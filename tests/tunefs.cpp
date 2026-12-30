// SPDX-License-Identifier: GPL-3.0-or-later
#include "tunefs.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==5);
    Driver d(argv[1],"ufs1");
    auto read=[](const char*path){
        auto in=std::fopen(path,"rb");REQUIRE(in&&!std::fseek(in,0,SEEK_END));
        auto length=std::ftell(in);REQUIRE(length>0&&length<128*1024*1024);
        std::rewind(in);std::vector<u8> image(length);
        REQUIRE(std::fread(image.data(),1,length,in)==size_t(length)&&!std::fclose(in));
        return image;
    };
    Disk disk(512,0);disk.image=read(argv[2]);
    auto primary=read(argv[3]),all=read(argv[4]);
    REQUIRE(primary.size()==disk.image.size()&&all.size()==disk.image.size());
    tune_berkeley(d,disk,std::getenv("BERKELEY_43"),primary.data(),all.data());
}
