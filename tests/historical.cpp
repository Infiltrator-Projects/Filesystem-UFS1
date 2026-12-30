// SPDX-License-Identifier: GPL-3.0-or-later
// Convert the small test volume to the historic fixed CG and old inode
// layout. The FreeBSD VM uses modern UFS1 and does not create this form.
#include "host.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==2);
    Driver d(argv[1],"ufs1");
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    for(u32 variant:{1,2}){
        Disk disk(512);auto rw=disk.host(),ro=disk.host(true);auto c=d.c;
        Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
        OK(d.v->format(&rw,variant,"EARLY",0));OK(c->mount(&rw,&v,&info));
        OK(c->create(v,"/old",IFS_FS_ENTRY_FILE));OK(c->write(v,"/old",0,"early",5));
        OK(c->unmount(v));
        auto read=[&](const u8*p,u32 n=4){
            u32 x=0;for(u32 j=0;j<n;j++)x=(x<<8)|p[variant==2?j:n-1-j];return x;
        };
        auto put=[&](u8*p,u32 x,u32 n=4){
            for(u32 j=0;j<n;j++){p[variant==1?j:n-1-j]=x;x>>=8;}
        };
        auto img=disk.image.data(),s=img+8192;
        auto frag=read(s+52);auto cg=img+read(s+12)*frag;
        auto table=img+read(s+16)*frag;
        auto data=img+read(table+2*128+40)*frag;
        put(s+1324,UINT32_MAX);put(s+1320,UINT32_MAX);put(s+1356,UINT32_MAX);
        for(u32 at=0;at<512;at+=read(data+at+4,2)){
            auto p=data+at;put(p+6,p[7],2);
            u32 i=read(p);put(table+128*i+4,3456,2);put(table+128*i+6,7890,2);
        }
        auto maps=std::vector<u8>(cg,cg+read(s+160));std::memset(cg+84,0,maps.size()-84);
        std::memcpy(cg+724,maps.data()+read(maps.data()+92),read(s+184)/8);
        std::memcpy(cg+984,maps.data()+read(maps.data()+96),(read(cg+20)+7)/8);
        put(cg+980,read(cg+4));put(cg+4,0);
        auto writes=disk.io.writes;
        REQUIRE(c->mount(&rw,&v,&info)!=0&&!v);
        OK(c->mount(&ro,&v,&info));
        IfsFsMetadataV2 meta{};meta.structure_bytes=sizeof meta;
        OK(m->get(v,"/old",&meta));REQUIRE(meta.owner==3456&&meta.group==7890);
        char out[5];OK(c->read(v,"/old",0,out,5));REQUIRE(!std::memcmp(out,"early",5));
        OK(c->unmount(v));cg[980]^=1;
        REQUIRE(c->mount(&ro,&v,&info)!=0&&!v&&disk.io.writes==writes&&!disk.allocated);
    }
    std::puts("Historical fixed cylinder groups, 16-bit owners and old directory lengths in both byte orders PASS");
}
