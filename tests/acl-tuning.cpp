// SPDX-License-Identifier: GPL-3.0-or-later
// Return two copies of the same newfs image with independent tunefs choices.
#include "host.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==5);
    Driver d(argv[1],"ufs1");
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    for(int j=0;j<2;j++){
        Disk disk(512);auto rw=disk.host(),ro=disk.host(true);
        auto in=std::fopen(argv[2],"rb");REQUIRE(in);
        REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),in)==disk.image.size());
        REQUIRE(std::fgetc(in)==EOF&&!std::ferror(in)&&!std::fclose(in));
        Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
        OK(d.c->mount(&rw,&v,&info));
        u32 flags=0,used=0;
        OK(m->get_xattr(v,"/","system.ufs1.features",&flags,4,&used));
        REQUIRE(used==4&&!(flags&0x110));
        const u32 wanted=flags|(j?0x100u:0x10u);
        OK(m->set_xattr(v,"/","system.ufs1.features_all",&wanted,4,0));
        OK(d.c->unmount(v));OK(d.c->mount(&ro,&v,&info));
        OK(m->get_xattr(v,"/","system.ufs1.features",&flags,4,&used));
        REQUIRE(used==4&&flags==wanted);
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
        OK(d.c->unmount(v));REQUIRE(!disk.allocated);
        auto out=std::fopen(argv[j+3],"wbx");REQUIRE(out);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),out)==disk.image.size()&&!std::fclose(out));
    }
    std::puts("FreeBSD newfs POSIX and NFSv4 ACL flags, remount and check PASS");
}
