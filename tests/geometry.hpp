// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void geometry(Driver&d,u32 order,const char*prefix=nullptr){
    auto c=d.c;
    auto meta=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    Disk disk(512);auto h=disk.host(),rw=disk.host(),ro=disk.host(true);
    h.options_format_id="ufs1";
    for(auto bad:{"newfs=2048/512","newfs=4096/256","newfs=4096/8192","newfs=8192/512","newfs=0/0","newfs=8192/10240",
                  "newfs=8192/1024/","newfs=08192/2048","newfs=8192/4095",
                  "newfs=65536/4096","newfs=8192/","newfs=8192x4096","newfs=8192/16384",
                  "newfs=4096/512,skew=1/1","newfs=4096/512,skew=0/2","newfs=4096/512,skew=2/3",
                  "newfs=4096/512,skew=65536/2","newfs=4096/512,skew=4/8x","newfs=4096/512,skew="}){
        h.options_data=bad;h.options_bytes=std::strlen(bad);
        REQUIRE(d.v->format(&h,order,"Invalid",0)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
    }
    auto wide=h;wide.logical_sector_bytes=wide.physical_sector_bytes=4096;
    wide.options_data="newfs=4096/512";wide.options_bytes=14;
    REQUIRE(d.v->format(&wide,order,"Mismatch",0)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
    struct Size {u32 b,f;};
    for(bool skew:{false,true})for(auto layout:{Size{4096,512},Size{4096,1024},Size{4096,2048},Size{4096,4096},
                     Size{8192,1024},Size{8192,2048},Size{16384,8192},Size{8192,8192},
                     Size{32768,4096},Size{65536,8192}}){
        const auto b=layout.b,f=layout.f;
        if(skew&&(b!=4096||f>1024))continue;
        char option[40];h.options_bytes=std::snprintf(option,sizeof option,"newfs=%u/%u%s",b,f,skew?",skew=2/4":"");
        h.options_data=option;std::memset(disk.image.data(),0xa5,8192);
        std::memset(disk.image.data()+8192,0,disk.image.size()-8192);
        OK(d.v->format(&h,order,"Geometry",0));
        for(u32 i=0;i<8192;i++)REQUIRE(disk.image[i]==0xa5);
        auto field=[&](u64 at){
            u32 x=0;for(u32 j=0;j<4;j++)x=(x<<8)|disk.image.at(at+(order==2?j:3-j));
            return x;
        };
        auto sb=[&](u32 pos){return field(8192+pos);};
        REQUIRE(sb(48)==b&&sb(52)==f&&sb(56)==b/f&&sb(160)<=b);
        REQUIRE(sb(104)==((1376+f-1)/f)*f);
        const u32 groups=sb(44),fpg=sb(188);
        REQUIRE(groups>=1&&groups<20&&fpg%(b/f)==0);
        if(f<=1024)REQUIRE(groups>1);
        if(b==4096)REQUIRE(sb(8)*f==16384&&sb(12)*f==24576&&sb(16)*f==28672);
        for(u32 i=0;i<groups;i++){
            REQUIRE(sb(24)==(skew?2*b/f:0)&&sb(28)==(skew?~3u:~0u));
            u64 base=u64(i)*fpg*f+(skew?(i%4)*2*b:0),alt=base+u64(sb(8))*f,cg=base+u64(sb(12))*f;
            REQUIRE(alt%b==0&&cg%b==0&&cg>=alt+8192);
            REQUIRE(field(alt+1372)==0x11954&&field(alt+48)==b&&field(alt+52)==f);
            REQUIRE(field(alt+104)==sb(104));
            REQUIRE(field(cg+4)==0x90255&&field(cg+12)==i);
            REQUIRE(field(cg+20)==(i+1==groups?sb(36)-fpg*i:fpg));
        }
        Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
        OK(c->mount(&rw,&v,&info));REQUIRE(info.block_bytes==b);
        OK(c->create(v,"/directory",IFS_FS_ENTRY_DIRECTORY));
        OK(c->create(v,"/directory/sub",IFS_FS_ENTRY_DIRECTORY));
        OK(c->create(v,"/directory/sub/text",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/directory/sub/text",0,"UFS1-test",9));
        OK(meta->hardlink(v,"/directory/sub/text","/hard"));
        OK(meta->symlink(v,"/soft","directory/sub/text"));
        OK(meta->symlink(v,"/long","././././././././././././././././././././././././directory/sub/text"));
        OK(c->create(v,"/edge",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/edge",12*b-4,"indirect",8));
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
        char bytes[8];OK(c->read(v,"/edge",12*b-4,bytes,8));REQUIRE(!std::memcmp(bytes,"indirect",8));
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        if(prefix){
            char file[1024];int n=std::snprintf(file,sizeof file,"%s%s-%u-%u.img",prefix,skew?"-skew":"",b,f);
            REQUIRE(n>0&&n<int(sizeof file));auto out=std::fopen(file,"wbx");REQUIRE(out);
            REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),out)==disk.image.size()&&!std::fclose(out));
        }
        std::printf("UFS1 %u block %u fragment %u groups %u skew %u maps, alternate copies and indirect data PASS\n",order,b,f,groups,u32(skew));
    }
}
