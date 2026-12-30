// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// Test-only damage to a disposable VAX partition. Lose a directory
// entry without changing its inode, any data, or allocation records.
static u32 orphan_name(Disk&disk,const char*name,char(&result)[48]){
    auto base=disk.image.data(),sb=base+8192;
    auto get=[](const u8*p,u32 n=4){u32 v=0;std::memcpy(&v,p,n);return v;};
    const auto frag=get(sb+52);
    const auto root=base+u64(get(sb+16))*frag+2*128;
    auto dir=base+u64(get(root+40))*frag;
    REQUIRE(get(root+8)<=512&&dir+512<=base+disk.image.size());
    for(u32 at=0;at<512;){
        auto p=dir+at;const auto span=get(p+4,2);
        REQUIRE(span>=8&&span<=512-at);
        if(get(p)&&get(p+6,2)==std::strlen(name)&&!std::memcmp(p+8,name,std::strlen(name))){
            const auto ino=get(p);std::memset(p,0,4);
            unsigned digits=0;
            for(u64 k=u64(get(sb+44))*get(sb+184);k;k/=10)++digits;
            std::snprintf(result,sizeof result,"/lost+found/#%0*u",int(digits),ino);
            return ino;
        }
        at+=span;
    }
    REQUIRE(false);return 0;
}
// Exercise the same repair on independent original mkfs output and
// on partitions that have already passed through the running kernel.
static void recover_names(Driver&driver,Disk&disk,Host&rw,bool link,char*resolved=nullptr){
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    auto ro=disk.host(true);auto c=driver.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_METADATA);
    OK(c->mount(&rw,&v,&info));
    OK(c->create(v,"/rescue",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/rescue",0,"reconnected\n",12));
    if(link)OK(m->symlink(v,"/reslink","document"));
    OK(c->unmount(v));char file[48],alias[48];
    orphan_name(disk,"rescue",file);
    if(resolved)std::snprintf(resolved,48,"%s",file);
    if(link)orphan_name(disk,"reslink",alias);
    const auto writes=disk.io.writes;
    REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
    OK(c->mount(&rw,&v,&info));
    char data[32]{};u64 fixed=0;
    REQUIRE(c->read(v,file,0,data,1)==IFS_FS_BUSY&&writes==disk.io.writes);
    disk.fail_write=writes+1;
    REQUIRE(driver.v->repair(v,0,&fixed)==IFS_FS_IO_ERROR&&!fixed);
    REQUIRE(c->unmount(v)!=0&&!disk.allocated);disk.fail_write=0;
    OK(c->mount(&rw,&v,&info));OK(driver.v->repair(v,0,&fixed));
    REQUIRE(fixed==(link?2u:1u));
    const auto done=disk.io.writes;
    OK(driver.v->repair(v,0,&fixed));REQUIRE(!fixed&&disk.io.writes==done);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    OK(c->read(v,file,0,data,12));REQUIRE(!std::memcmp(data,"reconnected\n",12));
    if(link){
        u32 length=0;OK(m->readlink(v,alias,data,sizeof data,&length));
        REQUIRE(length==8&&!std::strcmp(data,"document"));
    }
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("Native lost+found restored %s after interruption PASS\n",file);
}
// Both parents' link counts, the ".." switch, and the new name must
// survive an independent cold restart after each transfer or barrier.
static void recover_tree(Driver&driver,Disk&disk,Host&rw,bool interrupt,char(&result)[48]){
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    auto ro=disk.host(true);auto c=driver.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_METADATA);
    OK(c->mount(&rw,&v,&info));
    OK(c->create(v,"/tree",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/tree/sub",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/tree/sub/leaf",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/tree/sub/leaf",0,"recovered-tree\n",15));
    OK(m->hardlink(v,"/tree/sub/leaf","/sharedleaf"));
    OK(c->unmount(v));
    const auto ino=orphan_name(disk,"tree",result);
    const auto damaged=disk.image;
    auto repair=[&](int stage){
        REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
        OK(c->mount(&rw,&v,&info));u64 fixed=0;
        const auto writes=disk.io.writes,flushes=disk.io.flushes;
        if(stage){
            if(stage<=4)disk.fail_write=writes+stage;
            else disk.fail_flush=flushes+stage-4;
            REQUIRE(driver.v->repair(v,0,&fixed)==IFS_FS_IO_ERROR&&!fixed);
            REQUIRE(c->unmount(v)!=0&&!disk.allocated);
            disk.fail_flush=disk.fail_write=0;
            OK(c->mount(&rw,&v,&info));
        }
        OK(driver.v->repair(v,0,&fixed));
        REQUIRE(fixed==u64(stage!=8));
        if(!stage)REQUIRE(disk.io.writes==writes+4&&disk.io.flushes==flushes+4);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    };
    if(interrupt){
        auto base=disk.image.data(),sb=base+8192;
        auto get=[](const u8*p){u32 u;std::memcpy(&u,p,4);return u;};
        auto tab=base+u64(get(sb+16))*get(sb+52);
        REQUIRE(ino<get(sb+184));
        auto first=base+u64(get(tab+128*ino+40))*get(sb+52);
        const auto writes=disk.io.writes;
        std::memcpy(first+12,&ino,4);
        REQUIRE(c->mount(&rw,&v,&info)!=0&&!v&&disk.io.writes==writes);
        std::memcpy(base,damaged.data(),damaged.size());
        tab[2*128+2]+=2;
        REQUIRE(c->mount(&rw,&v,&info)!=0&&!v&&disk.io.writes==writes);
        std::memcpy(base,damaged.data(),damaged.size());
    }
    repair(0);
    if(interrupt){
        const auto expected=disk.image;
        for(int stage=1;stage<=8;stage++){
            std::memcpy(disk.image.data(),damaged.data(),damaged.size());
            repair(stage);REQUIRE(disk.image==expected);
        }
    }
    OK(c->mount(&ro,&v,&info));
    char leaf[96],data[32]{};
    std::snprintf(leaf,sizeof leaf,"%s/sub/leaf",result);
    for(auto path:{(const char*)leaf,"/sharedleaf"}){
        OK(c->read(v,path,0,data,15));REQUIRE(!std::memcmp(data,"recovered-tree\n",15));
    }
    u64 problems=1;OK(driver.v->check(v,0,&problems));REQUIRE(!problems);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("Native subtree restored %s with shared leaf%s PASS\n",result,interrupt?" and eight cold retries":"");
}
