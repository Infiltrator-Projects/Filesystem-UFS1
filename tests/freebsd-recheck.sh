#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
mnt=$(mktemp -d)
device=
mounted=0
detach(){
    if [ "$mounted" = 1 ];then umount "$mnt";mounted=0;fi
    if [ -n "$device" ];then mdconfig -d -u "${device#md}";device=;fi
}
trap 'detach; rmdir "$mnt"' EXIT
uname -a
cc -Wall -Wextra -Werror -o /tmp/ufsquota tests/freebsd-quota.c -lutil
for profile in portable aggressive;do
    for state in enabled disabled;do
        image="$PWD/returned/tunefs-j-$profile-$state.img"
        device=$(mdconfig -a -t vnode -f "$image")
        fsck_ffs -f -n "/dev/$device" >/tmp/check-j.log 2>&1 || { cat /tmp/check-j.log;exit 1; }
        if grep -Ei 'INCORRECT|UNEXPECTED|BAD SUPER|SALVAGE|FIX\?|REBUILD\?|ADJUST\?|CORRECT\?|MISSING|UNALLOCATED|ALLOCATED INODE.*UNREFERENCED' /tmp/check-j.log;then exit 1;fi
        tunefs -p "/dev/$device" > /tmp/journal-tuning.log 2>&1
        grep -F '(-j)' /tmp/journal-tuning.log | grep -E "[[:space:]]$state[[:space:]]*$"
        grep -F '(-n)' /tmp/journal-tuning.log | grep -E '[[:space:]]enabled[[:space:]]*$'
        mount -t ufs "/dev/$device" "$mnt"
        mounted=1
        test "$(cat "$mnt/journal-keep")" = keep
        test "$(stat -f '%z' "$mnt/.sujournal")" -eq 4194304
        if [ "$state" = disabled ];then rm "$mnt/.sujournal";fi
        printf 'updated' > "$mnt/kernel-edit"
        sync
        umount "$mnt";mounted=0
        fsck_ffs -f -n "/dev/$device"
        mount -t ufs -o ro "/dev/$device" "$mnt";mounted=1
        test "$(cat "$mnt/kernel-edit")" = updated
        if [ "$state" = enabled ];then test -s "$mnt/.sujournal";else test ! -e "$mnt/.sujournal";fi
        detach
        echo "FreeBSD verified $profile SUJ $state, native writes and cold reopen"
    done
