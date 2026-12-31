// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// Two independent copies of the discarded suffix cannot fit. The oldest
// snapshot must claim its blocks and pass them on when it is removed.
static void snapshot_transfer(Driver&driver,u32 order,u32 sector,u32 flags,bool quota,const char*out=nullptr){
    constexpr u32 mb=1u<<20,bytes=21*mb;
    auto c=driver.c;
    auto s=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_SNAPSHOTS);
    Disk disk(sector,32*mb);auto h=disk.host();void*v=nullptr;
    Info info{};info.structure_bytes=sizeof info;
    std::vector<u8> original(bytes);
    for(u32 j=0;j<bytes;j++)original[j]=u8(59*j+(j>>15));
    std::memcpy(original.data(),"ORIGINAL",8);
    std::memcpy(original.data()+mb,"SHAREDIT",8);
    std::memcpy(original.data()+bytes-8,"ORIGTAIL",8);
    OK(driver.v->format(&h,order,"TRANSFER",flags));OK(c->mount(&h,&v,&info));
    if(quota){
        u8 db[512]{};
        for(auto name:{"/quota.user","/quota.group"}){
            OK(c->create(v,name,IFS_FS_ENTRY_FILE));OK(c->write(v,name,0,db,sizeof db));
        }
        OK(c->unmount(v));h.options_format_id="ufs1";h.options_data="userquota,groupquota";h.options_bytes=20;
        OK(c->mount(&h,&v,&info));
    }
    auto cold=[&](){
        OK(c->unmount(v));REQUIRE(!disk.allocated);OK(c->mount(&h,&v,&info));
        u64 errors=1;OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
    };
    auto check=[&](void*volume,const char*word,u32 n){
        Entry e{};e.structure_bytes=sizeof e;OK(c->stat(volume,"/large",&e));
        REQUIRE(e.size_bytes==n);
        std::vector<u8> data(mb);
        for(u32 j=0;j<n;j+=mb){
            OK(c->read(volume,"/large",j,data.data(),mb));
            if(!j){
                REQUIRE(!std::memcmp(data.data(),word,8));
                std::memcpy(data.data(),original.data(),8);
            }
            REQUIRE(!std::memcmp(data.data(),original.data()+j,mb));
        }
    };
    OK(c->create(v,"/large",IFS_FS_ENTRY_FILE));OK(c->write(v,"/large",0,original.data(),bytes));cold();
    REQUIRE(info.free_bytes<bytes-5*mb);
    u64 a=0,b=0;
    OK(s->create(v,"first",&a));OK(c->write(v,"/large",0,"SECOND!!",8));cold();
    OK(s->create(v,"later",&b));REQUIRE(a!=b);cold();
    OK(c->write(v,"/large",0,"LIVEDATA",8));OK(c->truncate(v,"/large",5*mb));cold();
    check(v,"LIVEDATA",5*mb);OK(c->unmount(v));
    if(out){
        auto file=std::fopen(out,"wbx");REQUIRE(file);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),file)==disk.image.size()&&!std::fclose(file));
    }
    const auto pair=disk.image;
    for(bool oldest:{false,true}){
        disk.image=pair;OK(c->mount(&h,&v,&info));
        OK(s->remove(v,oldest?a:b));cold();
        const char*path=oldest?"/later":"/first";
        const char*word=oldest?"SECOND!!":"ORIGINAL";
        Disk view(sector,disk.image.size());auto ro=view.host(true);void*o=nullptr;
        for(u32 pos=0;pos<view.image.size();pos+=mb)
            OK(c->read(v,path,pos,view.image.data()+pos,mb));
        OK(c->unmount(v));OK(c->mount(&ro,&o,&info));check(o,word,bytes);OK(c->unmount(o));REQUIRE(!view.allocated);
        const auto survivor=disk.image;
        for(bool restore:{false,true}){
            disk.image=survivor;OK(c->mount(&h,&v,&info));
            if(restore)OK(s->revert(v,oldest?b:a,0));
            else OK(s->remove(v,oldest?b:a));
            cold();check(v,restore?word:"LIVEDATA",restore?bytes:5*mb);
            IfsFsSnapshotV2 item{};REQUIRE(s->list(v,0,&item)==IFS_FS_END);
            if(quota)for(auto name:{"/quota.user","/quota.group"}){
                REQUIRE(c->write(v,name,0,"x",1)==IFS_FS_ACCESS);
            }
            OK(c->unmount(v));REQUIRE(!disk.allocated);
        }
    }
    std::printf("UFS1 two views, 16 MB transfer, both removal orders, cold rollback order %u sector %u flags %u quotas %d PASS\n",order,sector,flags,quota);
}
