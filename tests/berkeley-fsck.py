# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the Berkeley checkers for read-only use on disposable UFS1 test files.

The caller has already created the 32-bit disk layout shim and verified
the sources. Replace the VAX command line and device interface, not the
five checking passes. Keep in-memory pointers outside the disk structs.
"""
from pathlib import Path
import re
import sys

release = sys.argv[1]
assert release in ("42", "43")
wrapper = """
#include <sys/stat.h>
#include <stdarg.h>
#include <pwd.h>
#include <strings.h>
#include <ctype.h>
#include "shim.h"
#define dbtob(n) ((n)*512)
#define MAXPATHLEN 1024
#define getline bsd_getline
int dirscan();
int error(char*,...),errexit(char*,...),pfatal(char*,...),pwarn(char*,...);
extern struct csum *native_cs[MAXCSBUFS];
#define readcs(fs, i) native_cs[(i) >> (fs)->fs_csshift][(i) & ~(fs)->fs_csmask]
"""
if release == "43":
    wrapper = '#include <signal.h>\n' + wrapper + '#include "adapt-fsck.h"\n'
# Only the kernel portion of the original directory header supplies this.
header = Path("bsd-dir.h").read_text()
wrapper += header[header.index("struct dirtemplate {"):header.rindex("#endif")]
Path("check-host.h").write_text(wrapper)

main = """
struct csum *native_cs[MAXCSBUFS];
int main(int argc,char **argv){
    struct stat st;
    if(argc!=2||stat(argv[1],&st)||!S_ISREG(st.st_mode))return 2;
    nflag=1; checkfilesys(argv[1]);return 0;
}
"""
# Use real varargs so the diagnostics do not truncate host addresses.
printers = """
#define printer(nm,ex) int nm(char*fmt,...){va_list a;va_start(a,fmt);vprintf(fmt,a);va_end(a);ex;return 0;}
printer(error,(void)0)
printer(errexit,exit(8))
printer(pfatal,(void)0)
printer(pwarn,(void)0)
"""


def replace_span(source, start, end, replacement=""):
    first = source.index(start)
    return source[:first] + replacement + source[source.index(end, first + 1):]


for path in Path(".").glob("source-*"):
    name = path.name[len("source-"):]
    code = re.sub(r"^#include.*$", "", path.read_text(), flags=re.M)
    code = re.sub(r"^(?:int\s+\(\*signal\(\)\)\(\)|long\s+lseek\(\)|time_t\s+time\(\)|char\s+\*calloc.*);$",
                  "", code, flags=re.M)
    code = code.replace("%ld", "%d").replace("%lu", "%u")
    code = code.replace("sblock.fs_csp[j]", "native_cs[j]").replace("sblock.fs_cs(", "readcs(")
    if name in ("fsck.c", "main.c"):
        code = replace_span(code, "main(argc, argv)", "\ncheckfilesys(filesys)", main)
        if release == "43":
            code = code[:code.index("char *\nblockcheck(name)")]
        code = code.replace("sync();", "")
    if name in ("fsck.c", "setup.c"):
        code = replace_span(code, "if ((statb.st_mode & S_IFMT)", "if ((dfile.rfdes")
        code = code.replace("nflag || (dfile.wfdes = open(dev, 1)) < 0", "1")
        assert "open(dev, 1)" not in code
    if name == "fsck.c":
        code = code.replace("getpw((int)dp->di_uid, uidbuf)", "1")
        code = replace_span(code, "error(s1, s2, s3, s4)", "\npreendie()", printers)
        code = replace_span(code, "pwarn(s, a1, a2, a3, a4, a5, a6)", "\n#ifndef lint")
    if name == "utilities.c":
        code = replace_span(code, "errexit(s1, s2, s3, s4)", "\n#ifndef lint", printers)
    Path("adapt-" + name).write_text(code)
