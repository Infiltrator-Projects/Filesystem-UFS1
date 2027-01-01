// SPDX-License-Identifier: GPL-3.0-or-later
#include "growth-image.hpp"
template<u64 Groups>static void exercise(Driver&d,u32 order,u32 flags,bool stagger=false,u64 fault=0){
    using Image=GrowthImage<Groups>;
    Image disk(order==1?512:4096);auto h=disk.volume(),small=h;
    small.volume_bytes=Image::start;
    auto c=d.c;auto ops=d.v;Info info{sizeof info};void*v=nullptr;
    auto word=[&](u64 pos){
        u32 n=0;for(u32 k=0;k<4;k++)n=n*256+disk.base[pos+(order==1?3-k:k)];
        return n;
    };
    if(stagger){
        small.options_data="newfs=16384/4096,skew=3/4";small.options_format_id="ufs1";
        small.options_bytes=std::strlen((const char*)small.options_data);
    }
    OK(ops->format(&small,order,"MOVE",flags));OK(c->mount(&h,&v,&info));
    const auto at=word(8192+152),fragment=word(8192+52),group=word(8192+188);
    REQUIRE(group==4096&&fragment==4096&&word(8192+156)==fragment);
    const u64 block=info.block_bytes,fan=block/4;
    const auto target=group+at+(stagger?12:0);
    if(stagger){
        REQUIRE(word(8192+24)==12&&word(8192+28)==~3u);
        const auto writes=disk.io.writes;
        REQUIRE(ops->resize(v,u64(target)*fragment,0)==IFS_FS_UNSUPPORTED);
        REQUIRE(disk.io.writes==writes);
    }
    const auto offset=(12+fan+fan*fan)*block;
    OK(c->create(v,"/branch",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/branch",offset,"indirect",8));
    OK(c->create(v,"/regular",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/regular",0,"regular",7));
    u32 filled=0;
    if(!flags){
        // Leave no complete block available for a copy of the old tree.
        auto f=(const IfsFsHandlesV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_HANDLES);
        void*token=nullptr;
        OK(f->open(v,"/filler",IFS_FS_OPEN_WRITE|IFS_FS_OPEN_CREATE,&token));
        std::vector<u8> data(Image::start,0x5a);
        OK(f->pwrite(v,token,0,data.data(),data.size(),&filled));
        REQUIRE(filled&&filled<data.size());
        for(u32 i=0;i<64;i++){
            u32 count=0;
            const auto rc=f->pwrite(v,token,filled,data.data(),data.size()-filled,&count);
            if(rc==IFS_FS_NO_SPACE){REQUIRE(!count);break;}
            REQUIRE(!rc&&count&&count<data.size()-filled);filled+=count;
        }
        OK(f->close(v,token));
        if(word(8192+196)){
            // The old indirect block cannot be reused until commit.
            OK(c->create(v,"/tail",IFS_FS_ENTRY_FILE));
            OK(c->write(v,"/tail",0,data.data(),word(8192+196)*block));
        }
        REQUIRE(!word(8192+196));
    }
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
    REQUIRE(word(8192+152)==target&&word(8192+156)==(Groups/256+1)*fragment&&word(8192+44)==Groups);
    REQUIRE(disk.base[Image::finish]==0xa7);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(!fault){
        // Neither an inconsistent wide address nor a changed alternate
        // or group count may cause the driver to overwrite the old area.
        auto writes=disk.io.writes;
        for(u64 p:{8192ull+1096,16384ull+152,1ull*target*fragment+4}){
            disk.base[p]^=1;REQUIRE(c->mount(&h,&v,&info)!=0&&!v);
            REQUIRE(writes==disk.io.writes&&!disk.allocated);disk.base[p]^=1;
        }
    }
    OK(c->mount(&h,&v,&info));
    char value[8];OK(c->read(v,"/branch",offset,value,8));REQUIRE(!std::memcmp(value,"indirect",8));
    OK(c->read(v,"/regular",0,value,7));REQUIRE(!std::memcmp(value,"regular",7));
    if(filled){
        OK(c->read(v,"/filler",filled-8,value,8));REQUIRE(!std::memcmp(value,"ZZZZZZZZ",8));
        OK(c->write(v,"/filler",filled,"new",3));
    }
    OK(c->create(v,"/added",IFS_FS_ENTRY_FILE));OK(c->write(v,"/added",0,"after",5));
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    OK(c->read(v,"/added",0,value,5));REQUIRE(!std::memcmp(value,"after",5));
    u64 issues=1;OK(ops->check(v,0,&issues));REQUIRE(!issues);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(!fault){
        REQUIRE(barriers>0&&barriers<=16);
        for(u64 i=1;i<=barriers;i++)exercise<Groups>(d,order,flags,stagger,i);
        std::printf("UFS1 order %u flags %u moved summary, %u groups, skew %u, %llu interrupted barriers PASS\n",
                    order,flags,(unsigned)Groups,u32(stagger),(unsigned long long)barriers);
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
// Grow once to move the summary into group one, then leave only a
// single partial group to add. The old copy can expand in place if
// and only if all its new fragments are free.
static void short_group(Driver&d,u32 order,u32 features,u32 suffix,u64 fault=0){
    using Image=GrowthImage<193>;
    Image disk(512);auto h=disk.volume(),small=h;
    small.volume_bytes=Image::start;
    small.options_data="newfs=8192/1024";small.options_bytes=15;small.options_format_id="ufs1";
    auto c=d.c;auto ops=d.v;Info info{sizeof info};void*v=nullptr;
    auto word=[&](u64 pos){
        u32 n=0;for(u32 k=0;k<4;k++)n=n*256+disk.base[8192+pos+(order==1?3-k:k)];
        return n;
    };
    OK(ops->format(&small,order,"SHORT",features));OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/keep",IFS_FS_ENTRY_FILE));OK(c->write(v,"/keep",98302,"12345",5));
    const u64 prior=192*Image::start;
    OK(ops->resize(v,prior,0));
    const u32 old=word(152),data=word(20);
    REQUIRE(old==word(188)+data&&word(156)==3072);
    const u64 end=prior+1024ull*(data+suffix);
    disk.base[end]=0xaf;
    disk.io={};disk.fail_flush=fault;
    const int status=ops->resize(v,end,0);
    disk.fail_flush=0;const u64 barriers=disk.io.flushes;
    if(fault){
        REQUIRE(status==IFS_FS_IO_ERROR);c->unmount(v);
        OK(c->mount(&h,&v,&info));u64 repaired=0;
        OK(ops->repair(v,0,&repaired));OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        REQUIRE(info.total_bytes==prior||info.total_bytes==end);
        if(info.total_bytes==prior)OK(ops->resize(v,end,0));
    }else OK(status);
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));REQUIRE(info.total_bytes==end);
    REQUIRE(word(152)==(suffix==4?prior/1024+data:old)&&word(156)==4096);
    char out[5];OK(c->read(v,"/keep",98302,out,5));REQUIRE(!std::memcmp(out,"12345",5));
    u64 issues=1;OK(ops->check(v,0,&issues));REQUIRE(!issues&&disk.base[end]==0xaf);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(!fault){
        REQUIRE(barriers&&barriers<12);
        for(u64 i=1;i<=barriers;i++)short_group(d,order,features,suffix,i);
        std::printf("UFS1 short final group, order %u features %u spare %u, %llu barriers PASS\n",
                    order,features,suffix,(unsigned long long)barriers);
    }
}
int main(int argc,char**argv){
    REQUIRE(argc==2||argc==3);Driver driver(argv[1],"ufs1");
    for(u32 order:{1u,2u})for(u32 flags:{2u,10u})for(u32 spare:{1u,3u,4u})
        short_group(driver,order,flags,spare);
    native(driver,argc==3?argv[2]:nullptr);
    for(u32 order:{1u,2u})exercise<257>(driver,order,0,true);
    for(u32 order:{1u,2u})for(u32 features:{2u,10u}){
        exercise<257>(driver,order,features);
        exercise<257>(driver,order,features,true);
        exercise<1025>(driver,order,features);
    }
}
