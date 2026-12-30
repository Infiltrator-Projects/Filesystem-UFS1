// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "berkeley-orphan.hpp"
// Lose two names and both dot entries, make a real two-directory cycle,
// share direct and indirect addresses, and contradict allocation counts.
// All damage is confined to the test partition in memory.
static void salvage_combined(Driver&d,Disk&disk,Host&rw,bool faults,char(&tree)[48]){
    auto c=d.c;auto ro=disk.host(true),opt=rw;
    opt.options_format_id="ufs1";opt.options_data="salvage";opt.options_bytes=7;
    auto word=[](const u8*p,u32 bytes=4){u32 n=0;std::memcpy(&n,p,bytes);return n;};
    auto base=disk.image.data(),sb=base+8192;
    const u32 F=word(sb+52),B=word(sb+48);
    auto inode=[&](u32 i){return vax_inode(disk,i);};
    auto page=[&](u32 i){return base+word(inode(i)+40)*F;};
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(c->mount(&rw,&v,&info));
    OK(c->create(v,"/loop",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/loop/down",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/loop/down/text",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/loop/down/text",0,"cycle-data\n",11));
    OK(m->hardlink(v,"/loop/down/text","/loop/down/arc"));
    const u64 far=(12+B/4)*u64(B)+19;
    for(auto name:{"/first","/second"}){
        OK(c->create(v,name,IFS_FS_ENTRY_FILE));
        OK(c->write(v,name,0,"duplicate\n",10));
        OK(c->write(v,name,12*B,"single",6));
        OK(c->write(v,name,far,"double",6));
    }
    OK(c->unmount(v));
    char tmp[48];
    u32 top=orphan_name(disk,"loop",tree),sub=orphan_name(disk,"down",tmp,top,false);
    // The lowest inode becomes the cycle root. Directory placement can
    // select an earlier cylinder group for the child.
    REQUIRE(top!=sub);
    if(top>sub)std::strcpy(tree,tmp);
    u32 a=orphan_name(disk,"first",tmp,2,false),b=orphan_name(disk,"second",tmp,2,false);
    std::memcpy(inode(b)+40,inode(a)+40,60);
    std::memcpy(page(top)+12,&sub,4);
    std::memset(page(sub),0,4);std::memset(page(sub)+12,0,4);
    std::memset(page(sub)+4,0,2);
    bool arc=false;
    for(u32 at=24;at<512;){
        auto p=page(sub)+at;
        if(word(p+6,2)==3&&!std::memcmp(p+8,"arc",3)){
            std::memcpy(p,&top,4);arc=true;
        }
        const auto span=word(p+4,2);REQUIRE(span>=12&&span<=512-at);at+=span;
    }
    REQUIRE(arc);
    inode(top)[2]=17;inode(a)[104]^=7;
    auto cg=base+F*word(sb+12);cg[724]^=4;cg[84]^=3;
    base[F*word(sb+152)]^=1;sb[196]^=8;
    const auto damaged=disk.image;
    u64 errors=0;const auto initial=disk.io.writes;
    REQUIRE(c->mount(&ro,&v,&info)!=0&&!v&&c->mount(&rw,&v,&info)!=0&&!v);
    if(faults){
        std::memcpy(inode(b)+40,inode(top)+40,4);
        REQUIRE(c->mount(&opt,&v,&info)!=0&&!v&&!disk.allocated);
        std::memcpy(base,damaged.data(),damaged.size());
    }
    OK(c->mount(&opt,&v,&info));
    REQUIRE(d.df->recover(v,0,&errors)==IFS_FS_UNSUPPORTED&&!errors);
    Entry e{};e.structure_bytes=sizeof e;
    REQUIRE(c->stat(v,"/first",&e)==IFS_FS_BUSY);
    page(a)[0]^=1;
    REQUIRE(d.v->repair(v,0,&errors)!=0&&!errors&&disk.io.writes==initial);
    page(a)[0]^=1;
    OK(d.v->repair(v,0,&errors));REQUIRE(errors&&disk.io.writes==initial+errors);
    const auto steps=errors;
    OK(d.v->repair(v,0,&errors));REQUIRE(!errors&&disk.io.writes==initial+steps);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    char path[100],child[100],removed[100];
    std::snprintf(path,sizeof path,"%s%s",tree,top<sub?"/down/text":"/text");
    std::snprintf(child,sizeof child,"%s%s",tree,top<sub?"/down":"/arc");
    std::snprintf(removed,sizeof removed,"%s%s",tree,top<sub?"/down/arc":"/arc/down");
    auto verify=[&](){
        char buf[16]{};
        OK(c->mount(&ro,&v,&info));
        OK(c->stat(v,child,&e));
        REQUIRE(orphan_name(disk,top<sub?"down":"arc",tmp,top<sub?top:sub,false)==(top<sub?sub:top));
        REQUIRE(c->stat(v,removed,&e)==IFS_FS_NOT_FOUND);
        OK(c->read(v,path,0,buf,11));REQUIRE(!std::memcmp(buf,"cycle-data\n",11));
        for(auto name:{"/first","/second"}){
            OK(c->read(v,name,0,buf,10));REQUIRE(!std::memcmp(buf,"duplicate\n",10));
            OK(c->read(v,name,12*B,buf,6));REQUIRE(!std::memcmp(buf,"single",6));
            OK(c->read(v,name,far,buf,6));REQUIRE(!std::memcmp(buf,"double",6));
        }
        for(u32 pos:{40u,88u,92u})REQUIRE(word(inode(a)+pos)!=word(inode(b)+pos));
        OK(d.v->check(v,0,&errors));REQUIRE(!errors);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    };
    verify();
    if(faults){
        for(u64 i=1;i<=steps*2;i++){
            std::memcpy(base,damaged.data(),damaged.size());
            OK(c->mount(&opt,&v,&info));
            if(i<=steps)disk.fail_write=disk.io.writes+i;
            else disk.fail_flush=disk.io.flushes+i-steps;
            REQUIRE(d.v->repair(v,0,&errors)==IFS_FS_IO_ERROR&&!errors);
            REQUIRE(c->unmount(v)!=0&&!disk.allocated);
            disk.fail_flush=disk.fail_write=0;
            OK(c->mount(&opt,&v,&info));OK(d.v->repair(v,0,&errors));OK(c->unmount(v));
            verify();
        }
        OK(c->mount(&rw,&v,&info));
        OK(c->write(v,"/second",far,"edited",6));
        char bytes[6];OK(c->read(v,"/first",far,bytes,6));REQUIRE(!std::memcmp(bytes,"double",6));
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    }
    if(top<sub){REQUIRE(std::strlen(tree)+5<sizeof tree);std::strcat(tree,"/down");}
    std::printf("FFS cycle, dots, direct through double-indirect duplicates, maps, counts, %llu cold restarts PASS\n",
        (unsigned long long)(faults?steps*2:0));
}

// A full 512-byte fragment forces allocation outside the last directory
// block. Preserve a conflicting inode name and both zero and stale links.
[[maybe_unused]] static void salvage_destination(Driver&d){
    for(bool missing:{true,false}){
        Disk disk(512,15884u*512);auto rw=disk.host(),opt=rw,ro=disk.host(true);
        opt.options_format_id="ufs1";opt.options_data="salvage";opt.options_bytes=7;
        auto c=d.c;
        OK(d.v->format(&rw,5,"",0));Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
        OK(c->mount(&rw,&v,&info));
        char paths[34][12],restored[34][48];
        for(u32 i=0;i<34;i++){
            std::snprintf(paths[i],sizeof paths[i],"/y%u",i);
            OK(c->create(v,paths[i],IFS_FS_ENTRY_FILE));OK(c->write(v,paths[i],0,&i,4));
        }
        OK(c->unmount(v));
        char occupied[48];orphan_name(disk,"y0",occupied,2,false);
        OK(c->mount(&rw,&v,&info));
        if(missing)OK(c->remove(v,"/lost+found"));
        else{
            OK(c->create(v,occupied,IFS_FS_ENTRY_FILE));OK(c->write(v,occupied,0,"kept",4));
        }
        OK(c->unmount(v));
        for(u32 i=0;i<34;i++){
            u32 id=orphan_name(disk,paths[i]+1,restored[i]);
            auto p=vax_inode(disk,id);
            p[2]=i&1?0:23;
        }
        if(!missing)std::strcat(restored[0],".1");
        auto base=disk.image.data();
        const auto broken=disk.image;
        u64 repairs=0,steps=0;
        for(u64 k=0;k<=steps;k++){
            std::memcpy(base,broken.data(),broken.size());OK(c->mount(&opt,&v,&info));
            if(k){
                disk.fail_write=disk.io.writes+k;
                REQUIRE(d.v->repair(v,0,&repairs)==IFS_FS_IO_ERROR&&!repairs);
                REQUIRE(c->unmount(v)!=0&&!disk.allocated);disk.fail_write=0;
                OK(c->mount(&opt,&v,&info));
            }
            OK(d.v->repair(v,0,&repairs));if(!k){REQUIRE(repairs>1);steps=repairs;}
            OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
            for(u32 i=0;i<34;i++){
                u32 value=99;OK(c->read(v,restored[i],0,&value,4));REQUIRE(value==i);
            }
            if(!missing){char buf[4];OK(c->read(v,occupied,0,buf,4));REQUIRE(!std::memcmp(buf,"kept",4));}
            Entry e{};e.structure_bytes=sizeof e;OK(c->stat(v,"/lost+found",&e));REQUIRE(e.size_bytes>=1024);
            OK(c->unmount(v));REQUIRE(!disk.allocated);
        }
        std::printf("FFS allocated lost+found, missing %u, 34 orphan link counts, %llu cold retries PASS\n",
            unsigned(missing),(unsigned long long)steps);
    }
}
