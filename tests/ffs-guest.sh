#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Only run in a disposable NetBSD or OpenBSD VM. Never use a host disk.
set -eu
os=$(uname -s)
arch=$(uname -m)
uname -a
case "$os/$arch" in
    NetBSD/amd64) tool=vndconfig; part=d;;
    NetBSD/sparc64) tool=vndconfig; part=c;;
    OpenBSD/amd64) tool=vnconfig; part=c;;
    *) exit 1;;
esac
out="$PWD/ffs-images"
mkdir -p "$out"
work=$(mktemp -d)
mkdir "$work/mnt"
mnt="$work/mnt"
image="$work/ffs.img"
attached=0
mounted=0
detach(){
    if [ "$mounted" = 1 ];then umount "$mnt";mounted=0;fi
    if [ "$attached" = 1 ];then "$tool" -u vnd0;attached=0;fi
}
trap 'detach; rm -f "$image" "$work/check"; rmdir "$mnt" "$work"' EXIT
raw=/dev/rvnd0$part
device=/dev/vnd0$part
check(){
    rc=0
    fsck_ffs -fn "$raw" > "$work/check" 2>&1 || rc=$?
    cat "$work/check"
    test "$rc" = 0
    if grep -Ei 'INCORRECT|UNEXPECTED|BAD SUPER|SALVAGE|FIX\?|REBUILD\?|ADJUST\?|CORRECT\?|MISSING|UNALLOCATED|UNREFERENCED' "$work/check";then exit 1;fi
}
dd if=/dev/zero of="$image" bs=1048576 count=64
if [ "$os" = NetBSD ];then
    newfs -F -O 1 -b 16384 -f 4096 "$image"
fi
"$tool" vnd0 "$image"
attached=1
if [ "$os" = OpenBSD ];then
    newfs -t ffs -O 1 -b 16384 -f 4096 "$raw"
fi
check
mount -t ffs "$device" "$mnt"
mounted=1
mkdir "$mnt/vendor"
printf 'native-%s' "$os" > "$mnt/vendor/text"
ln "$mnt/vendor/text" "$mnt/second"
ln -s vendor/text "$mnt/link"
dd if=/dev/zero of="$mnt/vendor/large" bs=16384 count=14
printf 'indirect' >> "$mnt/vendor/large"
umount "$mnt"
mounted=0
check
mount -t ffs -o ro "$device" "$mnt"
mounted=1
test "$(cat "$mnt/link")" = "native-$os"
test "$(cat "$mnt/second")" = "native-$os"
test "$(tail -c 8 "$mnt/vendor/large")" = indirect
detach
gzip -1c "$image" > "$out/$os-$arch.img.gz"
echo "Native $os $arch newfs, mount, fsck_ffs and remount PASS"
