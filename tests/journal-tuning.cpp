// SPDX-License-Identifier: GPL-3.0-or-later
#include "journal-tuning.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==4);Driver d(argv[1],"ufs1");Disk disk(512);
    auto f=std::fopen(argv[2],"rb");REQUIRE(f);
    REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&
            std::fgetc(f)==EOF&&!std::ferror(f)&&!std::fclose(f));
    tune_journal(d,disk,0,argv[3]);
}
