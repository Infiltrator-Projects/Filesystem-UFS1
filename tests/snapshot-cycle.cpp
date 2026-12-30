// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==3||argc==6);Driver d(argv[1],"ufs1");
    auto c=d.c;auto snap=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_SNAPSHOTS);
    REQUIRE(snap&&snap->create&&snap->list&&snap->remove);
    for(u32 variant:{1,2}){
        Disk disk(512),saved(512);
        auto h=disk.host(),ro=disk.host(true),nested=saved.host(true);
        void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
        OK(d.v->format(&h,variant,"LIVE",0));OK(c->mount(&h,&v,&info));
        OK(c->create(v,"/before",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/before",0,"original",8));
        OK(c->write(v,"/before",3*1024*1024,"indirect",8));
        u64 id=0;OK(snap->create(v,"point",&id));REQUIRE(id>2);
        IfsFsSnapshotV2 item{};OK(snap->list(v,0,&item));REQUIRE(id==item.id);
        REQUIRE(c->remove(v,"/point")!=0&&c->write(v,"/point",0,"bad",3)!=0);
        OK(c->write(v,"/before",0,"modified",8));OK(c->truncate(v,"/before",8));
        OK(c->create(v,"/later",IFS_FS_ENTRY_FILE));OK(c->unmount(v));
        OK(c->mount(&ro,&v,&info));
        for(u32 pos=0;pos<saved.image.size();pos+=65536)
            OK(c->read(v,"/point",pos,saved.image.data()+pos,65536));
        REQUIRE(snap->remove(v,id)==IFS_FS_ACCESS);OK(c->unmount(v));
        OK(c->mount(&nested,&v,&info));
        char data[8]{};OK(c->read(v,"/before",0,data,8));REQUIRE(!std::memcmp(data,"original",8));
        OK(c->read(v,"/before",3*1024*1024,data,8));REQUIRE(!std::memcmp(data,"indirect",8));
        Entry e{};e.structure_bytes=sizeof e;REQUIRE(c->stat(v,"/later",&e)==IFS_FS_NOT_FOUND);
        u64 errors=0;OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));
        if(variant==1&&argc==6){
            auto f=std::fopen(argv[3],"wbx");REQUIRE(f);
            REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
        }
        auto image=disk.image;
        OK(c->mount(&h,&v,&info));
        REQUIRE(snap->revert(v,id,1)==IFS_FS_UNSUPPORTED);
        OK(snap->revert(v,id,0));OK(c->unmount(v));
        OK(c->mount(&ro,&v,&info));
        OK(c->read(v,"/before",0,data,8));REQUIRE(!std::memcmp(data,"original",8));
        OK(c->read(v,"/before",3*1024*1024,data,8));REQUIRE(!std::memcmp(data,"indirect",8));
        REQUIRE(c->stat(v,"/later",&e)==IFS_FS_NOT_FOUND);
        REQUIRE(snap->list(v,0,&item)==IFS_FS_END);OK(c->unmount(v));disk.image.swap(image);
        OK(c->mount(&h,&v,&info));OK(snap->remove(v,id));
        REQUIRE(snap->list(v,0,&item)==IFS_FS_END);
        OK(c->read(v,"/before",0,data,8));REQUIRE(!std::memcmp(data,"modified",8));
        OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));
        REQUIRE(!disk.allocated&&!saved.allocated);
    }
    Disk disk(512);auto h=disk.host();void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    FILE*f=std::fopen(argv[2],"rb");REQUIRE(f&&std::fread(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    OK(c->mount(&h,&v,&info));IfsFsSnapshotV2 item{};OK(snap->list(v,0,&item));
    REQUIRE(c->write(v,"/point",0,"x",1)!=0&&!disk.io.writes);
    auto original=disk.image;
    auto save=[&](int index){
        if(argc==3)return;
        auto fp=std::fopen(argv[index],"wbx");REQUIRE(fp);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),fp)==disk.image.size()&&!std::fclose(fp));
    };
    OK(c->write(v,"/plain",0,"edited",6));
    OK(c->write(v,"/stable",0,"pinned",6));
    if(argc==6)OK(c->write(v,"/shared",524288,"newdata",7));
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    char actual[8];OK(c->read(v,"/plain",0,actual,6));REQUIRE(!std::memcmp(actual,"edited",6));
    u64 count=1;OK(d.v->check(v,0,&count));REQUIRE(!count);save(4);
    // A frozen shared view can include copies of its own private
    // storage. The destination marks those blocks free. They must
    // remain available to the next cold recovery.
    auto frozen=disk.image;
    OK(snap->revert(v,item.id,0));OK(c->unmount(v));
    std::swap(frozen,disk.image);
    OK(c->mount(&h,&v,&info));disk.fail_flush=disk.io.flushes+3;
    REQUIRE(snap->revert(v,item.id,0)!=0&&c->unmount(v)!=0&&!disk.allocated);
    disk.fail_flush=0;
    OK(c->mount(&h,&v,&info));OK(snap->revert(v,item.id,0));
    OK(c->unmount(v));REQUIRE(frozen==disk.image);
    OK(c->mount(&h,&v,&info));
    OK(c->read(v,"/plain",0,actual,6));REQUIRE(!std::memcmp(actual,"before",6));
    OK(c->read(v,"/stable",0,actual,6));REQUIRE(!std::memcmp(actual,"steady",6));
    if(argc==6){
        OK(c->read(v,"/shared",524288,actual,7));REQUIRE(!std::memcmp(actual,"olddata",7));
    }
    OK(d.v->check(v,0,&count));REQUIRE(!count);OK(c->unmount(v));save(5);
    disk.image=original;OK(c->mount(&h,&v,&info));OK(snap->revert(v,item.id,0));
    OK(c->read(v,"/stable",0,actual,6));REQUIRE(!std::memcmp(actual,"steady",6));
    OK(c->unmount(v));disk.image=original;OK(c->mount(&h,&v,&info));
    OK(snap->list(v,0,&item));
    OK(snap->remove(v,item.id));OK(c->write(v,"/plain",0,"x",1));
    u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::puts("Snapshot create, shared edits, native reversion, independent remount and removal PASS");
}
