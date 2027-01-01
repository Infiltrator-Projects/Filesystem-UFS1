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
