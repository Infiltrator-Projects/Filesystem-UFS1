// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// Populate a full directory tree using one slab write. Saturation,
// refusal, removal and reuse then go through the normal provider API.
static void link_capacity(Driver&d,u32 order,u32 sector,const char*output=nullptr){
    Disk disk(sector,16u<<20);auto h=disk.host(),ro=disk.host(true);
    auto c=d.c;auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(d.v->format(&h,order,"LINKS",0));OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/target",IFS_FS_ENTRY_FILE));OK(c->write(v,"/target",0,"payload",7));
    OK(c->create(v,"/packed",IFS_FS_ENTRY_DIRECTORY));OK(c->create(v,"/slab",IFS_FS_ENTRY_FILE));
    auto get=[&](const u8*p,u32 n=4){
        u32 x=0;for(u32 i=0;i<n;i++)x=x*256+p[order==2?i:n-1-i];return x;
    };
    auto put=[&](u8*p,u32 n,u32 x){
        for(u32 i=0;i<n;i++,x>>=8)p[order==2?n-1-i:i]=u8(x);
    };
    auto sb=disk.image.data()+8192;
    auto inode=[&](u32 id){
        const u32 ipg=get(sb+184);REQUIRE(ipg);const auto g=id/ipg;
        const u64 pos=(u64(g)*get(sb+188)+u64(get(sb+24))*(g&~get(sb+28))+get(sb+16))*get(sb+52)+128ull*(id%ipg);
        REQUIRE(pos+128<=disk.image.size());return disk.image.data()+pos;
    };
    auto locate=[&](const char*name)->u32{
        const u64 pos=u64(get(inode(2)+40))*get(sb+52);REQUIRE(pos+512<=disk.image.size());
        auto root=disk.image.data()+pos;
        for(u32 at=0;at<512;){
            auto p=root+at;u32 n=get(p+4,2);REQUIRE(n>=8&&at+n<=512);
            if(p[7]==std::strlen(name)&&!std::memcmp(p+8,name,p[7]))return get(p);
            at+=n;
        }
        REQUIRE(false);return 0;
    };
    const u32 target=locate("target"),dir=locate("packed"),slab=locate("slab");
    constexpr u32 names=65498,bytes=((32+names*16+511)/512)*512;
    std::vector<u8> records(bytes);
    auto entry=[&](u32 off,u32 id,u32 len,u8 type,const char*name){
        auto p=records.data()+off;put(p,4,id);put(p+4,2,len);p[6]=type;
        p[7]=std::strlen(name);std::memcpy(p+8,name,p[7]);
    };
    entry(0,dir,12,4,".");entry(12,2,20,4,"..");
    for(u32 j=0;j<names;j++){
        char key[16];std::snprintf(key,sizeof key,"%05u",j);
        const u32 off=32+j*16;entry(off,target,j+1==names?bytes-off:16,8,key);
    }
    OK(c->write(v,"/slab",0,records.data(),bytes));OK(c->unmount(v));
    auto file=inode(target),folder=inode(dir),tree=inode(slab);
    REQUIRE(get(folder+8+(order==2?4:0))==512&&get(tree+8+(order==2?4:0))==bytes);
    for(u32 j=8;j<108;j++)if(j<16||j>=40)std::swap(folder[j],tree[j]);
    put(file+2,2,names+1);
    OK(c->mount(&h,&v,&info));OK(m->hardlink(v,"/target","/last"));REQUIRE(get(file+2,2)==65500);
    const u64 before=disk.io.writes;
    REQUIRE(m->hardlink(v,"/target","/over")==IFS_FS_ACCESS&&disk.io.writes==before);
    OK(c->remove(v,"/last"));REQUIRE(get(file+2,2)==65499);
    OK(m->hardlink(v,"/packed/65497","/again"));REQUIRE(get(file+2,2)==65500);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    for(auto path:{"/packed/00000","/packed/65497","/again"}){
        char data[7];OK(c->read(v,path,0,data,7));REQUIRE(!std::memcmp(data,"payload",7));
    }
    u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(output){
        auto f=std::fopen(output,"wbx");REQUIRE(f);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    }
    std::printf("UFS1 65500 links, refusal without writes, reuse and cold read order %u sector %u PASS\n",order,sector);
}
