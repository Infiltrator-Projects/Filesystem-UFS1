// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "berkeley-orphan.hpp"
// Damage only the in-memory fixture. The last four objects must be
// reconnected by inode number and the unrelated file must remain named.
static void berkeley_clear(Driver&d,Disk&disk,Host&rw,bool faults,char*relinked=nullptr){
    auto c=d.c;auto ro=disk.host(true),strict=rw,opt=rw;
    strict.options_format_id=opt.options_format_id="ufs1";
    strict.options_data="salvage";strict.options_bytes=7;
    opt.options_data="salvage,clear";opt.options_bytes=13;
    auto get=[](const u8*p,u32 bytes=4){u32 n=0;std::memcpy(&n,p,bytes);return n;};
    auto put=[](u8*p,u32 n,u32 bytes=4){std::memcpy(p,&n,bytes);};
    auto base=disk.image.data(),sb=base+8192;
    const u32 F=get(sb+52),B=get(sb+48),slots=get(sb+44)*get(sb+184);
    auto node=[&](u32 i){return vax_inode(disk,i);};
    auto find=[&](u32 dir,const char*name)->u8*{
        auto p=node(dir);REQUIRE(get(p+8)<=12*B);
        for(u32 off=0;off<get(p+8);off+=512){
            auto q=base+u64(get(p+40+4*(off/B)))*F+off%B;
            for(u32 k=0;k<512;){
                auto row=q+k;const auto n=get(row+4,2);REQUIRE(n>=8&&n<=512-k);
                if(get(row)&&get(row+6,2)==std::strlen(name)&&!std::memcmp(row+8,name,std::strlen(name)))return row;
                k+=n;
            }
        }
        REQUIRE(false);return nullptr;
    };
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    OK(c->mount(&rw,&v,&info));
    OK(c->create(v,"/damage",IFS_FS_ENTRY_DIRECTORY));
    const char*names[]={"guard","notype","address","unknown","badsize","gone","false","torn","last"};
    char paths[9][48]{},recovered[4][48]{};
    for(u32 j=0;j<9;j++){
        std::snprintf(paths[j],48,"/damage/%s",names[j]);
        OK(c->create(v,paths[j],IFS_FS_ENTRY_FILE));
        OK(c->write(v,paths[j],0,names[j],std::strlen(names[j])));
    }
    OK(c->unmount(v));
    u32 dir=get(find(2,"damage")),id[9]{},digits=0;
    for(u32 i=slots;i;i/=10)digits++;
    u8*rows[9];
    for(u32 j=0;j<9;j++){
        rows[j]=find(dir,names[j]);id[j]=get(rows[j]);
        if(j>=5)std::snprintf(recovered[j-5],48,"/lost+found/#%0*u",int(digits),id[j]);
    }
    put(node(2),0100755,2);
    put(node(id[1]),0600,2);put(node(id[2])+40,get(sb+36)+400);
    put(node(id[3]),0170600,2);put(node(id[4])+12,1);
    put(rows[5],slots+42);std::memcpy(rows[6]+8,"guard",5);
    put(rows[7]+4,3,2);
    const auto broken=disk.image;
    Entry e{};e.structure_bytes=sizeof e;
    const auto initial=disk.io.writes;
    REQUIRE(c->mount(&rw,&v,&info)!=0&&!v);
    REQUIRE(c->mount(&strict,&v,&info)!=0&&!v);
    REQUIRE(!disk.allocated&&disk.io.writes==initial);
    u64 writes=0,steps=0;
    for(u64 k=0;k<=(faults?steps*2:0);k++){
        std::memcpy(base,broken.data(),broken.size());
        const auto before=disk.io.writes;
        OK(c->mount(&opt,&v,&info));REQUIRE(before==disk.io.writes);
        REQUIRE(c->stat(v,paths[0],&e)==IFS_FS_BUSY);
        if(!k){
            disk.fail_read=disk.io.reads+1;
            REQUIRE(d.v->repair(v,0,&writes)==IFS_FS_IO_ERROR&&!writes&&before==disk.io.writes);
            disk.fail_read=0;
        }else{
            if(k<=steps)disk.fail_write=before+k;
            else disk.fail_flush=disk.io.flushes+k-steps;
            REQUIRE(d.v->repair(v,0,&writes)==IFS_FS_IO_ERROR&&!writes);
            REQUIRE(c->unmount(v)!=0&&!disk.allocated);
            disk.fail_write=disk.fail_flush=0;
            OK(c->mount(&opt,&v,&info));
        }
        OK(d.v->repair(v,0,&writes));if(!k){REQUIRE(writes>1);steps=writes;}
        OK(d.v->repair(v,0,&writes));REQUIRE(!writes);OK(c->unmount(v));
        OK(c->mount(&ro,&v,&info));
        for(u32 j=0;j<9;j++){
            if(j)REQUIRE(c->stat(v,paths[j],&e)==IFS_FS_NOT_FOUND);
            if(j&&j<5){REQUIRE(!get(node(id[j]),2));continue;}
            char data[12]{};OK(c->read(v,j?recovered[j-5]:paths[j],0,data,std::strlen(names[j])));
            REQUIRE(!std::strcmp(data,names[j]));
        }
        OK(d.v->check(v,0,&writes));REQUIRE(!writes);OK(c->unmount(v));REQUIRE(!disk.allocated);
    }
    if(relinked)std::strcpy(relinked,recovered[0]);
    std::printf("FFS explicit clear, root type, four invalid inodes, one survivor and four reattachments, %llu cold retries PASS\n",
        (unsigned long long)(faults?steps*2:0));
}
