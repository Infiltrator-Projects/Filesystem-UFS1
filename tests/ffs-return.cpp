// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
#include <sys/stat.h>
int main(int argc,char**argv){
    REQUIRE(argc==5);
    Driver d(argv[1],"ufs1");
    Disk disk(512);
    struct stat st{};
    REQUIRE(!lstat(argv[2],&st)&&S_ISREG(st.st_mode)&&u64(st.st_size)==disk.image.size());
    FILE *f=std::fopen(argv[2],"rb");REQUIRE(f);
    REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    auto h=disk.host(true);
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);REQUIRE(m);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    char expected[32]{};
    int size=std::snprintf(expected,sizeof expected,"native-%s",argv[3]);REQUIRE(size>0&&size<32);
    for(int i=0;i<2;i++){
        OK(d.c->mount(&h,&v,&info));
        REQUIRE(info.variant==(!std::strcmp(argv[4],"sparc64")?2u:1u)&&info.block_bytes==16384);
        char out[32]{};u32 got=0;
        for(auto path:{"/vendor/text","/second"}){
            OK(d.c->read(v,path,0,out,size));REQUIRE(!std::memcmp(out,expected,size));
        }
        OK(m->readlink(v,"/link",out,sizeof out,&got));
        REQUIRE(got==11&&!std::memcmp(out,"vendor/text",11));
        OK(d.c->read(v,"/vendor/large",14*16384-8,out,16));
        REQUIRE(!std::memcmp(out,"\0\0\0\0\0\0\0\0indirect",16));
        OK(d.c->unmount(v));REQUIRE(!disk.io.writes&&!disk.allocated);
    }
    std::printf("Read native %s %s UFS1, hard link, short symlink and indirect data twice PASS\n",argv[3],argv[4]);
}
