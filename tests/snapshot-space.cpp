// SPDX-License-Identifier: GPL-3.0-or-later
#include "snapshot-space.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==2||argc==3);Driver driver(argv[1],"ufs1");
    if(argc==3)snapshot_space(driver,1,512,argv[2]);
    else for(u32 variant:{1,2})for(u32 sector:{512,4096})snapshot_space(driver,variant,sector);
}
