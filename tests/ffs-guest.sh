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
    if grep -Ei 'INCORRECT|UNEXPECTED|BAD SUPER|SALVAGE|FIX\?|REBUILD\?|ADJUST\?|CORRECT\?|WRONG|BAD CG|SUMMARY INFORMATION BAD|MISSING|UNALLOCATED|UNREFERENCED' "$work/check";then exit 1;fi
}
if [ "${1:-}" = verify ];then
    for profile in portable aggressive portable-format aggressive-format \
        portable-4096 aggressive-4096 portable-8192 aggressive-8192 portable-32768 aggressive-32768 \
        portable-short aggressive-short portable-65536 aggressive-65536 \
        portable-f512 aggressive-f512 portable-f1024 aggressive-f1024 \
        portable-f4096 aggressive-f4096 portable-f8192 aggressive-f8192;do
        bytes=67108864
        case "$profile" in
            *-short) block=8192;bytes=62914560;;
            *-65536) block=65536;bytes=62914560;;
            *-4096|*-f512|*-f4096) block=4096;;
            *-f1024|*-f8192) block=8192;;
            *-8192) block=8192;;
            *-32768) block=32768;;
            *) block=16384;;
        esac
        gzip -dc "$out/$profile-return.img.gz" > "$image"
        test "$(wc -c < "$image" | tr -d '[:space:]')" = "$bytes"
        rm "$out/$profile-return.img.gz"
        "$tool" vnd0 "$image"
        attached=1
        check
        mount -t ffs "$device" "$mnt"
        mounted=1
        test "$(cat "$mnt/vendor/text")" = "shared-$os"
        test "$(cat "$mnt/second")" = "shared-$os"
        test "$(cat "$mnt/provider-link")" = provider
        test "$(cat "$mnt/provider-sym")" = provider
        test "$(cat "$mnt/exchange/renamed")" = provider
        test ! -e "$mnt/exchange/temp"
        test ! -e "$mnt/gone"
        test "$(tail -c 8 "$mnt/exchange/large")" = boundary
        test "$(wc -c < "$mnt/vendor/large" | tr -d '[:space:]')" = "$((block+1))"
        test "$(wc -c < "$mnt/exchange/large" | tr -d '[:space:]')" = "$((14*block+8))"
        if [ "$bytes" = 62914560 ];then
            test "$(wc -c < "$mnt/end-of-volume" | tr -d '[:space:]')" = 50331648
            test "$(tail -c 8 "$mnt/end-of-volume")" = EEEEEEEE
        fi
        printf 'returned' > "$mnt/provider-link"
        umount "$mnt"
        mounted=0
        check
        mount -t ffs -o ro "$device" "$mnt"
        mounted=1
        test "$(cat "$mnt/provider-sym")" = returned
        test "$(cat "$mnt/exchange/renamed")" = returned
        detach
        gzip -6c "$image" > "$out/$profile-cold.img.gz"
        echo "$os $arch $profile checked provider edits, wrote through a hard link and remounted PASS"
    done
    exit 0
fi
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
