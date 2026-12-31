// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void handle_tests(Driver&d,u32 variant){
    const bool old=variant>2;
    Disk disk(512,old?15884u*512:32u<<20);
    auto rw=disk.host(),ro=disk.host(true);auto c=d.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    auto f=(const IfsFsHandlesV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_HANDLES);
    REQUIRE(m&&f&&f->header.capabilities==IFS_FS_HANDLE_ALL);
    OK(d.v->format(&rw,variant,"",0));
    if(!old){rw.options_format_id="ufs1";rw.options_data="rename_replace";rw.options_bytes=14;}
    Info info{sizeof(Info)};void*v=nullptr,*a=nullptr,*b=nullptr,*other=nullptr,*cursor=nullptr;
    OK(c->mount(&rw,&v,&info));
    const u32 r=IFS_FS_OPEN_READ,w=IFS_FS_OPEN_WRITE,create=w|IFS_FS_OPEN_CREATE;
    for(u32 bad:{0u,r|IFS_FS_OPEN_TRUNCATE,r|IFS_FS_OPEN_EXCLUSIVE,w|128u})
        REQUIRE(f->open(v,"/no",bad,&other)==IFS_FS_INVALID&&!other);
    OK(c->create(v,"/dir",IFS_FS_ENTRY_DIRECTORY));
    OK(f->open(v,"/dir/a",create|r|IFS_FS_OPEN_EXCLUSIVE,&a));
    REQUIRE(f->open(v,"/dir/a",create|IFS_FS_OPEN_EXCLUSIVE,&other)==IFS_FS_EXISTS&&!other);
    OK(m->hardlink(v,"/dir/a","/alias"));OK(f->open(v,"/alias",r,&b));
    OK(f->open_dir(v,"/dir",&cursor));REQUIRE(c->unmount(v)==IFS_FS_BUSY);
    OK(c->rename(v,"/dir","/renamed"));
    char data[64]{};Entry e{sizeof(Entry)};e.name=data;e.name_capacity=1;
    REQUIRE(f->next_dir(v,cursor,&e)==IFS_FS_NO_SPACE);
    e.name_capacity=sizeof data;OK(f->next_dir(v,cursor,&e));REQUIRE(!std::strcmp(data,"a"));
    REQUIRE(f->next_dir(v,cursor,&e)==IFS_FS_END);
    REQUIRE(f->close(v,cursor)==IFS_FS_INVALID);
    if(old){
        OK(m->symlink(v,"/s","renamed"));
        REQUIRE(f->open(v,"/s/a",r|IFS_FS_OPEN_NOFOLLOW,&other)==IFS_FS_UNSUPPORTED&&!other);
        OK(f->open(v,"/s/a",r,&other));OK(f->close(v,other));OK(c->remove(v,"/s"));
    }
    u32 bytes=0;OK(f->pwrite(v,a,84001,"after",5,&bytes));REQUIRE(bytes==5);
    REQUIRE(f->pwrite(v,b,0,"x",1,&bytes)==IFS_FS_ACCESS&&!bytes);
    OK(f->pread(v,b,84000,data,sizeof data,&bytes));REQUIRE(bytes==6&&!std::memcmp(data,"\0after",6));
    OK(c->remove(v,"/alias"));OK(c->remove(v,"/renamed/a"));
    REQUIRE(c->stat(v,"/renamed/a",&e)==IFS_FS_NOT_FOUND);
    void*second_dir=nullptr;
    OK(f->open_dir(v,"/renamed",&second_dir));
    OK(c->remove(v,"/renamed"));OK(c->create(v,"/renamed",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/renamed/child",IFS_FS_ENTRY_FILE));
    REQUIRE(f->next_dir(v,cursor,&e)==IFS_FS_END&&f->next_dir(v,second_dir,&e)==IFS_FS_END);
    OK(f->close_dir(v,cursor));
    u64 issues=0;OK(d.v->check(v,0,&issues));REQUIRE(!issues);
    disk.cancelled=true;REQUIRE(f->close_dir(v,second_dir)==IFS_FS_BUSY);disk.cancelled=false;
    OK(f->close_dir(v,second_dir));
    OK(c->remove(v,"/renamed/child"));
    OK(f->open_dir(v,"/renamed",&cursor));OK(c->create(v,"/source",IFS_FS_ENTRY_DIRECTORY));
    OK(c->rename(v,"/source","/renamed"));REQUIRE(f->next_dir(v,cursor,&e)==IFS_FS_END);
    OK(f->close_dir(v,cursor));OK(c->remove(v,"/renamed"));
    if(!old)REQUIRE(!disk.image[8192+209]);
    OK(f->pwrite(v,a,84001,"pinned",6,&bytes));OK(f->resize(v,a,84005));
    OK(f->sync(v,a,IFS_FS_SYNC_DATA_ONLY));REQUIRE(f->sync(v,a,128)==IFS_FS_INVALID);
    OK(f->pread(v,b,84001,data,sizeof data,&bytes));REQUIRE(bytes==4&&!std::memcmp(data,"pinn",4));
    OK(f->pread(v,b,UINT64_MAX,data,1,&bytes));REQUIRE(!bytes);
    OK(f->close(v,a));REQUIRE(f->close(v,a)==IFS_FS_INVALID);
    OK(f->open(v,"/alias",create,&other));OK(f->pwrite(v,other,0,"new",3,&bytes));
    OK(c->create(v,"/replace",IFS_FS_ENTRY_FILE));OK(c->write(v,"/replace",0,"live",4));
    OK(c->rename(v,"/replace","/alias"));OK(f->pwrite(v,other,3,"!",1,&bytes));
    u64 errors=0;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    OK(f->close(v,other));
    disk.cancelled=true;REQUIRE(f->close(v,b)==IFS_FS_BUSY);disk.cancelled=false;
    OK(f->pread(v,b,84001,data,sizeof data,&bytes));REQUIRE(bytes==4&&!std::memcmp(data,"pinn",4));
    OK(f->close(v,b));OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    if(!old)REQUIRE(disk.image[8192+209]==1);
    OK(c->read(v,"/alias",0,data,4));REQUIRE(!std::memcmp(data,"live",4));
    OK(f->open(v,"/alias",w|IFS_FS_OPEN_TRUNCATE,&a));OK(f->close(v,a));
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    OK(c->mount(&ro,&v,&info));void*second=nullptr;OK(c->mount(&ro,&second,&info));
    OK(f->open(v,"/alias",r,&a));REQUIRE(f->pread(second,a,0,data,1,&bytes)==IFS_FS_INVALID&&!bytes);
    OK(f->pread(v,a,0,data,1,&bytes));REQUIRE(!bytes);
    REQUIRE(f->open(second,"/alias",w,&other)==IFS_FS_ACCESS&&!other);
    OK(f->close(v,a));OK(c->unmount(second));OK(c->unmount(v));REQUIRE(!disk.allocated);
    // Exhaust space with an unaligned positioned transfer. Commit just
    // the returned prefix, then read it through an independent mount.
    OK(c->mount(&rw,&v,&info));
    OK(f->open(v,"/alias",w|r,&a));
    const u32 request=disk.image.size();
    std::vector<u8> payload(request);
    for(u32 i=0;i<request;i++)payload[i]=u8((i*13u)^(i>>10));
    disk.fail_write=disk.io.writes+1;
    REQUIRE(f->pwrite(v,a,13,payload.data(),request,&bytes)!=IFS_FS_OK&&!bytes);
    disk.fail_write=0;
    OK(f->pwrite(v,a,13,payload.data(),request,&bytes));
    REQUIRE(bytes&&bytes<request);
    const u32 first=bytes;
    u32 total=bytes;
    for(u32 k=0;k<64;k++){
        int rc=f->pwrite(v,a,13+total,payload.data()+total,request-total,&bytes);
        if(rc==IFS_FS_NO_SPACE){REQUIRE(!bytes);break;}
        REQUIRE(!rc&&bytes&&bytes<request-total);total+=bytes;REQUIRE(k!=63);
    }
    OK(f->pwrite(v,a,13+total-3,"endmore",7,&bytes));REQUIRE(bytes==3);
    std::memcpy(payload.data()+total-3,"end",3);
    OK(f->close(v,a));OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    OK(f->open(v,"/alias",r,&a));
    std::vector<u8> copy(total+32);
    OK(f->pread(v,a,0,copy.data(),copy.size(),&bytes));
    REQUIRE(bytes==total+13&&!std::memcmp(copy.data()+13,payload.data(),total));
    for(int i=0;i<13;i++)REQUIRE(!copy[i]);
    OK(f->close(v,a));OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));
    OK(c->mount(&rw,&v,&info));OK(f->open(v,"/alias",w,&a));
    OK(f->resize(v,a,0));OK(f->pwrite(v,a,0,"again",5,&bytes));REQUIRE(bytes==5);
    OK(f->close(v,a));OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("UFS1 %u short write %u, full at %u, cold data, truncate and retry PASS\n",variant,first,total);
    std::printf("UFS1 %u open inode, directory cursor, two zero-link inodes, replacement and last close PASS\n",variant);
}
