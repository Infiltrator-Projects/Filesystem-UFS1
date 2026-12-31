// SPDX-License-Identifier: GPL-3.0-or-later
#include "link-capacity.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==2||argc==3);Driver driver(argv[1],"ufs1");
    if(argc==3)link_capacity(driver,1,512,argv[2]);
    else for(u32 order:{1u,2u})for(u32 sector:{512u,4096u})link_capacity(driver,order,sector);
}
