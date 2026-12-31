// SPDX-License-Identifier: GPL-3.0-or-later
// A full-length directory with vacant interior records. Represent each
// repeated page once so neither a multi-GB image file nor RAM is required.
#include "host.hpp"
#include <sys/mman.h>
#include <unistd.h>
struct VolumeImage : Disk {
    static constexpr u64 bytes=3ull<<30;
    u8*base;
    u8 blank[4096]{};
    std::vector<u8> repeats;
    explicit VolumeImage(bool big):Disk(4096,4096),repeats(bytes/4096){
        base=(u8*)mmap(nullptr,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
        REQUIRE(base!=MAP_FAILED);
        for(u32 k=0;k<4096;k+=512)blank[k+(big?4:5)]=2;
    }
    ~VolumeImage(){REQUIRE(!munmap(base,bytes));}
    Host volume(){
        auto h=host();h.volume_bytes=bytes;
        h.read_at=[](void*ctx,u64 off,void*p,u32 n){
            auto&d=*static_cast<VolumeImage*>(static_cast<Disk*>(ctx));
            REQUIRE(n&&!(n%4096)&&!(off%4096)&&off<bytes&&n<=bytes-off);
            for(u32 j=0;j<n;j+=4096)
                std::memcpy((u8*)p+j,d.repeats[(off+j)/4096]?d.blank:d.base+off+j,4096);
            return 0;
        };
        h.write_at=[](void*ctx,u64 off,const void*p,u32 n){
            auto&d=*static_cast<VolumeImage*>(static_cast<Disk*>(ctx));
            REQUIRE(n&&!(n%4096)&&!(off%4096)&&off<bytes&&n<=bytes-off);
            ++d.io.writes;
            for(u32 j=0;j<n;j+=4096){
                auto&flag=d.repeats[(off+j)/4096];
                flag=!std::memcmp((const u8*)p+j,d.blank,4096);
                if(!flag)std::memcpy(d.base+off+j,(const u8*)p+j,4096);
            }
            return 0;
        };
        return h;
    }
};
static void exercise(Driver&drv,u32 order){
    const bool big=order==2;
    VolumeImage disk(big);auto h=disk.volume();auto c=drv.c;
    OK(drv.v->format(&h,order,"DIR",0));
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/payload",IFS_FS_ENTRY_FILE));OK(c->write(v,"/payload",0,"tail",4));
    OK(c->create(v,"/tree",IFS_FS_ENTRY_DIRECTORY));OK(c->create(v,"/slab",IFS_FS_ENTRY_FILE));
    auto get=[&](const u8*p,u32 n=4){
        u32 x=0;for(u32 i=0;i<n;i++)x=x*256+p[big?i:n-1-i];return x;
    };
    auto put=[&](u8*p,u32 n,u64 x){
        for(u32 i=0;i<n;i++,x>>=8)p[big?n-1-i:i]=u8(x);
    };
    auto sb=disk.base+8192;
    auto inode=[&](u32 id){
        const u32 ipg=get(sb+184);REQUIRE(ipg);const auto g=id/ipg;
        const u64 pos=(u64(g)*get(sb+188)+u64(get(sb+24))*(g&~get(sb+28))+get(sb+16))*get(sb+52)+128ull*(id%ipg);
        REQUIRE(pos+128<=disk.bytes);return disk.base+pos;
    };
    auto locate=[&](const char*name)->u32{
        const u64 pos=u64(get(inode(2)+40))*get(sb+52);REQUIRE(pos+512<=disk.bytes);
        auto root=disk.base+pos;
        for(u32 at=0;at<512;){
            auto p=root+at;u32 n=get(p+4,2);REQUIRE(n>=8&&at+n<=512);
            if(p[7]==std::strlen(name)&&!std::memcmp(p+8,name,p[7]))return get(p);
            at+=n;
        }
        REQUIRE(false);return 0;
    };
    const u32 target=locate("payload"),dir=locate("tree"),slab=locate("slab");
    constexpr u32 limit=0x7ffffe00,unit=2u<<20;
    constexpr u64 span=1ull<<31;
    int fd=memfd_create("empty-directory-records",MFD_CLOEXEC);REQUIRE(fd>=0);
    for(u32 k=0;k<unit;k+=4096)REQUIRE(write(fd,disk.blank,4096)==4096);
    auto raw=(u8*)mmap(nullptr,span,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    REQUIRE(raw!=MAP_FAILED);
    for(u64 at=0;at<span;at+=unit)
        REQUIRE(mmap(raw+at,unit,PROT_READ|PROT_WRITE,MAP_FIXED|MAP_PRIVATE,fd,0)==raw+at);
    REQUIRE(!close(fd));
    auto entry=[&](u32 off,u32 id,u32 length,u8 type,const char*name){
        auto p=raw+off;put(p,4,id);put(p+4,2,length);p[6]=type;p[7]=std::strlen(name);
        std::memcpy(p+8,name,p[7]);
    };
    entry(0,dir,12,4,".");entry(12,2,500,4,"..");entry(limit-512,target,512,8,"last");
    OK(c->write(v,"/slab",0,raw,limit));REQUIRE(!munmap(raw,span));OK(c->unmount(v));
    auto folder=inode(dir),tree=inode(slab);
    for(u32 j=8;j<108;j++)if(j<16||j>=40)std::swap(folder[j],tree[j]);
    put(inode(target)+2,2,2);
    const auto writes=disk.io.writes;
    put(folder+8,8,span);
    auto ro=h;ro.capabilities=IFS_FS_HOST_READ_ONLY|IFS_FS_HOST_CLOCK|IFS_FS_HOST_CANCEL;ro.write_at=nullptr;ro.flush=nullptr;
    OK(c->mount(&ro,&v,&info));char buf[4];
    REQUIRE(c->read(v,"/tree/last",0,buf,4)==IFS_FS_CORRUPT);OK(c->unmount(v));
    REQUIRE(disk.io.writes==writes);put(folder+8,8,limit);
    h.allocate=[](void*ctx,size_t n)->void*{
        if(n>64u<<20)return nullptr;
        auto p=std::malloc(n);if(p)++static_cast<Disk*>(ctx)->allocated;return p;
    };
    OK(c->mount(&h,&v,&info));OK(c->read(v,"/tree/last",0,buf,4));REQUIRE(!std::memcmp(buf,"tail",4));
    u64 issues=1;OK(drv.v->check(v,0,&issues));REQUIRE(!issues);
    OK(c->create(v,"/tree/added",IFS_FS_ENTRY_FILE));OK(c->unmount(v));
    OK(c->mount(&ro,&v,&info));OK(c->read(v,"/tree/last",0,buf,4));REQUIRE(!std::memcmp(buf,"tail",4));
    Entry e{};e.structure_bytes=sizeof e;
    OK(c->stat(v,"/tree/added",&e));OK(c->stat(v,"/tree",&e));REQUIRE(e.size_bytes==512);
    OK(drv.v->check(v,0,&issues));REQUIRE(!issues);OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("UFS1 order %u, maximum directory, last sector, over-limit refusal and bounded repack PASS\n",order);
}
int main(int argc,char**argv){
    REQUIRE(argc==2);Driver d(argv[1],"ufs1");for(u32 order:{1u,2u})exercise(d,order);
}