done
for profile in portable aggressive;do
    image="$PWD/returned/$profile.img"
    test "$(stat -f '%z' "$image")" = 100663296
    device=$(mdconfig -a -t vnode -f "$image")
    fsck_ffs -f -n "/dev/$device" > /tmp/check.log 2>&1 || { cat /tmp/check.log; exit 1; }
    cat /tmp/check.log
    if grep -Ei 'INCORRECT|UNEXPECTED|BAD SUPER|SALVAGE|FIX\?|REBUILD\?|ADJUST\?|CORRECT\?|MISSING|UNALLOCATED|ALLOCATED INODE.*UNREFERENCED' /tmp/check.log; then exit 1; fi
    tunefs -p "/dev/$device" > /tmp/tuning.log 2>&1
    cat /tmp/tuning.log
    for setting in 'n enabled' 't enabled' 'e 512' 'm 6%' 'k 128' 's 48' 'o space' 'f 16384';do
        flag=${setting% *}
        value=${setting#* }
        grep -F "(-$flag)" /tmp/tuning.log | grep -E "[[:space:]]$value[[:space:]]*$"
    done
    # Change the same field with FreeBSD. Check the result independently
    # in the unmounted primary and all alternate superblocks.
    tunefs -A -k 95 "/dev/$device"
    readword(){ od -An -tu4 -j "$1" -N 4 "$image" | tr -d '[:space:]'; }
    ratio=$(readword 8248)
    frag=$(readword 8244)
    groups=$(readword 8236)
    fpg=$(readword 8380)
    sblk=$(readword 8200)
    want=$((95 / ratio * ratio))
    copy=-1
    while [ "$copy" -lt "$groups" ]; do
        pos=8192
        if [ "$copy" -ge 0 ];then pos=$(((copy*fpg+sblk)*frag));fi
        test "$(od -An -tu8 -j "$((pos+880))" -N 8 "$image" | tr -d '[:space:]')" = "$want"
        copy=$((copy+1))
    done
    echo "FreeBSD $profile read provider metadata space and set $want fragments on all copies"
    # Read the inode count from the unmounted little-endian newfs
    # image, then ask the kernel for the two inode numbers independently.
    ipg=$(od -An -tu4 -j 8376 -N 4 "$image" | tr -d '[:space:]')
    test "$ipg" -gt 0
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test "$(cat "$mnt/native/text")" = FreeBSD-test
    test -f "$mnt/older" && test ! -s "$mnt/older" || exit 1
    test ! -e "$mnt/after-save"
    test ! -e "$mnt/second-view"
    /tmp/ufsquota "$mnt" verify
    test "$(cat "$mnt/second/check")" = multi-group
    parent=$(stat -f '%i' "$mnt/second")
    child=$(stat -f '%i' "$mnt/second/check")
    test "$((parent / ipg))" -eq "$((child / ipg))"
    echo "FreeBSD $profile verified directory and child in cylinder group $((parent / ipg))"
    test "$(stat -f '%l' "$mnt/second/check")" = 391
    last=$(printf '%0255d' 389)
    test "$(cat "$mnt/second/links/$last")" = multi-group
    test "$(stat -f '%z' "$mnt/large")" = 65537
    test "$(tail -c 3 "$mnt/tiers")" = xyz
    dd if=/dev/zero of="$mnt/beyond" bs=1m count=70
    sync
    umount "$mnt"; mounted=0
    fsck_ffs -f -n "/dev/$device"
    mount -t ufs -o ro "/dev/$device" "$mnt"; mounted=1
    test "$(stat -f '%z' "$mnt/beyond")" = 73400320
    test "$(cat "$mnt/native/text")" = FreeBSD-test
    echo "FreeBSD checked $profile growth, 70 MB allocation and triple-indirect data"
    detach
done
for image in returned/salvaged-*.img; do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_salvage(){
        fsck_ffs -f -n "/dev/$device" > /tmp/check.log 2>&1 || { cat /tmp/check.log; exit 1; }
        cat /tmp/check.log
        if grep -Ei 'INCORRECT|UNEXPECTED|BAD SUPER|SALVAGE|FIX[?]|REBUILD[?]|ADJUST[?]|CORRECT[?]|MISSING|UNALLOCATED|UNREFERENCED|DUPLICATE|WRONG' /tmp/check.log;then exit 1;fi
    }
    check_salvage
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test "$(cat "$mnt"/lost+found/#*/sub/proof)" = survived
    test "$(cat "$mnt/intact/live")" = safe
    test "$(stat -f '%l' "$mnt/first")" = 2
    test "$(cat "$mnt/locked")" = keep
    test -p "$mnt/pipe"
    test "$(stat -f '%i' "$mnt/first")" = "$(stat -f '%i' "$mnt/other")"
    test "$(stat -f '%i' "$mnt/first")" != "$(stat -f '%i' "$mnt/second")"
    block=$(od -An -tu4 -j 8240 -N 4 "$image" | tr -d '[:space:]')
    double_at=$(((12+block/4)*block+11))
    for file in first second;do
        test "$(dd if="$mnt/$file" bs=1 skip="$double_at" count=6 2>/dev/null)" = double
    done
    test "$(tail -c 6 "$mnt/first")" = triple
    test "$(tail -c 6 "$mnt/second")" = triple
    printf checked > "$mnt/other"
    test "$(cat "$mnt/short")" = checked
    test "$(head -c 8 "$mnt/second")" = original
    umount "$mnt"; mounted=0
    check_salvage
    mount -t ufs -o ro "/dev/$device" "$mnt"; mounted=1
    test "$(cat "$mnt/first")" = checked
    test "$(tail -c 6 "$mnt/second")" = triple
    detach
    echo "FreeBSD native fsck, recovered directory, private data after kernel truncation and cold remount $image PASS"
done
for image in returned/edited-*.img returned/replayed-*.img; do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean(){
        fsck_ffs -f -n "/dev/$device" > /tmp/check.log 2>&1 || { cat /tmp/check.log; exit 1; }
        cat /tmp/check.log
        if grep -Ei 'INCORRECT|UNEXPECTED|BAD SUPER|SALVAGE|FIX\?|REBUILD\?|ADJUST\?|CORRECT\?|MISSING|UNALLOCATED|ALLOCATED INODE.*UNREFERENCED' /tmp/check.log; then exit 1; fi
    }
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    case "$image" in
        *replayed-*)
            test -f "$mnt/frombsd"
            test "$(stat -f '%l' "$mnt/frombsd")" = 1
            test -f "$mnt/.sujournal"
            printf 'post-replay' > "$mnt/frombsd"
            umount "$mnt"
            mounted=0
            check_clean
            mount -t ufs -o ro "/dev/$device" "$mnt"
            mounted=1
            test "$(cat "$mnt/frombsd")" = post-replay
            detach
            echo "FreeBSD verified SUJ repair, fsck and remount on $image"
            continue ;;
    esac
    test "$(cat "$mnt/edited")" = checked
    test ! -e "$mnt/pending-dir"
    test "$(cat "$mnt/frombsd")" = FreeBSD
    test "$(cat "$mnt/locked")" = keep
    test -p "$mnt/pipe"
    test -p "$mnt/fifo"
    test "$(stat -f '%l' "$mnt/fifo2")" = 2
    test -c "$mnt/special"
    test "$(stat -f '%r' "$mnt/special")" = 10759
    test "$(stat -f '%f' "$mnt/protected")" = 2
    test "$(cat "$mnt/append")" = prefix-tail
    test "$(stat -f '%f' "$mnt/append")" = 4
    printf '%s' '-bsd' >> "$mnt/append"
    test "$(cat "$mnt/append")" = prefix-tail-bsd
    test "$(cat "$mnt/survivor")" = old
    test "$(stat -f '%l' "$mnt/survivor")" = 1
    test ! -e "$mnt/source"
    test "$(cat "$mnt/target")" = new
    test "$(stat -f '%f' "$mnt/target")" = 40833
    modified=$(stat -f '%m' "$mnt/clock")
    test "$modified" -gt 0
    test "$modified" -le "$(date +%s)"
    test "$modified" = "$(stat -f '%c' "$mnt/clock")"
    chflags 0 "$mnt/target"
    chflags nouchg "$mnt/protected"
    echo "FreeBSD flags, append, replacement and normalized unsigned UFS1 mtime PASS"
    printf unlocked > "$mnt/protected"
    case "$image" in *-10.img) test -f "$mnt/.sujournal";; esac
    printf FreeBSD > "$mnt/again"
    umount "$mnt"
    mounted=0
    check_clean
    detach
    echo "FreeBSD verified clean remount and writes on $image"
