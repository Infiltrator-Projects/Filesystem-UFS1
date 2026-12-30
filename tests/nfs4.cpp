// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
#include <array>
using Nfs=std::array<u8,4088>;
int main(int argc,char**argv){
    REQUIRE(argc==4||argc==5);
    const bool be=std::atoi(argv[2])==2;
    Driver drv(argv[1],"ufs1");Disk disk(std::atoi(argv[3]));
    auto h=disk.host(),ro=disk.host(true);auto c=drv.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(drv.api,IFS_FS_GROUP_METADATA);
    REQUIRE(m&&m->get_acl&&m->set_acl);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    REQUIRE(drv.v->format(&h,be?2:1,"ACL",0x110)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
    OK(drv.v->format(&h,be?2:1,"ACL",0x100));
    OK(c->mount(&h,&v,&info));OK(c->create(v,"/share",IFS_FS_ENTRY_DIRECTORY));
    auto put=[&](u8*p,u32 x,int n=4){for(int i=0;i<n;i++){p[be?n-i-1:i]=x;x>>=8;}};
    auto get=[&](const u8*p,int n=4){u32 x=0;for(int i=0;i<n;i++)x=x*256+p[be?i:n-1-i];return x;};
    Nfs a{},buf{};u32 size=0;
    put(a.data(),254);put(a.data()+4,6);
    auto ace=[&](int j,u32 tag,u32 id,u32 perm,u32 type,u32 flags){
        auto p=a.data()+24+j*16;put(p,tag);put(p+4,id);put(p+8,perm);
        put(p+12,type,2);put(p+14,flags,2);
    };
    ace(0,1,UINT32_MAX,0xfff9,256,0);ace(1,4,UINT32_MAX,16,512,0);
    ace(2,2,1234,0x64b9,256,3);ace(3,8,3456,16,512,5);ace(4,2,2222,8,256,1);
    ace(5,64,UINT32_MAX,25,256,0);
    for(int index:{0,4,24,28,32,36,38}){
        Nfs bad=a;put(bad.data()+index,index==4?125:index==28?0:0xffff,2);
        auto writes=disk.io.writes;
        REQUIRE(m->set_acl(v,"/share",bad.data(),bad.size())==IFS_FS_INVALID&&disk.io.writes==writes);
    }
    OK(m->set_acl(v,"/share",a.data(),a.size()));
    IfsFsMetadataV2 meta{};meta.structure_bytes=sizeof meta;
    OK(m->get(v,"/share",&meta));REQUIRE((meta.mode&0777)==0757);
    OK(c->create(v,"/share/sub",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/share/sub/file",IFS_FS_ENTRY_FILE));
    OK(c->create(v,"/share/direct",IFS_FS_ENTRY_FILE));
    OK(m->hardlink(v,"/share/sub/file","/alias"));
    auto verify=[&](const char*path,u32 count){
        REQUIRE(m->get_acl(v,path,nullptr,0,&size)==IFS_FS_NO_SPACE&&size==buf.size());
        OK(m->get_acl(v,path,buf.data(),buf.size(),&size));
        auto e=buf.data()+24;
        REQUIRE(get(buf.data())==254&&get(buf.data()+4)==count);
        if(count>3){
            REQUIRE(get(e)==2&&get(e+4)==1234&&get(e+12,2)==256);
            if(!std::strcmp(path,"/share/sub")){
                REQUIRE(get(e+8)==9&&get(e+14,2)==131&&get(e+30,2)==137);
            }else REQUIRE(get(e+8)==8&&get(e+14,2)==128);
            if(count==6)REQUIRE(get(e+16)==8&&get(e+20)==3456&&get(e+28,2)==512);
        }
    };
    verify("/share/sub",5);verify("/alias",5);verify("/share/direct",6);
    REQUIRE(m->set_acl(v,"/alias",a.data(),a.size())==IFS_FS_INVALID);
    meta.mask=IFS_FS_METADATA_MODE;meta.mode=0600;
    OK(m->set(v,"/share/direct",&meta));verify("/share/direct",3);
    u64 errors=1;OK(drv.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    verify("/share/sub/file",5);verify("/share/direct",3);
    OK(m->get_xattr(v,"/share","system.nfs4.acl",buf.data(),buf.size(),&size));
    REQUIRE(a==buf);OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(argc==5){
        auto f=std::fopen(argv[4],"wbx");REQUIRE(f);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    }
    std::printf("NFSv4 UFS1 allow, deny, inheritance, chmod and remount order %d sector %u PASS\n",1+be,disk.sector);
}
