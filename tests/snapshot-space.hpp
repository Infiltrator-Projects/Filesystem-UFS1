// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// Saving or retiring all the data by copying it would exceed free space.
static void snapshot_space(Driver&driver,u32 variant,u32 sector,const char*export_path=nullptr){
    const u32 mb=1024*1024,bytes=26*mb;
    auto c=driver.c;
    auto s=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_SNAPSHOTS);
    Disk disk(sector,32*mb);auto h=disk.host();void*v=nullptr;
    Info info{};info.structure_bytes=sizeof info;
    std::vector<u8> original(bytes);
    for(u32 j=0;j<bytes;j++)original[j]=u8(j*67+(j>>15));
    std::memcpy(original.data(),"ORIGINAL",8);
    std::memcpy(original.data()+mb,"SHAREDIT",8);
    std::memcpy(original.data()+bytes-8,"ORIGTAIL",8);
    OK(driver.v->format(&h,variant,"TIGHT",0));OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/saved",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/large",IFS_FS_ENTRY_FILE));OK(c->write(v,"/large",0,original.data(),bytes));
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));REQUIRE(info.free_bytes<bytes/3);
    const u64 start=disk.io.bytes;
    u64 id=0;
    REQUIRE(s->create(v,"/missing/point",&id)==IFS_FS_INVALID);
    REQUIRE(s->create(v,"/saved/../point",&id)==IFS_FS_INVALID);
    REQUIRE(s->create(v,"/.attribute/private",&id)==IFS_FS_ACCESS);
    REQUIRE(!id&&disk.io.bytes==start);
    OK(s->create(v,"/saved/point",&id));REQUIRE(id>2&&disk.io.bytes-start<bytes/3);
    OK(c->write(v,"/large",0,"MODIFIED",8));OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    // A cold edit must recognise the shared mapping too.
    OK(c->write(v,"/large",3*mb,"new-data",8));OK(c->truncate(v,"/large",10*mb));
    auto check=[&](void*handle,bool live){
        u64 errors=1;OK(driver.v->check(handle,0,&errors));REQUIRE(!errors);
        Entry e{};e.structure_bytes=sizeof e;OK(c->stat(handle,"/large",&e));
        REQUIRE(e.size_bytes==(live?10*mb:bytes));
        std::vector<u8> page(mb);
        for(u32 off=0;off<e.size_bytes;off+=mb){
            OK(c->read(handle,"/large",off,page.data(),mb));
            if(live&&(off==0||off==3*mb)){
                REQUIRE(!std::memcmp(page.data(),off?"new-data":"MODIFIED",8));
                std::memcpy(page.data(),original.data()+off,8);
            }
            REQUIRE(!std::memcmp(page.data(),original.data()+off,mb));
        }
    };
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));check(v,true);
    {
        Disk view(sector,disk.image.size());auto ro=view.host(true);void*o=nullptr;
        for(u32 off=0;off<view.image.size();off+=mb)
            OK(c->read(v,"/saved/point",off,view.image.data()+off,mb));
        OK(c->unmount(v));OK(c->mount(&ro,&o,&info));check(o,false);OK(c->unmount(o));REQUIRE(!view.allocated);
    }
    if(export_path){
        auto fp=std::fopen(export_path,"wbx");REQUIRE(fp);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),fp)==disk.image.size()&&!std::fclose(fp));
    }
    const auto before=disk.image;
    for(bool revert:{false,true}){
        disk.image=before;OK(c->mount(&h,&v,&info));
        if(revert)OK(s->revert(v,id,0));
        else OK(s->remove(v,id));
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));check(v,!revert);
        IfsFsSnapshotV2 item{};REQUIRE(s->list(v,0,&item)==IFS_FS_END);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    }
    std::printf("UFS1 26 MB in 32 MB snapshot, edit, 16 MB retirement, removal and rollback variant %u sector %u PASS\n",variant,sector);
}