done

for image in returned/acl-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    tunefs -p "/dev/$device" > /tmp/acl-tuning.log 2>&1
    cat /tmp/acl-tuning.log
    case "$image" in
        *-posix-*) enabled=a; disabled=N ;;
        *-nfs4-*) enabled=N; disabled=a ;;
        *) exit 1 ;;
    esac
    grep -F "(-$enabled)" /tmp/acl-tuning.log | grep -E '[[:space:]]enabled[[:space:]]*$'
    grep -F "(-$disabled)" /tmp/acl-tuning.log | grep -E '[[:space:]]disabled[[:space:]]*$'
    tunefs -A "-$enabled" disable "/dev/$device"
    check_clean
    mount -t ufs -o ro "/dev/$device" "$mnt"
    mounted=1
    test "$(cat "$mnt/native/text")" = FreeBSD-test
    detach
    echo "FreeBSD tunefs read and disabled ACL mode and rechecked $image"
done
for image in returned/links-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test "$(stat -f '%l' "$mnt/target")" = 65500
    test "$(cat "$mnt/packed/65497")" = payload
    if ln "$mnt/target" "$mnt/overflow";then exit 1;fi
    test ! -e "$mnt/overflow"
    rm "$mnt/again"
    test "$(stat -f '%l' "$mnt/target")" = 65499
    ln "$mnt/packed/00000" "$mnt/reuse"
    test "$(stat -f '%l' "$mnt/reuse")" = 65500
    printf native > "$mnt/reuse"
    test "$(cat "$mnt/packed/65497")" = native
    umount "$mnt"
    mounted=0
    check_clean
    detach
    echo "FreeBSD verified 65500 links, overflow refusal and reuse on $image"
