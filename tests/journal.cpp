// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
static u32 get(const u8*p){u32 v;std::memcpy(&v,p,4);return v;}
int main(int argc,char**argv){
    REQUIRE(argc==4);
    Driver drv(argv[1],"ufs1");Disk disk(512);
    auto c=drv.c;auto h=disk.host(),ro=disk.host(true);
    FILE*f=std::fopen(argv[2],"rb");REQUIRE(f);
    u8*img=disk.image.data(),*sb=img+8192;
    REQUIRE(std::fread(img,1,disk.image.size(),f)==disk.image.size()&&
        std::fgetc(f)==EOF&&!std::ferror(f)&&!std::fclose(f));
    REQUIRE(!sb[209]&&get(sb+1312)==10);
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    const u32 frag=get(sb+52);
    auto inodes=img+get(sb+16)*frag;
    u8*header=nullptr;
    for(int i=3;i<128;i++){
        auto inode=inodes+i*128;
        if((get(inode+100)&0x120000)==0x120000&&get(inode+8)==4194304){
            header=img+get(inode+40)*frag;break;
        }
    }
    REQUIRE(header&&header+512<img+disk.image.size()&&!std::memcmp(header+24,sb+1208,8));
    REQUIRE(c->mount(&ro,&v,&info)!=0&&!v&&!disk.io.writes);
    for(int k:{8,17,19,20,32}){
        header[k]^=0x80;
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&!disk.io.writes);
        header[k]^=0x80;
    }
    sb[1208]^=1;
    REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&!disk.io.writes);sb[1208]^=1;
    OK(c->mount(&h,&v,&info));REQUIRE(!disk.io.writes);
    REQUIRE(c->create(v,"/locked-until-recovery",IFS_FS_ENTRY_FILE)==IFS_FS_BUSY&&!disk.io.writes);
    OK(c->unmount(v));
    // A new directory entry may reach stable storage before the corrected
    // link count. Use the actual FreeBSD ADDREF to qualify that repair.
    REQUIRE(get(header+32)==1&&get(header+40)==2);
    auto i=get(header+36);REQUIRE(i>=3&&i<get(sb+184));
    auto target=inodes+128*i;
    REQUIRE(target[2]==1&&header[44]==0);
    target[2]=9;REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&!disk.io.writes);
    target[2]=0;
    OK(c->mount(&h,&v,&info));REQUIRE(!disk.io.writes);
    u64 count=0;OK(drv.v->repair(v,0,&count));REQUIRE(count&&target[2]==1&&sb[209]==1);
    auto writes=disk.io.writes;
    OK(drv.df->recover(v,0,&count));REQUIRE(!count&&writes==disk.io.writes);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    Entry entry{};entry.structure_bytes=sizeof(entry);OK(c->stat(v,"/frombsd",&entry));
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    f=std::fopen(argv[3],"wbx");REQUIRE(f);
    REQUIRE(std::fwrite(img,1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    std::puts("Native SUJ, epoch, sequence, malformed record, link replay and idempotent repair PASS");
}
