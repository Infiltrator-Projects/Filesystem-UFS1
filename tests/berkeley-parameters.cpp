// SPDX-License-Identifier: GPL-3.0-or-later
#include "tunefs.hpp"
#include <algorithm>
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
    u32 kind=0;OK(d.c->probe(&ro,&kind));const bool big=!std::strncmp(argv[3],"mkfsbe=",7);
    REQUIRE(kind==(big?2u:3u));
    if(big){
        const auto writes=disk.io.writes;
        auto sb=disk.image.data()+8192;
        // An alternate in another byte order must never authorise repair.
        std::reverse(sb+1372,sb+1376);
        REQUIRE(d.c->mount(&rw,&v,&info)!=0&&!v&&disk.io.writes==writes);
        std::reverse(sb+1372,sb+1376);
        std::memset(sb+48,0,4);std::memset(sb+1372,0,4);
        u64 repaired=0;
        OK(d.c->mount(&rw,&v,&info));REQUIRE(disk.io.writes==writes);
        OK(d.v->repair(v,0,&repaired));REQUIRE(repaired==2);
        OK(d.c->unmount(v));REQUIRE(disk.image==wanted);
        auto alt=rw;alt.options_format_id="ufs1";alt.options_data="sb=32";alt.options_bytes=5;
        std::memset(sb,0,8192);
        OK(d.c->mount(&alt,&v,&info));OK(d.v->repair(v,0,&repaired));REQUIRE(repaired>0);
        OK(d.c->unmount(v));REQUIRE(disk.image==wanted);
        tune_berkeley(d,disk,newer);
        std::memcpy(disk.image.data(),wanted.data(),wanted.size());
    }
    OK(d.c->mount(&rw,&v,&info));OK(d.c->create(v,"/proof",IFS_FS_ENTRY_FILE));
    OK(d.c->write(v,"/proof",8192,"edited",6));
    const auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    OK(d.c->create(v,"/folder",IFS_FS_ENTRY_DIRECTORY));
    OK(m->hardlink(v,"/proof","/folder/alias"));
    OK(m->symlink(v,"/folder/link","alias"));
    OK(d.c->write(v,"/proof",131073,"tail",4));OK(d.c->unmount(v));
    OK(d.c->mount(&ro,&v,&info));char bytes[6];OK(d.c->read(v,"/proof",8192,bytes,6));
    REQUIRE(!std::memcmp(bytes,"edited",6));u64 n=1;OK(d.v->check(v,0,&n));REQUIRE(!n);
    OK(d.c->read(v,"/folder/alias",131073,bytes,4));REQUIRE(!std::memcmp(bytes,"tail",4));
    OK(d.c->unmount(v));REQUIRE(!disk.allocated);
    if(big&&std::getenv("BERKELEY_RETURN")){
        auto out=std::fopen(std::getenv("BERKELEY_RETURN"),"wb");REQUIRE(out);
        REQUIRE(std::fwrite(disk.image.data(),1,length,out)==size_t(length)&&!std::fclose(out));
    }
    std::printf("Berkeley custom mkfs %s entire image equal, edit and reopen PASS\n",argv[3]);
}
