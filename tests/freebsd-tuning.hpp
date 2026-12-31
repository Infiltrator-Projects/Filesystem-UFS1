// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void tune_modern(Driver&d,u32 variant,u32 sector){
    Disk disk(sector,32u<<20);auto c=d.c;auto rw=disk.host(),ro=disk.host(true);
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    const auto primary="system.ufs1.tunefs",all="system.ufs1.tunefs_all";
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;u32 used=0,out[5]{};
    OK(d.v->format(&rw,variant,"TUNE",0));OK(c->mount(&rw,&v,&info));
    u32 values[]={3,512,1,8192,32};
    auto tune=[&](const char*key){return m->set_xattr(v,"/",key,values,sizeof values,0);};
    auto read=[&](u64 pos,u32 offset){
        auto p=disk.image.data()+pos+offset;u32 x=0;
        for(int i=0;i<4;i++)x=256*x+p[variant==2?i:3-i];
        return x;
    };
    const u32 offsets[]={60,92,128,1196,1200};
    auto check=[&](){
        REQUIRE(m->get_xattr(v,"/",primary,nullptr,0,&used)==IFS_FS_NO_SPACE&&used==20);
        OK(m->get_xattr(v,"/",primary,out,20,&used));
        REQUIRE(!std::memcmp(out,values,20));
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    };
    const auto prior=disk.image;
    for(u32 i=0;i<5;i++){
        auto old=values[i];values[i]=i==0?100:i==2?2:0;
        REQUIRE(tune(all)==IFS_FS_INVALID);values[i]=old;
    }
    REQUIRE(disk.image==prior);OK(tune(primary));check();OK(c->unmount(v));
    REQUIRE(!std::memcmp(prior.data()+16384,disk.image.data()+16384,prior.size()-16384));
    OK(c->mount(&ro,&v,&info));check();REQUIRE(tune(all)==IFS_FS_ACCESS);OK(c->unmount(v));
    OK(c->mount(&rw,&v,&info));const auto writes=disk.io.writes;OK(tune(all));check();
    auto groups=read(8192,44);REQUIRE(groups&&disk.io.writes==writes+groups);
    for(u32 g=0;g<groups;g++){
        const u64 base=(u64(g)*read(8192,188)+read(8192,8))*read(8192,52);
        for(u32 j=0;j<5;j++)REQUIRE(read(base,offsets[j])==values[j]);
    }
    OK(tune(all));REQUIRE(disk.io.writes==writes+groups);
    OK(c->unmount(v));auto expected=disk.image;
    for(u32 fault=1;fault<=groups+1;fault++){
        disk.image=prior;OK(c->mount(&rw,&v,&info));
        disk.fail_flush=disk.io.flushes+fault;REQUIRE(tune(all)==IFS_FS_IO_ERROR);
        REQUIRE(c->unmount(v)==IFS_FS_IO_ERROR);disk.fail_flush=0;
        OK(c->mount(&rw,&v,&info));OK(tune(all));check();OK(c->unmount(v));
        REQUIRE(disk.image==expected&&!disk.allocated);
    }
    const char *feature="system.ufs1.features",*copies="system.ufs1.features_all";
    auto set=[&](const char*key,u32 value){return m->set_xattr(v,"/",key,&value,4,0);};
    auto flags=[&](u32 want){
        u32 actual=0;
        REQUIRE(m->get_xattr(v,"/",feature,nullptr,0,&used)==IFS_FS_NO_SPACE&&used==4);
        OK(m->get_xattr(v,"/",feature,&actual,4,&used));REQUIRE(actual==want&&used==4);
        REQUIRE(read(8192,1312)==want);
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    };
    OK(c->mount(&rw,&v,&info));flags(0);
    for(u32 bad:{1u,8u,10u,0x110u,0x512u,0x4020u})REQUIRE(set(copies,bad)==IFS_FS_INVALID);
    REQUIRE(disk.image==expected);
    OK(set(feature,2));flags(2);OK(c->unmount(v));
    REQUIRE(!std::memcmp(expected.data()+16384,disk.image.data()+16384,expected.size()-16384));
    OK(c->mount(&ro,&v,&info));flags(2);REQUIRE(set(copies,0)==IFS_FS_ACCESS);OK(c->unmount(v));
    OK(c->mount(&rw,&v,&info));OK(set(copies,0x402));flags(0x402);OK(c->unmount(v));
    const auto on=disk.image;
    for(u32 g=0;g<groups;g++)
        REQUIRE(read((u64(g)*read(8192,188)+read(8192,8))*read(8192,52),1312)==0x402);
    for(u32 fault=1;fault<=groups+1;fault++){
        disk.image=expected;OK(c->mount(&rw,&v,&info));
        disk.fail_flush=disk.io.flushes+fault;REQUIRE(set(copies,0x402)==IFS_FS_IO_ERROR);
        REQUIRE(c->unmount(v)==IFS_FS_IO_ERROR);disk.fail_flush=0;
        OK(c->mount(&rw,&v,&info));OK(set(copies,0x402));flags(0x402);OK(c->unmount(v));
        REQUIRE(disk.image==on&&!disk.allocated);
    }
    OK(c->mount(&rw,&v,&info));OK(set(copies,0));flags(0);OK(c->unmount(v));
    REQUIRE(disk.image==expected);
    for(u32 mode:{16u,256u}){
        disk.image=expected;OK(c->mount(&rw,&v,&info));
        OK(set(feature,mode));flags(mode);OK(c->unmount(v));
        REQUIRE(!std::memcmp(expected.data()+16384,disk.image.data()+16384,expected.size()-16384));
        OK(c->mount(&rw,&v,&info));OK(set(copies,mode));flags(mode);OK(c->unmount(v));
        const auto complete=disk.image;
        for(u32 g=0;g<groups;g++)
            REQUIRE(read((u64(g)*read(8192,188)+read(8192,8))*read(8192,52),1312)==mode);
        for(bool flush:{false,true})for(u32 fault=1;fault<=groups+1;fault++){
            disk.image=expected;OK(c->mount(&rw,&v,&info));
            if(flush)disk.fail_flush=disk.io.flushes+fault;
            else disk.fail_write=disk.io.writes+fault;
            REQUIRE(set(copies,mode)==IFS_FS_IO_ERROR);
            REQUIRE(c->unmount(v)==IFS_FS_IO_ERROR);disk.fail_write=disk.fail_flush=0;
            OK(c->mount(&rw,&v,&info));OK(set(copies,mode));flags(mode);OK(c->unmount(v));
            REQUIRE(disk.image==complete&&!disk.allocated);
        }
        OK(c->mount(&rw,&v,&info));OK(set(copies,mode==16?256:16));OK(set(copies,0));
        OK(c->unmount(v));REQUIRE(disk.image==expected);
    }
    OK(d.v->format(&rw,variant,"JOURNAL",10));OK(c->mount(&rw,&v,&info));
    REQUIRE(set(copies,0)==IFS_FS_INVALID&&set(copies,8)==IFS_FS_INVALID);
    OK(set(copies,0x40a));flags(0x40a);OK(c->unmount(v));
    OK(c->mount(&rw,&v,&info));OK(set(copies,26));flags(26);
    OK(set(copies,266));flags(266);OK(set(copies,10));flags(10);OK(c->unmount(v));
    std::printf("FreeBSD UFS1 tunefs %u %u primary, all copies and interrupted flushes PASS\n",variant,sector);
}
