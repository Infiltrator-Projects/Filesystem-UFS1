// SPDX-License-Identifier: GPL-3.0-or-later
// This test program is compiled only in the disposable FreeBSD guest.
#include <sys/param.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <ufs/ufs/quota.h>
#include <fcntl.h>
#include <fstab.h>
#include <libutil.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
int main(int argc,char **argv){
    assert(argc==3);
    const int seed=strcmp(argv[2],"seed")==0;
    assert(seed||strcmp(argv[2],"verify")==0);
    struct fstab fs={.fs_file=argv[1],.fs_vfstype="ufs",.fs_mntops="rw,userquota,groupquota"};
    struct stat st={0};
    if(!seed){
        assert(chdir(argv[1])==0&&stat("charged",&st)==0);
        assert((st.st_flags&SF_ARCHIVED)!=0);
        assert(st.st_nlink==2&&st.st_uid==7&&st.st_gid==9&&st.st_blocks>0);
    }
    for(int type=USRQUOTA;type<=GRPQUOTA;type++){
        int id=type==USRQUOTA?7:9;
        struct quotafile *file=quota_open(&fs,type,seed?(O_CREAT|O_RDWR):O_RDONLY);
        if(!file){perror("quota_open");return 1;}
        struct dqblk limit={0};
        if(seed){
            limit.dqb_bhardlimit=64;limit.dqb_ihardlimit=3;
            assert(quota_write_limits(file,&limit,id)==0);
            assert(quota_write_limits(file,&limit,15)==0);
        }
        struct dqblk result={0};
        assert(quota_read(file,&result,id)==0);
        assert(result.dqb_bhardlimit==64&&result.dqb_ihardlimit==3);
        if(!seed){
            assert(result.dqb_curblocks==(uint64_t)st.st_blocks);
            assert(result.dqb_curinodes==1);
            assert(quota_read(file,&result,15)==0);
            assert(result.dqb_bhardlimit==128&&result.dqb_ihardlimit==7);
        }
        quota_close(file);
    }
    printf("FreeBSD quota %s user and group PASS\n",argv[2]);
    return 0;
}
