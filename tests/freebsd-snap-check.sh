#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# FreeBSD 14 fsck_ffs setup() calls ginode() on snapshots before
# setinodebuf() sets inode.c's static time. Nonzero UFS1 times then
# appear to be in the future even on kernel-created snapshots.
# Scan a fresh, ordinary UFS1 volume first in the same fsck process.
# Keep both volumes read-only during the check. Require all five
# passes on BOTH devices and reject every consistency warning.
set -eu
dir=$(mktemp -d)
ref=
cleanup(){
    if [ -n "$ref" ]; then mdconfig -d -u "${ref#md}"; fi
    rm -f "$dir/ref.img" "$dir/log"
    rmdir "$dir"
}
trap cleanup EXIT
truncate -s 32m "$dir/ref.img"
ref=$(mdconfig -a -t vnode -f "$dir/ref.img")
newfs -O 1 -U -b 16384 -f 4096 "/dev/$ref"
rc=0
fsck_ffs -f -n "/dev/$ref" "/dev/$1" > "$dir/log" 2>&1 || rc=$?
cat "$dir/log"
test "$rc" -eq 0
for n in 1 2 3 4 5; do
    test "$(grep -c "Phase $n " "$dir/log")" = 2
done
if grep -Ei 'INCORRECT|UNEXPECTED|BAD SUPER|SALVAGE|FIX\?|REBUILD\?|ADJUST\?|CORRECT\?|MISSING|UNALLOCATED|ALLOCATED INODE.*UNREFERENCED|SETTING DIRTY|NON-SNAPSHOT|FAILED' "$dir/log"; then exit 1; fi