done
cc -Wall -Wextra -Werror -o /tmp/ufs-live-snap tests/freebsd-snapshot-live.c
for image in returned/transfer-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    sh tests/freebsd-snap-check.sh "$device" 2 transfer
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test "$(stat -f '%z' "$mnt/large")" = 5242880
    test "$(head -c 8 "$mnt/large")" = LIVEDATA
    printf KERNELIO | dd of="$mnt/large" bs=8 seek=131072 conv=notrunc
    sync
    test "$(dd if="$mnt/large" bs=8 skip=131072 count=1 2>/dev/null)" = KERNELIO
    # Read the older image as the kernel replaces two disjoint ranges.
    # Keep one writable descriptor open across removal of its only name.
    exec 8<> "$mnt/large"
    /tmp/ufs-live-snap "$mnt"
    dd if=/dev/zero of="$mnt/large" bs=16384 seek=128 count=64 conv=notrunc &
    a=$!
    dd if=/dev/zero of="$mnt/large" bs=16384 seek=192 count=64 conv=notrunc &
    b=$!
    wait "$a"
    wait "$b"
    sync
    dd if="$mnt/large" of=/tmp/live-ranges bs=1m skip=2 count=2
    dd if=/dev/zero of=/tmp/zero-ranges bs=1m count=2
    cmp /tmp/live-ranges /tmp/zero-ranges
    rm /tmp/live-ranges /tmp/zero-ranges
    rm "$mnt/large"
    printf 'retained' >&8
    test ! -e "$mnt/large"
    exec 8>&-
    sync
    dd if="$mnt/later" of=/tmp/transfer-cold.img bs=1m count=32
    rm "$mnt/later"
    sync
    umount "$mnt"
    mounted=0
    check_clean
    detach
    for name in first later cold;do
        device=$(mdconfig -a -t vnode -f "/tmp/transfer-$name.img" -o readonly)
        mount -t ufs -o ro "/dev/$device" "$mnt"
        mounted=1
        word=ORIGINAL
        expected=0d1832f974667eb80604060d167044e33e59c2e976a179145a620dd7399aebf9
        if [ "$name" != first ];then
            word='SECOND!!'
            expected=d787b33ff25a43c482f22a580469d49d2e5be33ebad1d4fd94d0a65a595cd8ab
        fi
        test "$(sha256 -q "$mnt/large")" = "$expected"
        test "$(head -c 8 "$mnt/large")" = "$word"
        test "$(stat -f '%z' "$mnt/large")" = 22020096
        test "$(stat -f '%z' "$mnt/.sujournal")" = 0
        test "$(dd if="$mnt/large" bs=8 skip=131072 count=1 2>/dev/null)" = SHAREDIT
        test "$(tail -c 8 "$mnt/large")" = ORIGTAIL
        detach
        rm "/tmp/transfer-$name.img"
    done
    echo "FreeBSD verified low-space SUJ snapshots, kernel write and oldest-first ownership transfer on $image"
done
for image in returned/tight-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test "$(stat -f '%z' "$mnt/large")" = 10485760
    test "$(head -c 8 "$mnt/large")" = MODIFIED
    # Change one block that was still shared when the provider closed.
    printf KERNELIO | dd of="$mnt/large" bs=8 seek=131072 conv=notrunc
    sync
    test "$(dd if="$mnt/large" bs=8 skip=131072 count=1 2>/dev/null)" = KERNELIO
    dd if="$mnt/saved/point" of=/tmp/tight-ufs1.img bs=1m count=32
    rm "$mnt/saved/point"
    umount "$mnt"
    mounted=0
    check_clean
    detach
    device=$(mdconfig -a -t vnode -f /tmp/tight-ufs1.img -o readonly)
    check_clean
    mount -t ufs -o ro "/dev/$device" "$mnt"
    mounted=1
    test "$(stat -f '%z' "$mnt/large")" = 27262976
    test "$(head -c 8 "$mnt/large")" = ORIGINAL
    test "$(dd if="$mnt/large" bs=8 skip=131072 count=1 2>/dev/null)" = SHAREDIT
    test "$(tail -c 8 "$mnt/large")" = ORIGTAIL
    test ! -e "$mnt/saved/point"
    detach
    rm /tmp/tight-ufs1.img
    echo "FreeBSD verified low-space snapshot, shared kernel write and 16 MB of retained data on $image"
