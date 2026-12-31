// SPDX-License-Identifier: GPL-3.0-or-later
#include "snapshot-transfer.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==2||argc==3);Driver driver(argv[1],"ufs1");
    if(argc==3)snapshot_transfer(driver,1,512,10,true,argv[2]);
    else for(u32 order:{1u,2u})for(u32 sector:{512u,4096u})for(u32 flags:{0u,2u,10u})
        for(bool quota:{false,true})snapshot_transfer(driver,order,sector,flags,quota);
}
