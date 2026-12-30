// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void inode_limits(Driver&d,u32 variant){
    const bool old=variant>2;
    Disk disk(512,old?15884u*512:16u<<20);auto h=disk.host();
    auto c=d.c;auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    h.realtime_ns=[](void*)->u64{return 1000000000123456789ULL;};
    OK(d.v->format(&h,variant,"",0));
    Info info{sizeof(Info)};void*v=nullptr;
    OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/old",IFS_FS_ENTRY_FILE));OK(c->write(v,"/old",0,"A",1));
    OK(c->create(v,"/new",IFS_FS_ENTRY_FILE));OK(c->write(v,"/new",0,"B",1));
    IfsFsMetadataV2 meta{sizeof(meta)},out{sizeof(out)};
    OK(m->get(v,"/old",&out));
    const auto expected=old?1000000000000000000LL:1000000000123456789LL;
    REQUIRE(out.modified_ns==expected&&out.changed_ns==expected&&out.accessed_ns==expected);
    if(!old){
        auto writes=disk.io.writes;
        REQUIRE(c->rename(v,"/new","/old")==IFS_FS_EXISTS&&disk.io.writes==writes);
        OK(c->unmount(v));h.options_format_id="ufs1";h.options_data="rename_replace";
        h.options_bytes=sizeof("rename_replace")-1;OK(c->mount(&h,&v,&info));
        auto set=[&](const char*name,u32 f){
            meta.mask=IFS_FS_METADATA_ATTRIBUTES;meta.attributes=f;return m->set(v,name,&meta);
        };
        for(u32 flag:{2u,4u,16u}){
            OK(set("/old",flag));auto before=disk.io.writes;
            REQUIRE(c->rename(v,"/new","/old")==IFS_FS_ACCESS);
            REQUIRE(c->remove(v,"/old")==IFS_FS_ACCESS&&before==disk.io.writes);
            OK(set("/old",0));
        }
        for(u32 flag:{0x20u,0x40u,0x2000u,0x4000u,0x10000u,0x200000u})
            REQUIRE(set("/old",flag)==IFS_FS_UNSUPPORTED);
        OK(set("/old",0x9f81));OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        OK(m->get(v,"/old",&out));REQUIRE(out.attributes==0x9f81);
        OK(set("/old",0));
        OK(c->create(v,"/d",IFS_FS_ENTRY_DIRECTORY));OK(set("/d",4));
        OK(c->create(v,"/d/a",IFS_FS_ENTRY_FILE));
        REQUIRE(c->rename(v,"/new","/d/a")==IFS_FS_ACCESS);
        REQUIRE(c->remove(v,"/d/a")==IFS_FS_ACCESS);
        OK(set("/d",0));OK(c->remove(v,"/d/a"));OK(c->remove(v,"/d"));
        OK(c->create(v,"/empty",IFS_FS_ENTRY_DIRECTORY));OK(c->create(v,"/moved",IFS_FS_ENTRY_DIRECTORY));
        OK(c->create(v,"/moved/k",IFS_FS_ENTRY_FILE));OK(c->rename(v,"/moved","/empty"));
        REQUIRE(c->remove(v,"/empty")!=0);OK(c->remove(v,"/empty/k"));
        OK(c->remove(v,"/empty"));
    }
    OK(m->hardlink(v,"/old","/alias"));OK(c->rename(v,"/new","/old"));
    char x=0;OK(c->read(v,"/old",0,&x,1));REQUIRE(x=='B');
    OK(c->read(v,"/alias",0,&x,1));REQUIRE(x=='A');
    const auto limit=old?2147483647000000000LL:4294967295999999999LL;
    meta.mask=IFS_FS_METADATA_MODIFIED;meta.modified_ns=limit;OK(m->set(v,"/old",&meta));
    meta.modified_ns++;REQUIRE(m->set(v,"/old",&meta)==IFS_FS_INVALID);
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));OK(m->get(v,"/old",&out));
    REQUIRE(out.modified_ns==limit&&out.changed_ns==expected);
    u64 changed=0;
    if(old)REQUIRE(d.v->repair(v,1,&changed)==IFS_FS_UNSUPPORTED);
    else{
        meta.mask=IFS_FS_METADATA_ACCESSED|IFS_FS_METADATA_CHANGED;
        meta.accessed_ns=limit;meta.changed_ns=limit;
        OK(m->set(v,"/alias",&meta));
        auto before=disk.io.writes;
        REQUIRE(d.v->check(v,1,&changed)==IFS_FS_CORRUPT&&changed==2&&before==disk.io.writes);
        disk.cancelled=true;REQUIRE(d.v->repair(v,1,&changed)==IFS_FS_BUSY);disk.cancelled=false;
        REQUIRE(!changed&&before==disk.io.writes);
        OK(d.v->repair(v,1,&changed));REQUIRE(changed==2);
        before=disk.io.writes;OK(d.v->repair(v,1,&changed));REQUIRE(!changed&&before==disk.io.writes);
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));OK(m->get(v,"/old",&out));
        REQUIRE(out.modified_ns==1000000000999999999LL&&out.changed_ns==expected);
        OK(m->get(v,"/alias",&out));REQUIRE(out.accessed_ns==1000000000999999999LL&&out.changed_ns==out.accessed_ns);
    }
    OK(c->write(v,"/old",1,"C",1));OK(m->get(v,"/old",&out));
    REQUIRE(out.modified_ns==expected&&out.changed_ns==expected);
    u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));
    h.realtime_ns=[](void*)->u64{return 4294967296000000000ULL;};
    OK(c->mount(&h,&v,&info));auto before=disk.io.writes;
    REQUIRE(c->write(v,"/old",0,"x",1)==IFS_FS_INVALID);
    REQUIRE(c->create(v,"/overflow",IFS_FS_ENTRY_FILE)==IFS_FS_INVALID);
    REQUIRE(disk.io.writes==before);OK(c->unmount(v));
    REQUIRE(!disk.allocated);
    std::printf("UFS1 variant %u timestamp edges and same-directory replacement PASS\n",variant);
}
