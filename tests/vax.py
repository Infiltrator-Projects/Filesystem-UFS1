# SPDX-License-Identifier: GPL-3.0-or-later
"""Exchange disposable RA81 partitions with an offline VAX-11/780."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import pexpect

version = sys.argv[1]
assert version in ("42", "43")
# Each pair uses the same physical RA81 but a different mkfs geometry.
# The native formatter discards the trailing incomplete fragment.
layouts = (
    (32, 16, 8192, 1024, 16), (32, 16, 4096, 512, 8),
    (32, 8, 8192, 2048, 16), (32, 16, 4096, 4096, 8),
    (22, 19, 4096, 1024, 16), (51, 14, 8192, 1024, 16),
)
if len(sys.argv) == 2:
    # Keep system.dsk and the verified boot loader immutable. Each
    # geometry has its own pair of blank disks and fresh root clones.
    for number in range(len(layouts) + 1):
        with tempfile.TemporaryDirectory(dir=".") as tmp:
            work = Path(tmp)
            for name in ("exchange", "UFS1.so", "boot42", "system.dsk"):
                (work / name).symlink_to(Path(name).resolve(strict=True))
            subprocess.run(
                [sys.executable, "-u", str(Path(__file__).resolve()), version, str(number)],
                cwd=work, check=True,
            )
    print("Berkeley", version, "six partition layouts and whole RA81, a fresh root installation, 29 cold boots and 57 native fsck runs PASS")
    sys.exit(0)
layout = int(sys.argv[2])
assert len(sys.argv) == 3 and 0 <= layout <= len(layouts)
whole = layout == len(layouts)
if whole:
    layout = 0
variant = 3 + layout * 2 + int(version == "43")
geometry = layouts[layout]
fragment_sectors = geometry[3] // 512
partition = 891072 if whole else 15884
sectors = partition // fragment_sectors * fragment_sectors
print("Berkeley format variant", variant, "mkfs", *geometry, "usable sectors", sectors, flush=True)

assert Path("system.dsk").is_file() and Path("boot42").is_file()
assert not Path("native.dsk").exists()
drive_bytes = 891072 * 512
assert Path("system.dsk").stat().st_size == drive_bytes + 512
# The 4.2BSD GENERIC kernel probes only ra0 and ra1. Exchange the
# two media origins on sequential cold boots using the same controller.
config = """set verify
set cpu 8m
set rq0 ra81
set rq0 noautosize
att -f rq0 simh root.dsk
set rq1 ra81
set rq1 noautosize
att -f rq1 simh {data}
set rq2 dis
set rq3 dis
set rp dis
set lpt dis
set rl dis
set tq dis
set tu dis
set tti 7b
set tto 7b
load -o boot42 0
d r10 9
d r11 2
run 2
"""


def driver(stage):
    subprocess.run(["./exchange", "./UFS1.so", version, stage, "whole" if whole else str(variant)], check=True)


def console(text):
    for line in text.splitlines():
        if line:
            print("VAX |", line, flush=True)


def boot(first, data, install=False):
    print("Cold boot", version, data, "outbound" if first else "return", flush=True)
    Path("boot.ini").write_text(config.format(data=data))
    # Boot a fresh copy each time to exclude the guest's buffer cache.
    subprocess.run(["cp", "--sparse=always", "system.dsk", "root.dsk"], check=True)
    # The archive also has a simulator footer outside the RA81 address space.
    with open("root.dsk", "r+b") as root:
        root.truncate(drive_bytes)
    driver("install" if install else "system")
    child = pexpect.spawn("vax780", ["boot.ini"], echo=False, encoding="latin-1", timeout=90)
    child.delaybeforesend = 0

    def prompt(command):
        # SIMH's console can overrun the guest receiver when the host
        # is busy. The original tty echoes input one byte at a time.
        # Wait for that acknowledgement before sending the next byte.
        for ch in command:
            child.send(ch)
            child.expect_exact(ch)
            if child.before:
                raise RuntimeError(("Unexpected console input", command, child.before))
        console(command)
        child.send("\r")
        if child.expect([r"[\r\n]# ", r"sim> "]):
            raise RuntimeError("Unexpected simulator stop")
        console(child.before)
        return [s.strip() for s in child.before.splitlines() if s.strip()]

    def run(command, expected=()):
        lines = prompt(command)
        if lines != list(expected):
            raise AssertionError((command, lines, expected))

    def check(raw):
        lines = prompt("/etc/fsck -n " + raw)
        phases = [int(x[9]) for x in lines if re.match(r"^\*\* Phase [1-5] - ", x)]
        assert phases == [1, 2, 3, 4, 5], lines
        assert any(re.match(r"^\d+ files, \d+ used, \d+ free ", x) for x in lines), lines
        for line in lines:
            if raw=="/dev/rra0a" and line=="** Root file system":
                continue
            assert line.startswith(("** " + raw, "** Last Mounted on", "** Phase ")) or re.match(
                r"^\d+ files, \d+ used, \d+ free ", line), line

    def finish():
        run("sync")
        run("sync")
        run("sync")
        child.sendcontrol("e")
        child.expect_exact("sim> ")
        child.sendline("quit")
        child.expect(pexpect.EOF)
        child.close()
        assert child.exitstatus == 0 and not child.signalstatus
        assert Path(data).stat().st_size == drive_bytes
        driver("reopen")

    try:
        if child.expect_exact(["4." + version[1] + " BSD UNIX", "sim> "]):
            raise RuntimeError("Simulator stopped before the kernel banner")
        console(child.before + child.after)
        if child.expect([r"[\r\n]# ", r"sim> "]):
            raise RuntimeError("Unexpected simulator stop")
        console(child.before)
        run("cat /ufsproof", ["root-provider"])
        run("echo root-bsd >>/ufsproof")
        run("cat /ufsproof", ["root-provider", "root-bsd"])
        if install:
            run("sync")
            run("sync")
            run("sync")
            check("/dev/rra0a")
            finish()
            print("Installed Berkeley root boot, shell write, native fsck and cold provider check PASS")
            return
        run("cd /dev")
        prompt("/bin/sh MAKEDEV ra1")
        run("cd /")
        run("mkdir /exchange")
        part = "c" if whole else "a"
        raw, dev = "/dev/rra1" + part, "/dev/ra1" + part
        if first and data == "native.dsk":
            out = prompt("/etc/mkfs " + raw + f" {partition} " + " ".join(map(str, geometry)))
            assert any(re.search(rf":\s+{sectors} sectors\b", line) for line in out), out
        check(raw)
        run("/etc/mount " + dev + " /exchange")
        run("cd /exchange")
        if whole:
            if first:
                run("echo vax >guest")
            else:
                run("cat guest", ["vax", "provider"])
                run("echo confirmed >>guest")
                run("echo vax >>edge")
        elif first:
            if data == "provider.dsk":
                run("cat relative", ["from-provider"])
                run("echo updated >>alias")
                run("cat host/file", ["from-provider", "updated"])
            run("mkdir guest")
            run("echo from-vax >guest/file")
            run("ln guest/file fromguest")
            run("cat fromguest", ["from-vax"])
        else:
            for name in ("back", "return", "fromguest"):
                run("cat " + name, ["from-vax", "round-trip"])
            recovered, tree, cycle, relinked, *forest = Path(data + ".names").read_text().splitlines()
            assert len(set(forest)) == len(forest) == 4
            assert all(re.fullmatch(r"lost\+found/#[0-9]+", name) for name in (recovered, tree, relinked, *forest))
            assert re.fullmatch(r"lost\+found/#[0-9]+(?:/down)?", cycle)
            run("cat " + recovered, ["reconnected"])
            run("cat " + tree + "/sub/leaf", ["recovered-tree"])
            run("cat " + cycle + "/text", ["cycle-data"])
            run("cat " + relinked + "; echo", ["gone"])
            run("cat damage/guard; echo", ["guard"])
            run("echo from-berkeley >damage/guard")
            run("dd if=second bs=10 count=1 2>/dev/null", ["duplicate"])
            run("echo guest-copy >second")
            run("dd if=first bs=10 count=1 2>/dev/null", ["duplicate"])
            run("cat jump/through", ["resolved"])
            run("echo native >>jump/through")
            run("cat resolved", ["resolved", "native"])
            run("cat sharedleaf", ["recovered-tree"])
            for directory in forest:
                run("cat " + directory + "/data", ["forest"])
            block = geometry[2]
            run(f"dd if=sparse bs={block} skip={12 + block // 4} 2>/dev/null", ["double-data"])
            run("echo truncated-bsd >sparse")
            run("cat sparse", ["truncated-bsd"])
            run("cat renamed kept charged", ["surviving-data", "old-name", "quota-data"])
            for name, kind, minor in (("devb", "b", 12), ("devc", "c", 13)):
                result = prompt("ls -l " + name)
                assert len(result) == 1 and result[0].startswith(kind), result
                assert re.search(rf"\b7,\s*{minor}\b", result[0]), result
                # Only manipulate the directory entries. No device I/O.
                run("rm -f " + name)
                run(f"/etc/mknod {name} {kind} 7 {minor}")
            result = prompt("ls -l socketnode")
            assert len(result) == 1 and result[0].startswith("s"), result
            run("ln socketnode socketlink")
            run("rm -f socketnode")
            # Build once on each disk. Reject any byte difference before
            # running the executable from the exchange partition. Both
            # /usr and /tmp belong to a fresh disposable system clone.
            run("/etc/mount /dev/ra0h /usr")
            run("/bin/cc -o local local.c")
            run("/bin/cc -o /tmp/ufslocal local.c")
            run("sync")
            run("cmp local /tmp/ufslocal")
            run("./local " + version, ["quota and last close", "permissions and rmdir", "bound"])
            run("rm -f local /tmp/ufslocal local.c")
            run("/etc/umount /dev/ra0h")
            run("ln guestnode guestlink")
            result = prompt("ls -l guestlink")
            assert len(result) == 1 and result[0].startswith("s"), result
            run("rm -f guestlink")
            run("mv back checked")
            run("cat checked", ["from-vax", "round-trip"])
        run("cd /")
        run("sync")
        run("/etc/umount " + dev)
        check(raw)
        finish()
    except Exception:
        console(child.before or "")
        raise
    finally:
        child.close(force=True)


driver("prepare")
# Both guest and provider see partition a or c of the disposable data drive.
for path in ("native.dsk", "provider.dsk"):
    with open(path, "xb" if path.startswith("native") else "r+b") as disk:
        disk.truncate(drive_bytes)
if whole:
    boot(True, "provider.dsk", install=True)
for stage in (True, False):
    if not stage:
        driver("return")
    for medium in ("provider.dsk", "native.dsk"):
        boot(stage, medium)
driver("verify")
print("UFS1 VAX 4." + version[1] + "BSD bidirectional exchange and native fsck PASS")
