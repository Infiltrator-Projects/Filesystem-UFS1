// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void test_resize(Driver&driver){
    constexpr u64 MB=1ull<<20,initial=16*MB,mid=23*MB+4096,final=45*MB;
    auto c=driver.c;auto ops=driver.v;
    for(u32 variant:{1u,2u})for(u32 flags:{0u,2u,10u}){
        Disk disk(variant==2?4096:512,final+MB);
        auto h=disk.host(),small=h,ro=disk.host(true);small.volume_bytes=initial;
        OK(ops->format(&small,variant,"Expansion",flags));
        Info info{sizeof(Info)};void*v=nullptr;u64 errors=0;
        OK(c->mount(&h,&v,&info));REQUIRE(info.total_bytes==initial);
        OK(c->create(v,"/proof",IFS_FS_ENTRY_FILE));OK(c->write(v,"/proof",12345,"native",6));
        const auto writes=disk.io.writes;
        OK(ops->resize(v,initial,0));
        REQUIRE(ops->resize(v,initial+512,0)&&ops->resize(v,initial-4096,0));
        REQUIRE(ops->resize(v,h.volume_bytes+4096,0)&&ops->resize(v,mid,1));
        REQUIRE(ops->resize(v,initial+4096,0));
        disk.cancelled=true;REQUIRE(ops->resize(v,mid,0)==IFS_FS_BUSY);disk.cancelled=false;
        REQUIRE(writes==disk.io.writes);
        OK(ops->resize(v,mid,0));OK(ops->check(v,0,&errors));REQUIRE(!errors);
        OK(ops->query(v,&info));REQUIRE(info.total_bytes==mid);
        const auto free_before=info.free_bytes;
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        std::memset(disk.image.data()+mid,0x5a,disk.image.size()-mid);
        const auto baseline=disk.image;
        auto verify=[&](){
            char proof[6]{};OK(c->read(v,"/proof",12345,proof,6));
            REQUIRE(!std::memcmp(proof,"native",6));
            OK(ops->check(v,0,&errors));REQUIRE(!errors);
            OK(ops->query(v,&info));REQUIRE(info.total_bytes==mid||info.total_bytes==final);
            for(u64 i=final;i<disk.image.size();i++)REQUIRE(disk.image[i]==0x5a);
        };
        OK(c->mount(&h,&v,&info));disk.io={};
        OK(ops->resize(v,final,0));auto count=disk.io;
        verify();REQUIRE(info.total_bytes==final&&info.free_bytes>free_before+20*MB);
        // A live write must allocate in the newly covered area.
        std::vector<u8> data(24*MB,0x63);
        OK(c->create(v,"/new",IFS_FS_ENTRY_FILE));OK(c->write(v,"/new",0,data.data(),data.size()));
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
        REQUIRE(ops->resize(v,final,0));verify();
        u8 end=0;OK(c->read(v,"/new",data.size()-1,&end,1));REQUIRE(end==0x63);
        OK(c->unmount(v));
        for(unsigned mode:{0u,1u})for(u64 fault=1;fault<=(mode?count.writes:count.flushes);fault++){
            disk.image=baseline;OK(c->mount(&h,&v,&info));disk.io={};
            (mode?disk.fail_write:disk.fail_flush)=fault;
            REQUIRE(ops->resize(v,final,0)==IFS_FS_IO_ERROR);
            disk.fail_write=disk.fail_flush=0;
            int rc=c->unmount(v);REQUIRE((!rc||rc==IFS_FS_IO_ERROR)&&!disk.allocated);
            OK(c->mount(&h,&v,&info));u64 fixed=0;OK(ops->repair(v,0,&fixed));
            OK(ops->repair(v,0,&fixed));REQUIRE(!fixed);
            OK(c->unmount(v));OK(c->mount(&ro,&v,&info));verify();OK(c->unmount(v));
            REQUIRE(!disk.allocated);
        }
        std::printf("UFS1 growth order %u flags %u, %llu interrupted writes and flushes PASS\n",
                    variant,flags,(unsigned long long)(count.writes+count.flushes));
    }
}
