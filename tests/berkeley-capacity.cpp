// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
#include <unistd.h>
// Use a sparse temporary backing file so the fixture consumes only the
// actual metadata and user data. All I/O stays inside this file.
struct LargeHost:Disk{
    FILE*f=std::tmpfile();
    static constexpr u64 capacity=(4194303ull*512);
    explicit LargeHost(u32 s):Disk(s,1ull<<20){REQUIRE(f&&!ftruncate(fileno(f),capacity));}
    ~LargeHost(){REQUIRE(!std::fclose(f));}
    Host media(bool ro){
        auto h=host(ro);h.volume_bytes=capacity;
        h.read_at=[](void*ctx,u64 off,void*p,u32 n){
            auto&d=*static_cast<LargeHost*>(static_cast<Disk*>(ctx));
            REQUIRE(off<=capacity&&n<=capacity-off&&n<=d.limit&&off%d.sector==0&&n%d.sector==0);
            if(++d.io.reads==d.fail_read)return -1;
            return pread(fileno(d.f),p,n,off)==n?0:-1;
        };
        if(!ro)h.write_at=[](void*ctx,u64 off,const void*p,u32 n){
            auto&d=*static_cast<LargeHost*>(static_cast<Disk*>(ctx));
            REQUIRE(off<=capacity&&n<=capacity-off&&n<=d.limit&&off%d.sector==0&&n%d.sector==0);
            ++d.io.writes;
            return pwrite(fileno(d.f),p,n,off)==n?0:-1;
        };
        if(ro)h.allocate=[](void*ctx,size_t bytes)->void*{
            auto&d=*static_cast<LargeHost*>(static_cast<Disk*>(ctx));
            if(bytes>384ull<<20)return nullptr;
            void*p=std::malloc(bytes);if(p)++d.allocated;return p;
        };
        return h;
    }
};
int main(int argc,char**argv){
    REQUIRE(argc==4);Driver d(argv[1],"ufs1");
    const auto version=std::atoi(argv[2]);
    REQUIRE(version==42||version==43);
    {
        LargeHost disk(512);auto h=disk.media(false);auto ro=disk.media(true);auto rw=h;
        h.options_format_id="ufs1";h.options_data="mkfs=32,16,8192,1024,16,10,60,2048";h.options_bytes=std::strlen((const char*)h.options_data);
        h.realtime_ns=[](void*)->u64{return 450000000ull*1000000000;};
        auto above=h;above.volume_bytes+=512;
        REQUIRE(d.v->format(&above,version-39,"",0)==IFS_FS_UNSUPPORTED&&disk.io.writes==0);
        OK(d.v->format(&h,version-39,"",0));
        auto actual=fileno(disk.f);auto old=std::fopen(argv[3],"rb");REQUIRE(old);
        const auto step=1048576;std::vector<u8> x(step),y(step);
        for(u64 pos=0;pos<disk.capacity;pos+=step){
            auto n=std::min(u64(step),disk.capacity-pos);
            REQUIRE(pread(actual,x.data(),n,pos)==ssize_t(n)&&fread(y.data(),1,n,old)==n);
            if(std::memcmp(x.data(),y.data(),n)){
                for(u64 i=0;i<n;i++)if(x[i]!=y[i]){
                    std::printf("Difference at %llu: %u versus %u\n",(unsigned long long)(pos+i),x[i],y[i]);return 1;
                }
            }
        }
        REQUIRE(std::fgetc(old)==EOF&&!std::ferror(old)&&!std::fclose(old));
        u32 fields[48]{};REQUIRE(pread(actual,fields,sizeof fields,8192)==ssize_t(sizeof fields));
        REQUIRE(fields[11]==512&&fields[46]==1920);
        std::printf("Original 4.%uBSD 2147483136 bytes identical, 512 groups, 983040 inodes, over-limit rejected before writes PASS\n",version%10);
        Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
        OK(d.c->mount(&rw,&v,&info));OK(d.c->create(v,"/end",IFS_FS_ENTRY_FILE));
        OK(d.c->write(v,"/end",INT32_MAX-1,"B",1));
        const auto writes=disk.io.writes;
        REQUIRE(d.c->write(v,"/end",INT32_MAX,"Z",1)==IFS_FS_NO_SPACE&&writes==disk.io.writes);
        OK(d.c->unmount(v));
        OK(d.c->mount(&ro,&v,&info));char bytes[2];OK(d.c->read(v,"/end",INT32_MAX-2,bytes,2));REQUIRE(!bytes[0]&&bytes[1]=='B');
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(d.c->unmount(v));REQUIRE(!disk.allocated);
        std::printf("4.%uBSD last signed EOF, cold read and filesystem check PASS\n",version%10);
    }
}
