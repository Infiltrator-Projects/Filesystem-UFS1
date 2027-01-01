// SPDX-License-Identifier: GPL-3.0-or-later
// Compare UFS1 provider records with the real FreeBSD UFS ACL code.
// UFS2 supplies native extended attributes on the GENERIC guest kernel.
#define _ACL_PRIVATE
#include <sys/types.h>
#include <sys/acl.h>
#include <sys/stat.h>
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>

static acl_t expected(FILE *f,uint32_t *mode){
    acl_t a=acl_init(ACL_MAX_ENTRIES);
    assert(a && sizeof(a->ats_acl)==4088);
    assert(fread(mode,sizeof(*mode),1,f)==1);
    assert(fread(&a->ats_acl,sizeof(a->ats_acl),1,f)==1);
    a->ats_brand=ACL_BRAND_NFS4;
    return a;
}
static void compare(const char *path,acl_t want,uint32_t mode){
    struct stat st;
    assert(stat(path,&st)==0);
    acl_t got=acl_get_file(path,ACL_TYPE_NFS4);
    assert(got);
    if(acl_cmp_np(want,got)!=0 || (st.st_mode&0777)!=mode){
        fprintf(stderr,"%s expected %o\n%s\nkernel %o\n%s\n",path,mode,
            acl_to_text_np(want,NULL,ACL_TEXT_NUMERIC_IDS),(unsigned)(st.st_mode&0777),
            acl_to_text_np(got,NULL,ACL_TEXT_NUMERIC_IDS));
        fflush(stderr);
        _exit(1);
    }
    acl_free(got);acl_free(want);
}
int main(int argc,char **argv){
    assert(argc==3);
    FILE *f=fopen(argv[1],"rb");
    assert(f && chdir(argv[2])==0);
    umask(0);
    assert(mkdir("share",0755)==0);
    uint32_t mode;
    acl_t parent=expected(f,&mode);
    assert(acl_set_file("share",ACL_TYPE_NFS4,parent)==0);
    compare("share",parent,mode);
    assert(mkdir("share/sub",0755)==0);
    assert(close(open("share/sub/file",O_CREAT|O_EXCL|O_RDWR,0644))==0);
    assert(link("share/sub/file","alias")==0);
    assert(close(open("share/direct",O_CREAT|O_EXCL|O_RDWR,0644))==0);
    const char *paths[]={"share/sub","alias","share/direct"};
    for(unsigned j=0;j<3;j++){
        acl_t want=expected(f,&mode);
        compare(paths[j],want,mode);
    }
    const mode_t changes[]={0600,0741,0007,0710,0600};
    for(unsigned j=0;j<sizeof(changes)/sizeof(*changes);j++){
        assert(chmod("share/direct",changes[j])==0);
        acl_t want=expected(f,&mode);
        compare("share/direct",want,mode);
    }
    assert(fgetc(f)==EOF && !ferror(f));
    fclose(f);
    printf("FreeBSD kernel agreed with all nine ACL and mode comparisons for %s\n",argv[1]);
    return 0;
}
