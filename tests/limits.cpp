// SPDX-License-Identifier: GPL-3.0-or-later
// Sparse, anonymous address space. No disk devices or backing files.
#include "host.hpp"
#include <sys/mman.h>
struct Virtual : Disk {
    u8*base;
    u64 bytes;
    explicit Virtual(u64 n):Disk(4096,4096),bytes(n){
        base=(u8*)mmap(nullptr,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
        REQUIRE(base!=MAP_FAILED);
    }
    ~Virtual(){REQUIRE(!munmap(base,bytes));}
    Host volume(){
        Host h=host();h.volume_bytes=bytes;
        h.read_at=[](void*ctx,u64 off,void*p,u32 n){
            auto& d=*static_cast<Virtual*>(static_cast<Disk*>(ctx));
            REQUIRE(n&&!(n%4096)&&!(off%4096)&&off<d.bytes&&n<=d.bytes-off);
            std::memcpy(p,d.base+off,n);return 0;
        };
        h.write_at=[](void*ctx,u64 off,const void*p,u32 n){
            auto& d=*static_cast<Virtual*>(static_cast<Disk*>(ctx));
            REQUIRE(n&&!(n%4096)&&!(off%4096)&&off<d.bytes&&n<=d.bytes-off);
            ++d.io.writes;std::memcpy(d.base+off,p,n);return 0;
        };
        return h;
    }
};
int main(int argc,char**argv){
    REQUIRE(argc==2);Driver drv(argv[1],"ufs1");auto c=drv.c;
    constexpr u64 maximum=u64(INT32_MAX)*8192;
    Virtual d(maximum);auto h=d.volume();
    h.volume_bytes+=8192;
    REQUIRE(drv.v->format(&h,1,"OVER",0)==IFS_FS_UNSUPPORTED&&!d.io.writes);h.volume_bytes=maximum;
    OK(drv.v->format(&h,1,"LARGE",0));
    REQUIRE(!d.allocated);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(c->mount(&h,&v,&info));REQUIRE(info.total_bytes==maximum);
    OK(c->create(v,"/sparse",IFS_FS_ENTRY_FILE));
    const u64 offset=maximum-8192;
    OK(c->write(v,"/sparse",offset,"edge",4));OK(c->unmount(v));
    OK(c->mount(&h,&v,&info));
    char buf[8];OK(c->read(v,"/sparse",offset-4,buf,8));
    REQUIRE(!std::memcmp(buf,"\0\0\0\0edge",8));
    OK(c->unmount(v));REQUIRE(!d.allocated);
    std::puts("UFS1 virtual volume, 2147483647 fragments, 4194304 inodes, sparse write and remount PASS");
}
