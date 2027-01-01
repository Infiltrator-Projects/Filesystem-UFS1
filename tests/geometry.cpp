// SPDX-License-Identifier: GPL-3.0-or-later
#include "geometry.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==2||argc==3);
    Driver d(argv[1],"ufs1");geometry(d,1,argc==3?argv[2]:nullptr);geometry(d,2);
}
