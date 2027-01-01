// SPDX-License-Identifier: GPL-3.0-or-later
#include "growth-image.hpp"
template<u64 Groups>static void exercise(Driver&d,u32 order,u32 flags,u64 fault=0){
    using Image=GrowthImage<Groups>;
    Image disk(order==1?512:4096);auto h=disk.volume(),small=h;
    small.volume_bytes=Image::start;
    auto c=d.c;auto ops=d.v;Info info{sizeof info};void*v=nullptr;
    auto word=[&](u64 pos){
        u32 n=0;for(u32 k=0;k<4;k++)n=n*256+disk.base[pos+(order==1?3-k:k)];
        return n;
    };
    OK(ops->format(&small,order,"MOVE",flags));OK(c->mount(&h,&v,&info));
    const auto at=word(8192+152),fragment=word(8192+52),group=word(8192+188);
    REQUIRE(group==4096&&fragment==4096&&word(8192+156)==fragment);
    const u64 block=info.block_bytes,fan=block/4;
    const auto offset=(12+fan+fan*fan)*block;
    OK(c->create(v,"/branch",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/branch",offset,"indirect",8));
    OK(c->create(v,"/regular",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/regular",0,"regular",7));
    // Capture all old inodes, including the root and indirect tree.
    const u64 pos=u64(word(8192+16))*fragment;
    if constexpr(Groups==257){
        // Model an already relocated root. Exchange two one-fragment
        // allocations and the corresponding pointers on a closed image.
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        const u64 root=pos+2*128+40;
        u64 ordinary=0;
        for(u32 id=3;id<word(8192+184);id++){
            const u64 ptr=pos+id*128+40;
            const u64 data=u64(word(ptr))*fragment;
            if(data&&data+7<=Image::start&&!std::memcmp(disk.base+data,"regular",7)){
                REQUIRE(!ordinary);ordinary=ptr;
            }
        }
        REQUIRE(ordinary&&word(root)==at+1&&word(ordinary)>at+1);
        const auto a=u64(word(root))*fragment,b=u64(word(ordinary))*fragment;
        for(u32 i=0;i<fragment;i++)std::swap(disk.base[a+i],disk.base[b+i]);
        for(u32 i=0;i<4;i++)std::swap(disk.base[root+i],disk.base[ordinary+i]);
        OK(c->mount(&h,&v,&info));
        u64 problems=1;OK(ops->check(v,0,&problems));REQUIRE(!problems);
    }
    const std::vector<u8> old(disk.base+pos,disk.base+pos+128*word(8192+184));
    disk.io={};disk.fail_flush=fault;
    const int rc=ops->resize(v,Image::finish,0);
    const auto barriers=disk.io.flushes;
    disk.fail_flush=0;
    if(fault){
        REQUIRE(rc==IFS_FS_IO_ERROR);
        c->unmount(v);REQUIRE(!disk.allocated);
        OK(c->mount(&h,&v,&info));u64 repaired=0;
        OK(ops->repair(v,0,&repaired));OK(c->unmount(v));
        OK(c->mount(&h,&v,&info));
        REQUIRE(info.total_bytes==Image::start||info.total_bytes==Image::finish);
        if(info.total_bytes==Image::start)OK(ops->resize(v,Image::finish,0));
    }else OK(rc);
    REQUIRE(!std::memcmp(old.data(),disk.base+pos,old.size()));
    REQUIRE(word(8192+152)==group+at&&word(8192+156)==(Groups/256+1)*fragment&&word(8192+44)==Groups);
    REQUIRE(disk.base[Image::finish]==0xa7);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(!fault){
        // Neither an inconsistent wide address nor a changed alternate
        // or group count may cause the driver to overwrite the old area.
        auto writes=disk.io.writes;
        for(u64 p:{8192ull+1096,16384ull+152,1ull*(at+group)*fragment+4}){
            disk.base[p]^=1;REQUIRE(c->mount(&h,&v,&info)!=0&&!v);
            REQUIRE(writes==disk.io.writes&&!disk.allocated);disk.base[p]^=1;
        }
    }
    OK(c->mount(&h,&v,&info));
    char value[8];OK(c->read(v,"/branch",offset,value,8));REQUIRE(!std::memcmp(value,"indirect",8));
    OK(c->read(v,"/regular",0,value,7));REQUIRE(!std::memcmp(value,"regular",7));
    OK(c->create(v,"/added",IFS_FS_ENTRY_FILE));OK(c->write(v,"/added",0,"after",5));
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    OK(c->read(v,"/added",0,value,5));REQUIRE(!std::memcmp(value,"after",5));
    u64 issues=1;OK(ops->check(v,0,&issues));REQUIRE(!issues);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(!fault){
        REQUIRE(barriers>0&&barriers<=16);
        for(u64 i=1;i<=barriers;i++)exercise<Groups>(d,order,flags,i);
        std::printf("UFS1 order %u flags %u moved summary, %u groups, %llu interrupted barriers PASS\n",
                    order,flags,(unsigned)Groups,(unsigned long long)barriers);
    }
}
// Supply native FreeBSD with a sparse, provider-grown 129 group
// filesystem. Subsequent growth moves the summary a second time.
static void native(Driver&d,const char*path){
    using Image=GrowthImage<193>;
    Image disk(512);auto h=disk.volume(),small=h;
    small.volume_bytes=Image::start;
    small.options_data="newfs=8192/1024";small.options_bytes=15;small.options_format_id="ufs1";
    auto c=d.c;auto ops=d.v;Info info{sizeof info};void*v=nullptr;
    OK(ops->format(&small,1,"Moved",2));OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/edge",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/edge",8192*12-4,"indirect",8));
    auto word=[&](u32 pos){u32 n=0;std::memcpy(&n,disk.base+8192+pos,4);return n;};
    auto check=[&](u64 end,u32 prior){
        OK(ops->resize(v,end,0));OK(c->unmount(v));
        REQUIRE(word(152)==prior*word(188)+word(20));
        OK(c->mount(&h,&v,&info));REQUIRE(info.total_bytes==end);
        char value[8];OK(c->read(v,"/edge",8192*12-4,value,8));REQUIRE(!std::memcmp(value,"indirect",8));
        u64 issues=1;OK(ops->check(v,0,&issues));REQUIRE(!issues);
    };
    const auto size=129*Image::start;
    check(size,1);
    if(path){
        auto f=std::fopen(path,"wbx");REQUIRE(f);
        u8 zero[16384]{};
        for(u64 off=0;off<size;off+=sizeof zero){
            if(!std::memcmp(disk.base+off,zero,sizeof zero))continue;
            REQUIRE(!std::fseek(f,off,SEEK_SET));
            REQUIRE(std::fwrite(disk.base+off,1,sizeof zero,f)==sizeof zero);
        }
        REQUIRE(!std::fseek(f,size-1,SEEK_SET)&&std::fputc(disk.base[size-1],f)!=EOF&&!std::fclose(f));
    }
    check(Image::finish,129);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::puts("UFS1 soft updates, 129 and 193 groups, two summary moves and split data PASS");
}
int main(int argc,char**argv){
    REQUIRE(argc==2||argc==3);Driver driver(argv[1],"ufs1");
    native(driver,argc==3?argv[2]:nullptr);
    for(u32 order:{1u,2u})for(u32 features:{2u,10u}){
        exercise<257>(driver,order,features);
        exercise<1025>(driver,order,features);
    }
}