done
for image in returned/point-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test "$(cat "$mnt/before")" = modified
    test -f "$mnt/later"
    test -f "$mnt/point"
    printf kernel > "$mnt/before"
    # Extract the saved image through the kernel's own snapshot reader.
    dd if="$mnt/point" of=/tmp/saved-ufs1.img bs=1m count=64
    rm "$mnt/point"
    umount "$mnt"
    mounted=0
    check_clean
    detach
    device=$(mdconfig -a -t vnode -f /tmp/saved-ufs1.img -o readonly)
    check_clean
    mount -t ufs -o ro "/dev/$device" "$mnt"
    mounted=1
    test "$(head -c 8 "$mnt/before")" = original
    test "$(tail -c 8 "$mnt/before")" = indirect
    test ! -e "$mnt/later"
    detach
    rm /tmp/saved-ufs1.img
    echo "FreeBSD checked provider snapshot, mutation, removal and saved image on $image"
done

for image in returned/frozen-*.img returned/restored-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    case "$image" in
        *frozen-*)
            test "$(cat "$mnt/plain")" = edited
            test "$(cat "$mnt/stable")" = pinned
            test "$(dd if="$mnt/shared" bs=1 skip=524288 count=7 2>/dev/null)" = newdata
            dd if="$mnt/point" of=/tmp/previous.img bs=1m count=64
            rm "$mnt/point"
            umount "$mnt"
            mounted=0
            check_clean
            detach
            device=$(mdconfig -a -t vnode -f /tmp/previous.img -o readonly)
            check_clean
            mount -t ufs -o ro "/dev/$device" "$mnt"
            mounted=1
            ;;
    esac
    test "$(cat "$mnt/plain")" = before
    test "$(cat "$mnt/stable")" = steady
    test "$(dd if="$mnt/shared" bs=1 skip=524288 count=7 2>/dev/null)" = olddata
    detach
    case "$image" in *frozen-*) rm /tmp/previous.img;; esac
    echo "FreeBSD verified shared snapshot preservation and native file contents on $image"
done

for image in returned/cold-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    case "$image" in
        *cold-second-*) test "$(cat "$mnt/plain")" = 'after!' ;;
        *) test "$(cat "$mnt/plain")" = before ;;
    esac
    case "$image" in
        *cold-journal-*) test -s "$mnt/.sujournal" ;;
    esac
    test "$(cat "$mnt/stable")" = steady
    test "$(dd if="$mnt/shared" bs=1 skip=524288 count=7 2>/dev/null)" = olddata
    printf resumed > "$mnt/after-recovery"
    sync
    umount "$mnt"
    mounted=0
    check_clean
    mount -t ufs -o ro "/dev/$device" "$mnt"
    mounted=1
    test "$(cat "$mnt/after-recovery")" = resumed
    detach
    echo "FreeBSD checked recovered kernel snapshot before and after native writes on $image"
done

for image in returned/orphan-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test ! -e "$mnt/frombsd"
    case "$image" in
        *orphan-directory-*)
            mkdir "$mnt/frombsd"
            test -d "$mnt/frombsd/.."
            rmdir "$mnt/frombsd"
            echo "FreeBSD reused a recovered SUJ directory on $image"
            ;;
    esac
    printf reusable > "$mnt/frombsd"
    umount "$mnt"
    mounted=0
    check_clean
    mount -t ufs -o ro "/dev/$device" "$mnt"
    mounted=1
    test "$(cat "$mnt/frombsd")" = reusable
    detach
    echo "FreeBSD checked SUJ orphan reclamation, reuse and remount on $image"
done

for image in returned/truncated-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test "$(stat -f '%z' "$mnt/frombsd")" = 213009
    test "$(tail -c 17 "$mnt/frombsd")" = nnnnnnnnnnnnnnnnn
    truncate -s 213073 "$mnt/frombsd"
    tail -c 64 "$mnt/frombsd" > /tmp/zero-tail
    dd if=/dev/zero bs=64 count=1 2>/dev/null | cmp - /tmp/zero-tail
    umount "$mnt"
    mounted=0
    check_clean
    detach
    echo "FreeBSD checked indirect SUJ truncation, re-extension and discarded tail on $image"
