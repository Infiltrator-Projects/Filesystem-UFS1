#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# FreeBSD 14 setup() reads each snapshot inode before setinodebuf()
# sets inode.c's clock. A forced read-only check reports a pair of
# diagnostics per nonzero snapshot timestamp, even for newfs/mksnap_ffs.
# Compare the exact pre-scan signature, require all five clean passes,
# then test native maintenance separately on a disposable byte copy.
set -eu
dir=$(mktemp -d)
clone=
cleanup(){
    if [ -n "$clone" ]; then mdconfig -d -u "${clone#md}"; fi
    rm -f "$dir/check.img" "$dir/log" "$dir/preen"
    rmdir "$dir"
}
trap cleanup EXIT
verify(){
    rc=0
    fsck_ffs -f -n "/dev/$1" > "$dir/log" 2>&1 || rc=$?
    cat "$dir/log"
    test "$rc" = 0
    awk -v count="$2" '
        /^SETTING DIRTY FLAG IN READ_ONLY MODE$/ && !phase && !prefix { prefix=1; next }
        /^$/ { next }
        /^UNEXPECTED SOFT UPDATE INCONSISTENCY$/ && !phase && prefix { prefix=0; ++hits; next }
        prefix { bad=1 }
        /^\*\* Phase [1-5] / { if ($3 != ++phase) bad=1 }
        /INCORRECT|UNEXPECTED|BAD SUPER|SALVAGE|FIX\?|REBUILD\?|ADJUST\?|CORRECT\?|MISSING|UNALLOCATED|ALLOCATED INODE.*UNREFERENCED|SETTING DIRTY|[Nn]on-snapshot|FAILED|MODIFIED/ { bad=1 }
        END { if (prefix || bad || phase!=5 || (hits && hits!=count)) exit 1 }
    ' "$dir/log"
}
verify "$1" "$2"
dd if="/dev/$1" of="$dir/check.img" bs=1m
clone=$(mdconfig -a -t vnode -f "$dir/check.img")
rc=0
fsck_ffs -p -f "/dev/$clone" > "$dir/preen" 2>&1 || rc=$?
cat "$dir/preen"
test "$rc" = 0
if grep -Ei 'UNEXPECTED|INCORRECT|SALVAGE|FAILED|REBUILT|ADJUSTED|CORRECTED|FIXED' "$dir/preen"; then exit 1; fi
verify "$clone" 0
