# SPDX-License-Identifier: GPL-3.0-or-later
"""Exchange disposable RA81 partitions with an offline VAX-11/780."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import pexpect

version = sys.argv[1]
assert version in ("42", "43")
assert Path("system.dsk").is_file() and Path("boot42").is_file()
assert not Path("native.dsk").exists()
Path("boot.ini").write_text("""set rq0 ra81
att rq0 root.dsk
set rq1 ra81
att rq1 provider.dsk
set rq2 ra81
att rq2 native.dsk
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
""")


def driver(stage):
    subprocess.run(["./exchange", "./UFS1.so", version, stage], check=True)


def console(text):
    for line in text.splitlines():
        if line:
            print("VAX |", line, flush=True)


def boot(first):
    # Boot a fresh copy each time to exclude the guest's buffer cache.
    shutil.copyfile("system.dsk", "root.dsk")
    child = pexpect.spawn("vax780", ["boot.ini"], echo=False, encoding="latin-1", timeout=90)
    child.delaybeforesend = 0

    def send(command):
        for ch in command + "\r":
            child.send(ch)
            time.sleep(0.012)

    def prompt(command):
        send(command)
        child.expect(r"[\r\n]# ")
        console(child.before)
        return [s.strip() for s in child.before.splitlines() if s.strip() and s.strip() != command]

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
            assert line.startswith(("** " + raw, "** Last Mounted on", "** Phase ")) or re.match(
                r"^\d+ files, \d+ used, \d+ free ", line), line

    try:
        child.expect_exact("4." + version[1] + " BSD UNIX")
        console(child.before + child.after)
        child.expect(r"[\r\n]# ")
        console(child.before)
        run("cd /dev")
        prompt("/bin/sh MAKEDEV ra1 ra2")
        run("cd /")
        run("mkdir /exchange")
        for unit in ("1", "2"):
            raw, dev = "/dev/rra" + unit + "a", "/dev/ra" + unit + "a"
            if first and unit == "2":
                out = prompt("/etc/mkfs " + raw + " 15884 51 14 8192 1024 16")
                assert any("15884 sectors" in line for line in out), out
            check(raw)
            run("/etc/mount " + dev + " /exchange")
            run("cd /exchange")
            if first:
                if unit == "1":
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
                run("mv back checked")
                run("cat checked", ["from-vax", "round-trip"])
            run("cd /")
            run("sync")
            run("/etc/umount " + dev)
            check(raw)
        run("sync")
        child.sendcontrol("e")
        child.expect_exact("sim> ")
        child.sendline("quit")
        child.expect(pexpect.EOF)
    except Exception:
        console(child.before or "")
        raise
    finally:
        child.close(force=True)


driver("prepare")
# The controller exposes an entire drive, the provider only partition a.
for path in ("native.dsk", "provider.dsk"):
    with open(path, "xb" if path.startswith("native") else "r+b") as disk:
        disk.truncate(891072 * 512)
boot(True)
driver("return")
boot(False)
print("UFS1 VAX 4." + version[1] + "BSD bidirectional exchange and native fsck PASS")
