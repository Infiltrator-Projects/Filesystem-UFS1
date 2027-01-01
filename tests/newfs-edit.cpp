// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise a 64 MiB newfs partition or explicitly request big-endian UFS1.
#include "host.hpp"
#include <sys/stat.h>
int main(int argc,char**argv){
    REQUIRE(argc==5);
    Driver driver(argv[1],"ufs1");
    Disk d(std::atoi(argv[2]));
    auto h=d.host();auto ro=d.host(true);auto c=driver.c;
    FILE* f=nullptr;
    const bool reversed=!std::strcmp(argv[3],"--big-endian");
    if(reversed){
        OK(driver.v->format(&h,2,"BIGENDIAN",0));
    }else{
        struct stat st{};
        REQUIRE(!lstat(argv[3],&st)&&S_ISREG(st.st_mode)&&u64(st.st_size)==d.image.size());
        f=std::fopen(argv[3],"rb");REQUIRE(f);
        REQUIRE(std::fread(d.image.data(),1,d.image.size(),f)==d.image.size()&&!std::fclose(f));
    }
    if(!reversed){
        // The kernel left a formatted 64 MB filesystem in a larger host.
        d.image.resize(96ull<<20,0x5a);h=d.host();ro=d.host(true);
    }
    if(!reversed){
        h.options_format_id="ufs1";h.options_data="userquota,groupquota";h.options_bytes=20;
    }
    Info info{};info.structure_bytes=sizeof info;void* v=nullptr;
    u64 errors=0;
    OK(c->mount(&h,&v,&info));OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
    REQUIRE(info.variant==(reversed?2u:1u));
    if(!reversed){
        REQUIRE(info.total_bytes==64ull<<20);
        OK(driver.v->resize(v,96ull<<20,0));OK(driver.v->query(v,&info));
        REQUIRE(info.total_bytes==96ull<<20);
        OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
        REQUIRE(c->write(v,"/quota.user",0,"x",1)==IFS_FS_ACCESS);
        REQUIRE(c->write(v,"/quota.group",0,"x",1)==IFS_FS_ACCESS);
        OK(c->unmount(v));h=d.host();OK(c->mount(&h,&v,&info));
        std::puts("FreeBSD native newfs 64 to 96 MB growth PASS");
        std::puts("Both native quota databases remained protected across growth PASS");
    }
    const u64 block=info.block_bytes,fan=block/4;
    if(!reversed){
        // Make a succession of isolated blocks before the first free
        // cluster on a native volume with cylinder-group cluster summaries.
        std::vector<u8> span(8*block,0x63);char temp[32];
        auto fence=[&](u32 i){std::snprintf(temp,sizeof temp,"/fence%02u",i);return temp;};
        for(u32 i=0;i<16;i++){
            OK(c->create(v,fence(i),IFS_FS_ENTRY_FILE));OK(c->write(v,temp,0,span.data(),block));
        }
        for(u32 i=0;i<16;i+=2)OK(c->remove(v,fence(i)));
        OK(c->create(v,"/cluster",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/cluster",0,span.data(),span.size()));
        IfsFsExtentV2 runs[16]{};u32 count=0;
        OK(driver.df->map(v,"/cluster",0,runs,16,&count));
        REQUIRE(count==1&&runs[0].length==span.size());
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        std::vector<u8> got(span.size());OK(c->read(v,"/cluster",0,got.data(),got.size()));REQUIRE(got==span);
        OK(c->remove(v,"/cluster"));for(u32 i=1;i<16;i+=2)OK(c->remove(v,fence(i)));
        OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
        std::puts("FreeBSD clustered allocation past eight isolated blocks PASS");
    }
    const u64 triple=(12+fan+fan*fan)*block;
    OK(c->create(v,"/tiers",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/tiers",triple-1,"xyz",3));
    OK(c->create(v,"/second",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/second/check",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/second/check",0,"multi-group",11));
    // Exercise non-contiguous directory blocks beyond direct pointers.
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_METADATA);REQUIRE(m);
    OK(c->create(v,"/wide",IFS_FS_ENTRY_DIRECTORY));
    char name[270];
    for(u32 i=0;i<390;i++){
        REQUIRE(std::snprintf(name,sizeof name,"/wide/%0255u",i)==261);
        OK(m->hardlink(v,"/second/check",name));
    }
    Entry entry{};entry.structure_bytes=sizeof entry;
    OK(c->stat(v,"/wide",&entry));REQUIRE(entry.size_bytes>12*block);
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    char sample[11];OK(c->read(v,name,0,sample,sizeof sample));REQUIRE(!std::memcmp(sample,"multi-group",11));
    OK(c->rename(v,"/wide","/second/links"));
    // Exceed one group with nonzero data. Exercise all allocation maps.
    std::vector<u8> data(17*1024*1024);
    for(u32 i=0;i<data.size();i++)data[i]=u8(i*19+i/31);
    OK(c->create(v,"/second/large",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/second/large",0,data.data(),data.size()));
    OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->rename(v,"/second/large","/large"));
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    std::vector<u8> out(data.size());
    OK(c->read(v,"/large",0,out.data(),out.size()));REQUIRE(out==data);
    OK(c->truncate(v,"/large",65537));
    void* plan=nullptr;u64 moved=0;
    OK(driver.df->plan(v,"/large",10,&plan));
    OK(driver.df->execute(v,plan,&moved));OK(driver.df->verify(v,plan));driver.df->release_plan(v,plan);
    REQUIRE(moved==65537);
    OK(c->unmount(v));
    if(!reversed){
        auto q=h;q.options_format_id="ufs1";
        constexpr char options[]="userquota,groupquota,sysflags=0,freebsd=0:0:0";
        q.options_data=options;q.options_bytes=sizeof(options)-1;
        OK(c->mount(&q,&v,&info));
        OK(c->create(v,"/charged",IFS_FS_ENTRY_FILE));
        IfsFsMetadataV2 ids{};ids.structure_bytes=sizeof ids;ids.owner=7;ids.group=9;
        ids.mask=IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP;
        OK(m->set(v,"/charged",&ids));OK(c->write(v,"/charged",0,data.data(),5609));
        OK(m->hardlink(v,"/charged","/charged-link"));
        REQUIRE(c->write(v,"/charged",0,data.data(),65536)==IFS_FS_ACCESS);
        for(auto path:{"/quota.user","/quota.group"}){
            u64 limits[8]{};u32 returned=0;
            OK(m->get_xattr(v,path,"system.ufs1.quota.15",limits,sizeof limits,&returned));
            REQUIRE(returned==64&&limits[0]==64&&limits[3]==3);
            limits[0]=128;limits[3]=7;
            OK(m->set_xattr(v,path,"system.ufs1.quota.15",limits,sizeof limits,0));
        }
        ids.mask=IFS_FS_METADATA_ATTRIBUTES;ids.attributes=0x10000;
        OK(m->set(v,"/charged",&ids));
        const u32 features=0x402;
        OK(m->set_xattr(v,"/","system.ufs1.features_all",&features,sizeof features,0));
        const u32 zone=128;
        OK(m->set_xattr(v,"/","system.ufs1.metaspace_all",&zone,sizeof zone,0));
        const u32 tune[]={6,512,1,16384,48};
        OK(m->set_xattr(v,"/","system.ufs1.tunefs_all",tune,sizeof tune,0));
        OK(c->unmount(v));
        q.options_data="userquota,groupquota";q.options_bytes=20;
        OK(c->mount(&q,&v,&info));
        auto snap=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_SNAPSHOTS);
        REQUIRE(snap);
        u64 older=0,second=0;
        OK(snap->create(v,"older",&older));OK(snap->create(v,"second-view",&second));
        OK(c->create(v,"/after-save",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/after-save",0,"new",3));
        OK(c->unmount(v));OK(c->mount(&q,&v,&info));
        OK(snap->revert(v,second,0));
        Entry e{};e.structure_bytes=sizeof e;
        OK(c->stat(v,"/older",&e));REQUIRE(!e.size_bytes);
        REQUIRE(c->stat(v,"/after-save",&e)==IFS_FS_NOT_FOUND);
        REQUIRE(c->write(v,"/quota.user",0,"z",1)==IFS_FS_ACCESS);
        // Leave the empty placeholder for the native guest. Its block
        // charge must have been removed from both restored databases.
        OK(c->unmount(v));
        std::puts("Restored second FreeBSD newfs snapshot with both quotas PASS");
    }
    OK(c->mount(&ro,&v,&info));
    OK(c->read(v,"/large",0,out.data(),65537));REQUIRE(!std::memcmp(data.data(),out.data(),65537));
    OK(driver.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));REQUIRE(!d.allocated);
    f=std::fopen(argv[4],"wbx");REQUIRE(f);
    REQUIRE(std::fwrite(d.image.data(),1,d.image.size(),f)==d.image.size()&&!std::fclose(f));
    std::printf("%s writes, directory growth, truncation, defrag and reopen passed, sector %u\n",
                reversed?"Big-endian UFS1":"Multi-group newfs",d.sector);
}
