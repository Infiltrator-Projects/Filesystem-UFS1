// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
static u32 get(const u8*p){u32 v;std::memcpy(&v,p,4);return v;}
int main(int argc,char**argv){
    REQUIRE(argc==4||argc==5||argc==6);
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
    target[2]=1;
    const auto image=disk.image;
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
    // Model a complete last unlink while a regular file is still
    // open. Retain the kernel journal and use one real free fragment.
    // Exercise both fs_sujfree and an isolated last REMREF record.
    auto put=[](u8*p,u32 value){std::memcpy(p,&value,4);};
    for(unsigned route=0;route<2;route++){
        std::memcpy(img,image.data(),image.size());
        auto cg=img+get(sb+12)*frag;
        auto avail=cg+get(cg+96);auto used=cg+get(cg+92);
        auto root=inodes+2*128;
        auto name=img+get(root+40)*frag+get(header+48);
        REQUIRE(get(name)==i&&!std::memcmp(name+8,"frombsd",7));
        u32 block=get(target+40);
        if(!block){
            block=get(sb+20)+1;
            while(block<get(cg+20)&&!(avail[block/8]&(1u<<(block%8))))++block;
        }
        REQUIRE(block<get(cg+20)&&frag==4096);
        avail[block/8]&=~(1u<<(block%8));
        put(target+40,block);put(target+104,frag/512);put(target+8,20);
        put(sb+1112,1);put(sb+1104,frag/512);
        if(!route)put(sb+1216,i);
        else {put(header+32,2);header[44]=1;}
        auto start=disk.io.writes;
        // An orphan record must never delete a still-named file.
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
        put(name,0);target[2]=0;
        if(!route){
            put(target+4,i);
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
            put(target+4,0);
        }
        put(target+40,get(root+40));
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
        put(target+40,block);OK(c->mount(&h,&v,&info));REQUIRE(disk.io.writes==start);
        OK(drv.v->repair(v,0,&count));REQUIRE(count&&sb[209]==1);
        REQUIRE(!get(sb+1216)&&!get(sb+1112)&&!get(sb+1104)&&!get(target));
        REQUIRE(!(used[i/8]&(1u<<(i%8)))&&(avail[block/8]&(1u<<(block%8))));
        start=disk.io.writes;OK(drv.v->repair(v,0,&count));REQUIRE(!count&&disk.io.writes==start);
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        REQUIRE(c->stat(v,"/frombsd",&entry)==IFS_FS_NOT_FOUND);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        if(!route&&argc>=5){
            FILE*out=std::fopen(argv[4],"wbx");REQUIRE(out);
            REQUIRE(std::fwrite(img,1,disk.image.size(),out)==disk.image.size()&&!std::fclose(out));
        }
    }
    // Fill 12 direct and three indirect data blocks and make a single
    // active segment with a known pair of size records. A later SYNC
    // must cancel an earlier truncate, even if it would discard data.
    const u32 blocksize=get(sb+48);
    REQUIRE(blocksize==16384&&frag==4096);
    for(int trial=0;trial<4;trial++){
        std::memcpy(img,image.data(),image.size());
        auto cg=img+get(sb+12)*frag;
        auto avail=cg+get(cg+96);
        auto mark=[&](u32 f,bool free){
            if(free)avail[f/8]|=1u<<(f%8);
            else avail[f/8]&=~(1u<<(f%8));
        };
        REQUIRE(get(target+8)<=frag);
        if(get(target+40))mark(get(target+40),true);
        u32 next=(get(sb+20)+7)&~3u;
        auto alloc=[&](u8 ch){
            while(next+4<=get(cg+20)){
                u32 at=next;next+=4;
                if((avail[at/8]&(15u<<(at%8)))!=(15u<<(at%8)))continue;
                for(u32 k=0;k<4;k++)mark(at+k,false);
                std::memset(img+at*frag,ch,blocksize);return at;
            }
            std::abort();
        };
        put(target+8,15*blocksize);put(target+104,16*(blocksize/512));
        for(u32 k=0;k<12;k++)put(target+40+4*k,alloc('a'+k));
        const u32 indirect=alloc(0);put(target+88,indirect);
        for(u32 k=0;k<3;k++)put(img+indirect*frag+4*k,alloc('m'+k));
        // Give the controlled segment a distinct epoch.
        sb[1208]^=8;
        for(unsigned j=3;j<128;j++)if(get(inodes+j*128+40)*frag==u64(header-img))
            std::memcpy(inodes+j*128+120,sb+1208,8);
        std::memcpy(header+24,sb+1208,8);
        std::memset(header,0,24);header[16]=3;header[18]=1;
        std::memset(header+64,0,64);
        const u32 limit=trial==0?0:trial==1?blocksize+17:13*blocksize+17;
        put(header+64,6);put(header+68,i);put(header+72,limit);
        put(header+96,trial==2?7:6);put(header+100,i);put(header+104,14*blocksize);
        auto start=disk.io.writes;
        OK(c->mount(&h,&v,&info));REQUIRE(disk.io.writes==start);
        OK(drv.v->repair(v,0,&count));REQUIRE(count);
        u32 expected=trial==2?15*blocksize:limit;
        REQUIRE(get(target+8)==expected);
        if(expected<=12*blocksize)REQUIRE(!get(target+88));
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        std::vector<u8> actual(expected);
        if(expected)OK(c->read(v,"/frombsd",0,actual.data(),expected));
        for(u32 j=0;j<expected;j++)REQUIRE(actual[j]=='a'+j/blocksize);
        OK(drv.v->check(v,0,&count));REQUIRE(!count);
        if(trial==3&&argc==6){
            FILE*out=std::fopen(argv[5],"wbx");REQUIRE(out);
            REQUIRE(std::fwrite(img,1,disk.image.size(),out)==disk.image.size()&&!std::fclose(out));
        }
        OK(c->truncate(v,"/frombsd",expected+64));
        u8 buf[64];OK(c->read(v,"/frombsd",expected,buf,sizeof buf));
        for(auto b:buf)REQUIRE(!b);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    }
    std::puts("Native SUJ truncate, indirect tail, zero-fill and fsync cancellation PASS");
    std::puts("Native SUJ orphan chain, last unlink, cycle, duplicate ownership and retry PASS");
    std::puts("Native SUJ, epoch, sequence, malformed record, link replay and idempotent repair PASS");
}
