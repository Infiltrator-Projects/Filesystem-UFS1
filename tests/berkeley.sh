#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Optional interoperability test only. Use the original Berkeley
# formatter with 32-bit VAX field widths on a hosted Linux compiler.
# Run it on temporary, ordinary files. Nothing enters the driver.
set -euo pipefail
test "$#" -gt 0
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
g++ -std=c++20 -Wall -Wextra -Werror -O2 -Iinclude -Imodule tests/berkeley.cpp -ldl -o "$work/check"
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
for path in sys/h/dir.h sys/h/fs.h sys/h/inode.h etc/mkfs.c etc/ncheck.c; do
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
574ea267d3da558a87e25c04b5c2e900ac09bcba8233b4d2935c2cdc8ceae91a  42-fs.h
7552cc4df2edf042c211b40d42d3708b2a56803470fcd94503aac68d5069c399  42-inode.h
d44ecb5f30938690b55b6a1a9b7381caf65cdc3c4a153de43609b26a877e3ccb  42-mkfs.c
99fc05b4604810cb198f58726471882b219d69fd188a80e956c39715249b396c  42-ncheck.c
SUM
else
sha256sum -c <<'SUM'
a8b80c4bb8f93a2cb6ac58b1635c9e088193adcd0c09dad167dbc136ccc016e4  43-dir.h
c159443e3e9b9d8c3ae78df084233f0baacf79df239ceecc691731d935be5091  43-fs.h
3388ac70024472878783cf1b2b92ac556b09c5d6b2f710b60f8d563fac38d5d1  43-inode.h
c4abf51e48b3680b528078876f4863677687b182865133d53ad90b13155c0d9a  43-mkfs.c
9517d816c279a93da9a1540bbe675a7e730162ae869dc4c5689560947fc3b8b7  43-ncheck.c
SUM
fi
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
./mkfs min.img 32768 >min.log
./mkfs uneven.img 76086 >uneven.log
./mkfs hist.img 131072 >h.log;./mkfs small.img 65536 32 16 4096 512 8 >s.log;./mkfs wide.img 131072 32 8 8192 2048 16 >w.log
if [[ $release == 43 ]];then
    ./mkfs space.img 131072 32 16 8192 1024 16 10 60 2048 s >space.log
fi
)
for so in "$@";do
    BERKELEY_EXCHANGE=1 "$work/check" "$so" "$dir/"*.img
    for volume in "$dir/"*.img.changed; do
        "$dir/ncheck" "$volume" >"$work/names"
        cat "$work/names"
        awk '
            $2 == "/alias" {a=$1}
            $2 == "/lost+found/b/." {b=$1}
            $2 == "/lost+found/b/document" {d=$1}
            $2 == "/lost+found/b/link" {s=$1}
            END {exit !(a>3 && a==d && b>3 && b!=a && s>3 && s!=a && s!=b)}
        ' "$work/names"
        rm -f -- "$volume"
    done
done
done
