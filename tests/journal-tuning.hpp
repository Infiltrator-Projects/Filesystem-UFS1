// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void tune_journal(Driver&d,Disk&disk,u32 order,const char*output=nullptr){
    auto h=disk.host(),ro=disk.host(true);auto c=d.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    const auto property="system.ufs1.sujournal",name="/.sujournal";
    constexpr u32 minimum=4u<<20;
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    if(order)OK(d.v->format(&h,order,"TUNESUJ",0));
    OK(c->mount(&h,&v,&info));
    auto set=[&](u32 bytes){return m->set_xattr(v,"/",property,&bytes,4,0);};
    auto get=[&](const char*key){
        u32 used=0,value=0;OK(m->get_xattr(v,"/",key,&value,4,&used));
        REQUIRE(used==4);return value;
    };
    const char*marker="/journal-keep";
    OK(c->create(v,marker,IFS_FS_ENTRY_FILE));OK(c->write(v,marker,0,"keep",4));
    OK(c->create(v,name,IFS_FS_ENTRY_FILE));OK(c->write(v,name,0,"taken",5));
    auto before=disk.io.writes;
    REQUIRE(set(1)==IFS_FS_INVALID&&set(minimum)==IFS_FS_EXISTS&&disk.io.writes==before);
    OK(c->remove(v,name));OK(c->unmount(v));
    auto save=[&](const char*suffix){
        if(!output)return;
        char path[512];std::snprintf(path,sizeof path,"%s-%s.img",output,suffix);
        auto f=std::fopen(path,"wbx");REQUIRE(f);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    };
    auto check=[&](u32 size,bool present){
        REQUIRE(get(property)==size);
        REQUIRE((get("system.ufs1.features")&8)==(size?8:0));
        char text[4];OK(c->read(v,marker,0,text,4));REQUIRE(!std::memcmp(text,"keep",4));
        Entry e{};e.structure_bytes=sizeof e;
        if(present){
            OK(c->stat(v,name,&e));REQUIRE(e.size_bytes==(size?size:minimum));
            REQUIRE(e.attributes==(size?0x120001u:0u));
        }else REQUIRE(c->stat(v,name,&e)==IFS_FS_NOT_FOUND);
        u64 issues=1;OK(d.v->check(v,0,&issues));REQUIRE(!issues);
    };
    for(bool enable:{true,false}){
        const u32 target=enable?minimum:0;
        const auto original=disk.image;
        OK(c->mount(&h,&v,&info));disk.io={};OK(set(target));
        const auto counts=disk.io;OK(set(target));REQUIRE(counts.writes==disk.io.writes);
        if(enable){REQUIRE(set(minimum*2)==IFS_FS_BUSY);REQUIRE(c->remove(v,name)==IFS_FS_ACCESS);}
        else REQUIRE(set(minimum)==IFS_FS_EXISTS);
        check(target,true);OK(c->unmount(v));OK(c->mount(&ro,&v,&info));check(target,true);
        OK(c->unmount(v));REQUIRE(!disk.allocated);save(enable?"enabled":"disabled");
        if(output)continue;
        const auto converted=disk.image;
        for(bool flush:{false,true}){
            const auto number=flush?counts.flushes:counts.writes;
            for(u64 fault=1;fault<=number;fault++){
                // Cover every metadata write, plus both ends of the new
                // unreferenced journal data. All barriers are exercised.
                if(enable&&!flush&&fault>1&&fault<minimum/info.block_bytes)continue;
                disk.image=original;OK(c->mount(&h,&v,&info));disk.io={};
                (flush?disk.fail_flush:disk.fail_write)=fault;
                REQUIRE(set(target)==IFS_FS_IO_ERROR);
                disk.fail_write=disk.fail_flush=0;
                OK(c->unmount(v));OK(c->mount(&ro,&v,&info));check(enable?0:minimum,!enable);
                OK(c->unmount(v));REQUIRE(!disk.allocated);
            }
        }
        disk.image=converted;
    }
    OK(c->mount(&h,&v,&info));OK(c->remove(v,name));check(0,false);
    OK(set(minimum+1));check(minimum+info.block_bytes,true);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("UFS1 %u sector %u journal conversion, preserved file, cleanup and reactivation PASS\n",order,disk.sector);
}
