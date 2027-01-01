#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Optional interoperability test only. Use the original Berkeley
# formatter with 32-bit VAX field widths on a hosted Linux compiler.
# Run it on temporary, ordinary files. Nothing enters the driver.
set -euo pipefail
test "$#" -gt 0
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
g++ -std=c++20 -Wall -Wextra -Werror -O2 -Iinclude -Imodule tests/berkeley.cpp -ldl -o "$work/check"
g++ -std=c++20 -Wall -Wextra -Werror -O2 -Iinclude -Imodule tests/berkeley-parameters.cpp -ldl -o "$work/parameters"
g++ -std=c++20 -Wall -Wextra -Werror -O2 -Iinclude -Imodule tests/tunefs.cpp -ldl -o "$work/tune"
g++ -std=c++20 -Wall -Wextra -Werror -O2 -Iinclude -Imodule tests/berkeley-capacity.cpp -ldl -o "$work/capacity"
for release in 42 43;do
dir="$work/$release"
mkdir "$dir"
unset BERKELEY_43
if [[ $release == 42 ]];then
    revision=688d422e29b5a00a8b3112d96fde7e442099d1bd
else
    revision=e7fc404b85bcd41c7723bb05136cd36bade9eae7
    export BERKELEY_43=1
fi
(
cd "$dir"
for path in sys/h/dir.h sys/h/fs.h sys/h/inode.h sys/sys/ufs_alloc.c etc/mkfs.c etc/ncheck.c etc/tunefs.c; do
    dst="$release-${path##*/}"
    if [[ -n "${BERKELEY_SOURCE:-}" ]]; then
        cp "$BERKELEY_SOURCE/$dst" "$dst"
    else
        curl --fail --silent --show-error --retry 3 --max-time 60 \
          "https://raw.githubusercontent.com/dspinellis/unix-history-repo/$revision/usr/src/$path" -o "$dst"
    fi
done
if [[ $release == 42 ]];then
sha256sum -c <<'SUM'
f5799150973027a6dad11c3c363062600e4ccc2bd63dc3e84edcbaa806f0e1b2  42-dir.h
f688f3e327ef89334269a4cc202a89889cb25072382bd7b68ede8817690bcb48  42-tunefs.c
574ea267d3da558a87e25c04b5c2e900ac09bcba8233b4d2935c2cdc8ceae91a  42-fs.h
7552cc4df2edf042c211b40d42d3708b2a56803470fcd94503aac68d5069c399  42-inode.h
1e16cb61efd147a217c132ca17919bc66e674a6a9d3ca97f6b284f9855a19d9e  42-ufs_alloc.c
d44ecb5f30938690b55b6a1a9b7381caf65cdc3c4a153de43609b26a877e3ccb  42-mkfs.c
99fc05b4604810cb198f58726471882b219d69fd188a80e956c39715249b396c  42-ncheck.c
SUM
else
sha256sum -c <<'SUM'
a8b80c4bb8f93a2cb6ac58b1635c9e088193adcd0c09dad167dbc136ccc016e4  43-dir.h
bf9fd8ee4c7bb41be02a6a127e9bbc9d22e4d846263e1eabca138f472b9732e5  43-tunefs.c
c159443e3e9b9d8c3ae78df084233f0baacf79df239ceecc691731d935be5091  43-fs.h
3388ac70024472878783cf1b2b92ac556b09c5d6b2f710b60f8d563fac38d5d1  43-inode.h
5ec1e3d5b30114e495cb0ad51ddf235b01fff4fa09942e0d3b92a13f5561f262  43-ufs_alloc.c
c4abf51e48b3680b528078876f4863677687b182865133d53ad90b13155c0d9a  43-mkfs.c
9517d816c279a93da9a1540bbe675a7e730162ae869dc4c5689560947fc3b8b7  43-ncheck.c
SUM
fi
# Compare policy directly with the original kernel routines.
python3 - "$release-ufs_alloc.c" <<'PYCODE'
from pathlib import Path
import re, sys
s=Path(sys.argv[1]).read_text()
bodies=re.findall(r"^(?:ino_t|daddr_t|u_long)\n(?:dirpref|blkpref|hashalloc)\(.*?^}",s,re.M|re.S)
assert len(bodies)==3
Path("original-alloc.inc").write_text("\n".join(bodies)+"\n")
PYCODE
gcc -std=gnu89 -fwrapv -I. -c "$here/berkeley-placement.c" -o policy.o
g++ -std=c++20 -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers -I"$here/../include" -I"$here/../module" "$here/berkeley-placement.cpp" policy.o -ldl -o policy
for src in dir.h fs.h inode.h mkfs.c ncheck.c;do
    cp "$release-$src" "bsd-$src"
done
cat >shim.h <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <stddef.h>
#include <time.h>
#define time_t int
#define time(ptr) (*(ptr)=450000000)
#define MAXBSIZE 8192
#define MAXFRAG 8
#define DEV_BSIZE 512
#define NBBY 8
#define vax 1
#define MAX(a,b) ((a)>(b)?(a):(b))
#define MIN(a,b) ((a)<(b)?(a):(b))
#define btodb(n) ((n)/512)
#define tell(fd) lseek(fd,0,SEEK_CUR)
#define long int
#define u_long unsigned
#define ino_t unsigned
#define uid_t uint16_t
#define gid_t uint16_t
#define quad struct {int val[2];}
#define howmany(x,y) (((x)+(y)-1)/(y))
#define roundup(x,y) (howmany(x,y)*(y))
#define setbit(a,i) ((a)[(i)/8]|=1<<((i)%8))
#define clrbit(a,i) ((a)[(i)/8]&=~(1<<((i)%8)))
#define isset(a,i) ((a)[(i)/8]&(1<<((i)%8)))
#define isclr(a,i) (!isset(a,i))
#include "bsd-inode.h"
// The VAX headers name the least significant half of a quad by index.
// Switch only those aliases when targeting a big-endian processor.
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#undef i_size
#undef di_size
#define i_size i_ic.ic_size.val[1]
#define di_size di_ic.ic_size.val[1]
#endif
#include "fix-fs.h"
#include "bsd-dir.h"
_Static_assert(sizeof(struct direct)==264,"dir");
_Static_assert(offsetof(struct fs,fs_magic)==1372,"fs");
_Static_assert(offsetof(struct cg,cg_magic)==980,"cg");
_Static_assert(sizeof(struct dinode)==128,"inode");
_Static_assert(offsetof(struct icommon,ic_db)==40,"direct pointers");
_Static_assert(offsetof(struct icommon,ic_blocks)==104,"block count");
EOF
sed -E 's/struct[[:space:]]+(cg|fs|csum)[[:space:]]+\*((fs|cg)_(r?link|csp))/int \2/' bsd-fs.h >fix-fs.h
sed -e '/^#include/d' -e 's/%ld/%d/g' -e 's/%lu/%u/g' bsd-mkfs.c >fix-mkfs.c
gcc -w -std=gnu89 -fwrapv -include shim.h fix-mkfs.c -o mkfs 2>mk.err || { head -26 mk.err;exit 1; }
# No global sync is required when inspecting a private, closed file.
sed -e '/^#include/d' -e '/^long.*atol();/d' -e '/^[[:space:]]*sync();/d' bsd-ncheck.c >fix-ncheck.c
gcc -w -std=gnu89 -fwrapv -include shim.h fix-ncheck.c -o ncheck
# Keep the original option handling and writes. Admit only existing
# private regular files and do not consult the host's mount database.
sed -e '/^#include/d' -e '/extern char .*sprintf/d' -e 's/fs = getfsfile(special);/fs = NULL;/' \
    -e '/if ((st.st_mode .*S_IFBLK/,/S_IFCHR)/c\    if (!S_ISREG(st.st_mode))' \
    "$release-tunefs.c" >fix-tune.c
gcc -w -std=gnu89 -fwrapv -DMAXPATHLEN=1024 -include sys/stat.h -include fstab.h -include shim.h fix-tune.c -o tunefs
if [[ $release == 42 ]];then
    files="fsck.c ufs_subr.c ufs_tables.c"
    cat >checker.sha256 <<'SUM'
3ffebc93bb4ccca1ed1a3ec02c9be177b328a3cd7397c56cc515e165de5fd307  source-fsck.c
58dbd49d3bee671dd59fe1575ed777da2cd22f315ee55c6a012506efb511abbd  source-ufs_subr.c
8bb0e0548db2d02f0d420fd01374b50b0903f50afa9627f41c839622d3af14f6  source-ufs_tables.c
SUM
else
    files="fsck.h dir.c inode.c main.c pass1.c pass1b.c pass2.c pass3.c pass4.c pass5.c setup.c utilities.c ufs_subr.c ufs_tables.c"
    cat >checker.sha256 <<'SUM'
c7f288ead19578f3cc9fd8d309ebbdde6c02611151efa9324121e84156ee9f9a  source-fsck.h
30b0c0653e747a067189688789da90cd6e6148e24fe3bec6f6a7fe69944f9533  source-dir.c
03119155a00bc107c12850ab67cb0c78f5ce186dd351b20a997e19d56d1d88e1  source-inode.c
27892ae5247566152cc9b2c9da6c726f42b5a30116fcc98701bf089855f46e6a  source-main.c
b28c1a6c80f09aab0dfc137a60c748952cc40ed972c2edb8342b1d7d0813208d  source-pass1.c
2cc8709254e50771da27fb43bf22695d4a26ffc018e8bd210d712a4564bd8186  source-pass1b.c
70ee22988e54d685d8ed9d06a68451b84653191562f1bdf26504f15fb9faff4b  source-pass2.c
15c84e96d351fdb8414ad3238f94799db3604d58ccb69c0a656f2c6f2bcc56c5  source-pass3.c
c6cad84f6fd2451794208d695151329f63dfc615406f3936b449840455e6627b  source-pass4.c
f3beff7ed2020a9362f9273d3d33bd86ef384dd5cc30f757a3f91ca097c0fb17  source-pass5.c
f5899f3934ddc3b97f606ce8e3419381ce5d180b5f2f4c7b57c81817d5ac5ecf  source-setup.c
5d59aee7f38dc3ff163330cf7990a8e47731a66fe79d2c56a372c20ab4f155a1  source-utilities.c
2f02a6f69328a47672bf758e23f4a0256708d5bd33a177515fa9be3a5f8c6af3  source-ufs_subr.c
8eadd234d7aac837a0959ac4e4277ad242b894f880bd85439564f1efbbd32364  source-ufs_tables.c
SUM
fi
for file in $files;do
    if [[ -n "${BERKELEY_SOURCE:-}" ]];then
        cp "$BERKELEY_SOURCE/$release-$file" "source-$file"
    else
        path=etc/fsck
        if [[ $file == ufs_* ]];then path=sys/sys;fi
        curl --fail --silent --show-error --retry 3 --max-time 60 \
            "https://raw.githubusercontent.com/dspinellis/unix-history-repo/$revision/usr/src/$path/$file" -o "source-$file"
    fi
done
sha256sum -c checker.sha256
python3 "$here/berkeley-fsck.py" "$release"
gcc -w -O1 -std=gnu89 -fcommon -fwrapv -fno-strict-aliasing -include check-host.h adapt-*.c -o check
if [[ ${BERKELEY_BIG_ENDIAN:-0} == 1 ]];then
    cross=(powerpc-linux-gnu-gcc -static -fsigned-char -w -std=gnu89 -fwrapv)
    "${cross[@]}" -include shim.h fix-mkfs.c -o mkfs-ppc
    "${cross[@]}" -include shim.h fix-ncheck.c -o ncheck-ppc
    "${cross[@]}" -O1 -fcommon -fno-strict-aliasing -include check-host.h adapt-*.c -o check-ppc
    qemu-ppc ./mkfs-ppc be-density.raw 32768 32 5 4096 1024 16 3 75 4096 >be-density.log
    qemu-ppc ./mkfs-ppc be-cylinder.raw 65536 128 1 8192 1024 32 20 90 1024 >be-cylinder.log
    qemu-ppc ./mkfs-ppc be-odd.raw 65536 25 8 8192 2048 12 0 50 8192 >be-odd.log
fi
./mkfs high.raw 4194303 32 16 8192 1024 16 10 60 2048 >high.log
./mkfs density.raw 32768 32 5 4096 1024 16 3 75 4096 >density.log
./mkfs cylinder.raw 65536 128 1 8192 1024 32 20 90 1024 >cylinder.log
./mkfs odd.raw 65536 25 8 8192 2048 12 0 50 8192 >odd.log
./mkfs ra81.img 15884 51 14 8192 1024 16 >ra81.log
cp ra81.img primary.raw
cp ra81.img every.raw
args=(-m 7 -d 3 -a 2 -e 32)
if [[ $release == 43 ]];then args+=(-o space);fi
./tunefs "${args[@]}" "$dir/primary.raw"
./tunefs -A "${args[@]}" "$dir/every.raw"
./mkfs tiny.img 256 >tiny.log
./mkfs boot.img 4096 >boot.log
./mkfs min.img 32768 >min.log
./mkfs uneven.img 76086 >uneven.log
./mkfs hist.img 131072 >h.log;./mkfs small.img 65536 32 16 4096 512 8 >s.log;./mkfs wide.img 131072 32 8 8192 2048 16 >w.log
./mkfs full.img 65536 32 16 4096 4096 8 >f.log
./mkfs skew.img 65536 22 19 4096 1024 16 >k.log
if [[ $release == 43 ]];then
    ./mkfs space.img 131072 32 16 8192 1024 16 10 60 2048 s >space.log
fi
)
for so in "$@";do
    "$work/capacity" "$so" "$release" "$dir/high.raw"
    "$dir/policy" "$so" "$release"
    "$work/tune" "$so" "$dir/ra81.img" "$dir/primary.raw" "$dir/every.raw"
    "$work/parameters" "$so" "$dir/density.raw" mkfs=32,5,4096,1024,16,3,75,4096 0
    "$work/parameters" "$so" "$dir/cylinder.raw" mkfs=128,1,8192,1024,32,20,90,1024 0
    "$work/parameters" "$so" "$dir/odd.raw" mkfs=25,8,8192,2048,12,0,50,8192 0
    if [[ ${BERKELEY_BIG_ENDIAN:-0} == 1 ]];then
        for spec in density:32,5,4096,1024,16,3,75,4096 cylinder:128,1,8192,1024,32,20,90,1024 odd:25,8,8192,2048,12,0,50,8192;do
            volume="$dir/returned.raw"
            BERKELEY_RETURN="$volume" "$work/parameters" "$so" "$dir/be-${spec%%:*}.raw" "mkfsbe=${spec#*:}" 0
            qemu-ppc "$dir/ncheck-ppc" "$volume" >"$work/names"
            cat "$work/names"
            awk '$2=="/proof"{a=$1} $2=="/folder/alias"{b=$1} $2=="/folder/link"{s=$1}
                END{exit !(a>3 && a==b && s>3 && s!=a)}' "$work/names"
            qemu-ppc "$dir/check-ppc" "$volume" >"$work/scan"
            cat "$work/scan"
            test "$(wc -l < "$work/scan")" -eq 8
            grep -q ' (NO WRITE)$' "$work/scan"
            for phase in 1 2 3 4 5;do grep -Fq "** Phase $phase - " "$work/scan";done
            grep -q '^5 files, .* free (' "$work/scan"
            rm -- "$volume"
        done
    fi
    BERKELEY_EXCHANGE=1 "$work/check" "$so" "$dir/"*.img
    for volume in "$dir/"*.img.changed "$dir/"*.img.cleared; do
        count=10
        extras=0
        if [[ $volume == *.cleared ]];then count=16; extras=4; fi
        "$dir/ncheck" "$volume" >"$work/names"
        cat "$work/names"
        awk -v extras="$extras" '
            $2 == "/damage/guard" {kept=$1}
            $2 == "/alias" {a=$1}
            $2 == "/lost+found/b/." {b=$1}
            $2 == "/lost+found/b/document" {d=$1}
            $2 == "/lost+found/b/link" {s=$1}
            $2 ~ /^\/lost\+found\/#[0-9]+$/ {recovered++}
            $2 == "/sharedleaf" {leaf=$1}
            $2 ~ /^\/lost\+found\/#[0-9]+\/sub\/leaf$/ {nested=$1}
            END {exit !(recovered==2+extras && (!extras || kept>3) && leaf>3 && leaf==nested && a>3 && a==d && b>3 && b!=a && s>3 && s!=a && s!=b)}
        ' "$work/names"
        "$dir/check" "$volume" >"$work/scan"
        cat "$work/scan"
        # With -n the vintage checkers can print diagnostics and
        # still exit zero. Accept only the five phases and the summary.
        test "$(wc -l < "$work/scan")" -eq 8
        grep -q ' (NO WRITE)$' "$work/scan"
        for phase in 1 2 3 4 5;do grep -Fq "** Phase $phase - " "$work/scan";done
        grep -q "^$count files, .* free (" "$work/scan"
        rm -f -- "$volume"
    done
done
done
