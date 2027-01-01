// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void freebsd_access(Driver&d,u32 order,u32 policy){
    Disk disk(512,32u<<20);auto root=disk.host(),caller=root,ro=disk.host(true);
    auto c=d.c;auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    const char*account="freebsd=70001:70001:80002:90003:90004";
    auto as=[&](Host&h,const char*id){
        h.options_format_id="ufs1";h.options_data=id;h.options_bytes=std::strlen(id);
    };
    auto put=[&](u8*p,u32 n,u32 bytes=4){
        for(u32 k=0;k<bytes;k++){p[order==2?bytes-1-k:k]=n;n>>=8;}
    };
    OK(d.v->format(&root,order,"ACL",policy));
    Info info{sizeof(Info)};void*v=nullptr;OK(c->mount(&root,&v,&info));
    OK(c->create(v,"/space",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/space/read",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/space/read",0,"a",1));
    OK(c->create(v,"/space/none",IFS_FS_ENTRY_FILE));
    OK(c->create(v,"/space/group",IFS_FS_ENTRY_FILE));
    OK(c->create(v,"/locked",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/locked/child",IFS_FS_ENTRY_FILE));
    IfsFsMetadataV2 meta{sizeof(meta)};meta.mode=01777;meta.group=90003;
    meta.mask=IFS_FS_METADATA_MODE|IFS_FS_METADATA_GROUP;OK(m->set(v,"/space",&meta));
    meta.mask=IFS_FS_METADATA_MODE;meta.mode=0700;OK(m->set(v,"/locked",&meta));
    if(policy==16){
        auto rule=[&](const char*path,u32 tag,u32 subject,u32 bits,u32 mask){
            u8 acl[388]{};put(acl,5);
            auto entry=[&](u32 index,u32 tag,u32 id,u32 mode){
                auto e=acl+4+index*12;put(e,tag);put(e+4,id);put(e+8,mode,2);
            };
            entry(0,1,UINT32_MAX,6);
            entry(tag==2?1:2,tag,subject,bits);
            entry(tag==2?2:1,4,UINT32_MAX,0);
            entry(3,16,UINT32_MAX,mask);entry(4,32,UINT32_MAX,7);
            OK(m->set_acl(v,path,acl,sizeof acl));
        };
        rule("/space/read",2,70001,6,4);
        rule("/space/none",2,70001,0,7);
        rule("/space/group",8,90004,6,6);
    }else if(policy==256){
        auto rule=[&](const char*path,u32 who,u32 deny,u32 allow){
            u8 acl[4088]{};put(acl,254);put(acl+4,4);
            auto ace=[&](u32 index,u32 tag,u32 id,u32 bits,u32 kind){
                auto e=acl+24+16*index;put(e,tag);put(e+4,id);put(e+8,bits);
                put(e+12,kind,2);
            };
            ace(0,who,who==2?70001:90004,deny,512);
            ace(1,who,who==2?70001:90004,allow,256);
            ace(2,64,UINT32_MAX,24,512);
            ace(3,64,UINT32_MAX,24,256);
            OK(m->set_acl(v,path,acl,sizeof acl));
        };
        rule("/space/read",2,16|128,24|64);rule("/space/none",2,24|192,24|192);
        rule("/space/group",8,0,24|192);
    }else{
        meta.mode=0600;OK(m->set(v,"/space/none",&meta));
        meta.mask|=IFS_FS_METADATA_GROUP;meta.mode=0660;meta.group=90004;
        OK(m->set(v,"/space/group",&meta));
    }
    const auto key="user.comment",remove="system.ufs1.extattr_remove.user.comment";
    OK(m->set_xattr(v,"/space/read",key,"fixed",5,0));
    OK(m->set_xattr(v,"/space/none",key,"locked",6,0));
    OK(m->hardlink(v,"/space/group","/space/alias"));
    if(policy){
        const u64 writes=disk.io.writes;
        for(u32 proposed:{0u,policy==16?256u:16u}){
            for(auto property:{"system.ufs1.features","system.ufs1.features_all"})
                REQUIRE(m->set_xattr(v,"/",property,&proposed,4,0)==IFS_FS_BUSY);
        }
        REQUIRE(writes==disk.io.writes);
    }
    OK(c->unmount(v));
    for(auto id:{"freebsd=0:0","freebsd=1:4294967295:2","freebsd=2:-1:4","freebsd=3:4:5:","bsd43=1:2:3",
                 "sysflags=2,freebsd=0:0:0","sysflags=0,freebsd=42:42:4","sysflags=0,bsd42=0:0:0",
                 "vfs=0,freebsd=1:1:1","vfs=8,freebsd=1:1:1","vfs=7,freebsd=0:0:0",
                 "vfs=7,bsd43=1:1:1","vfs=2,sysflags=0,freebsd=1:1:1","vfs=11,freebsd=1:1:1"}){
        as(caller,id);REQUIRE(c->mount(&caller,&v,&info)==IFS_FS_UNSUPPORTED&&!v);
    }
    auto flags=[&](u32 value){
        IfsFsMetadataV2 change{sizeof(change)};change.mask=IFS_FS_METADATA_ATTRIBUTES;
        change.attributes=value;return m->set(v,"/space/read",&change);
    };
    as(caller,"sysflags=1,freebsd=0:0:0");OK(c->mount(&caller,&v,&info));
    REQUIRE(flags(0x200000)==IFS_FS_ACCESS);REQUIRE(flags(0x80000)==IFS_FS_UNSUPPORTED);
    OK(flags(0x10000));OK(flags(0x20000));REQUIRE(flags(0)==IFS_FS_ACCESS);
    REQUIRE(c->write(v,"/space/read",0,"x",1)==IFS_FS_ACCESS);OK(c->unmount(v));
    as(caller,"vfs=7,freebsd=70001:70001:80002");OK(c->mount(&caller,&v,&info));
    REQUIRE(c->write(v,"/space/read",0,"x",1)==IFS_FS_ACCESS);
    REQUIRE(flags(0)==IFS_FS_ACCESS);OK(c->unmount(v));
    OK(c->mount(&root,&v,&info));REQUIRE(flags(0)==IFS_FS_ACCESS);OK(c->unmount(v));
    as(caller,"sysflags=0,freebsd=0:0:0");OK(c->mount(&caller,&v,&info));
    OK(flags(0x40000));REQUIRE(c->write(v,"/space/read",0,"x",1)==IFS_FS_ACCESS);
    OK(flags(0x100000));REQUIRE(c->remove(v,"/space/read")==IFS_FS_ACCESS);
    OK(flags(0));OK(c->unmount(v));
    as(caller,account);as(ro,account);OK(c->mount(&caller,&v,&info));
    Entry e{sizeof(Entry)};char byte=0;auto writes=disk.io.writes;
    REQUIRE(c->stat(v,"/locked/child",&e)==IFS_FS_ACCESS);
    REQUIRE(c->stat(v,"/.attribute",&e)==IFS_FS_ACCESS);
    OK(c->read(v,"/space/read",0,&byte,1));REQUIRE(byte=='a');
    REQUIRE(c->write(v,"/space/read",0,"b",1)==IFS_FS_ACCESS);
    REQUIRE(c->read(v,"/space/none",0,&byte,0)==IFS_FS_ACCESS);
    REQUIRE(c->write(v,"/space/none",0,"c",1)==IFS_FS_ACCESS);
    REQUIRE(c->remove(v,"/space/read")==IFS_FS_ACCESS);
    REQUIRE(m->set_acl(v,"/space/read",&byte,1)==IFS_FS_ACCESS);
    u32 used=0;char data[16]{};
    OK(m->get_xattr(v,"/space/read",key,data,sizeof data,&used));
    REQUIRE(used==5&&!std::memcmp(data,"fixed",5));
    REQUIRE(m->get_xattr(v,"/space/none",key,data,sizeof data,&used)==IFS_FS_ACCESS);
    for(auto denied:{"/space/none","/space/read","/locked/child"}){
        REQUIRE(m->set_xattr(v,denied,key,"new",3,0)==IFS_FS_ACCESS);
        REQUIRE(m->set_xattr(v,denied,remove,nullptr,0,0)==IFS_FS_ACCESS);
    }
    REQUIRE(m->set_xattr(v,"/space/group","user.absent","x",1,0)==IFS_FS_NOT_FOUND);
    for(auto name:{"system.ufs1.extattr_service","system.ufs1.extattr_drop.user.comment",
                   "system.ufs1.extattr_remove.system.posix1e.acl_access","system.posix1e.acl_access"})
        REQUIRE(m->set_xattr(v,"/space/group",name,nullptr,0,0)==IFS_FS_ACCESS);
    REQUIRE(writes==disk.io.writes);
    OK(m->set_xattr(v,"/space/group",key,"shared",6,0));
    OK(m->get_xattr(v,"/space/alias",key,data,sizeof data,&used));
    REQUIRE(used==6&&!std::memcmp(data,"shared",6));
    OK(m->set_xattr(v,"/space/alias",remove,nullptr,0,0));
    REQUIRE(m->get_xattr(v,"/space/group",key,data,sizeof data,&used)==IFS_FS_NOT_FOUND);
    OK(m->set_xattr(v,"/space/alias",key,"final",5,0));
    OK(c->write(v,"/space/group",0,"g",1));
    OK(c->create(v,"/space/owned",IFS_FS_ENTRY_FILE));
    OK(m->get(v,"/space/owned",&meta));REQUIRE(meta.owner==70001&&meta.group==90003);
    OK(c->write(v,"/space/owned",0,"w",1));OK(c->unmount(v));
    OK(c->mount(&ro,&v,&info));OK(c->read(v,"/space/group",0,&byte,1));REQUIRE(byte=='g');
    OK(m->get_xattr(v,"/space/group",key,data,sizeof data,&used));
    REQUIRE(used==5&&!std::memcmp(data,"final",5));
    REQUIRE(m->set_xattr(v,"/space/group",key,"x",1,0)==IFS_FS_ACCESS);
    OK(c->read(v,"/space/owned",0,&byte,1));REQUIRE(byte=='w');OK(c->unmount(v));
    OK(c->mount(&caller,&v,&info));OK(c->remove(v,"/space/owned"));
    u64 issues=1;OK(d.v->check(v,0,&issues));REQUIRE(!issues);OK(c->unmount(v));REQUIRE(!disk.allocated);
    for(unsigned mask=1;mask<=7;mask++){
        char grants[96];std::snprintf(grants,sizeof grants,"vfs=%u,%s",mask,account);
        as(caller,grants);OK(c->mount(&caller,&v,&info));
        auto count=disk.io.writes;
        const auto lookup=c->stat(v,"/locked/child",&e);
        REQUIRE(lookup==((mask&1)?0:IFS_FS_ACCESS));
        const auto read=c->read(v,"/space/none",0,&byte,0);
        REQUIRE(read==((mask&4)?0:IFS_FS_ACCESS));
        REQUIRE(c->stat(v,"/.attribute",&e)==IFS_FS_ACCESS);
        REQUIRE(m->set_acl(v,"/space/read",&byte,1)==IFS_FS_ACCESS);
        REQUIRE(m->set_xattr(v,"/","system.ufs1.extattr_service",nullptr,0,0)==IFS_FS_ACCESS);
        if(policy==256){
            REQUIRE(m->get_xattr(v,"/space/none",key,data,sizeof data,&used)==IFS_FS_ACCESS);
            REQUIRE(m->set_xattr(v,"/space/none",key,"x",1,0)==IFS_FS_ACCESS);
        }
        REQUIRE(count==disk.io.writes);
        auto write=c->write(v,"/space/none",0,"p",1);
        REQUIRE(write==((mask&2)?0:IFS_FS_ACCESS));
        if(!(mask&2))REQUIRE(count==disk.io.writes);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    }
    as(caller,account);OK(c->mount(&caller,&v,&info));
    REQUIRE(c->read(v,"/space/none",0,&byte,1)==IFS_FS_ACCESS);
    REQUIRE(c->write(v,"/space/none",0,"x",1)==IFS_FS_ACCESS);
    OK(c->unmount(v));OK(c->mount(&root,&v,&info));
    OK(c->read(v,"/space/none",0,&byte,1));REQUIRE(byte=='p');
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("FreeBSD identity, access policy %u, order %u, access masks, named subjects and sticky parent PASS\n",policy,order);
}
