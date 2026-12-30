// SPDX-License-Identifier: GPL-3.0-or-later
// Hosted test shim for the pinned original ufs_alloc.c functions.
// The compiler sees their unmodified bodies in a private test directory.
typedef unsigned long u_long;
typedef unsigned int ino_t;
typedef int daddr_t;
struct csum {int cs_ndir,cs_nbfree,cs_nifree,cs_nffree;};
struct fs {
    int fs_ncg,fs_ipg,fs_fpg,fs_frag,fs_cgrotor,fs_maxbpg;
    int fs_maxcontig,fs_rotdelay,fs_rps,fs_nsect,fs_nspf;
    struct csum fs_cstotal,groups[128];
};
struct inode {struct fs *i_fs;int i_number;};
#define NDADDR 12
#define NULL 0
#define NSPF(f) ((f)->fs_nspf)
#define itog(f,n) ((n)/(f)->fs_ipg)
#define dtog(f,n) ((n)/(f)->fs_fpg)
#define fs_cs(f,g) groups[g]
#define blkstofrags(f,n) ((n)*(f)->fs_frag)
#define roundup(n,b) ((((n)+(b)-1)/(b))*(b))
#include "original-alloc.inc"
static struct fs disk;
static struct inode file;
static unsigned int *trace;
static int steps;
static u_long record(struct inode *ip,int g,long pref,int size){
    trace[steps++]=g;return 0;
}
void ref_init(const unsigned int *v,const int *counts){
    int i;
    disk.fs_ncg=v[0];disk.fs_ipg=v[1];disk.fs_fpg=v[2];disk.fs_frag=v[3];
    disk.fs_cgrotor=v[4];disk.fs_maxbpg=v[5];disk.fs_maxcontig=v[6];
    disk.fs_rotdelay=v[7];disk.fs_rps=v[8];disk.fs_nsect=v[9];disk.fs_nspf=v[10];
    disk.fs_cstotal.cs_nbfree=0;disk.fs_cstotal.cs_nifree=0;
    for(i=0;i<disk.fs_ncg;++i){
        disk.groups[i].cs_ndir=counts[3*i];
        disk.fs_cstotal.cs_nbfree+=(disk.groups[i].cs_nbfree=counts[3*i+1]);
        disk.fs_cstotal.cs_nifree+=(disk.groups[i].cs_nifree=counts[3*i+2]);
    }
    file.i_fs=&disk;
}
unsigned int ref_directory(void){return dirpref(&disk);}
unsigned int ref_block(unsigned int ino,unsigned int lbn,unsigned int index,int *array){
    file.i_number=ino;return blkpref(&file,lbn,index,array);
}
unsigned int ref_trace(unsigned int g,unsigned int *out){
    trace=out;steps=0;hashalloc(&file,g,0L,0,record);return steps;
}
