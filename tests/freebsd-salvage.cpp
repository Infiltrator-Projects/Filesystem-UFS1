// SPDX-License-Identifier: GPL-3.0-or-later
// Input is a checked, clean and unmounted FreeBSD newfs partition.
#include "freebsd-salvage.hpp"
#include <sys/stat.h>
int main(int argc,char**argv){
    REQUIRE(argc==4);
    Driver driver(argv[1],"ufs1");Disk disk(512);
    struct stat st{};
    REQUIRE(!lstat(argv[2],&st)&&S_ISREG(st.st_mode)&&u64(st.st_size)==disk.image.size());
    FILE*f=std::fopen(argv[2],"rb");REQUIRE(f);
    REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    modern_salvage(driver,disk,false,false);
    f=std::fopen(argv[3],"wbx");REQUIRE(f);
    REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
}
