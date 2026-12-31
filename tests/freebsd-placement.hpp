// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// Decode the actual cylinder summaries and extent locations rather than
// relying on hints returned by the allocator being exercised.
static void freebsd_placement(Driver&driver,u32 order,u32 flags){
    constexpr u64 span=16ull<<20;
    Disk disk(order==1?512:4096,4*span);auto h=disk.host(),small=h;
    small.volume_bytes=span;
    auto c=driver.c;
    OK(driver.v->format(&small,order,"GROUPS",flags));
    Info info{sizeof(Info)};void*v=nullptr;OK(c->mount(&h,&v,&info));
    OK(driver.v->resize(v,h.volume_bytes,0));
    auto word=[&](u64 pos){
        REQUIRE(pos+4<=disk.image.size());u32 value=0;
        for(u32 k=0;k<4;k++)value=value*256+disk.image[pos+(order==1?3-k:k)];
        return value;
    };
    const u32 frag=word(8192+52),group=word(8192+12)*frag,inodes=word(8192+184);
    REQUIRE(word(8192+44)==4&&word(8192+188)*frag==span&&inodes==256);
    auto count=[&](u32 g,u32 off){return word(g*span+group+off);};
    auto check_data=[&](const char*path,u32 home,u32 length){
        IfsFsExtentV2 extents[16]{};u32 used=0;
        OK(driver.df->map(v,path,0,extents,16,&used));REQUIRE(used==1);
        REQUIRE(extents[0].length==length&&extents[0].physical_offset/span==home);
    };
    const u32 expected[]={1,3,2};
    std::vector<u8> data(6*info.block_bytes,0x82);
    for(u32 k=0;k<3;k++){
        const auto home=expected[k];char name[32];
        std::snprintf(name,sizeof name,"/tree%u",k);
        REQUIRE(count(home,24)==0);
        OK(c->create(v,name,IFS_FS_ENTRY_DIRECTORY));
        REQUIRE(count(home,24)==1&&count(home,32)==inodes-1);
        std::snprintf(name,sizeof name,"/tree%u/item",k);
        OK(c->create(v,name,IFS_FS_ENTRY_FILE));REQUIRE(count(home,32)==inodes-2);
        OK(c->write(v,name,0,data.data(),data.size()));check_data(name,home,data.size());
        REQUIRE(count(home,40)<span/frag&&count(home,44)<span/frag&&count(home,48)<inodes);
    }
    if(!flags){
        // Empty every inode slot in group one, verify fallback to the
        // next group, then make a slot available in the home group again.
        char name[36];
        for(u32 i=2;i<inodes;i++){
            std::snprintf(name,sizeof name,"/tree0/child%03u",i);
            OK(c->create(v,name,IFS_FS_ENTRY_FILE));
        }
        REQUIRE(!count(1,32));const auto left=count(2,32);
        OK(c->create(v,"/tree0/overflow",IFS_FS_ENTRY_FILE));REQUIRE(count(2,32)+1==left);
        OK(c->write(v,"/tree0/overflow",0,data.data(),data.size()));
        check_data("/tree0/overflow",2,data.size());
        OK(c->remove(v,"/tree0/child007"));REQUIRE(count(1,32)==1);
        OK(c->create(v,"/tree0/reuse",IFS_FS_ENTRY_FILE));REQUIRE(!count(1,32));
    }
    OK(c->unmount(v));auto ro=disk.host(true);
    OK(c->mount(&ro,&v,&info));u64 errors=9;OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
    std::vector<u8> bytes(data.size());
    OK(c->read(v,"/tree1/item",0,bytes.data(),bytes.size()));REQUIRE(bytes==data);
    if(!flags)check_data("/tree0/overflow",2,data.size());
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("UFS1 order %u flags %u four groups, directory and file placement%s PASS\n",
                order,flags,flags?"":", exhausted inode group and reuse");
}
