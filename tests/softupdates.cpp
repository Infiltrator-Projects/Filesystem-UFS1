// SPDX-License-Identifier: GPL-3.0-or-later
// Exchanges aligned and partial-block images with FreeBSD.
#include "host.hpp"
#include <sys/stat.h>
static constexpr const char* journal="/.sujournal";
static void image_io(const char*path,Disk&disk,bool create){
    if(!create){
        struct stat st{};
        REQUIRE(!lstat(path,&st)&&S_ISREG(st.st_mode)&&u64(st.st_size)==disk.image.size());
    }
    auto f=std::fopen(path,create?"wbx":"rb");REQUIRE(f);
    auto data=disk.image.data();auto n=disk.image.size();
    REQUIRE((create?std::fwrite(data,1,n,f):std::fread(data,1,n,f))==n);
    REQUIRE(!std::fclose(f));
}
int main(int argc,char**argv){
    REQUIRE(argc==7);
    Driver drv(argv[1],"ufs1");
    const bool tail=!std::strcmp(argv[5],"tail")||std::strstr(argv[5],"tail-");
    Disk disk(std::atoi(argv[2]),(64ull<<20)+(tail?12800:0));
    const bool trim=!std::strcmp(argv[5],"trim")||std::strstr(argv[5],"trim-");
    u32 flags=std::atoi(argv[3]);const bool suj=flags==10;
    bool create=!std::strcmp(argv[4],"create");REQUIRE(create||!std::strcmp(argv[4],"returned"));
    auto c=drv.c;auto h=disk.host();auto ro=disk.host(true);
    const auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(drv.api,IFS_FS_GROUP_METADATA);
    REQUIRE(m&&m->hardlink);
    if(create){
        REQUIRE(drv.v->format(&h,1,"NO",8)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
        if(tail)std::memset(disk.image.data()+disk.image.size()-512,0xad,512);
        REQUIRE(drv.v->format(&h,1,"NO",0x408)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
        OK(drv.v->format(&h,1,"SOFT",flags|(trim?0x400:0)));
    }else image_io(argv[5],disk,false);
    std::vector<u8> saved(disk.image.end()-512,disk.image.end());
    if(!create){
        h.options_format_id="ufs1";h.options_data="rename_replace";
        h.options_bytes=sizeof("rename_replace")-1;
    }
    auto sb=disk.image.data()+8192;REQUIRE((sb[1312]&10)==flags&&sb[209]==1);
    if(trim)REQUIRE(sb[1313]&4);
    for(u32 ratio:{1u,2u,8u}){
        char key[16];std::snprintf(key,sizeof key,"-frag%u-",ratio);
        if(std::strstr(argv[5],key)){
            u32 shape[3]{};std::memcpy(shape,sb+48,sizeof shape);
            REQUIRE(shape[0]==8192&&shape[1]==8192/ratio&&shape[2]==ratio);
        }
    }
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    auto before=disk.io.writes;
    // Without an eligible mount epoch, a dirty journal cannot be replayed.
    u8 epoch[8];std::memcpy(epoch,sb+1208,8);std::memset(sb+1208,0,8);
    sb[209]=0;
    REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==before);
    sb[209]=1;std::memcpy(sb+1208,epoch,8);
    sb[1216]=1;
    REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==before);
    sb[1216]=0;
    if(std::strstr(argv[5],"large-")){
        REQUIRE(sb[48]==0&&sb[49]==0&&sb[50]==1&&sb[51]==0);
        auto alternate=disk.image.data()+65536;
        // Neither a random location nor inconsistent structural fields
        // are permitted, even for the 64 KiB native first copy.
        for(int k:{992,52,144}){
            alternate[k]^=1;
            REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==before);
            alternate[k]^=1;
        }
    }
    OK(c->mount(&h,&v,&info));u64 errors=1;OK(drv.v->check(v,0,&errors));REQUIRE(!errors);
    std::vector<u8> original;
    char buf[16]{};
    if(!create){
        OK(c->read(v,"/frombsd",0,buf,7));REQUIRE(!std::memcmp(buf,"FreeBSD",7));
        OK(c->read(v,"/locked",0,buf,4));REQUIRE(!std::memcmp(buf,"keep",4));
        REQUIRE(c->remove(v,"/locked")!=0&&c->write(v,"/locked",0,"x",1)!=0);
        REQUIRE(c->rename(v,"/locked","/unlocked")!=0);
        Entry e{};e.structure_bytes=sizeof e;OK(c->stat(v,"/pipe",&e));REQUIRE(e.type==IFS_FS_ENTRY_FIFO);
    }
    if(suj){
        Entry e{};e.structure_bytes=sizeof e;OK(c->stat(v,journal,&e));
        REQUIRE(e.size_bytes>=(4u<<20)&&e.size_bytes<=disk.image.size());
        original.resize(e.size_bytes);OK(c->read(v,journal,0,original.data(),original.size()));
        before=disk.io.writes;
        IfsFsMetadataV2 meta{};meta.structure_bytes=sizeof meta;
        OK(m->get(v,journal,&meta));REQUIRE((meta.attributes&0x120000)==0x120000);
        meta.mask=IFS_FS_METADATA_MODE;meta.mode=0644;
        REQUIRE(m->set(v,journal,&meta)!=0&&m->hardlink(v,journal,"/bad")!=0);
        REQUIRE(c->write(v,journal,0,"x",1)!=0&&c->truncate(v,journal,1)!=0);
        REQUIRE(c->remove(v,journal)!=0&&c->rename(v,journal,"/bad")!=0);
        void*plan=nullptr;REQUIRE(drv.df->plan(v,journal,10,&plan)!=0&&!plan);
        REQUIRE(disk.io.writes==before);
    }
    if(!create){
        OK(c->create(v,"/fifo",IFS_FS_ENTRY_FIFO));
        OK(c->create(v,"/special",IFS_FS_ENTRY_CHAR_DEVICE));
        IfsFsDeviceNumberV2 num{42,7};
        OK(m->set_xattr(v,"/special",IFS_FS_DEVICE_PROPERTY,&num,sizeof num,0));
        OK(m->hardlink(v,"/fifo","/fifo2"));
        OK(c->create(v,"/protected",IFS_FS_ENTRY_FILE));
        IfsFsMetadataV2 meta{};meta.structure_bytes=sizeof meta;
        meta.mask=IFS_FS_METADATA_ATTRIBUTES;meta.attributes=2;
        OK(m->set(v,"/protected",&meta));
        before=disk.io.writes;
        REQUIRE(c->rename(v,"/source","/protected")==IFS_FS_ACCESS);
        REQUIRE(c->rename(v,"/source","/target")==IFS_FS_ACCESS);
        REQUIRE(c->write(v,"/append",0,"x",1)==IFS_FS_ACCESS);
        REQUIRE(c->truncate(v,"/append",0)==IFS_FS_ACCESS);
        REQUIRE(c->remove(v,"/append")==IFS_FS_ACCESS&&disk.io.writes==before);
        OK(c->write(v,"/append",6,"-tail",5));
        meta.attributes=0;OK(m->set(v,"/target",&meta));
        OK(c->rename(v,"/source","/target"));
        meta.attributes=0x9f81;OK(m->set(v,"/target",&meta));
        OK(c->create(v,"/clock",IFS_FS_ENTRY_FILE));
        meta.mask=IFS_FS_METADATA_MODIFIED;meta.modified_ns=4294967295999999999LL;
        OK(m->set(v,"/clock",&meta));
        OK(m->get(v,"/clock",&meta));REQUIRE(meta.modified_ns==4294967295999999999LL);
        before=disk.io.writes;
        REQUIRE(drv.v->check(v,1,&errors)==IFS_FS_CORRUPT&&errors==1&&before==disk.io.writes);
        OK(drv.v->repair(v,1,&errors));REQUIRE(errors==1);
        OK(m->get(v,"/clock",&meta));
        REQUIRE(meta.modified_ns>0&&meta.modified_ns%1000000000==999999999&&
                meta.modified_ns/1000000000==meta.changed_ns/1000000000);
        OK(drv.v->check(v,1,&errors));REQUIRE(!errors);
        std::puts("FreeBSD flags, protected replacement, append and 2106 mtime normalization staged");
    }
    auto path=create?"/initial":"/edited";
    OK(c->create(v,path,IFS_FS_ENTRY_FILE));OK(c->write(v,path,0,"checked",7));
    void*plan=nullptr;u64 moved=0;
    OK(drv.df->plan(v,"/",10,&plan));OK(drv.df->execute(v,plan,&moved));REQUIRE(moved>=7);
    OK(drv.df->verify(v,plan));drv.df->release_plan(v,plan);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    if(trim)REQUIRE(sb[1313]&4);
    OK(c->read(v,path,0,buf,7));REQUIRE(!std::memcmp(buf,"checked",7));
    if(suj){
        std::vector<u8> actual(original.size());
        OK(c->read(v,journal,0,actual.data(),actual.size()));REQUIRE(actual==original);
    }
    OK(drv.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(!suj){
        // Interrupt a plain soft-updates mount after a name was
        // removed but before its parent count and the allocation
        // bitmap were reduced. Use an actual free fragment.
        auto get=[](u8*p){u32 x;std::memcpy(&x,p,4);return x;};
        auto put=[](u8*p,u32 x){std::memcpy(p,&x,4);};
        const u32 F=get(sb+52);
        auto cg=disk.image.data()+get(sb+12)*F;
        auto inode=disk.image.data()+get(sb+16)*F+256;
        auto map=cg+get(cg+96);
        u32 f=get(sb+20)+1;
        while(f<get(cg+20)&&!(map[f/8]&(1u<<(f%8))))++f;
        REQUIRE(f<get(cg+20)&&inode[2]>1&&inode[2]<250);
        map[f/8]&=~(1u<<(f%8));sb[209]=0;
        if(!get(sb+1208))put(sb+1208,get(sb+1072));
        const u8 links=inode[2];++inode[2];
        before=disk.io.writes;
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&before==disk.io.writes);
        put(sb+1104,F/512);inode[2]=links-1;
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&before==disk.io.writes);
        inode[2]=links+1;
        auto used=cg+get(cg+92);
        u32 orphan=3;
        while(orphan<get(sb+184)&&(used[orphan/8]&(1u<<(orphan%8))))++orphan;
        REQUIRE(orphan<get(sb+184));
        auto detached=inode+(orphan-2)*128;
        std::memset(detached,0,128);put(detached,0100644);
        used[orphan/8]|=1u<<(orphan%8);
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&before==disk.io.writes);
        put(sb+1112,1);detached[2]=1;
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&before==disk.io.writes);
        detached[2]=0;
        OK(c->mount(&h,&v,&info));
        REQUIRE(before==disk.io.writes);
        REQUIRE(c->write(v,path,0,"x",1)==IFS_FS_BUSY);
        map[f/8]|=1u<<(f%8);
        REQUIRE(drv.v->repair(v,0,&errors)!=0&&before==disk.io.writes);
        map[f/8]&=~(1u<<(f%8));
        OK(drv.v->repair(v,0,&errors));REQUIRE(errors&&inode[2]==links);
        REQUIRE((map[f/8]&(1u<<(f%8)))&&sb[209]==1&&!get(sb+1104));
        REQUIRE(!(used[orphan/8]&(1u<<(orphan%8)))&&!get(detached)&&!get(sb+1112));
        before=disk.io.writes;
        OK(drv.v->repair(v,0,&errors));REQUIRE(!errors&&before==disk.io.writes);
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
        OK(c->read(v,path,0,buf,7));REQUIRE(!std::memcmp(buf,"checked",7));
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        std::puts("Plain soft updates pending free, excess links, changed map and retry PASS");
        if(!create){
            // Recover a removed, empty directory before handing the
            // image back to FreeBSD. Keep the parent's old link count.
            OK(c->mount(&h,&v,&info));OK(c->create(v,"/pending-dir",IFS_FS_ENTRY_DIRECTORY));
            OK(c->unmount(v));
            const auto B=get(sb+48),ipg=get(sb+184);
            REQUIRE(!get(sb+24)&&!get(inode+12)&&get(inode+8)<=12*B);
            u32 id=0;
            for(u32 off=0;off<get(inode+8);off+=512){
                auto page=disk.image.data()+u64(get(inode+40+4*(off/B)))*F+off%B;
                for(u32 k=0;k<512;){
                    auto e=page+k;u32 size=e[4]+256u*e[5];REQUIRE(size>=8&&size<=512-k);
                    if(get(e)&&e[7]==11&&!std::memcmp(e+8,"pending-dir",11)){
                        REQUIRE(!id&&e[6]==4);id=get(e);put(e,0);e[6]=0;
                    }
                    k+=size;
                }
            }
            REQUIRE(id>=3&&id<ipg*get(sb+44));
            auto dir=disk.image.data()+(u64(id/ipg)*get(sb+188)+get(sb+16))*F+128ull*(id%ipg);
            REQUIRE(dir[2]==2&&!dir[3]&&get(dir+8)==512&&get(dir+104));
            const auto generation=get(dir+108);
            dir[2]=0;sb[209]=0;put(sb+1104,get(dir+104));put(sb+1112,1);
            if(!get(sb+1208))put(sb+1208,get(sb+1072));
            OK(c->mount(&h,&v,&info));OK(drv.v->repair(v,0,&errors));REQUIRE(errors);
            OK(c->unmount(v));
            REQUIRE(!get(dir)&&get(dir+108)==generation&&inode[2]==links&&!get(sb+1112)&&!get(sb+1104));
            OK(c->mount(&ro,&v,&info));OK(drv.v->check(v,0,&errors));REQUIRE(!errors);
            OK(c->read(v,path,0,buf,7));REQUIRE(!std::memcmp(buf,"checked",7));
            OK(c->unmount(v));REQUIRE(!disk.allocated);
            std::puts("FreeBSD UFS1 pending rmdir recovered for native fsck");
        }
    }
    if(tail){
        REQUIRE(info.total_bytes==disk.image.size()-512);
        REQUIRE(!std::memcmp(saved.data(),disk.image.data()+disk.image.size()-512,512));
        if(create)for(auto byte:saved)REQUIRE(byte==0xad);
    }
    image_io(argv[6],disk,true);
    std::printf("UFS1 %s native flags %u sector %u PASS\n",argv[4],flags,disk.sector);
}