done

for image in returned/many-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    printf C > "$mnt/value"
    dd if="$mnt/point00" of=/tmp/oldest.img bs=1m count=64
    rm "$mnt/point00"
    dd if="$mnt/point01" of=/tmp/newer.img bs=1m count=64
    rm "$mnt/point01"
    test "$(cat "$mnt/value")" = C
    umount "$mnt"
    mounted=0
    check_clean
    detach
    for name in oldest newer;do
        device=$(mdconfig -a -t vnode -f "/tmp/$name.img" -o readonly)
        check_clean
        mount -t ufs -o ro "/dev/$device" "$mnt"
        mounted=1
        if [ "$name" = oldest ];then
            test "$(cat "$mnt/value")" = A
        else
            test "$(cat "$mnt/value")" = B
            test "$(stat -f '%z' "$mnt/point00")" = 0
        fi
        detach
        rm "/tmp/$name.img"
    done
    echo "FreeBSD verified two distinct snapshot generations and oldest-first removal on $image"
done

# FreeBSD created both views with an overlapping indirect data block.
# Read each back after the provider changed that data and the kernel
# subsequently changed it again. Remove the younger snapshot first.
for image in returned/pair-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    check_clean
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test "$(cat "$mnt/plain")" = edited
    test "$(dd if="$mnt/shared" bs=1 skip=524288 count=7 2>/dev/null)" = newdata
    printf kernel3 | dd of="$mnt/shared" bs=1 seek=524288 conv=notrunc
    sync
    for name in second point;do
        dd if="$mnt/$name" of="/tmp/view-$name.img" bs=1m count=64
        rm "$mnt/$name"
    done
    umount "$mnt"
    mounted=0
    check_clean
    detach
    for name in second point;do
        device=$(mdconfig -a -t vnode -f "/tmp/view-$name.img" -o readonly)
        mount -t ufs -o ro "/dev/$device" "$mnt"
        mounted=1
        if [ "$name" = point ];then
            test "$(cat "$mnt/plain")" = before
        else
            test "$(cat "$mnt/plain")" = 'after!'
        fi
        test "$(dd if="$mnt/shared" bs=1 skip=524288 count=7 2>/dev/null)" = olddata
        detach
        rm "/tmp/view-$name.img"
    done
    echo "FreeBSD verified both kernel snapshots after provider and kernel edits on $image"
done

# Check the live SUJ file and the journal-free saved view separately.
for image in returned/jpoint-*.img returned/jrestore-*.img;do
    device=$(mdconfig -a -t vnode -f "$PWD/$image")
    case "$image" in
        *jpoint-*) sh tests/freebsd-snap-check.sh "$device" 2 ;;
        *jrestore-*) check_clean ;;
    esac
    mount -t ufs "/dev/$device" "$mnt"
    mounted=1
    test "$(stat -f '%z' "$mnt/.sujournal")" -eq 4194304
    case "$image" in
        *jpoint-*)
            test "$(head -c 6 "$mnt/value")" = edited
            test "$(dd if="$mnt/value" bs=1 skip=524288 count=8 2>/dev/null)" = replaced
            dd if="$mnt/later" of=/tmp/sujview.img bs=1m count=64
            rm "$mnt/first" "$mnt/later"
            ;;
        *jrestore-*)
            test "$(head -c 6 "$mnt/value")" = stable
            test "$(dd if="$mnt/value" bs=1 skip=524288 count=8 2>/dev/null)" = indirect
            ;;
    esac
    printf kernel > "$mnt/next"
    sync
    umount "$mnt"
    mounted=0
    check_clean
    detach
    case "$image" in
        *jpoint-*)
            device=$(mdconfig -a -t vnode -f /tmp/sujview.img -o readonly)
            mount -t ufs -o ro "/dev/$device" "$mnt"
            mounted=1
            test "$(stat -f '%z' "$mnt/.sujournal")" = 0
            test "$(head -c 6 "$mnt/value")" = second
            test "$(dd if="$mnt/value" bs=1 skip=524288 count=8 2>/dev/null)" = indirect
            detach
            rm /tmp/sujview.img
            ;;
    esac
    echo "FreeBSD verified SUJ journal, snapshot data and native writes on $image"
done
