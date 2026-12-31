// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// When the two reference images are available, compare the entire
// partition against each original utility, including every alternate.
static void tune_berkeley(Driver&d,Disk&disk,bool newer,const u8*primary=nullptr,const u8*all=nullptr){
    auto c=d.c;auto rw=disk.host(),ro=disk.host(true);
    const char*root=newer?"bsd43=0:0:0":"bsd42=0:0:0";
    for(auto h:{&rw,&ro}){h->options_format_id="ufs1";h->options_data=root;h->options_bytes=std::strlen(root);}
    const auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    const char*one="system.ufs1.tunefs",*every="system.ufs1.tunefs_all";
    u32 bytes=newer?20:16,needed=0,values[]={7,3,2,32,1},out[5]{};
    auto tune=[&](const char*key){return m->set_xattr(v,"/",key,values,bytes,0);};
    auto check=[&](){
        OK(c->mount(&ro,&v,&info));
        REQUIRE(m->get_xattr(v,"/",one,nullptr,0,&needed)==IFS_FS_NO_SPACE&&needed==bytes);
        OK(m->get_xattr(v,"/",one,out,bytes,&needed));REQUIRE(!std::memcmp(out,values,bytes));
        REQUIRE(tune(one)==IFS_FS_ACCESS);u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    };
    const auto initial=disk.image;
    auto user=rw;user.options_data=newer?"bsd43=1:1:1":"bsd42=1:1:1";
    OK(c->mount(&user,&v,&info));REQUIRE(tune(one)==IFS_FS_ACCESS);OK(c->unmount(v));
    OK(c->mount(&rw,&v,&info));
    REQUIRE(m->set_xattr(v,"/",one,values,bytes==16?20:16,0)==IFS_FS_INVALID);
    for(u32 i=0;i<bytes/4;i++){
        u32 saved=values[i];values[i]=i==0?100:i==1?UINT32_MAX:i==4?2:0;
        REQUIRE(tune(one)==IFS_FS_INVALID);values[i]=saved;
    }
    REQUIRE(disk.image==initial);
    const auto writes=disk.io.writes;
    OK(tune(one));OK(tune(one));OK(c->unmount(v));REQUIRE(disk.io.writes==writes+1);
    if(primary)REQUIRE(!std::memcmp(disk.image.data(),primary,disk.image.size()));
    REQUIRE(!std::memcmp(disk.image.data()+16384,initial.data()+16384,disk.image.size()-16384));
    check();
    OK(c->mount(&rw,&v,&info));OK(tune(every));OK(c->unmount(v));
    const auto expected=disk.image;
    if(all)REQUIRE(!std::memcmp(expected.data(),all,expected.size()));
    check();
    const u64 changed=disk.io.writes-writes;
    REQUIRE(changed>=2);
    for(u64 i=1;i<=2*changed;i++){
        std::memcpy(disk.image.data(),initial.data(),initial.size());
        OK(c->mount(&rw,&v,&info));
        if(i<=changed)disk.fail_write=disk.io.writes+i;
        else disk.fail_flush=disk.io.flushes+i-changed;
        REQUIRE(tune(every)==IFS_FS_IO_ERROR);
        REQUIRE(c->unmount(v)==IFS_FS_IO_ERROR&&!disk.allocated);disk.fail_write=disk.fail_flush=0;
        OK(c->mount(&rw,&v,&info));OK(tune(every));OK(c->unmount(v));
        REQUIRE(disk.image==expected);check();
    }
    std::memcpy(disk.image.data(),initial.data(),initial.size());
    std::printf("Berkeley %u tunefs primary and -A %s, %llu interrupted writes and flushes PASS\n",
        newer?43:42,all?"byte identical to original":"standalone",(unsigned long long)(changed*2));
}
static void tune_modern(Driver&d,u32 variant,u32 sector){
    Disk disk(sector,32u<<20);auto c=d.c;auto rw=disk.host(),ro=disk.host(true);
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    const auto primary="system.ufs1.tunefs",all="system.ufs1.tunefs_all";
    Info info{sizeof(Info)};void*v=nullptr;u32 used=0,out[5]{};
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
    std::printf("FreeBSD UFS1 tunefs %u %u primary, all copies and interrupted flushes PASS\n",variant,sector);
}
