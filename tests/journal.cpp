// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
static u32 get(const u8*p){u32 v;std::memcpy(&v,p,4);return v;}
int main(int argc,char**argv){
    REQUIRE(argc>=4&&argc<=7);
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
    // Model rmdir after the parent loses the name, with either an
    // open unlinked directory or all three FreeBSD REMREF records.
    // Include device numbers and inline links that resemble live blocks.
    for(u32 kind:{0040000u,0120000u,0010000u,0140000u,0020000u,0060000u})
    for(u32 chain=0;chain<2;chain++){
        std::memcpy(img,image.data(),image.size());
        auto cg=img+get(sb+12)*frag;
        auto avail=cg+get(cg+96);auto used=cg+get(cg+92);
        auto root=inodes+2*128;
        const u32 off=get(header+48),live=get(root+40);
        auto name=img+live*frag+off;
        REQUIRE(get(name)==i&&off>=24);
        put(name,0);
        if(get(target+40)){
            const u32 old=get(target+40);REQUIRE(get(target+8)<=frag);
            avail[old/8]|=1u<<(old%8);
        }
        put(target,kind|0755);put(target+4,0);
        put(target+8,0);std::memset(target+40,0,60);put(target+104,0);
        sb[1208]^=4;
        for(unsigned j=3;j<128;j++)if(get(inodes+j*128+40)*frag==u64(header-img))
            std::memcpy(inodes+j*128+120,sb+1208,8);
        std::memcpy(header+24,sb+1208,8);
        std::memset(header,0,24);header[16]=1;header[18]=1;
        auto rem=[&](u32 pos,u32 child,u32 parent,u32 old,u32 type,u32 loc){
            auto rec=header+pos;
            std::memset(rec,0,32);put(rec,2);put(rec+4,child);put(rec+8,parent);
            put(rec+12,old|((type|0755)<<16));put(rec+16,loc);
        };
        rem(32,i,2,kind==0040000?2:1,kind,off);
        if(chain)put(sb+1216,i);
        put(sb+1112,1);
        auto writes=disk.io.writes;
        u32 block=0;
        if(kind==0040000){
            block=get(sb+20)+1;
            while(block<get(cg+20)&&!(avail[block/8]&(1u<<(block%8))))++block;
            REQUIRE(block<get(cg+20));
            avail[block/8]&=~(1u<<(block%8));
            put(target+40,block);put(target+104,frag/512);put(target+8,512);
            put(sb+1104,frag/512);
            auto folder=img+block*frag;
            std::memset(folder,0,512);std::memcpy(folder,img+live*frag,24);
            put(folder,i);folder[16]=244;folder[17]=1;
            if(!chain){
                target[2]=2;put(target+4,1); // on-disk directory depth
                root[2]++;header[16]=3;
                rem(64,i,i,1,0040000,0);
                rem(96,2,i,root[2],0040000,12);
                header[16]=2;
                REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==writes);
                header[16]=3;
            }
            put(folder+12,i);
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==writes);
            put(folder+12,2);
            folder[16]=12;folder[17]=0;
            std::memcpy(folder+24,img+live*frag+24,16);
            folder[28]=232;folder[29]=1;
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==writes);
            folder[16]=244;folder[17]=1;std::memset(folder+24,0,16);
        }else if(kind==0120000||kind==0020000||kind==0060000){
            put(target+40,live);
            if(kind==0120000)put(target+8,4);
        }
        OK(c->mount(&h,&v,&info));REQUIRE(disk.io.writes==writes);
        OK(drv.v->repair(v,0,&count));REQUIRE(count&&!get(target));
        REQUIRE(!(used[i/8]&(1u<<(i%8)))&&!(avail[live/8]&(1u<<(live%8))));
        if(block)REQUIRE(avail[block/8]&(1u<<(block%8)));
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
        REQUIRE(c->stat(v,"/frombsd",&entry)==IFS_FS_NOT_FOUND);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        if(block&&!chain&&argc>=7){
            FILE*out=std::fopen(argv[6],"wbx");REQUIRE(out);
            REQUIRE(std::fwrite(img,1,disk.image.size(),out)==disk.image.size()&&!std::fclose(out));
        }
    }
    std::puts("SUJ empty directory, three rmdir references, device, FIFO, socket and symlink recovery PASS");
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
        // An allocation grew from one fragment to a whole block but
        // the new pointer was never installed. A shorter record must
        // not authorise reclaiming a neighbouring unrecorded fragment.
        auto unreferenced=alloc('x');
        header[16]=4;std::memset(header+128,0,32);
        put(header+128,3);put(header+132,i);put(header+136,unreferenced);
        put(header+144,15);put(header+152,3|(1u<<16));
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
        put(header+152,4|(5u<<16));
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
        put(header+152,4|(1u<<16));
        // A single FREEBLK can retire a whole detached indirect
        // tree. Allocate a separate branch of each native depth.
        const u32 depth=trial%3+1;
        u32 pages[4]{};u64 span=blocksize/4,base=12;
        pages[0]=alloc(0);
        for(u32 level=1;level<=depth;level++){
            pages[level]=alloc(level==depth?'t':0);
            put(img+pages[level-1]*frag+20,pages[level]);
            if(level<depth){base+=span;span*=blocksize/4;}
        }
        header[16]=5;auto tree=header+160;
        std::memset(tree,0,32);put(tree,4);put(tree+4,i);put(tree+8,pages[0]);
        const u64 key=0-base-(depth-1);
        std::memcpy(tree+16,&key,8);put(tree+24,4);
        // Neither an uninitialised NEWBLK nor a cycle is evidence.
        put(tree,3);REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
        put(tree,4);put(img+pages[0]*frag+20,pages[0]);
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
        put(img+pages[0]*frag+20,pages[1]);
        // A later allocation prevents the old root from being followed.
        header[16]=6;std::memcpy(tree+32,tree,32);put(tree+32,3);
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
        header[16]=5;
        OK(c->mount(&h,&v,&info));REQUIRE(disk.io.writes==start);
        OK(drv.v->repair(v,0,&count));REQUIRE(count);
        for(u32 k=0;k<4;k++)REQUIRE(avail[(unreferenced+k)/8]&(1u<<((unreferenced+k)%8)));
        for(u32 level=0;level<=depth;level++)for(u32 k=0;k<4;k++){
            const auto block=pages[level]+k;
            REQUIRE(avail[block/8]&(1u<<(block%8)));
        }
        u32 expected=trial==2?15*blocksize:limit;
        REQUIRE(get(target+8)==expected);
        if(expected<=12*blocksize)REQUIRE(!get(target+88));
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        std::vector<u8> actual(expected);
        if(expected)OK(c->read(v,"/frombsd",0,actual.data(),expected));
        for(u32 j=0;j<expected;j++)REQUIRE(actual[j]=='a'+j/blocksize);
        OK(drv.v->check(v,0,&count));REQUIRE(!count);
        if(trial==3&&argc>=6){
            FILE*out=std::fopen(argv[5],"wbx");REQUIRE(out);
            REQUIRE(std::fwrite(img,1,disk.image.size(),out)==disk.image.size()&&!std::fclose(out));
        }
        OK(c->truncate(v,"/frombsd",expected+64));
        u8 buf[64];OK(c->read(v,"/frombsd",expected,buf,sizeof buf));
        for(auto b:buf)REQUIRE(!b);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    }
    std::puts("Native SUJ detached indirect trees, fragment growth, truncate, indirect tail, zero-fill and fsync cancellation PASS");
    std::puts("Native SUJ orphan chain, last unlink, cycle, duplicate ownership and retry PASS");
    std::puts("Native SUJ, epoch, sequence, malformed record, link replay and idempotent repair PASS");
}
