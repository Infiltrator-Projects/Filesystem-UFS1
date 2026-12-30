// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
// Test-only damage to a disposable VAX partition. Lose a directory
// entry without changing its inode, any data, or allocation records.
static u32 orphan_name(Disk&disk,const char*name,char(&result)[48],u32 parent=2,bool remove=true){
    auto base=disk.image.data(),sb=base+8192;
    auto get=[](const u8*p,u32 n=4){u32 v=0;std::memcpy(&v,p,n);return v;};
    const auto frag=get(sb+52);
    REQUIRE(parent<get(sb+184));
    const auto root=base+u64(get(sb+16))*frag+parent*128;
    auto dir=base+u64(get(root+40))*frag;
    REQUIRE(get(root+8)<=512&&dir+512<=base+disk.image.size());
    for(u32 at=0;at<512;){
        auto p=dir+at;const auto span=get(p+4,2);
        REQUIRE(span>=8&&span<=512-at);
        if(get(p)&&get(p+6,2)==std::strlen(name)&&!std::memcmp(p+8,name,std::strlen(name))){
            const auto ino=get(p);if(remove)std::memset(p,0,4);
            unsigned digits=0;
            for(u64 k=u64(get(sb+44))*get(sb+184);k;k/=10)++digits;
            std::snprintf(result,sizeof result,"/lost+found/#%0*u",int(digits),ino);
            return ino;
        }
        at+=span;
    }
    REQUIRE(false);return 0;
}
