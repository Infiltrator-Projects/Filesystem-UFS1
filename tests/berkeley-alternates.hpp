// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// Use the provider only for the repair. Compare the whole image with
// the original, including live mount data and all untouched alternates.
static void recover_geometry(Driver&driver,Disk&disk,Host&rw,bool extensive){
    auto ro=disk.host(true);auto c=driver.c;void*v=nullptr;
    Info info{};info.structure_bytes=sizeof info;
    const auto saved=disk.image;
    auto header=disk.image.data()+8192;
    auto get=[&](u32 n){u32 x;std::memcpy(&x,header+n,4);return x;};
    const auto groups=get(44);bool eligible=groups>1;
    auto other=disk.image.data()+16384;
    u64 number=0;
    const auto start=disk.io.writes;
    header[48]^=1;header[52]^=1;
    if(eligible){
        // Exercise a whole-sector publication followed by a power boundary
        // before the separate magic sector. No rewritten primary counters.
        header[1372]^=1;
        OK(c->mount(&rw,&v,&info));
        REQUIRE(driver.df->recover(v,0,&number)==IFS_FS_UNSUPPORTED&&!number);
        other[52]^=1;
        REQUIRE(driver.v->repair(v,0,&number)!=0&&!number&&disk.io.writes==start);
        other[52]^=1;
        disk.fail_write=start+2;
        REQUIRE(driver.v->repair(v,0,&number)==IFS_FS_IO_ERROR&&!number);
        REQUIRE(c->unmount(v)!=0&&!disk.allocated);disk.fail_write=0;
        OK(c->mount(&rw,&v,&info));OK(driver.v->repair(v,0,&number));
        REQUIRE(number==1&&disk.image==saved);OK(c->unmount(v));
        header[48]^=1;header[52]^=1;header[116]^=1;header[1372]^=1;
        OK(c->mount(&rw,&v,&info));OK(driver.v->repair(v,0,&number));
        REQUIRE(number==4&&disk.image==saved);OK(c->unmount(v));
        header[48]^=1;header[52]^=1;
    }else REQUIRE(c->mount(&rw,&v,&info)!=0&&!v&&disk.io.writes==start);
    header[52]^=1;
    if(!eligible){
        REQUIRE(c->mount(&rw,&v,&info)!=0&&!v&&disk.io.writes==start);
        header[48]^=1;return;
    }
    // A first alternate matching neither the primary nor the next
    // backup cannot be used, even when it is otherwise plausible.
    const auto saved_writes=disk.io.writes;
    other[48]^=2;
    REQUIRE(c->mount(&rw,&v,&info)!=0&&!v&&disk.io.writes==saved_writes);
    other[48]^=2;header[48]^=1;
    for(u32 word:{48u,52u,8u,44u,116u,184u,1372u}){
        if(!extensive&&word!=48)continue;
        const auto before=disk.io.writes;
        header[word]^=1;
        REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
        OK(c->mount(&rw,&v,&info));
        REQUIRE(c->create(v,"/blocked",IFS_FS_ENTRY_FILE)==IFS_FS_BUSY);
        other[116]^=1;
        REQUIRE(driver.v->repair(v,0,&number)!=0&&!number&&disk.io.writes==before);
        other[116]^=1;
        header[32]^=1;
        REQUIRE(driver.v->repair(v,0,&number)!=0&&!number&&disk.io.writes==before);
        header[32]^=1;
        if(word==48||word==52){
            if(word==48)disk.fail_write=before+1;
            else disk.fail_flush=disk.io.flushes+1;
            REQUIRE(driver.v->repair(v,0,&number)==IFS_FS_IO_ERROR&&!number);
            REQUIRE(c->unmount(v)!=0&&!disk.allocated);
            disk.fail_write=disk.fail_flush=0;
            OK(c->mount(&rw,&v,&info));
        }
        OK(driver.v->repair(v,0,&number));REQUIRE(number==u64(word!=52));
        REQUIRE(disk.image==saved);const auto final=disk.io.writes;
        OK(driver.v->repair(v,0,&number));REQUIRE(!number&&disk.io.writes==final);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    }
    std::printf("Berkeley primary geometry restored from %u groups, boot and dynamic fields unchanged PASS\n",groups);
}
