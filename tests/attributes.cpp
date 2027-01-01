// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
#include <array>
using ACL=std::array<u8,388>;
static ACL record(bool be){
    ACL a{};
    auto put=[&](u32 at,u32 width,u32 x){
        for(u32 i=0;i<width;i++){a[at+(be?width-i-1:i)]=x;x>>=8;}
    };
    put(0,4,5);
    const int tags[]={1,2,4,16,32},perms[]={7,4,5,4,0};
    for(int i=0;i<5;i++){
        put(4+i*12,4,tags[i]);put(8+i*12,4,i==1?1234:UINT32_MAX);put(12+i*12,2,perms[i]);
    }
    return a;
}
int main(int argc,char**argv){
    REQUIRE(argc==4||argc==5);
    const bool be=std::atoi(argv[2])==2;
    Driver drv(argv[1],"ufs1");Disk disk(std::atoi(argv[3]));
    auto h=disk.host(),ro=disk.host(true);auto c=drv.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(drv.api,IFS_FS_GROUP_METADATA);
    REQUIRE(m&&m->set_acl&&m->get_acl&&m->get_xattr&&m->set_xattr);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(drv.v->format(&h,be?2:1,"EA",16));
    OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/folder",IFS_FS_ENTRY_DIRECTORY));
    auto a=record(be);ACL buf{};u32 got=0;
    auto bad=a;bad[12+be]=8;
    const u64 writes=disk.io.writes;
    REQUIRE(m->set_acl(v,"/folder",bad.data(),bad.size())==IFS_FS_INVALID);
    REQUIRE(m->set_xattr(v,"/folder","user../x",a.data(),2,0)==IFS_FS_INVALID);
    REQUIRE(writes==disk.io.writes);
    OK(m->set_xattr(v,"/folder","system.posix1e.acl_default",a.data(),a.size(),0));
    OK(c->create(v,"/folder/sub",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/folder/sub/test",IFS_FS_ENTRY_FILE));
    IfsFsMetadataV2 meta{};meta.structure_bytes=sizeof meta;
    OK(m->get(v,"/folder/sub/test",&meta));REQUIRE((meta.mode&0777)==0640);
    OK(m->get_acl(v,"/folder/sub/test",buf.data(),buf.size(),&got));
    REQUIRE(got==a.size()&&buf[12+be]==6&&buf[24+be]==4);
    OK(m->set_acl(v,"/folder/sub/test",a.data(),a.size()));
    OK(m->get(v,"/folder/sub/test",&meta));REQUIRE((meta.mode&0777)==0740);
    OK(m->hardlink(v,"/folder/sub/test","/alias"));
    u32 width=1023;
    OK(m->set_xattr(v,"/","system.ufs1.extattr_size.user.prepared",&width,4,0));
    const auto reserve="system.ufs1.extattr_preallocate.user.prepared";
    REQUIRE(m->set_xattr(v,"/alias",reserve,nullptr,0,0)==IFS_FS_INVALID);
    REQUIRE(m->set_xattr(v,"/",reserve,&width,4,0)==IFS_FS_INVALID);
    REQUIRE(m->set_xattr(v,"/","system.ufs1.extattr_preallocate.user.missing",nullptr,0,0)==IFS_FS_NOT_FOUND);
    REQUIRE(m->set_xattr(v,"/","system.ufs1.extattr_preallocate.system.posix1e.acl_access",nullptr,0,0)==IFS_FS_ACCESS);
    disk.fail_write=disk.io.writes+2;
    REQUIRE(m->set_xattr(v,"/",reserve,nullptr,0,0)==IFS_FS_IO_ERROR);
    disk.fail_write=0;
    OK(m->set_xattr(v,"/",reserve,nullptr,0,0));
    auto count=disk.io.writes;OK(m->set_xattr(v,"/",reserve,nullptr,0,0));REQUIRE(count==disk.io.writes);
    OK(m->set_xattr(v,"/","system.ufs1.extattr_size.user.gone",&width,4,0));
    OK(m->set_xattr(v,"/","system.ufs1.extattr_drop.user.gone",nullptr,0,0));
    OK(m->set_xattr(v,"/alias","user.colour","cerulean",8,0));
    REQUIRE(m->get_xattr(v,"/folder/sub/test","user.colour",nullptr,0,&got)==IFS_FS_NO_SPACE&&got==8);
    OK(m->set_xattr(v,"/folder/sub/test","user.colour","blue",4,0));
    OK(m->set_xattr(v,"/","system.ufs1.extattr_preallocate.user.colour",nullptr,0,0));
    OK(m->set_xattr(v,"/alias","system.note","note",4,0));
    OK(m->set_xattr(v,"/alias","user.empty",nullptr,0,0));
    OK(m->get_xattr(v,"/alias","user.empty",nullptr,0,&got));REQUIRE(!got);
    std::vector<u8> large(42000,0x67),out(large.size());
    OK(m->set_xattr(v,"/alias","user.long",large.data(),large.size(),0));
    OK(c->create(v,"/retired",IFS_FS_ENTRY_FILE));
    OK(m->set_xattr(v,"/retired","user.colour","stale",5,0));
    OK(m->set_acl(v,"/retired",a.data(),a.size()));
    OK(c->remove(v,"/retired"));
    OK(c->create(v,"/replacement",IFS_FS_ENTRY_FILE));
    REQUIRE(m->get_xattr(v,"/replacement","user.colour",buf.data(),buf.size(),&got)==IFS_FS_NOT_FOUND);
    OK(m->get_acl(v,"/replacement",buf.data(),buf.size(),&got));REQUIRE(buf[be?3:0]==3);
    REQUIRE(c->write(v,"/.attribute/user/colour",0,"x",1)==IFS_FS_ACCESS);
    u64 errors=1;OK(drv.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    OK(m->get_xattr(v,"/alias","user.long",out.data(),out.size(),&got));REQUIRE(got==out.size()&&out==large);
    OK(m->get_xattr(v,"/folder/sub/test","user.colour",buf.data(),buf.size(),&got));REQUIRE(got==4&&!std::memcmp(buf.data(),"blue",4));
    OK(m->get_acl(v,"/alias",buf.data(),buf.size(),&got));REQUIRE(got==a.size()&&buf==a);
    REQUIRE(m->set_xattr(v,"/",reserve,nullptr,0,0)==IFS_FS_ACCESS);
    REQUIRE(m->set_acl(v,"/alias",a.data(),a.size())==IFS_FS_ACCESS);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(argc==5){
        auto f=std::fopen(argv[4],"wbx");REQUIRE(f);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    }
    std::printf("UFS1 native attributes, inode reuse and inherited POSIX ACLs order %d sector %u PASS\n",1+be,disk.sector);
}
