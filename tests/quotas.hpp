// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void test_quotas(Driver&driver,u32 variant,bool wide){
    const bool classic=variant>2,big=wide||variant==2;
    const u32 width=classic?20:wide?64:32,header=wide?64:0,size=wide?8:4;
    Disk disk(512,classic?15884u*512:16u<<20);
    auto c=driver.c;auto ops=driver.v;auto h=disk.host();
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_METADATA);
    OK(ops->format(&h,variant,"",0));
    Info info{sizeof(Info)};void*v=nullptr;OK(c->mount(&h,&v,&info));
    const char*accounts=classic?"/quotas":"/quota.user";
    const char*groups="/quota.group";
    auto set=[&](u8*p,u64 value,u32 bytes){
        for(u32 i=0;i<bytes;i++){p[big?bytes-i-1:i]=value;value>>=8;}
    };
    auto read=[&](const u8*p,u32 bytes){
        u64 n=0;for(u32 i=0;i<bytes;i++)n=n*256+p[big?i:bytes-i-1];return n;
    };
    auto setup=[&](const char*path,bool group){
        std::vector<u8> file(header+16*width);
        if(wide){
            std::memcpy(file.data(),"QUOTA64",8);
            set(file.data()+8,0x20081104,4);set(file.data()+12,64,4);set(file.data()+16,64,4);
        }
        auto base=file.data()+header;
        if(!classic)set(base+6*size,60,size);
        auto user=base+width*7;
        set(user,1000,size);set(user+size,1,size);set(user+3*size,3,classic?2:size);
        if(classic){user[18]=1;user[19]=2;}
        if(group)set(base+4*width+3*size,1,size);
        OK(c->create(v,path,IFS_FS_ENTRY_FILE));OK(c->write(v,path,0,file.data(),file.size()));
    };
    setup(accounts,false);if(!classic)setup(groups,true);
    OK(c->create(v,"/file",IFS_FS_ENTRY_FILE));OK(c->unmount(v));
    auto quota=h;quota.options_format_id="ufs1";
    const char*mode=classic?"userquota":"userquota,groupquota";
    quota.options_data=mode;quota.options_bytes=std::strlen(mode);
    quota.realtime_ns=[](void*)->u64{return 400000000ull*1000000000;};
    OK(c->mount(&quota,&v,&info));
    auto assign=[&](const char*name,u32 user,u32 group){
        IfsFsMetadataV2 meta{sizeof(IfsFsMetadataV2)};
        meta.mask=IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP;meta.owner=user;meta.group=group;
        return m->set(v,name,&meta);
    };
    auto record=[&](const char*path,u32 id,u32 off,u32 len){
        u8 buf[8]{};OK(c->read(v,path,header+width*id+off,buf,len));return read(buf,len);
    };
    auto blocks=[&](const char*path,u32 id){return record(path,id,2*size,size);};
    auto files=[&](const char*path,u32 id){return record(path,id,classic?16:5*size,classic?2:size);};
    REQUIRE(c->remove(v,accounts)==IFS_FS_ACCESS);
    REQUIRE(c->write(v,accounts,0,"z",1)==IFS_FS_ACCESS);
    REQUIRE(ops->resize(v,quota.volume_bytes,0)==IFS_FS_UNSUPPORTED);
    if(!classic){
        REQUIRE(assign("/file",7,4)==IFS_FS_ACCESS);
        REQUIRE(!files(accounts,7)&&!files(groups,4));
    }
    OK(assign("/file",7,7));REQUIRE(files(accounts,7)==1);
    OK(c->write(v,"/file",0,"A",1));
    const u64 charge=blocks(accounts,7);REQUIRE(charge&&charge<=info.block_bytes/512);
    if(!classic){
        REQUIRE(files(groups,7)==1&&blocks(groups,7)==charge);
        REQUIRE(record(accounts,7,6*size,size)==400000060);
    }
    OK(m->hardlink(v,"/file","/alias"));REQUIRE(files(accounts,7)==1);
    OK(c->remove(v,"/file"));REQUIRE(files(accounts,7)==1);
    OK(c->create(v,"/two",IFS_FS_ENTRY_FILE));OK(assign("/two",7,7));
    OK(c->create(v,"/three",IFS_FS_ENTRY_FILE));REQUIRE(assign("/three",7,7)==IFS_FS_ACCESS);
    REQUIRE(files(accounts,7)==2);
    REQUIRE(assign("/three",16,0)==IFS_FS_NO_SPACE);
    OK(c->unmount(v));
    if(classic){
        OK(c->mount(&h,&v,&info));u8 none=0;
        OK(c->write(v,accounts,7*width+18,&none,1));OK(c->unmount(v));
    }
    quota.realtime_ns=[](void*)->u64{return 400000061ull*1000000000;};
    OK(c->mount(&quota,&v,&info));
    REQUIRE(c->write(v,"/alias",info.block_bytes,"B",1)==IFS_FS_ACCESS);
    Entry e{sizeof(Entry)};OK(c->stat(v,"/alias",&e));REQUIRE(e.size_bytes==1);
    REQUIRE(blocks(accounts,7)==charge);
    OK(c->truncate(v,"/alias",0));REQUIRE(!blocks(accounts,7));
    if(classic)REQUIRE(record(accounts,7,18,1)==3);
    OK(c->write(v,"/alias",0,"C",1));
    OK(assign("/alias",8,8));REQUIRE(!blocks(accounts,7)&&blocks(accounts,8)==charge);
    if(!classic)REQUIRE(!blocks(groups,7)&&blocks(groups,8)==charge);
    OK(c->remove(v,"/two"));OK(c->unmount(v));OK(c->mount(&quota,&v,&info));
    REQUIRE(!files(accounts,7)&&files(accounts,8)==1);
    char byte=0;OK(c->read(v,"/alias",0,&byte,1));REQUIRE(byte=='C');
    u64 errors=1;OK(ops->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("UFS1 quota format %u width %u, limits, hard links, transfers and expiration PASS\n",variant,width);
}
