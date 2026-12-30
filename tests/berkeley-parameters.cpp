// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
// argv[2] is an untouched image from the original 4.2 or 4.3 mkfs.
int main(int argc,char**argv){
    REQUIRE(argc==5);
    Driver d(argv[1],"ufs1");FILE*in=std::fopen(argv[2],"rb");
    REQUIRE(in&&!std::fseek(in,0,SEEK_END));const auto length=std::ftell(in);
    REQUIRE(length>0&&length<=(128<<20));std::rewind(in);
    Disk disk(512,length);std::vector<u8>wanted(length);
    REQUIRE(std::fread(wanted.data(),1,length,in)==size_t(length)&&!std::fclose(in));
    auto h=disk.host();
    h.realtime_ns=[](void*)->u64{return 450000000ull*1000000000;};
    h.options_format_id="ufs1";h.options_data=argv[3];h.options_bytes=std::strlen(argv[3]);
    const bool newer=std::getenv("BERKELEY_43")!=nullptr;
    const u32 variant=newer?4:3;
    const u32 flags=std::atoi(argv[4]);
    auto wrong=h;wrong.options_bytes=6;
    REQUIRE(d.v->format(&wrong,variant,"",0)!=0);
    REQUIRE(d.v->format(&h,1,"",0)!=0&&!disk.io.writes);
    OK(d.v->format(&h,variant,"",flags));
    for(size_t k=0;k<wanted.size();k++)if(disk.image[k]!=wanted[k]){
        std::fprintf(stderr,"Custom %s offset %zu got %02x want %02x\n",argv[3],k,disk.image[k],wanted[k]);
        REQUIRE(false);
    }
    auto rw=disk.host(),ro=disk.host(true);void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    u32 kind=0;OK(d.c->probe(&ro,&kind));REQUIRE(kind==3);
    OK(d.c->mount(&rw,&v,&info));OK(d.c->create(v,"/proof",IFS_FS_ENTRY_FILE));
    OK(d.c->write(v,"/proof",8192,"edited",6));OK(d.c->unmount(v));
    OK(d.c->mount(&ro,&v,&info));char bytes[6];OK(d.c->read(v,"/proof",8192,bytes,6));
    REQUIRE(!std::memcmp(bytes,"edited",6));u64 n=1;OK(d.v->check(v,0,&n));REQUIRE(!n);
    OK(d.c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("Berkeley custom mkfs %s entire image equal, edit and reopen PASS\n",argv[3]);
}
