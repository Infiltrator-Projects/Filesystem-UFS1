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
    // Match an observed FreeBSD return where the root kept a full block
    // count after its empty directory padding was freed. Use an aligned
    // free run for this separate trial, then restore the exact guest image.
    auto root_inode=inodes+256;
    const auto root_block=get(root_inode+40),block_bytes=get(sb+48);
    auto root_data=img+u64(root_block)*frag;
    if(get(root_inode+8)==1024&&frag==4096&&block_bytes==16384&&
       !std::memcmp(root_data+520,".sujournal",11)&&root_data[517]==2){
        auto cg=img+get(sb+12)*frag;
        auto avail=cg+get(cg+96);
        u32 spare=0;
        for(u32 k=4;k+4<get(cg+20);k+=4)if(((avail[k/8]>>(k%8))&15)==15){spare=k;break;}
        REQUIRE(spare&&root_block<get(cg+20));
        auto clone=img+u64(spare)*frag;
        std::memcpy(clone,root_data,1024);std::memset(clone+1024,0,block_bytes-1024);
        for(u32 pos=1024;pos<block_bytes;pos+=512)clone[pos+5]=2;
        avail[root_block/8]|=1u<<(root_block%8);avail[spare/8]&=~(1u<<(spare%8));
        std::memcpy(root_inode+40,&spare,4);
        const u32 stale=block_bytes/512;std::memcpy(root_inode+104,&stale,4);
        for(auto p:{root_inode+104,clone+1024,clone+frag+5,clone+block_bytes-1}){
            *p^=1;REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&!disk.io.writes);*p^=1;
        }
        OK(c->mount(&h,&v,&info));
        u64 repairs=0;OK(drv.v->repair(v,0,&repairs));REQUIRE(repairs&&get(root_inode+104)==frag/512);
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));OK(drv.v->check(v,0,&repairs));REQUIRE(!repairs);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        std::memcpy(img,image.data(),image.size());disk.io={};
        std::puts("SUJ root sector count, four contradictory states and cold repair PASS");
    }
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
    // Keep the FreeBSD ADDREF at the start of the live sequence.
    // Any later asynchronous write beyond a gap must be ignored,
    // including one with a valid but destructive truncate record.
    for(int trial=0;trial<9;trial++){
        std::memcpy(img,image.data(),image.size());
        target[2]=0;
        auto segment=[&](u32 sector,u32 seq,u32 oldest,u32 blocks){
            auto p=header+sector*512;
            if(sector)std::memcpy(p,header,512);
            put(p,seq);put(p+8,oldest);p[18]=blocks;
            return p;
        };
        segment(0,10,10,1);
        auto later=segment(3,12,10,1);
        put(later+32,6);std::memset(later+40,0,24);
        if(trial==0)segment(1,11,10,2); // Missing second sector.
        if(trial==1)put(later+32,0xdead); // Payload after gap.
        if(trial==2){ // Wrap around to a complete two-sector segment.
            segment(6,9,9,2);segment(7,9,9,2);
            put(header+8,9);put(later+8,9);
        }
        if(trial==3)segment(1,10,10,1); // Duplicate live number.
        if(trial==4)put(later+8,11); // Oldest complete segment missing.
        if(trial==5){segment(1,11,10,2);segment(2,11,10,2)[16]=2;}
        if(trial==6){put(later+32,0xdead);segment(1,11,10,1);}
        if(trial==7){segment(1,13,10,1);segment(2,11,10,1);}
        if(trial==8){ // The torn tail cannot expire the first record.
            segment(4,13,13,2);
        }
        const auto before=disk.io.writes;
        if(trial>=3&&trial<=7){
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&before==disk.io.writes&&!disk.allocated);
            continue;
        }
        OK(c->mount(&h,&v,&info));REQUIRE(before==disk.io.writes);
        OK(drv.v->repair(v,0,&count));REQUIRE(count&&target[2]==1);
        REQUIRE(get(target+8)==get(image.data()+(target-img)+8));
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        const auto after=disk.io.writes;
        OK(drv.v->repair(v,0,&count));REQUIRE(!count&&after==disk.io.writes);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    }
    std::puts("SUJ torn tail, asynchronous gap, sequence wrap, missing oldest and repeated headers PASS");
    for(unsigned route=0;route<3;route++){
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
        put(name,0);target[2]=route==2?1:0;
        if(route==2){
            auto off=get(header+48);
            put(header+48,12); // ".." cannot prove a file unlink.
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
            put(header+48,off);target[2]=2;
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
            target[2]=1;
        }
        if(!route){
            put(target+4,i);
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
            put(target+4,0);
        }
        put(target+40,get(root+40));
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
        put(target+40,block);OK(c->mount(&h,&v,&info));REQUIRE(disk.io.writes==start);
        const auto pending=disk.image;
        // The generation participates in the staged correction. It
        // cannot change between discovery and final publication.
        target[108]^=1;REQUIRE(drv.v->repair(v,0,&count)!=0&&!count&&disk.io.writes==start);
        target[108]^=1;
        disk.io={};OK(drv.v->repair(v,0,&count));REQUIRE(count&&sb[209]==1);
        const auto cost=disk.io;
        REQUIRE(cost.writes&&cost.flushes);
        REQUIRE(!get(sb+1216)&&!get(sb+1112)&&!get(sb+1104)&&!get(target));
        REQUIRE(!(used[i/8]&(1u<<(i%8)))&&(avail[block/8]&(1u<<(block%8))));
        start=disk.io.writes;OK(drv.v->repair(v,0,&count));REQUIRE(!count&&disk.io.writes==start);
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        REQUIRE(c->stat(v,"/frombsd",&entry)==IFS_FS_NOT_FOUND);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        const auto final_image=disk.image;
        for(u32 mode=0;mode<3;mode++)for(u64 k=1;k<=(mode==2?cost.flushes:cost.writes);k++){
            std::memcpy(img,pending.data(),pending.size());auto trial=h;
            if(mode==1)trial.write_at=[](void*context,u64 pos,const void*data,u32 n){
                auto&d=*(Disk*)context;REQUIRE(d.valid(pos,n));
                const bool stop=++d.io.writes==d.fail_write;
                std::memcpy(d.image.data()+pos,data,stop?n/2:n);return stop?-1:0;
            };
            OK(c->mount(&trial,&v,&info));disk.io={};
            (mode==2?disk.fail_flush:disk.fail_write)=k;
            REQUIRE(drv.v->repair(v,0,&count)==IFS_FS_IO_ERROR&&!count);
            disk.fail_flush=disk.fail_write=0;OK(c->unmount(v));
            REQUIRE(disk.image==pending&&!disk.allocated);
            OK(c->mount(&h,&v,&info));OK(drv.v->repair(v,0,&count));REQUIRE(count);
            OK(c->unmount(v));REQUIRE(!disk.allocated&&disk.image==final_image);
        }
        std::printf("SUJ unlink route %u, generation conflict and %llu byte-exact cold retries PASS\n",
            route,(unsigned long long)(2*cost.writes+cost.flushes));
        if(!route&&argc>=5){
            FILE*out=std::fopen(argv[4],"wbx");REQUIRE(out);
            REQUIRE(std::fwrite(img,1,disk.image.size(),out)==disk.image.size()&&!std::fclose(out));
        }
    }
    // Model rmdir after the parent loses the name, with either an
    // open unlinked directory or all three FreeBSD REMREF records.
    // Include device numbers and inline links that resemble live blocks.
    for(u32 kind:{0040000u,0120000u,0010000u,0140000u,0020000u,0060000u})
    for(u32 chain=0;chain<(kind==0040000?4u:2u);chain++){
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
        if(chain==1)put(sb+1216,i);
        put(sb+1112,1);
        auto writes=disk.io.writes;
        u32 block=0,child=0;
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
            if(chain!=1){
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
            if(chain>=2){
                // The directory name vanished before the last child
                // unlink. In one case another hard link is still live.
                child=i+1;
                while(child<get(sb+184)&&(used[child/8]&(1u<<(child%8))))++child;
                REQUIRE(child<get(sb+184));
                used[child/8]|=1u<<(child%8);
                auto p=inodes+128*child;std::memset(p,0,128);
                put(p,0100644);p[2]=chain-1;
                if(chain==3){put(name,child);name[6]=8;}
                else put(sb+1112,2);
                folder[16]=12;folder[17]=0;put(folder+24,child);
                folder[28]=232;folder[29]=1;folder[30]=8;folder[31]=1;folder[32]='x';
                REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==writes);
                header[16]=4;
                rem(128,child,i,chain-1,0100000,28);
                REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==writes);
                put(header+144,24);
            }
        }else if(kind==0120000||kind==0020000||kind==0060000){
            put(target+40,live);
            if(kind==0120000)put(target+8,4);
        }
        OK(c->mount(&h,&v,&info));REQUIRE(disk.io.writes==writes);
        OK(drv.v->repair(v,0,&count));REQUIRE(count&&!get(target));
        REQUIRE(!(used[i/8]&(1u<<(i%8)))&&!(avail[live/8]&(1u<<(live%8))));
        if(block)REQUIRE(avail[block/8]&(1u<<(block%8)));
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
        if(chain==3){
            OK(c->stat(v,"/frombsd",&entry));
            REQUIRE(entry.type==IFS_FS_ENTRY_FILE&&inodes[128*child+2]==1);
        }else{
            REQUIRE(c->stat(v,"/frombsd",&entry)==IFS_FS_NOT_FOUND);
            if(child)REQUIRE(!get(inodes+128*child)&&!(used[child/8]&(1u<<(child%8))));
        }
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        if(block&&chain==0&&argc>=7){
            FILE*out=std::fopen(argv[6],"wbx");REQUIRE(out);
            REQUIRE(std::fwrite(img,1,disk.image.size(),out)==disk.image.size()&&!std::fclose(out));
        }
    }
    std::puts("SUJ directory removal, detached children, retained hard links, device, FIFO, socket and symlink recovery PASS");
    // Fill 12 direct and three indirect data blocks and make a single
    // active segment with a known pair of size records. A later SYNC
    // must cancel an earlier truncate, even if it would discard data.
    const u32 blocksize=get(sb+48);
    REQUIRE(blocksize==16384&&frag==4096);
    for(int trial=0;trial<7;trial++){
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
        if(trial>=4){
            // The final pointer was cleared before di_blocks changed.
            // Also remove the block at the new EOF in the sparse case.
            const u32 dropped=trial==4?14:13;
            auto ptr=img+indirect*frag+4*(dropped-12);
            const auto address=get(ptr);
            put(ptr,0);
            auto record=header+192;
            std::memset(record,0,32);put(record,4);put(record+4,i);
            put(record+8,address);put(record+16,dropped);put(record+24,4);
            header[16]=6;
            put(target+104,19*(blocksize/512)); // Unexplained discrepancy.
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==start);
            put(target+104,(trial==6?14:16)*(blocksize/512));
        }
        OK(c->mount(&h,&v,&info));REQUIRE(disk.io.writes==start);
        OK(drv.v->repair(v,0,&count));REQUIRE(count);
        for(u32 k=0;k<4;k++)REQUIRE(avail[(unreferenced+k)/8]&(1u<<((unreferenced+k)%8)));
        for(u32 level=0;level<=depth;level++)for(u32 k=0;k<4;k++){
            const auto block=pages[level]+k;
            REQUIRE(avail[block/8]&(1u<<(block%8)));
        }
        u32 expected=trial==2?15*blocksize:trial>=5?13*blocksize:limit;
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
    std::puts("Native SUJ partial truncation, stale sector and link counts, orphan chain, last unlink and retry PASS");
    std::puts("Native SUJ, epoch, sequence, malformed record, link replay and idempotent repair PASS");
}
