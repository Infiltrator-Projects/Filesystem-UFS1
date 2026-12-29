// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise a 64 MiB UFS1 partition created independently with newfs.
#include "host.hpp"
#include <sys/stat.h>
int main(int argc,char**argv){
    REQUIRE(argc==5);
    Driver driver(argv[1],"ufs1");
    Disk d(std::atoi(argv[2]));
    struct stat st{};
    REQUIRE(!lstat(argv[3],&st)&&S_ISREG(st.st_mode)&&u64(st.st_size)==d.image.size());
    FILE* f=std::fopen(argv[3],"rb");REQUIRE(f);
    REQUIRE(std::fread(d.image.data(),1,d.image.size(),f)==d.image.size()&&!std::fclose(f));
    auto h=d.host();auto ro=d.host(true);auto c=driver.c;
    Info info{};info.structure_bytes=sizeof info;void* v=nullptr;
    u64 errors=0;
    OK(c->mount(&h,&v,&info));OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
    const u64 block=info.block_bytes,fan=block/4;
    const u64 triple=(12+fan+fan*fan)*block;
    OK(c->create(v,"/tiers",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/tiers",triple-1,"xyz",3));
    OK(c->create(v,"/second",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/second/check",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/second/check",0,"multi-group",11));
    // Exceed one group with nonzero data. Exercise all allocation maps.
    std::vector<u8> data(17*1024*1024);
    for(u32 i=0;i<data.size();i++)data[i]=u8(i*19+i/31);
    OK(c->create(v,"/second/large",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/second/large",0,data.data(),data.size()));
    OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->rename(v,"/second/large","/large"));
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    std::vector<u8> out(data.size());
    OK(c->read(v,"/large",0,out.data(),out.size()));REQUIRE(out==data);
    OK(c->truncate(v,"/large",65537));
    void* plan=nullptr;u64 moved=0;
    OK(driver.df->plan(v,"/large",10,&plan));
    OK(driver.df->execute(v,plan,&moved));OK(driver.df->verify(v,plan));driver.df->release_plan(v,plan);
    REQUIRE(moved==65537);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    OK(c->read(v,"/large",0,out.data(),65537));REQUIRE(!std::memcmp(data.data(),out.data(),65537));
    OK(driver.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));REQUIRE(!d.allocated);
    f=std::fopen(argv[4],"wbx");REQUIRE(f);
    REQUIRE(std::fwrite(d.image.data(),1,d.image.size(),f)==d.image.size()&&!std::fclose(f));
    std::printf("newfs multi-group writes, truncation, defrag and reopen passed, sector %u\n",d.sector);
}
