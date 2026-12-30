// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "berkeley-orphan.hpp"

static void berkeley_tail(Driver&d,u32 variant){
    Disk disk(512,15884u*512);auto h=disk.host();auto c=d.c;
    OK(d.v->format(&h,variant,"",0));
    Info info{sizeof(Info)};void*v=nullptr;
    OK(c->mount(&h,&v,&info));
    // Repack lost+found to a single DIRBLKSIZ with room in its fragment.
    OK(c->create(v,"/lost+found/marker",IFS_FS_ENTRY_FILE));
    OK(c->remove(v,"/lost+found/marker"));
    constexpr u32 count=38;
    const u32 types[]={IFS_FS_ENTRY_BLOCK_DEVICE,IFS_FS_ENTRY_CHAR_DEVICE,IFS_FS_ENTRY_SOCKET};
    auto meta=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    char names[count][12],restored[count][48];
    for(u32 i=0;i<count;i++){
        std::snprintf(names[i],sizeof names[i],"/x%u",i);
        OK(c->create(v,names[i],i<3?types[i]:u32(IFS_FS_ENTRY_FILE)));
        if(i<2){
            IfsFsDeviceNumberV2 device{5,9+i};
            OK(meta->set_xattr(v,names[i],IFS_FS_DEVICE_PROPERTY,&device,sizeof device,0));
        }
        if(i>=3&&i+1<count)OK(c->write(v,names[i],0,&i,sizeof i));
    }
    OK(c->unmount(v));
    auto get=[&](u64 off){u32 r;std::memcpy(&r,disk.image.data()+off,4);return r;};
    const u32 frag=get(8192+52),inode=get(8192+16)*frag+3*128;
    REQUIRE(frag>=1024&&get(inode+8)==512);
    const auto blocks=get(inode+104),tail=get(inode+40)*frag+512;
    std::memset(disk.image.data()+tail,0xa5,512);
    for(u32 i=0;i<count;i++)orphan_name(disk,names[i]+1,restored[i]);
    auto damaged=disk.image;
    auto attempt=[&](u32 write,u32 flush){
        OK(c->mount(&h,&v,&info));
        disk.fail_write=write?disk.io.writes+write:0;
        disk.fail_flush=flush?disk.io.flushes+flush:0;
        u64 fixed=0;
        int rc=d.v->repair(v,0,&fixed);
        disk.fail_write=disk.fail_flush=0;
        if(write||flush){
            REQUIRE(rc==IFS_FS_IO_ERROR&&!fixed);
            REQUIRE(c->unmount(v)!=0);
        }else{
            OK(rc);OK(c->unmount(v));
        }
        REQUIRE(!disk.allocated);return fixed;
    };
    OK(c->mount(&h,&v,&info));
    const auto before=disk.io.writes;
    u64 repaired=0;
    REQUIRE(d.df->recover(v,0,&repaired)==IFS_FS_UNSUPPORTED&&!repaired);
    disk.image[tail]^=1;
    REQUIRE(d.v->repair(v,0,&repaired)!=0&&!repaired&&disk.io.writes==before);
    OK(c->unmount(v));disk.image=damaged;
    REQUIRE(attempt(0,0)==count);
    REQUIRE(get(inode+8)==1024&&get(inode+104)==blocks);
    auto clean=disk.image;
    OK(c->mount(&h,&v,&info));
    for(u32 i=0;i<count;i++){
        Entry e{sizeof e};OK(c->stat(v,restored[i],&e));
        REQUIRE(e.type==(i<3?types[i]:u32(IFS_FS_ENTRY_FILE)));
        REQUIRE(e.size_bytes==(i>=3&&i+1<count?sizeof i:0));
        if(i<2){
            IfsFsDeviceNumberV2 device{};u32 n=0;
            OK(meta->get_xattr(v,restored[i],IFS_FS_DEVICE_PROPERTY,&device,sizeof device,&n));
            REQUIRE(n==sizeof device&&device.major_number==5&&device.minor_number==9+i);
        }
        if(e.size_bytes){u32 got=count;OK(c->read(v,restored[i],0,&got,sizeof got));REQUIRE(got==i);}
    }
    OK(c->unmount(v));
    for(u32 i=1;i<=5;i++){
        disk.image=damaged;
        attempt(i<=3?i:0,i<=3?0:i-3);
        attempt(0,0);REQUIRE(disk.image==clean);
        REQUIRE(!attempt(0,0)&&disk.image==clean);
    }
}
