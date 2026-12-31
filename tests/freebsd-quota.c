// SPDX-License-Identifier: GPL-3.0-or-later
// This test program is compiled only in the disposable FreeBSD guest.
#include <sys/param.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <ufs/ufs/quota.h>
#include <fcntl.h>
#include <fts.h>
#include <errno.h>
#include <fstab.h>
#include <libutil.h>
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
// Account for the restored root-owned tree independently of the
// provider. Count each inode once, even with hundreds of hard links.
static void check_root(int type,const struct dqblk *usage){
    char root[]=".";
    char *paths[]={root,NULL};
    FTS *walk=fts_open(paths,FTS_PHYSICAL|FTS_XDEV|FTS_NOCHDIR,NULL);
    assert(walk!=NULL);
    ino_t seen[2048];
    size_t count=0;
    uint64_t sectors=0;
    for(;;){
        errno=0;
        FTSENT *ent=fts_read(walk);
        if(!ent){assert(errno==0);break;}
        assert(ent->fts_info!=FTS_ERR&&ent->fts_info!=FTS_DNR&&ent->fts_info!=FTS_NS);
        if(ent->fts_info==FTS_DP)continue;
        const struct stat *st=ent->fts_statp;
        assert(st!=NULL);
        if(type==USRQUOTA?st->st_uid:st->st_gid)continue;
        size_t i=0;
        while(i<count&&seen[i]!=st->st_ino)++i;
        if(i<count)continue;
        assert(count<sizeof seen/sizeof *seen);
        seen[count++]=st->st_ino;
        sectors+=st->st_blocks;
    }
    assert(fts_close(walk)==0);
    printf("Restored root quota %d measured %ju blocks %zu inodes, stored %ju and %ju\n",
           type,(uintmax_t)sectors,count,(uintmax_t)usage->dqb_curblocks,(uintmax_t)usage->dqb_curinodes);
    assert(usage->dqb_curblocks==sectors&&usage->dqb_curinodes==count);
}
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
            assert(quota_read(file,&result,0)==0);check_root(type,&result);
        }
        quota_close(file);
    }
    printf("FreeBSD quota %s user and group PASS\n",argv[2]);
    return 0;
}
