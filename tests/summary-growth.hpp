// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
#include <sys/mman.h>
// 257 groups need two summary fragments instead of one. Use an anonymous
// sparse mapping, a root directory at the boundary and a sentinel past EOF.
template<u64 Groups>struct GrowthImage: Disk {
    static constexpr u64 start=16ull<<20,finish=Groups*start,capacity=finish+4096;
    u8*base;
    explicit GrowthImage(u32 sector):Disk(sector,4096){
        base=(u8*)mmap(nullptr,capacity,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
        REQUIRE(base!=MAP_FAILED);base[finish]=0xa7;
    }
    ~GrowthImage(){REQUIRE(!munmap(base,capacity));}
    Host volume(){
        Host h=host();h.volume_bytes=capacity;
        h.read_at=[](void*ctx,u64 off,void*p,u32 n){
            auto&d=*static_cast<GrowthImage*>(static_cast<Disk*>(ctx));
            REQUIRE(n&&off%d.sector==0&&n%d.sector==0&&off<capacity&&n<=capacity-off);
            std::memcpy(p,d.base+off,n);return 0;
        };
        h.write_at=[](void*ctx,u64 off,const void*p,u32 n){
            auto&d=*static_cast<GrowthImage*>(static_cast<Disk*>(ctx));
            REQUIRE(n&&off%d.sector==0&&n%d.sector==0&&off<finish&&n<=finish-off);
            if(++d.io.writes==d.fail_write)return -1;
            std::memcpy(d.base+off,p,n);return 0;
        };
        return h;
    }
};
using GrowingDisk=GrowthImage<257>;
static void indirect_growth(Driver&driver,u32 order,u32 depth){
    // With 1025 groups the fifth summary fragment overlaps the first
    // full block. A sparse write puts a data or index page there.
    using Image=GrowthImage<1025>;
    Image disk(order==1?512:4096);auto h=disk.volume(),small=h;
    small.volume_bytes=Image::start;
    void*v=nullptr;Info info{sizeof info};auto c=driver.c;
    OK(driver.v->format(&small,order,"INDIRECT",0));OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/branch",IFS_FS_ENTRY_FILE));
    const u64 block=info.block_bytes,fan=block/4;
    const u64 offset=(12+(depth>1?fan:0)+(depth>2?fan*fan:0))*block;
    OK(c->write(v,"/branch",offset,"indirect",8));
    auto word=[&](u64 pos){
        u32 n=0;for(u32 k=0;k<4;k++)n=n*256+disk.base[pos+(order==1?3-k:k)];
        return n;
    };
    const u32 fragment=word(8192+52),start=word(8192+20);
    auto pointers=[&](bool moved){
        const u64 inode=u64(word(8192+16))*fragment+3*128;
        auto at=word(inode+88+(depth-1)*4);bool conflict=false;
        for(u32 k=0;k<=depth;k++){
            REQUIRE(at&&at<4096);if(at<start+5)conflict=true;
            if(k<depth)at=word(u64(at)*fragment);
        }
        REQUIRE(conflict!=moved);
    };
    pointers(false);
    // Interrupt relocation from staged data up to the clean primary.
    // Check the old geometry, the moved file and its allocation maps.
    const std::vector<u8> old(disk.base,disk.base+Image::start);
    OK(c->unmount(v));
    for(u32 fault:{1u,2u,3u,4u,5u,6u,7u,8u}){
        std::memcpy(disk.base,old.data(),old.size());
        OK(c->mount(&h,&v,&info));disk.io={};disk.fail_flush=fault;
        REQUIRE(driver.v->resize(v,Image::finish,0)==IFS_FS_IO_ERROR);
        disk.fail_flush=0;c->unmount(v);REQUIRE(!disk.allocated);
        OK(c->mount(&h,&v,&info));u64 fixed=0;OK(driver.v->repair(v,0,&fixed));
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        REQUIRE(info.total_bytes==Image::start);
        char saved[8];OK(c->read(v,"/branch",offset,saved,8));REQUIRE(!std::memcmp(saved,"indirect",8));
        OK(driver.v->check(v,0,&fixed));REQUIRE(!fixed);OK(c->unmount(v));
    }
    std::memcpy(disk.base,old.data(),old.size());
    OK(c->mount(&h,&v,&info));OK(driver.v->resize(v,Image::finish,0));
    REQUIRE(word(8192+156)==5*fragment&&word(8192+44)==1025);
    REQUIRE(disk.base[Image::finish]==0xa7);pointers(true);
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    u64 issues=1;OK(driver.v->check(v,0,&issues));REQUIRE(!issues);
    char bytes[16]{};OK(c->read(v,"/branch",offset-8,bytes,16));
    REQUIRE(!std::memcmp(bytes,"\0\0\0\0\0\0\0\0indirect",16));
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("UFS1 order %u 1025 groups, tier %u relocation and cold reopen PASS\n",order,depth);
}
static void summary_growth(Driver&driver,u32 order,u32 flags,u64 fault=0){
    GrowingDisk disk(order==1?512:4096);auto h=disk.volume(),small=h;
    small.volume_bytes=GrowingDisk::start;
    auto c=driver.c;auto ops=driver.v;void*v=nullptr;Info info{sizeof info};
    OK(ops->format(&small,order,"GROW",flags));OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/root-proof",IFS_FS_ENTRY_FILE));OK(c->write(v,"/root-proof",0,"intact",6));
    OK(c->create(v,"/quota.user",IFS_FS_ENTRY_FILE));u8 rows[64]{};
    OK(c->write(v,"/quota.user",0,rows,sizeof rows));OK(c->unmount(v));
    h.options_format_id="ufs1";h.options_data="userquota";h.options_bytes=9;
    OK(c->mount(&h,&v,&info));
    auto field=[&](u32 at){
        u32 n=0;for(u32 j=0;j<4;j++)n=n*256+disk.base[8192+at+(order==1?3-j:j)];
        return n;
    };
    const auto initial=order==2?GrowingDisk::start*2:GrowingDisk::start;
    if(order==2)OK(ops->resize(v,initial,0));
    REQUIRE(field(156)==4096);disk.io={};disk.fail_flush=fault;
    int rc=ops->resize(v,GrowingDisk::finish,0);const auto barriers=disk.io.flushes;
    disk.fail_flush=0;
    if(fault){
        REQUIRE(rc==IFS_FS_IO_ERROR);
        c->unmount(v);REQUIRE(!disk.allocated);
        auto clean=disk.volume();
        if(flags&&fault==5){
            // The two reserved copies must agree byte for byte. A damaged
            // surplus extent cannot be used as proof for a repair.
            const u64 old_root=u64(field(20)+1)*field(52);
            auto writes=disk.io.writes;disk.base[old_root+79]^=0x42;
            REQUIRE(c->mount(&clean,&v,&info)!=0&&!v&&writes==disk.io.writes);
            disk.base[old_root+79]^=0x42;
        }
        OK(c->mount(&clean,&v,&info));u64 fixed=0;OK(ops->repair(v,0,&fixed));
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        REQUIRE(info.total_bytes==initial||info.total_bytes==GrowingDisk::finish);
        if(info.total_bytes==initial)OK(ops->resize(v,GrowingDisk::finish,0));
    }else OK(rc);
    REQUIRE(field(156)==8192&&field(44)==257&&disk.base[GrowingDisk::finish]==0xa7);
    REQUIRE(c->write(v,"/quota.user",0,"x",1)==IFS_FS_ACCESS);
    OK(c->create(v,"/added",IFS_FS_ENTRY_FILE));OK(c->write(v,"/added",0,"new",3));
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    REQUIRE(info.total_bytes==GrowingDisk::finish);
    char data[6];OK(c->read(v,"/root-proof",0,data,6));REQUIRE(!std::memcmp(data,"intact",6));
    OK(c->read(v,"/added",0,data,3));REQUIRE(!std::memcmp(data,"new",3));
    u64 errors=1;OK(ops->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(!fault){
        REQUIRE(barriers>0&&barriers<=32);
        for(u64 i=1;i<=barriers;i++)summary_growth(driver,order,flags,i);
        std::printf("UFS1 257 groups order %u features %u root relocation and %llu interrupted barriers PASS\n",
                    order,flags,(unsigned long long)barriers);
    }
}
