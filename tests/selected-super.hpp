// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// Exercise an alternate selected by DEV_BSIZE address, not by group
// ordinal. Place live data after mkfs so its free counts are obsolete.
[[maybe_unused]] static void select_backup(Driver&driver,Disk&disk,Host&rw,bool faults){
    auto c=driver.c;auto ro=disk.host(true),fix=rw;void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    auto base=disk.image.data(),header=base+8192;
    auto get=[](const u8*q){u32 r;std::memcpy(&r,q,4);return r;};
    const auto groups=get(header+44);
    REQUIRE(groups);
    const auto initial=disk.image;
    const u64 last=groups-1;
    const u64 pos=(last*get(header+188)+get(header+24)*(last&~get(header+28))+get(header+8))*get(header+52);
    REQUIRE(pos%512==0&&pos+8192<=disk.image.size());
    char option[32];std::snprintf(option,sizeof option,"sb=%llu",(unsigned long long)(pos/512));
    for(auto h:{&ro,&fix}){
        h->options_format_id="ufs1";h->options_data=option;h->options_bytes=std::strlen(option);
    }
    OK(c->mount(&rw,&v,&info));OK(c->create(v,"/after",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/after",16384,"preserved",9));OK(c->unmount(v));
    const auto good=disk.image;
    std::memset(header,0,8192);const auto lost=disk.image;
    auto verify=[&](Host&h){
        u64 errors=0;char buf[9];
        OK(c->mount(&h,&v,&info));OK(c->read(v,"/after",16384,buf,9));
        REQUIRE(!std::memcmp(buf,"preserved",9));
        OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    };
    auto unreadable=ro;
    unreadable.read_at=[](void*ctx,u64 off,void*p,u32 n){
        auto&d=*static_cast<Disk*>(ctx);
        REQUIRE(p&&d.valid(off,n));if(off<16384&&off+n>8192)return -1;
        ++d.io.reads;std::memcpy(p,d.image.data()+off,n);return 0;
    };
    const auto before=disk.io.writes;
    verify(unreadable);REQUIRE(before==disk.io.writes&&disk.image==lost);
    auto bad=fix;bad.options_data="sb=33";bad.options_bytes=5;
    REQUIRE(c->mount(&bad,&v,&info)!=0&&!v&&!disk.allocated);
    base[16384+52]^=1;
    REQUIRE(c->mount(&fix,&v,&info)!=0&&!v&&!disk.allocated);base[16384+52]^=1;
    header[2048]=51;
    REQUIRE(c->mount(&fix,&v,&info)!=0&&!v&&!disk.allocated);header[2048]=0;
    OK(c->mount(&fix,&v,&info));u64 changed=0;
    REQUIRE(driver.df->recover(v,0,&changed)==IFS_FS_UNSUPPORTED&&!changed);
    REQUIRE(c->create(v,"/stop",IFS_FS_ENTRY_FILE)==IFS_FS_BUSY);
    base[pos+32]^=1;
    REQUIRE(driver.v->repair(v,0,&changed)!=0&&!changed&&before==disk.io.writes);base[pos+32]^=1;
    OK(driver.v->repair(v,0,&changed));REQUIRE(changed&&disk.io.writes==before+changed);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    const auto expected=disk.image;
    REQUIRE(!std::memcmp(good.data(),base,8192)&&!std::memcmp(good.data()+16384,base+16384,good.size()-16384));
    REQUIRE(!std::memcmp(header+192,good.data()+8192+192,16));
    auto normal=disk.host(true);verify(normal);
    const auto count=faults?2*changed:0;
    for(u64 k=1;k<=count;k++){
        std::memcpy(base,lost.data(),lost.size());
        OK(c->mount(&fix,&v,&info));u64 number=0;
        if(k<=changed)disk.fail_write=disk.io.writes+k;
        else disk.fail_flush=disk.io.flushes+k-changed;
        REQUIRE(driver.v->repair(v,0,&number)==IFS_FS_IO_ERROR&&!number);
        REQUIRE(c->unmount(v)==IFS_FS_IO_ERROR&&!disk.allocated);disk.fail_write=disk.fail_flush=0;
        OK(c->mount(&fix,&v,&info));OK(driver.v->repair(v,0,&number));
        OK(c->unmount(v));verify(normal);REQUIRE(expected==disk.image);
    }
    std::memcpy(base,initial.data(),initial.size());
    std::printf("Berkeley %s, unreadable primary, rebuilt counts and %llu interruptions PASS\n",option,(unsigned long long)count);
}
// Return a repaired primary, not its saved predecessor, to the external
// checker and the original kernel. Never operate on the system disk.
[[maybe_unused]] static void rebuild_for_exchange(Driver&d,Disk&disk,Host&h){
    auto fix=h;fix.options_format_id="ufs1";fix.options_data="sb=32";fix.options_bytes=5;
    auto header=disk.image.data()+8192;u8 totals[16];std::memcpy(totals,header+192,16);
    std::memset(header,0,8192);
    Info info{};info.structure_bytes=sizeof info;
    void*v=nullptr;u64 changes=0;
    OK(d.c->mount(&fix,&v,&info));OK(d.v->repair(v,0,&changes));REQUIRE(changes);
    OK(d.c->unmount(v));REQUIRE(!disk.allocated&&!std::memcmp(totals,header+192,16));
    std::puts("Rebuilt erased Berkeley primary from sector 32 for independent verification PASS");
}
