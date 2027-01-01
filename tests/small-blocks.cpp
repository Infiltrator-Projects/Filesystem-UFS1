// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise each fragment ratio and logical sector size with plain,
// soft updates and journalled media, including a short final group.
#include "host.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==2);Driver d(argv[1],"ufs1");auto c=d.c;
    unsigned accepted=0,rejected=0;
    for(u32 sector:{512u,1024u,2048u,4096u})
    for(u32 fragment:{512u,1024u,2048u,4096u})
    for(u32 order:{1u,2u})for(u32 features:{0u,2u,10u})
    for(u64 size:{16ull<<20,(31ull<<20)+4096,64ull<<20}){
        std::printf("UFS1 sector %u fragment %u order %u flags %u bytes %llu ",
                    sector,fragment,order,features,(unsigned long long)size);
        Disk disk(sector,size);auto h=disk.host(),rw=disk.host(),ro=disk.host(true);
        char opts[40];h.options_format_id="ufs1";
        h.options_bytes=std::snprintf(opts,sizeof opts,"newfs=4096/%u",fragment);
        h.options_data=opts;
        auto rc=d.v->format(&h,order,"small",features);
        if(fragment<sector){
            REQUIRE(rc==IFS_FS_UNSUPPORTED&&!disk.io.writes&&!disk.allocated);
            std::puts("incompatible, zero writes PASS");++rejected;continue;
        }
        OK(rc);Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
        OK(c->mount(&rw,&v,&info)); REQUIRE(info.block_bytes==4096&&info.total_bytes==size);
        OK(c->create(v,"/bound",IFS_FS_ENTRY_FILE));
        // Three bytes in the last singly indirect block and four
        // bytes at the beginning of the doubly indirect tree.
        constexpr u64 start=4096*(12+1024)-3;
        OK(c->write(v,"/bound",start,"pointer",7));
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
        char value[16]; OK(c->read(v,"/bound",start-9,value,16));
        REQUIRE(!std::memcmp(value,"\0\0\0\0\0\0\0\0\0pointer",16));
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        std::puts("double indirect boundary PASS");++accepted;
    }
    REQUIRE(accepted==180&&rejected==108);
    std::printf("%u valid and %u rejected PASS\n",accepted,rejected);
}
