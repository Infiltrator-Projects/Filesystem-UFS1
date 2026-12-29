// SPDX-License-Identifier: GPL-3.0-or-later
// Read disposable, cleanly unmounted images returned by the FreeBSD VM.
#include "host.hpp"
#include <sys/stat.h>
int main(int argc,char**argv){
    REQUIRE(argc==4);
    Driver driver(argv[1],"ufs1");
    Disk media(512,!std::strcmp(argv[3],"/native/text")?(64ull<<20):(128ull<<20));
    struct stat st{};
    REQUIRE(!lstat(argv[2],&st)&&S_ISREG(st.st_mode)&&u64(st.st_size)==media.image.size());
    FILE*f=std::fopen(argv[2],"rb");REQUIRE(f);
    REQUIRE(std::fread(media.image.data(),1,media.image.size(),f)==media.image.size()&&!std::fclose(f));
    auto h=media.host(true);
    Info info{};info.structure_bytes=sizeof info;
    void* v=nullptr;
    OK(driver.c->mount(&h,&v,&info));
    char out[13]{};
    OK(driver.c->read(v,argv[3],0,out,12));
    REQUIRE(!std::strcmp(out,"FreeBSD-test"));
    OK(driver.c->unmount(v));REQUIRE(!media.io.writes&&!media.allocated);
    std::printf("Read %s from %s PASS\n",argv[3],argv[2]);
}
