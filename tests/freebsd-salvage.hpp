// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// Work on an isolated formatted image. Keep both original data extents
// identical so that no inference about unobserved user bytes is needed.
static void modern_salvage(Driver&d,Disk&disk,bool be,bool faults){
    auto c=d.c;auto rw=disk.host(),ro=disk.host(true),opt=rw;
    auto meta=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    opt.options_format_id="ufs1";opt.options_data="salvage";opt.options_bytes=7;
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    auto word=[&](const u8*p,u32 bytes=4){
        u32 n=0;for(u32 j=0;j<bytes;j++)n|=u32(p[be?bytes-1-j:j])<<(8*j);return n;
    };
    auto put=[&](u8*p,u32 n,u32 bytes=4){
        for(u32 j=0;j<bytes;j++)p[be?bytes-1-j:j]=n>>(8*j);
    };
    auto base=disk.image.data(),sb=base+8192;
    const u32 F=word(sb+52),B=word(sb+48),ipg=word(sb+184),fpg=word(sb+188);
    const u64 fan=B/4,far=(12+fan)*B+11,deep=(12+fan+fan*fan)*B+23;
    auto inode=[&](u32 id){return base+(u64(id/ipg)*fpg+word(sb+16))*F+128*(id%ipg);};
    auto page=[&](u32 id){return base+u64(word(inode(id)+40))*F;};
    auto row=[&](u32 folder,const char*name)->u8*{
        auto p=page(folder);
        for(u32 off=0;off<512;){
            const u32 size=word(p+off+4,2);REQUIRE(size>=8&&size<=512-off);
            if(word(p+off)&&p[off+7]==std::strlen(name)&&!std::memcmp(p+off+8,name,p[off+7]))return p+off;
            off+=size;
        }
        REQUIRE(false);return nullptr;
    };
    u64 fixed=99;
    OK(c->mount(&rw,&v,&info));
    OK(c->create(v,"/detached",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/detached/sub",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/detached/sub/proof",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/detached/sub/proof",0,"survived",8));
    OK(meta->symlink(v,"/short","first"));
    for(auto name:{"/first","/second"}){
        OK(c->create(v,name,IFS_FS_ENTRY_FILE));OK(c->write(v,name,0,"original",8));
        OK(c->write(v,name,12*B,"single",6));OK(c->write(v,name,far,"double",6));
        OK(c->write(v,name,deep,"triple",6));
    }
    OK(meta->hardlink(v,"/first","/other"));OK(meta->hardlink(v,"/first","/again"));
    OK(c->create(v,"/intact",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/intact/live",IFS_FS_ENTRY_FILE));OK(c->write(v,"/intact/live",0,"safe",4));
    OK(c->unmount(v));
    const auto writes=disk.io.writes;
    OK(c->mount(&opt,&v,&info));OK(d.v->repair(v,0,&fixed));OK(c->unmount(v));
    REQUIRE(!fixed&&disk.io.writes==writes);
    const u32 a=word(row(2,"first")),b=word(row(2,"second"));
    auto edge=row(2,"detached");const u32 top=word(edge),sub=word(row(top,"sub"));
    put(edge,0);put(page(sub),0);put(page(sub)+12,0);
    row(2,"other")[6]=4;put(inode(a)+2,1,2);put(inode(b)+104,1);
    std::memcpy(inode(b)+40,inode(a)+40,60);
    sb[209]=0;sb[196]^=4;sb[1016]^=1;base[u64(word(sb+152))*F]^=1;
    auto group=base+u64(word(sb+12))*F;
    group[28]^=4;group[word(group+96)+word(inode(a)+40)%fpg/8]^=1u<<(word(inode(a)+40)%8);
    // Lose only the root type. Both canonical self links and the
    // original allocated root extent remain independently readable.
    const auto root_mode=word(inode(2),2);put(inode(2),root_mode&07777,2);
    const u32 child=word(row(2,"intact")),childmode=word(inode(child),2);
    put(inode(child),childmode&07777,2);
    auto repeated=row(2,"again");std::memcpy(repeated+8,"first",5);
    const auto damaged=disk.image;
    u32 width=0;for(u32 k=ipg*word(sb+44);k;k/=10)++width;
    char path[96]{};std::snprintf(path,sizeof path,"/lost+found/#%0*u/sub/proof",int(width),top);
    auto reset=[&](){std::memcpy(base,damaged.data(),damaged.size());};
    REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
    REQUIRE(c->mount(&rw,&v,&info)!=0&&!v);
    for(u32 field:{0u,4u,6u,7u,8u,12u,18u,19u,20u,21u}){
        page(2)[field]^=1;
        REQUIRE(c->mount(&opt,&v,&info)!=0&&!v&&disk.io.writes==writes);reset();
    }
    put(inode(2),0100644,2);
    REQUIRE(c->mount(&opt,&v,&info)!=0&&!v&&disk.io.writes==writes);reset();
    for(u32 field:{0u,4u,6u,7u,8u,12u,18u,19u,20u,21u}){
        page(child)[field]^=1;
        REQUIRE(c->mount(&opt,&v,&info)!=0&&!v&&disk.io.writes==writes);reset();
    }
    put(repeated,b);
    REQUIRE(c->mount(&opt,&v,&info)!=0&&!v&&disk.io.writes==writes);reset();
    put(row(2,"intact"),0);
    REQUIRE(c->mount(&opt,&v,&info)!=0&&!v&&disk.io.writes==writes);reset();
    row(2,"intact")[6]=8;
    REQUIRE(c->mount(&opt,&v,&info)!=0&&!v&&disk.io.writes==writes);reset();
    // Cross-role collision and contradictory backups must fail without writes.
    put(inode(b)+40,word(inode(top)+40));
    REQUIRE(c->mount(&opt,&v,&info)!=0&&!v);reset();
    base[u64(word(sb+8))*F+52]^=1;
    REQUIRE(c->mount(&opt,&v,&info)!=0&&!v);reset();
    OK(c->mount(&opt,&v,&info));
    REQUIRE(d.df->recover(v,0,&fixed)==IFS_FS_UNSUPPORTED&&!fixed);
    page(a)[17]^=1;REQUIRE(d.v->repair(v,0,&fixed)!=0&&!fixed);page(a)[17]^=1;
    REQUIRE(disk.io.writes==writes);
    OK(d.v->repair(v,0,&fixed));REQUIRE(fixed&&disk.io.writes==writes+fixed);
    const u64 steps=fixed;OK(c->unmount(v));
    auto verify=[&](){
        REQUIRE(word(inode(2),2)==root_mode);
        OK(c->mount(&ro,&v,&info));char out[16]{};u32 got=0;
        REQUIRE(word(inode(child),2)==childmode);
        OK(c->read(v,"/intact/live",0,out,4));REQUIRE(!std::memcmp(out,"safe",4));
        OK(c->read(v,path,0,out,8));REQUIRE(!std::memcmp(out,"survived",8));
        OK(meta->readlink(v,"/short",out,sizeof out,&got));REQUIRE(got==5&&!std::memcmp(out,"first",5));
        for(auto name:{"/first","/other","/second"}){
            OK(c->read(v,name,0,out,8));REQUIRE(!std::memcmp(out,"original",8));
            OK(c->read(v,name,12*B,out,6));REQUIRE(!std::memcmp(out,"single",6));
            OK(c->read(v,name,far,out,6));REQUIRE(!std::memcmp(out,"double",6));
            OK(c->read(v,name,deep-2,out,8));REQUIRE(!std::memcmp(out,"\0\0triple",8));
        }
        for(u32 k:{40u,88u,92u,96u})REQUIRE(word(inode(a)+k)!=word(inode(b)+k));
        REQUIRE(word(inode(a)+2,2)==2&&word(inode(b)+2,2)==1);
        OK(d.v->check(v,0,&fixed));REQUIRE(!fixed);OK(c->unmount(v));REQUIRE(!disk.allocated);
    };
    verify();
    if(faults)for(bool barrier:{false,true})for(u64 j=1;j<=steps;j++){
        reset();OK(c->mount(&opt,&v,&info));
        if(barrier)disk.fail_flush=disk.io.flushes+j;else disk.fail_write=disk.io.writes+j;
        REQUIRE(d.v->repair(v,0,&fixed)==IFS_FS_IO_ERROR&&!fixed);
        REQUIRE(c->unmount(v)==IFS_FS_IO_ERROR&&!disk.allocated);disk.fail_flush=disk.fail_write=0;
        OK(c->mount(&opt,&v,&info));OK(d.v->repair(v,0,&fixed));OK(c->unmount(v));verify();
    }
    std::printf("FreeBSD UFS1 sector %u big endian %u reconnected %s, cloned direct through triple-indirect data, %llu cold retries PASS\n",
        disk.sector,u32(be),path,(unsigned long long)(faults?2*steps:0));
}
