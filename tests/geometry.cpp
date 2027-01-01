// SPDX-License-Identifier: GPL-3.0-or-later
#include "geometry.hpp"
// Old FreeBSD directory entries carry no type byte. A lost directory
// type needs evidence from the parent and an independently intact child.
static void old_salvage(Driver&d,const Disk&seed,u32 order,u32 sector){
    Disk disk(sector,seed.image.size());disk.image=seed.image;
    auto c=d.c;auto rw=disk.host(),ro=disk.host(true),repair=rw;
    repair.options_format_id="ufs1";repair.options_data="salvage";repair.options_bytes=7;
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(c->mount(&rw,&v,&info));
    OK(c->create(v,"/tree",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/tree/child",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/tree/child/value",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/tree/child/value",0,"survived",8));OK(c->unmount(v));
    auto word=[&](u64 at,u32 len=4){
        REQUIRE(at+len<=disk.image.size());
        u32 x=0;for(u32 j=0;j<len;j++)x=256*x+disk.image[at+(order==1?len-j-1:j)];
        return x;
    };
    const u64 table=4096ull*word(8192+16);
    auto inode=[&](u32 n){return table+128ull*n;};
    auto data=[&](u32 n){return 4096ull*word(inode(n)+40);};
    auto find=[&](u32 n,const char*name){
        const u64 start=data(n);
        for(u64 at=start;at<start+512;){
            const auto len=word(at+6,2),size=word(at+4,2);
            REQUIRE(size>=8&&at+size<=start+512);
            if(word(at)&&len==std::strlen(name)&&!std::memcmp(disk.image.data()+at+8,name,len))return at;
            at+=size;
        }
        REQUIRE(false);return u64(0);
    };
    const u64 forward=find(2,"tree");const u32 tree=word(forward);
    const u64 down=find(tree,"child");const u32 child=word(down);
    const u64 root=data(2),mid=data(tree),leaf=data(child);
    const u32 shift=order==1?1:0;
    auto erase=[&](u32 n){
        REQUIRE((word(inode(n),2)&0170000)==0040000);
        disk.image[inode(n)+shift]&=15;
    };
    const auto root_mode=word(inode(2),2),tree_mode=word(inode(tree),2);
    erase(2);erase(tree);disk.image[8192+209]=0;
    const auto bad=disk.image;const auto before=disk.io.writes;
    auto refuse=[&](){
        REQUIRE(c->mount(&repair,&v,&info)!=0&&!v&&!disk.allocated&&disk.io.writes==before);
        disk.image=bad;
    };
    for(auto at:{root,mid,leaf}){
        for(auto delta:{0u,6u,7u,12u,18u,19u,21u}){
            disk.image[at+delta]^=1;refuse();
        }
    }
    erase(child);refuse();
    disk.image[inode(tree)+2+1-shift]^=1;refuse();
    for(auto at:{forward,down}){
        std::memset(disk.image.data()+at,0,4);refuse();
    }
    REQUIRE(c->mount(&rw,&v,&info)!=0&&!v);
    OK(c->mount(&repair,&v,&info));u64 fixed=0;
    disk.image[leaf+12]^=1;
    REQUIRE(d.v->repair(v,0,&fixed)!=0&&!fixed&&disk.io.writes==before);
    disk.image[leaf+12]^=1;
    OK(d.v->repair(v,0,&fixed));REQUIRE(fixed);OK(c->unmount(v));
    const u64 steps=fixed;
    auto check=[&](){
        REQUIRE(word(inode(2),2)==root_mode&&word(inode(tree),2)==tree_mode);
        OK(c->mount(&ro,&v,&info));
        char bytes[8];OK(c->read(v,"/tree/child/value",0,bytes,8));REQUIRE(!std::memcmp(bytes,"survived",8));
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));
        const auto writes=disk.io.writes;
        OK(c->mount(&repair,&v,&info));OK(d.v->repair(v,0,&fixed));OK(c->unmount(v));
        REQUIRE(!fixed&&!disk.allocated&&disk.io.writes==writes);
    };
    check();
    for(bool flush:{false,true})for(u64 k=1;k<=steps;k++){
        disk.image=bad;OK(c->mount(&repair,&v,&info));
        if(flush)disk.fail_flush=disk.io.flushes+k;else disk.fail_write=disk.io.writes+k;
        REQUIRE(d.v->repair(v,0,&fixed)==IFS_FS_IO_ERROR&&!fixed);
        REQUIRE(c->unmount(v)==IFS_FS_IO_ERROR&&!disk.allocated);
        disk.fail_write=disk.fail_flush=0;
        OK(c->mount(&repair,&v,&info));OK(d.v->repair(v,0,&fixed));OK(c->unmount(v));check();
    }
    std::printf("Old UFS1 directory type order %u sector %u, 25 contradictory layouts, stale plan, %llu cold retries PASS\n",
                order,sector,(unsigned long long)(steps*2));
}
// FreeBSD stores a 16-bit directory name length when the on-disk
// symlink limit is zero. Shorter positive limits still use typed names.
static void link_geometry(Driver&d,u32 order){
    auto c=d.c;
    auto meta=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    for(u32 flags:{0u,2u,10u})for(u32 threshold=0;threshold<=60;threshold++){
        Disk disk(order==1?512:4096,32ull<<20);auto rw=disk.host(),ro=disk.host(true),h=rw;
        h.options_format_id="ufs1";
        h.options_data="newfs=16384/4096";h.options_bytes=std::strlen((const char*)h.options_data);
        if(!threshold)for(u32 invalid:{8u,0x110u,0x112u,0x11au,0x80000000u}){
            REQUIRE(d.v->format(&h,order,"INVALID",invalid)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
        }
        OK(d.v->format(&h,order,"LINKS",flags));
        auto word=[&](u64 at){
            u32 n=0;for(u32 j=0;j<4;j++)n=n*256+disk.image[at+(order==1?3-j:j)];return n;
        };
        const auto header=8192u;
        // Current FreeBSD requires 60 in newly formatted superblocks.
        // Construct the older layout independently on offline media.
        REQUIRE(word(header+1320)==60&&word(header+44)==1);
        const u64 inodes=4096ull*word(header+16),root=4096ull*word(inodes+256+40);
        const u64 backup=4096ull*word(header+8);
        REQUIRE(word(backup+1320)==60);
        const u32 byte=order==1?0:3;
        disk.image[header+1320+byte]=disk.image[backup+1320+byte]=threshold;
        if(!threshold){
            for(u32 pos=0;pos<512;){
                auto p=disk.image.data()+root+pos;
                const u32 rec=order==1?p[4]+256*p[5]:p[5]+256*p[4];
                REQUIRE(rec>=12&&rec<=512-pos);
                const u8 length=p[7];p[6]=order==1?length:0;p[7]=order==1?0:length;
                pos+=rec;
            }
        }
        REQUIRE(disk.image[root+6]==(threshold?4:order==1?1:0));
        REQUIRE(disk.image[root+7]==(!threshold&&order==1?0:1));
        Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
        OK(c->mount(&rw,&v,&info));
        OK(c->create(v,"/folder",IFS_FS_ENTRY_DIRECTORY));
        OK(c->create(v,"/folder/value",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/folder/value",0,"link",4));
        OK(meta->symlink(v,"/resolve","folder/value"));
        OK(meta->symlink(v,"/folder/relative","../resolve"));
        OK(meta->symlink(v,"/loop","loop"));
        OK(meta->symlink(v,"/alias","/folder"));
        for(u32 i=0;i<3;i++){
            const u32 size=threshold>1?threshold-1+i:1+i;
            char value[80];std::memset(value,'A'+i,size);value[size]=0;
            OK(meta->symlink(v,"/pending",value));
            OK(c->rename(v,"/pending","/folder/moved"));
            OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
            u32 got=0;char bytes[96];
            OK(meta->readlink(v,"/folder/moved",bytes,sizeof bytes,&got));
            REQUIRE(got==size&&!std::strcmp(value,bytes));
            OK(c->read(v,"/resolve",0,bytes,4));REQUIRE(!std::memcmp(bytes,"link",4));
            OK(c->read(v,"/alias/relative",0,bytes,4));REQUIRE(!std::memcmp(bytes,"link",4));
            REQUIRE(c->read(v,"/loop",0,bytes,1)==IFS_FS_INVALID);
            u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
            OK(c->unmount(v));OK(c->mount(&rw,&v,&info));
            OK(c->remove(v,"/folder/moved"));
        }
        OK(c->remove(v,"/loop"));OK(c->remove(v,"/folder/relative"));OK(c->remove(v,"/alias"));
        OK(c->remove(v,"/resolve"));OK(c->remove(v,"/folder/value"));OK(c->remove(v,"/folder"));
        OK(c->unmount(v));OK(c->mount(&rw,&v,&info));
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));
        if(!flags&&!threshold)for(u32 sector:{512u,4096u})old_salvage(d,disk,order,sector);
        const auto writes=disk.io.writes;
        disk.image[header+1320+(order==1?0:3)]=61;
        REQUIRE(c->mount(&rw,&v,&info)!=0&&!v&&writes==disk.io.writes&&!disk.allocated);
    }
    std::printf("UFS1 order %u, 183 link geometries, 549 boundary edits and 183 invalid limits PASS\n",order);
}
int main(int argc,char**argv){
    REQUIRE(argc==2||argc==3);
    Driver d(argv[1],"ufs1");geometry(d,1,argc==3?argv[2]:nullptr);geometry(d,2);
    link_geometry(d,1);link_geometry(d,2);
}
