// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
static void save(const char*path,const Disk&d){
    auto file=std::fopen(path,"wbx");REQUIRE(file);
    REQUIRE(std::fwrite(d.image.data(),1,d.image.size(),file)==d.image.size()&&!std::fclose(file));
}
int main(int argc,char**argv){
    REQUIRE(argc==2||argc==4);
    Driver d(argv[1],"ufs1");auto c=d.c;
    auto snaps=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_SNAPSHOTS);
    for(u32 order:{1u,2u})for(u32 sector:{512u,4096u}){
        Disk disk(sector),view(sector);auto h=disk.host(),ro=view.host(true);
        Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
        OK(d.v->format(&h,order,"JOURNAL",10));
        OK(c->mount(&h,&v,&info));OK(c->create(v,"/value",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/value",0,"before",6));
        OK(c->write(v,"/value",524288,"indirect",8));
        u64 a=0,b=0;
        OK(snaps->create(v,"first",&a));OK(c->write(v,"/value",0,"second",6));
        OK(snaps->create(v,"later",&b));OK(c->write(v,"/value",0,"edited",6));
        OK(c->write(v,"/value",524288,"replaced",8));
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        auto read=[&](const char*word,const char*tail){
            char bytes[8]{};
            OK(c->read(v,"/value",0,bytes,6));REQUIRE(!std::memcmp(bytes,word,6));
            OK(c->read(v,"/value",524288,bytes,8));REQUIRE(!std::memcmp(bytes,tail,8));
        };
        auto journal=[&](bool empty){
            Entry e{};e.structure_bytes=sizeof e;
            OK(c->stat(v,"/.sujournal",&e));REQUIRE(e.size_bytes==(empty?0u:4194304u));
            if(!empty){
                auto start=disk.io.writes;
                REQUIRE(c->write(v,"/.sujournal",0,"x",1)!=0);
                REQUIRE(c->remove(v,"/.sujournal")!=0&&disk.io.writes==start);
            }
        };
        journal(false);read("edited","replaced");
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
        if(argc==4&&sector==512&&order==1)save(argv[2],disk);
        for(u32 k=0;k<view.image.size();k+=65536)
            OK(c->read(v,"/later",k,view.image.data()+k,65536));
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
        journal(true);read("second","indirect");OK(c->unmount(v));
        // A replaced journal must never be grafted into an older image.
        auto field=[&](u32 off){
            u32 n=0;for(int k=0;k<4;k++)n=n*256+disk.image[8192+off+(order==1?3-k:k)];
            return n;
        };
        auto generation=u64(field(16))*field(52)+3*128+108;
        REQUIRE(generation<disk.image.size());
        disk.image[generation]^=1;
        OK(c->mount(&h,&v,&info));auto before=disk.io.writes;
        REQUIRE(snaps->revert(v,b,0)!=0&&disk.io.writes==before);
        OK(c->unmount(v));disk.image[generation]^=1;
        OK(c->mount(&h,&v,&info));OK(snaps->remove(v,a));
        // Send FreeBSD a volume completed after a cold restart, and
        // require the result to match the uninterrupted restore exactly.
        const auto pending=disk.image;
        OK(snaps->revert(v,b,0));OK(c->unmount(v));const auto clean=disk.image;
        disk.image=pending;OK(c->mount(&h,&v,&info));disk.fail_flush=disk.io.flushes+3;
        REQUIRE(snaps->revert(v,b,0)!=0);REQUIRE(c->unmount(v)!=0);disk.fail_flush=0;
        OK(c->mount(&h,&v,&info));before=disk.io.writes;
        disk.image[generation]^=1;
        REQUIRE(snaps->revert(v,b,0)!=0&&disk.io.writes==before);
        disk.image[generation]^=1;
        OK(snaps->revert(v,b,0));OK(c->unmount(v));REQUIRE(clean==disk.image);
        std::puts("SUJ saved source survives cold restart before alternate publication PASS");
        disk.image=pending;OK(c->mount(&h,&v,&info));disk.fail_flush=disk.io.flushes+5;
        REQUIRE(snaps->revert(v,b,0)!=0);REQUIRE(c->unmount(v)!=0);disk.fail_flush=0;
        OK(c->mount(&h,&v,&info));u64 fixes=0;OK(d.v->repair(v,0,&fixes));
        REQUIRE(fixes==1&&clean==disk.image);
        std::puts("SUJ restored after interrupted publication, byte-identical to uninterrupted restore PASS");
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        journal(false);read("second","indirect");
        std::vector<u8> payload(4194304,1);
        OK(c->read(v,"/.sujournal",0,payload.data(),payload.size()));
        for(auto x:payload)REQUIRE(!x);
        OK(d.v->check(v,0,&errors));REQUIRE(!errors);
        OK(c->write(v,"/value",0,"stable",6));OK(c->unmount(v));
        REQUIRE(!disk.allocated&&!view.allocated);
        if(argc==4&&sector==512&&order==1)save(argv[3],disk);
        std::printf("SUJ snapshot journal exclusion, removal and clean restore order %u sector %u PASS\n",order,sector);
    }
}
