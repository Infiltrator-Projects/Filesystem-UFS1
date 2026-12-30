// SPDX-License-Identifier: GPL-3.0-or-later
// Exchanges aligned and partial-block images with FreeBSD.
#include "host.hpp"
#include <sys/stat.h>
static constexpr const char* journal="/.sujournal";
static void image_io(const char*path,Disk&disk,bool create){
    if(!create){
        struct stat st{};
        REQUIRE(!lstat(path,&st)&&S_ISREG(st.st_mode)&&u64(st.st_size)==disk.image.size());
    }
    auto f=std::fopen(path,create?"wbx":"rb");REQUIRE(f);
    auto data=disk.image.data();auto n=disk.image.size();
    REQUIRE((create?std::fwrite(data,1,n,f):std::fread(data,1,n,f))==n);
    REQUIRE(!std::fclose(f));
}
int main(int argc,char**argv){
    REQUIRE(argc==7);
    Driver drv(argv[1],"ufs1");
    const bool tail=!std::strcmp(argv[5],"tail")||std::strstr(argv[5],"tail-");
    Disk disk(std::atoi(argv[2]),(64ull<<20)+(tail?12800:0));
    const bool trim=!std::strcmp(argv[5],"trim")||std::strstr(argv[5],"trim-");
    u32 flags=std::atoi(argv[3]);const bool suj=flags==10;
    bool create=!std::strcmp(argv[4],"create");REQUIRE(create||!std::strcmp(argv[4],"returned"));
    auto c=drv.c;auto h=disk.host();auto ro=disk.host(true);
    const auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(drv.api,IFS_FS_GROUP_METADATA);
    REQUIRE(m&&m->hardlink);
    if(create){
        REQUIRE(drv.v->format(&h,1,"NO",8)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
        if(tail)std::memset(disk.image.data()+disk.image.size()-512,0xad,512);
        REQUIRE(drv.v->format(&h,1,"NO",0x408)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
        OK(drv.v->format(&h,1,"SOFT",flags|(trim?0x400:0)));
    }else image_io(argv[5],disk,false);
    std::vector<u8> saved(disk.image.end()-512,disk.image.end());
    auto sb=disk.image.data()+8192;REQUIRE((sb[1312]&10)==flags&&sb[209]==1);
    if(trim)REQUIRE(sb[1313]&4);
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    auto before=disk.io.writes;
    // Without an eligible mount epoch, a dirty journal cannot be replayed.
    u8 epoch[8];std::memcpy(epoch,sb+1208,8);std::memset(sb+1208,0,8);
    sb[209]=0;
    REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==before);
    sb[209]=1;std::memcpy(sb+1208,epoch,8);
    sb[1216]=1;
    REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==before);
    sb[1216]=0;
    if(std::strstr(argv[5],"large-")){
        REQUIRE(sb[48]==0&&sb[49]==0&&sb[50]==1&&sb[51]==0);
        auto alternate=disk.image.data()+65536;
        // Neither a random location nor inconsistent structural fields
        // are permitted, even for the 64 KiB native first copy.
        for(int k:{992,52,144}){
            alternate[k]^=1;
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==before);
            alternate[k]^=1;
        }
    }
    OK(c->mount(&h,&v,&info));u64 errors=1;OK(drv.v->check(v,0,&errors));REQUIRE(!errors);
    std::vector<u8> original;
    char buf[16]{};
    if(!create){
        OK(c->read(v,"/frombsd",0,buf,7));REQUIRE(!std::memcmp(buf,"FreeBSD",7));
        OK(c->read(v,"/locked",0,buf,4));REQUIRE(!std::memcmp(buf,"keep",4));
        REQUIRE(c->remove(v,"/locked")!=0&&c->write(v,"/locked",0,"x",1)!=0);
        REQUIRE(c->rename(v,"/locked","/unlocked")!=0);
        Entry e{};e.structure_bytes=sizeof e;OK(c->stat(v,"/pipe",&e));REQUIRE(e.type==IFS_FS_ENTRY_FIFO);
    }
    if(suj){
        Entry e{};e.structure_bytes=sizeof e;OK(c->stat(v,journal,&e));
        REQUIRE(e.size_bytes>=(4u<<20)&&e.size_bytes<=disk.image.size());
        original.resize(e.size_bytes);OK(c->read(v,journal,0,original.data(),original.size()));
        before=disk.io.writes;
        IfsFsMetadataV2 meta{};meta.structure_bytes=sizeof meta;
        OK(m->get(v,journal,&meta));REQUIRE((meta.attributes&0x120000)==0x120000);
        meta.mask=IFS_FS_METADATA_MODE;meta.mode=0644;
        REQUIRE(m->set(v,journal,&meta)!=0&&m->hardlink(v,journal,"/bad")!=0);
        REQUIRE(c->write(v,journal,0,"x",1)!=0&&c->truncate(v,journal,1)!=0);
        REQUIRE(c->remove(v,journal)!=0&&c->rename(v,journal,"/bad")!=0);
        void*plan=nullptr;REQUIRE(drv.df->plan(v,journal,10,&plan)!=0&&!plan);
        REQUIRE(disk.io.writes==before);
    }
    if(!create){
        OK(c->create(v,"/fifo",IFS_FS_ENTRY_FIFO));
        OK(c->create(v,"/special",IFS_FS_ENTRY_CHAR_DEVICE));
        IfsFsDeviceNumberV2 num{42,7};
        OK(m->set_xattr(v,"/special",IFS_FS_DEVICE_PROPERTY,&num,sizeof num,0));
        OK(m->hardlink(v,"/fifo","/fifo2"));
        OK(c->create(v,"/protected",IFS_FS_ENTRY_FILE));
        IfsFsMetadataV2 meta{};meta.structure_bytes=sizeof meta;
        meta.mask=IFS_FS_METADATA_ATTRIBUTES;meta.attributes=2;
        OK(m->set(v,"/protected",&meta));
    }
    auto path=create?"/initial":"/edited";
    OK(c->create(v,path,IFS_FS_ENTRY_FILE));OK(c->write(v,path,0,"checked",7));
    void*plan=nullptr;u64 moved=0;
    OK(drv.df->plan(v,"/",10,&plan));OK(drv.df->execute(v,plan,&moved));REQUIRE(moved>=7);
    OK(drv.df->verify(v,plan));drv.df->release_plan(v,plan);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    if(trim)REQUIRE(sb[1313]&4);
    OK(c->read(v,path,0,buf,7));REQUIRE(!std::memcmp(buf,"checked",7));
    if(suj){
        std::vector<u8> actual(original.size());
        OK(c->read(v,journal,0,actual.data(),actual.size()));REQUIRE(actual==original);
    }
    OK(drv.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(tail){
        REQUIRE(info.total_bytes==disk.image.size()-512);
        REQUIRE(!std::memcmp(saved.data(),disk.image.data()+disk.image.size()-512,512));
        if(create)for(auto byte:saved)REQUIRE(byte==0xad);
    }
    image_io(argv[6],disk,true);
    std::printf("UFS1 %s native flags %u sector %u PASS\n",argv[4],flags,disk.sector);
}
