// SPDX-License-Identifier: GPL-3.0-or-later
// All destructive calls target memory owned by this test process.
#include "host.hpp"
#include <algorithm>
#include "maintenance.hpp"
#include "snapshot-space.hpp"
#include "snapshot-transfer.hpp"
#include "link-capacity.hpp"
static constexpr char file[]="/PROOF.BIN";
static u64 get(const u8*p,unsigned n){
    u64 v=0;while(n)v=(v<<8)|p[--n];return v;
}
static u32 crc(const u8*p,u32 bytes){
    u32 table[256];
    for(u32 i=0;i<256;i++){
        u32 a=i;for(int j=0;j<8;j++)a=(a&1)?(a>>1)^0xedb88320u:a>>1;
        table[i]=a;
    }
    u32 v=~0u;
    while(bytes--)v=(v>>8)^table[(v^*p++)&255];
    return ~v;
}
static void partition(Driver& mod,Disk& d){
    const auto* ext=ifs_fs_partition_v2(mod.api);REQUIRE(ext);
    auto h=d.host();u32 s=d.sector;
    auto plan=[&](IfsPartitionV2& slot,u64 previous=0){
        return ext->plan_partition(mod.api,d.image.size(),s,previous,&slot);
    };
    IfsPartitionV2 slots[]={{0,16<<20,"A"},{0,16<<20,"B"}};
    IfsPartitionV2 bad{0,1048576,"small"};
    REQUIRE(plan(bad)!=0);
    OK(plan(slots[0]));OK(plan(slots[1],slots[0].offset+slots[0].bytes));
    REQUIRE(slots[0].offset==1048576&&slots[1].offset==(17<<20));
    std::vector<u8> mem(ifs_partition_workspace_v2(s));
    IfsPartitionHostV2 ph{sizeof ph,IFS_PARTITION_V2_EXCLUSIVE,d.image.size(),s,s,
        &d,h.read_at,h.write_at,h.flush,h.random_bytes,mem.data(),u32(mem.size()),0};
    auto apply=[&]{return ext->create_partitions(&ph,slots,2);};
    ph.flags=0;REQUIRE(apply()!=0);ph.flags=IFS_PARTITION_V2_EXCLUSIVE;
    --ph.workspace_bytes;REQUIRE(apply()!=0);++ph.workspace_bytes;
    --slots[1].offset;REQUIRE(apply()!=0);++slots[1].offset;
    d.no_entropy=true;REQUIRE(apply()!=0&&!d.io.writes);d.no_entropy=false;
    d.fail_flush=1;REQUIRE(apply()!=0&&d.io.writes==1&&d.io.flushes==1);
    REQUIRE(!get(d.image.data()+510,2));
    d.fail_flush=0;d.io={};
    d.fail_read=1;REQUIRE(apply()!=0&&d.io.writes==1);d.fail_read=0;d.io={};
    OK(apply());REQUIRE(d.io.writes==2&&d.io.flushes==2);
    REQUIRE(get(d.image.data()+510,2)==0xaa55&&d.image[450]==0xee);
    u64 last=d.image.size()/s-1;
    for(u64 k:{u64(1),last}){
        u8* p=d.image.data()+k*s;
        REQUIRE(!std::memcmp(p,"EFI PART",8)&&get(p+24,8)==k&&get(p+32,8)==last+1-k);
        u8 buf[92];std::memcpy(buf,p,92);std::memset(buf+16,0,4);
        REQUIRE(get(p+12,4)==92&&crc(buf,92)==get(p+16,4));
        auto lba=get(p+72,8);REQUIRE(lba==(k==1?2:last-16384/s));
        u8* entries=d.image.data()+lba*s;
        REQUIRE(crc(entries,16384)==get(p+88,4));
        REQUIRE(!std::memcmp(entries,d.image.data()+2*s,16384));
        for(int j=0;j<2;j++){
            auto row=entries+j*128;
            REQUIRE(get(row+32,8)*s==slots[j].offset);
            REQUIRE((get(row+40,8)+1)*s==slots[j].offset+slots[j].bytes);
        }
    }
    std::fill(d.image.begin(),d.image.end(),0);d.io={};
}
static void mapping(Driver& mod,Disk& d,void* v,const u8*p,u32 n){
    u64 pos=0;u32 count=0;
    for(u32 i=0;i<4096;i++){
        IfsFsExtentV2 e{};int rc=mod.df->map(v,file,i,&e,1,&count);
        if(rc==IFS_FS_END){REQUIRE(pos==n&&!count);break;}
        REQUIRE(!rc&&count==1&&e.logical_offset==pos&&!e.flags&&e.length&&e.length<=n-pos);
        REQUIRE(e.physical_offset<d.image.size()&&e.length<=d.image.size()-e.physical_offset);
        REQUIRE(!std::memcmp(p+pos,d.image.data()+e.physical_offset,e.length));pos+=e.length;
    }
    REQUIRE(pos==n);
    Info info{};info.structure_bytes=sizeof info;OK(mod.v->query(v,&info));
    u64 at=0,unknown=0,available=0;
    for(u32 i=0;i<10000;i++){
        IfsFsAllocationRangeV2 range{};
        int rc=mod.space->map(v,at,&range,1,&count);
        REQUIRE(ifs_fs_allocation_page_v2_valid(d.image.size(),at,rc,&range,1,count,&at,&unknown));
        if(rc==IFS_FS_END)break;
        if(range.state==IFS_FS_SPACE_FREE)available+=range.length;
    }
    REQUIRE(at==d.image.size()&&!unknown&&available==info.free_bytes);
    IfsFsAllocationRangeV2 range{};
    REQUIRE(mod.space->map(v,at+1,&range,1,&count)!=0&&!count);
}
static void run(Driver& mod,u32 s,u32 order){
    bool nt=!std::strcmp(mod.api->format_id,"ntfs");
    Disk d(s);partition(mod,d);
    d.limit=4096;auto h=d.host();auto ro=d.host(true);
    auto c=mod.c;auto v=mod.v;auto df=mod.df;
    void* vol=nullptr;Info info{};info.structure_bytes=sizeof info;
    u32 variant=42;
    REQUIRE(c->probe(&ro,&variant)==IFS_FS_NOT_FOUND&&variant==0);
    auto bad=h;bad.capabilities&=~IFS_FS_HOST_DURABLE;
    REQUIRE(v->format(&bad,1,"",0)!=0&&v->format(&ro,1,"",0)!=0);
    bad=h;bad.legacy_codepage=437;REQUIRE(v->format(&bad,1,"",0)==IFS_FS_UNSUPPORTED);
    d.cancelled=true;REQUIRE(v->format(&h,1,"",0)!=0);d.cancelled=false;
    d.no_entropy=true;bad=h;bad.structure_bytes=IFS_FS_HOST_V2_ENTROPY_BYTES;
    REQUIRE(v->format(&bad,1,"",0)!=0);d.no_entropy=false;
    REQUIRE(v->format(&h,1,"",1)!=0&&!d.io.writes);
    d.fail_flush=1;REQUIRE(v->format(&h,1,"",0)!=0);d.fail_flush=0;
    REQUIRE(c->probe(&ro,&variant)!=0);
    REQUIRE(v->format(&h,3,"Lab",0)==IFS_FS_UNSUPPORTED);
    for(auto flags:{0x400u,0x402u,0x40au}){
        OK(v->format(&h,order,"Trim",flags));
        const auto sb=d.image.data()+8192;
        REQUIRE(sb[1312+(order==1?1:2)]==4&&sb[1312+(order==1?0:3)]==(flags&255));
        OK(c->mount(&h,&vol,&info));
        OK(c->create(vol,"/sample",IFS_FS_ENTRY_FILE));
        OK(c->unmount(vol));vol=nullptr;
        REQUIRE(sb[1312+(order==1?1:2)]==4&&sb[1312+(order==1?0:3)]==(flags&255));
    }
    OK(v->format(&h,order,"Lab",0));OK(c->probe(&ro,&variant));REQUIRE(variant==order);
    if(!nt){
        auto number=[&](u64 off,int bytes){
            u64 value=0;
            for(int i=0;i<bytes;i++)value=value*256+d.image.at(off+(order==1?bytes-1-i:i));
            return value;
        };
        const u64 sb=8192,ino=number(sb+16,4)*4096+256,root=number(ino+40,4)*4096;
        REQUIRE(number(sb+1372,4)==0x11954&&number(sb+48,4)==16384);
        REQUIRE(number(ino,2)==0040755&&number(ino+8,8)==512);
        REQUIRE(number(root,4)==2&&number(root+4,2)==12&&number(root+6,2)==(order==1?0x104:0x401));
        REQUIRE(number(root+16,2)==500);
    }
    d.fail_read=d.io.reads+1;REQUIRE(c->mount(&h,&vol,&info)!=0&&!vol&&!d.allocated);d.fail_read=0;
    OK(c->mount(&h,&vol,&info));REQUIRE(vol);
    {
        auto meta=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(mod.api,IFS_FS_GROUP_METADATA);
        u8 value[388]{};u32 len=42;const auto before=d.io.writes;
        REQUIRE(meta->get_acl(vol,"/",value,sizeof value,&len)==IFS_FS_UNSUPPORTED&&!len);
        REQUIRE(meta->set_acl(vol,"/",value,sizeof value)==IFS_FS_UNSUPPORTED);
        REQUIRE(meta->get_xattr(vol,"/","system.posix1e.acl_access",value,sizeof value,&len)==IFS_FS_UNSUPPORTED&&!len);
        REQUIRE(d.io.writes==before);
    }
    void* other=nullptr;REQUIRE(c->mount(&ro,&other,&info)!=0&&!other&&v->format(&h,1,"",0)!=0);
    char label[64];u32 size=0;OK(v->label(vol,label,sizeof label,&size));REQUIRE(size==3&&!std::strcmp(label,"Lab"));
    REQUIRE(v->label(vol,label,2,&size)!=0);
    auto writes=d.io.writes;
    d.cancelled=true;REQUIRE(c->create(vol,file,IFS_FS_ENTRY_FILE)!=0);d.cancelled=false;
    REQUIRE(c->create(vol,"/../x",IFS_FS_ENTRY_FILE)!=0&&d.io.writes==writes);
    OK(c->create(vol,file,IFS_FS_ENTRY_FILE));REQUIRE(c->create(vol,file,IFS_FS_ENTRY_FILE)==IFS_FS_EXISTS);
    std::vector<u8> src(77767),out(src.size());
    for(u32 i=0;i<src.size();i++)src[i]=u8(i*37+i/17);
    OK(c->write(vol,file,0,src.data(),465));mapping(mod,d,vol,src.data(),465);
    if(nt){
        auto reserved_tile=[&](){
            void* token=nullptr;u64 moved=0;
            OK(df->plan(vol,file,10,&token));OK(df->execute(vol,token,&moved));
            OK(df->verify(vol,token));df->release_plan(vol,token);
            REQUIRE(moved==465);mapping(mod,d,vol,src.data(),465);
            IfsFsExtentV2 extent{};u32 used=0;
            OK(df->map(vol,file,0,&extent,1,&used));
            REQUIRE(used==1&&extent.length==465&&!(extent.physical_offset%info.block_bytes));
            IfsFsAllocationRangeV2 r{};
            OK(mod.space->map(vol,extent.physical_offset+info.block_bytes,&r,1,&used));
            REQUIRE(used==1&&r.state==IFS_FS_SPACE_FREE&&r.length>=info.block_bytes);
        };
        reserved_tile();
    }
    REQUIRE(c->read(vol,file,UINT64_MAX,out.data(),1)!=0&&c->write(vol,file,UINT64_MAX,src.data(),2)!=0);
    OK(c->write(vol,file,0,src.data(),src.size()));
    std::memset(src.data()+4093,133,20000);
    OK(c->write(vol,file,4093,src.data()+4093,20000));
    mapping(mod,d,vol,src.data(),src.size());
    if(nt){
        OK(c->create(vol,"/Café.txt",IFS_FS_ENTRY_FILE));REQUIRE(c->create(vol,"/CAFÉ.TXT",IFS_FS_ENTRY_FILE)==IFS_FS_EXISTS);
        OK(c->create(vol,"/.hidden",IFS_FS_ENTRY_FILE));OK(c->create(vol,"/dir",IFS_FS_ENTRY_DIRECTORY));
        OK(c->rename(vol,"/.hidden","/dir/moved"));REQUIRE(c->remove(vol,"/dir")!=0);
        OK(c->remove(vol,"/dir/moved"));OK(c->remove(vol,"/dir"));OK(c->remove(vol,"/Café.txt"));
    }else{
        auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(mod.api,2);REQUIRE(m);
        IfsFsMetadataV2 meta{};meta.structure_bytes=sizeof meta;
        OK(m->get(vol,file,&meta));REQUIRE((meta.mask&IFS_FS_METADATA_MODE)&&(meta.mode&0777)==0644);
        OK(c->create(vol,"/dir",IFS_FS_ENTRY_DIRECTORY));
        REQUIRE(m->get_xattr&&m->set_xattr);
        for(u32 type:{IFS_FS_ENTRY_CHAR_DEVICE,IFS_FS_ENTRY_BLOCK_DEVICE,IFS_FS_ENTRY_FIFO,IFS_FS_ENTRY_SOCKET}){
            const char*path="/dir/node";
            OK(c->create(vol,path,type));
            OK(m->hardlink(vol,path,"/dir/alias"));
            auto before=d.io.writes;
            REQUIRE(c->write(vol,path,0,"x",1)!=0&&c->truncate(vol,path,1)!=0);
            REQUIRE(c->read(vol,path,0,nullptr,0)!=0&&before==d.io.writes);
            IfsFsDeviceNumberV2 num{0x82,0x12ab00de};
            const auto key=IFS_FS_DEVICE_PROPERTY;u32 bytes=0;
            bool device=type==IFS_FS_ENTRY_CHAR_DEVICE||type==IFS_FS_ENTRY_BLOCK_DEVICE;
            if(device){
                REQUIRE(m->get_xattr(vol,path,key,nullptr,0,&bytes)==IFS_FS_NO_SPACE&&bytes==sizeof num);
                num.minor_number|=256;
                REQUIRE(m->set_xattr(vol,path,key,&num,sizeof num,0)==IFS_FS_INVALID);
                num.minor_number^=256;
                REQUIRE(m->set_xattr(vol,path,key,&num,sizeof num,1)==IFS_FS_UNSUPPORTED);
                REQUIRE(m->set_xattr(vol,path,"other",&num,sizeof num,0)==IFS_FS_UNSUPPORTED);
                REQUIRE(before==d.io.writes);
                OK(m->set_xattr(vol,path,key,&num,sizeof num,0));
            }else REQUIRE(m->set_xattr(vol,path,key,&num,sizeof num,0)==IFS_FS_UNSUPPORTED);
            OK(c->remove(vol,path));OK(c->unmount(vol));OK(c->mount(&ro,&vol,&info));
            Entry e{};e.structure_bytes=sizeof e;OK(c->stat(vol,"/dir/alias",&e));
            REQUIRE(e.type==type&&!e.size_bytes);
            if(device){
                num={};OK(m->get_xattr(vol,"/dir/alias",key,&num,sizeof num,&bytes));
                REQUIRE(num.major_number==0x82&&num.minor_number==0x12ab00de&&bytes==sizeof num);
                REQUIRE(m->set_xattr(vol,"/dir/alias",key,&num,sizeof num,0)==IFS_FS_ACCESS);
            }
            OK(c->unmount(vol));OK(c->mount(&h,&vol,&info));OK(c->remove(vol,"/dir/alias"));
        }
        OK(c->create(vol,"/flags",IFS_FS_ENTRY_FILE));
        meta.mask=IFS_FS_METADATA_ATTRIBUTES;meta.attributes=2;
        OK(m->set(vol,"/flags",&meta));
        REQUIRE(c->write(vol,"/flags",0,"x",1)==IFS_FS_ACCESS);
        meta.attributes=0;OK(m->set(vol,"/flags",&meta));
        meta.attributes=4;OK(m->set(vol,"/flags",&meta));
        OK(c->write(vol,"/flags",0,"a",1));OK(c->write(vol,"/flags",1,"b",1));
        REQUIRE(c->write(vol,"/flags",0,"x",1)==IFS_FS_ACCESS&&c->remove(vol,"/flags")==IFS_FS_ACCESS);
        meta.attributes=0;OK(m->set(vol,"/flags",&meta));
        meta.attributes=16;OK(m->set(vol,"/flags",&meta));REQUIRE(c->remove(vol,"/flags")==IFS_FS_ACCESS);
        meta.attributes=0x10000;REQUIRE(m->set(vol,"/flags",&meta)==IFS_FS_UNSUPPORTED);
        meta.attributes=0;OK(m->set(vol,"/flags",&meta));OK(c->remove(vol,"/flags"));
        OK(c->create(vol,"/dir/a",IFS_FS_ENTRY_DIRECTORY));
        OK(c->create(vol,"/dir/a/b",IFS_FS_ENTRY_DIRECTORY));
        OK(c->create(vol,"/dir/a/b/f",IFS_FS_ENTRY_FILE));
        OK(c->write(vol,"/dir/a/b/f",0,src.data(),512));
        OK(c->create(vol,"/a",IFS_FS_ENTRY_DIRECTORY));
        REQUIRE(c->remove(vol,"/dir/a")!=0);
        REQUIRE(c->rename(vol,"/dir","/dir/a/b/x")!=0);
        REQUIRE(c->create(vol,"/missing/leaf",IFS_FS_ENTRY_FILE)!=0);
        REQUIRE(c->remove(vol,"/")!=0&&c->truncate(vol,"/dir",0)!=0);
        OK(c->rename(vol,"/dir/a","/a/c"));
        OK(c->remove(vol,"/dir"));
        OK(m->hardlink(vol,"/a/c/b/f","/a/alias"));
        REQUIRE(m->hardlink(vol,"/a","/cycle")!=0);
        OK(c->rename(vol,"/a/c/b/f","/a/c/b/other"));
        OK(c->write(vol,"/a/alias",0,src.data()+1,512));
        OK(c->read(vol,"/a/c/b/other",0,out.data(),512));
        REQUIRE(!std::memcmp(out.data(),src.data()+1,512));
        OK(c->remove(vol,"/a/c/b/other"));OK(c->remove(vol,"/a/c/b"));
        OK(c->remove(vol,"/a/c"));
        OK(m->symlink(vol,"/a/short","alias"));
        const char*long_name="0123456789abcdefghij0123456789abcdefghij0123456789abcdefghij";
        OK(m->symlink(vol,"/a/long",long_name));
        char link[65];u32 got=0;
        REQUIRE(m->readlink(vol,"/a/long",link,60,&got)==IFS_FS_NO_SPACE&&!got);
        OK(m->readlink(vol,"/a/long",link,sizeof link,&got));
        REQUIRE(got==60&&!std::strcmp(link,long_name));
        OK(m->readlink(vol,"/a/short",link,sizeof link,&got));
        REQUIRE(got==5&&!std::strcmp(link,"alias"));
        meta.mask=IFS_FS_METADATA_MODE|IFS_FS_METADATA_OWNER|IFS_FS_METADATA_MODIFIED;
        meta.mode=0640;meta.owner=98765;meta.modified_ns=1723000000123456789LL;
        OK(m->set(vol,"/a/alias",&meta));
        meta.mask=IFS_FS_METADATA_GROUP;meta.group=76543;OK(m->set(vol,"/a/alias",&meta));
        meta.mask=IFS_FS_METADATA_MODE;meta.mode=0040700;REQUIRE(m->set(vol,"/a/alias",&meta)!=0);
        OK(v->set_label(vol,"Updated"));REQUIRE(v->set_label(vol,"/bad")!=0);
        OK(v->sync(vol));OK(c->unmount(vol));OK(c->mount(&h,&vol,&info));
        OK(v->label(vol,label,sizeof label,&size));REQUIRE(!std::strcmp(label,"Updated"));
        OK(m->get(vol,"/a/alias",&meta));
        REQUIRE(meta.mode==0100640&&meta.owner==98765&&meta.group==76543&&meta.modified_ns==1723000000123456789LL);
        OK(c->remove(vol,"/a/alias"));OK(c->remove(vol,"/a/long"));OK(c->remove(vol,"/a/short"));
        OK(c->remove(vol,"/a"));OK(v->set_label(vol,"Lab"));
        // One 255-byte name per record. Grow through several blocks
        // and test the shrink back to an empty directory after remount.
        OK(c->create(vol,"/wide",IFS_FS_ENTRY_DIRECTORY));
        char path[270];
        auto alias=[&](unsigned i){
            REQUIRE(std::snprintf(path,sizeof path,"/wide/%0255u",i)==261);
            return path;
        };
        for(unsigned i=0;i<80;i++)OK(m->hardlink(vol,file,alias(i)));
        OK(c->unmount(vol));OK(c->mount(&h,&vol,&info));
        Entry wide{};wide.structure_bytes=sizeof wide;
        OK(c->stat(vol,"/wide",&wide));REQUIRE(wide.size_bytes>2*info.block_bytes);
        OK(c->read(vol,alias(79),0,out.data(),512));REQUIRE(!std::memcmp(out.data(),src.data(),512));
        OK(c->rename(vol,alias(79),"/moved"));
        for(unsigned i=0;i<79;i++)OK(c->remove(vol,alias(i)));
        OK(c->remove(vol,"/moved"));OK(c->remove(vol,"/wide"));
        // Exercise each addressing boundary without a giant host image.
        const u64 block=info.block_bytes,fan=block/4;
        const u64 single=12*block,doubled=single+fan*block,triple=doubled+fan*fan*block;
        OK(c->create(vol,"/levels",IFS_FS_ENTRY_FILE));
        for(auto at:{single,doubled,triple})OK(c->write(vol,"/levels",at-1,"ab",2));
        OK(c->unmount(vol));OK(c->mount(&h,&vol,&info));
        void* token=nullptr;u64 moved=0;
        OK(df->plan(vol,"/levels",10,&token));OK(df->execute(vol,token,&moved));
        OK(df->verify(vol,token));df->release_plan(vol,token);
        for(auto at:{single,doubled,triple}){
            OK(c->read(vol,"/levels",at-2,out.data(),3));REQUIRE(!out[0]&&out[1]=='a'&&out[2]=='b');
        }
        IfsFsExtentV2 spans[16]{};u32 parts=0;OK(df->map(vol,"/levels",0,spans,16,&parts));
        REQUIRE(parts>=6&&parts<16&&spans[0].flags&&spans[0].length==11*block);
        OK(c->truncate(vol,"/levels",doubled+1));
        OK(c->read(vol,"/levels",doubled-1,out.data(),2));REQUIRE(out[0]=='a'&&out[1]=='b');
        OK(c->truncate(vol,"/levels",single+1));OK(c->remove(vol,"/levels"));
    }
    for(u32 policy:{0u,10u}){
        void* plan=nullptr;u64 moved=0;
        REQUIRE(df->plan(vol,file,11,&plan)!=0&&!plan);
        OK(df->plan(vol,file,policy,&plan));REQUIRE(plan&&df->verify(vol,plan)!=0);
        REQUIRE(c->remove(vol,file)!=0&&df->execute(vol,nullptr,&moved)!=0);
        OK(df->execute(vol,plan,&moved));if(policy)REQUIRE(moved==src.size());
        OK(df->verify(vol,plan));REQUIRE(df->execute(vol,plan,&moved)!=0);
        df->release_plan(vol,plan);REQUIRE(df->verify(vol,plan)!=0);
        std::fill(out.begin(),out.end(),0);OK(c->read(vol,file,0,out.data(),out.size()));REQUIRE(src==out);
        mapping(mod,d,vol,src.data(),src.size());
    }
    char name[32];
    for(int i=0;i<128;i++){
        std::snprintf(name,sizeof name,"/N%03d",i);
        OK(c->create(vol,name,IFS_FS_ENTRY_FILE));
    }
    u64 errors=1;OK(v->check(vol,0,&errors));REQUIRE(!errors);
    u64 fixes=1;OK(df->recover(vol,0,&fixes));REQUIRE(!fixes);
    auto stale=vol;OK(c->unmount(vol));REQUIRE(!d.allocated);
    ro.structure_bytes=IFS_FS_HOST_V2_BASE_BYTES;ro.random_bytes=nullptr;
    writes=d.io.writes;OK(c->mount(&ro,&vol,&info));OK(c->mount(&ro,&other,&info));
    REQUIRE(c->unmount(stale)==IFS_FS_INVALID&&c->remove(vol,file)!=0);
    OK(c->unmount(other));
    for(int i=0;i<128;i++){
        std::snprintf(name,sizeof name,"/N%03d",i);
        Entry e{};e.structure_bytes=sizeof e;
        OK(c->stat(vol,name,&e));REQUIRE(e.type==IFS_FS_ENTRY_FILE);
    }
    OK(c->read(vol,file,0,out.data(),out.size()));REQUIRE(src==out);
    REQUIRE(df->recover(vol,0,&fixes)!=0);OK(c->unmount(vol));REQUIRE(d.io.writes==writes&&!d.allocated);
    auto clean=d.image;
    if(nt){
        // Corrupt the last byte, well beyond both journal restart pages.
        const auto* boot=d.image.data();
        const u64 mirror=get(boot+56,8)*s*boot[13];
        const u64 last=mirror+4*std::max(s,1024u)+(2u<<20)-1;
        REQUIRE(last<d.image.size()&&d.image[last]==255);
        d.image[last]^=1;
        const auto written=d.io.writes;
        OK(c->mount(&h,&vol,&info));
        OK(c->read(vol,file,0,out.data(),out.size()));REQUIRE(src==out);
        void* badplan=nullptr;
        REQUIRE(c->write(vol,file,0,src.data(),4096)==IFS_FS_UNSUPPORTED);
        REQUIRE(c->create(vol,"/REFUSE",IFS_FS_ENTRY_FILE)==IFS_FS_UNSUPPORTED);
        REQUIRE(df->plan(vol,file,10,&badplan)==IFS_FS_UNSUPPORTED&&!badplan);
        OK(c->unmount(vol));REQUIRE(written==d.io.writes&&!d.allocated);
        d.image=clean;
        OK(c->mount(&h,&vol,&info));
        d.fail_read=d.io.reads+1;
        Entry e{};e.structure_bytes=sizeof e;
        REQUIRE(c->stat(vol,file,&e)==IFS_FS_IO_ERROR);
        d.fail_read=0;
        OK(c->stat(vol,file,&e));REQUIRE(e.size_bytes==src.size());
        REQUIRE(c->create(vol,"/HiberFil.Sys",IFS_FS_ENTRY_FILE)==IFS_FS_ACCESS);
        REQUIRE(c->rename(vol,file,"/hiberfil.sys")==IFS_FS_ACCESS);
        OK(c->unmount(vol));REQUIRE(written==d.io.writes&&!d.allocated);
    }
    // Reuse a name and inode after shrink, rename and removal. Positive
    // writable lookups must never obscure a change or leak into a new lease.
    OK(c->mount(&h,&vol,&info));
    Entry entry{};entry.structure_bytes=sizeof entry;
    OK(c->stat(vol,file,&entry));REQUIRE(entry.size_bytes==src.size());
    OK(c->truncate(vol,file,37));
    OK(c->stat(vol,file,&entry));REQUIRE(entry.size_bytes==37);
    OK(c->rename(vol,file,"/MOVED.BIN"));
    REQUIRE(c->stat(vol,file,&entry)==IFS_FS_NOT_FOUND);
    OK(c->stat(vol,"/MOVED.BIN",&entry));REQUIRE(entry.size_bytes==37);
    OK(c->remove(vol,"/MOVED.BIN"));
    REQUIRE(c->stat(vol,"/MOVED.BIN",&entry)==IFS_FS_NOT_FOUND);
    OK(c->create(vol,file,IFS_FS_ENTRY_FILE));OK(c->stat(vol,file,&entry));
    REQUIRE(!entry.size_bytes);OK(c->unmount(vol));REQUIRE(!d.allocated);
    d.image=clean;
    // Force the reservation barrier to fail after its writes. A fresh session
    // must verify ownership before accepting explicit recovery.
    OK(c->mount(&h,&vol,&info));void* plan=nullptr;
    OK(df->plan(vol,file,10,&plan));
    u64 moved=0;d.fail_flush=d.io.flushes+(nt?2:4);
    REQUIRE(df->execute(vol,plan,&moved)!=0&&!moved);df->release_plan(vol,plan);
    REQUIRE(c->unmount(vol)!=0);d.fail_flush=0;
    REQUIRE(c->mount(&ro,&vol,&info)!=0&&!vol);OK(c->mount(&h,&vol,&info));
    REQUIRE(c->read(vol,file,0,out.data(),out.size())!=0);
    auto interrupted=d.image;
    OK(df->recover(vol,0,&fixes));REQUIRE(fixes);
    OK(c->read(vol,file,0,out.data(),out.size()));REQUIRE(src==out);OK(c->unmount(vol));
    d.image=interrupted;OK(c->mount(&h,&vol,&info));
    OK(v->repair(vol,0,&fixes));REQUIRE(fixes);
    OK(v->repair(vol,0,&fixes));REQUIRE(!fixes);
    OK(c->read(vol,file,0,out.data(),out.size()));REQUIRE(src==out);
    OK(c->unmount(vol));REQUIRE(!d.allocated);
    d.image=clean;writes=d.io.writes;
    if(nt){
        auto p=d.image.data();auto mft=get(p+48,8)*s*p[13];REQUIRE(mft+510<d.image.size());
        p[mft+510]^=1;
    }else d.image[8192+1312]=1;
    REQUIRE(c->mount(&h,&vol,&info)!=0&&!vol&&d.io.writes==writes);
    d.image=clean;OK(c->mount(&h,&vol,&info));
    d.fail_write=d.io.writes+1;
    REQUIRE(c->write(vol,file,0,src.data(),4096)!=0);REQUIRE(c->unmount(vol)!=0&&!d.allocated);
    std::printf("%s %u variant %u Contract, partitions, mapping, edits, defrag, recovery, damaged media PASS\n",mod.api->format_id,s,order);
}
// Stop on every barrier of a real RA81 relocation. Both sides of
// the pointer switch must converge without writing a private marker.
static void interrupted_berkeley(Driver&d,u32 variant){
    Disk disk(512,15884u*512);auto h=disk.host(),ro=disk.host(true);
    auto c=d.c;auto df=d.df;void*v=nullptr;
    Info info{};info.structure_bytes=sizeof info;
    OK(d.v->format(&h,variant,nullptr,0));OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/payload",IFS_FS_ENTRY_FILE));
    std::vector<u8> data(13*8192+49),actual(data.size());
    for(u32 i=0;i<data.size();++i)data[i]=u8(i*37+i/73);
    OK(c->write(v,"/payload",0,data.data(),data.size()));OK(c->unmount(v));
    const auto before=disk.image;
    for(u32 barrier=1;barrier<=8;++barrier){
        disk.image=before;OK(c->mount(&h,&v,&info));void*token=nullptr;
        OK(df->plan(v,"/payload",10,&token));
        disk.fail_flush=disk.io.flushes+barrier;u64 n=0;
        REQUIRE(df->execute(v,token,&n)==IFS_FS_IO_ERROR&&!n);
        df->release_plan(v,token);c->unmount(v);REQUIRE(!disk.allocated);disk.fail_flush=0;
        const auto writes=disk.io.writes;
        if(barrier==4||barrier==5){
            REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
            OK(c->mount(&h,&v,&info));
            REQUIRE(c->read(v,"/payload",0,actual.data(),1)==IFS_FS_BUSY);
            auto sb=disk.image.data()+8192;
            auto cg=disk.image.data()+get(sb+12,4)*get(sb+52,4);
            cg[212]^=1;
            REQUIRE(d.v->repair(v,0,&n)!=0&&!n&&disk.io.writes==writes);
            cg[212]^=1;OK(c->unmount(v));
            // A changed rotation count may never be treated as an interruption.
            cg[212]^=1;REQUIRE(c->mount(&h,&v,&info)!=0&&!v);cg[212]^=1;
        }
        OK(c->mount(&h,&v,&info));REQUIRE(disk.io.writes==writes);
        OK(d.v->repair(v,0,&n));if(barrier==4||barrier==5)REQUIRE(n==1);
        const auto done=disk.io.writes;OK(d.v->repair(v,0,&n));REQUIRE(!n&&disk.io.writes==done);
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
        OK(c->read(v,"/payload",0,actual.data(),actual.size()));REQUIRE(actual==data);
        OK(d.v->check(v,0,&n));REQUIRE(!n);OK(c->unmount(v));REQUIRE(!disk.allocated);
        REQUIRE(!std::memcmp(disk.image.data(),before.data(),8192));
        REQUIRE(!std::memcmp(disk.image.data()+8192+208,before.data()+8192+208,8192-208));
    }
    std::printf("Berkeley variant %u RA81 cold recovery across eight barriers PASS\n",variant);
}
// Interrupt each durable step in the native snapshot restore path.
// Only the fully written view with matching clean alternates may be
// finished by repair. A partial data copy is never published as clean.
static void interrupted_restore(Driver&driver,u32 variant,u32 sector,u32 flags){
    Disk d(sector,32u<<20);auto rw=d.host(),ro=d.host(true);
    auto c=driver.c;
    auto s=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_SNAPSHOTS);
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    std::memset(d.image.data(),0xa5,8192);
    OK(driver.v->format(&rw,variant,"ORIGIN",flags));
    OK(c->mount(&rw,&v,&info));
    OK(c->create(v,"/value",IFS_FS_ENTRY_FILE));
    OK(c->write(v,"/value",0,"before",6));
    OK(c->write(v,"/value",512*1024,"indirect",8));
    u64 id=0;OK(s->create(v,"snapshot",&id));
    OK(c->write(v,"/value",0,"edited",6));OK(c->truncate(v,"/value",6));
    OK(c->create(v,"/later",IFS_FS_ENTRY_FILE));OK(c->unmount(v));
    auto before=d.image;
    auto field=[&](u32 off){
        u32 n=0;for(int k=0;k<4;k++)n=n*256+before[8192+off+(variant==1?3-k:k)];
        return n;
    };
    const u64 backup=u64(field(8))*field(52);
    REQUIRE(backup>=16384&&backup+8192<=d.image.size());
    const u64 source=u64(field(16))*field(52)+id*128;
    const u64 sector_start=source/sector*sector;
    REQUIRE(source+128<=before.size());
    OK(c->mount(&rw,&v,&info));const auto start=d.io.writes;
    OK(s->revert(v,id,0));OK(c->unmount(v));
    const auto transfers=d.io.writes-start;REQUIRE(transfers>=8);
    const auto expected=d.image;
    // Interrupt the six barriers and individual data writes, including
    // interruption just before retirement of the preserved inode sector.
    for(u32 stop=1;stop<=9;stop++){
        d.image=before;OK(c->mount(&rw,&v,&info));
        if(stop<=6)d.fail_flush=d.io.flushes+stop;
        else d.fail_write=d.io.writes+(stop==7?4:stop==8?transfers/2:transfers-1);
        REQUIRE(s->revert(v,id,0)!=0);d.fail_flush=d.fail_write=0;
        REQUIRE(c->unmount(v)!=0&&!d.allocated);
        auto writes=d.io.writes;
        const bool partial=stop<5||stop>6;
        if(stop!=6)REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
        if(stop!=6){
            d.image[backup+144]^=1;
            REQUIRE(c->mount(&rw,&v,&info)!=0&&!v&&writes==d.io.writes);
            d.image[backup+144]^=1;
        }
        if(stop==3){
            // A missing direct pointer could be mistaken for a shared
            // block. A duplicate or metadata address is never a source.
            for(int kind=0;kind<3;kind++){
                u8 saved[4];auto q=d.image.data()+source+40;
                std::memcpy(saved,q,4);
                if(kind==0)std::memset(q,0,4);
                if(kind==1)std::memcpy(q,q+4,4);
                if(kind==2)std::memcpy(q,before.data()+8192+16,4);
                OK(c->mount(&rw,&v,&info));
                REQUIRE(s->revert(v,id,0)!=0&&writes==d.io.writes);
                OK(c->unmount(v));std::memcpy(q,saved,4);
            }
        }
        OK(c->mount(&rw,&v,&info));u64 repairs=7;
        char data[8]{};
        if(partial){
            REQUIRE(!std::memcmp(before.data()+sector_start,d.image.data()+sector_start,sector));
            REQUIRE(c->read(v,"/value",0,data,6)==IFS_FS_BUSY);
            REQUIRE(driver.v->repair(v,0,&repairs)==IFS_FS_BUSY&&!repairs);
            REQUIRE(driver.df->recover(v,0,&repairs)==IFS_FS_BUSY&&!repairs);
            REQUIRE(s->revert(v,id+1,0)!=0&&writes==d.io.writes);
            d.image[source+108]^=1;
            REQUIRE(s->revert(v,id,0)!=0&&writes==d.io.writes);
            d.image[source+108]^=1;
            d.image[backup+680]^=1;
            REQUIRE(s->revert(v,id,0)!=0&&writes==d.io.writes);
            d.image[backup+680]^=1;
            d.cancelled=true;
            REQUIRE(s->revert(v,id,0)==IFS_FS_BUSY&&writes==d.io.writes);
            d.cancelled=false;
            OK(s->revert(v,id,0));
        }else{
            if(stop==5){
                REQUIRE(c->read(v,"/value",0,data,6)==IFS_FS_BUSY);
                d.image[backup+680]^=1;
                REQUIRE(driver.v->repair(v,0,&repairs)!=0&&!repairs&&writes==d.io.writes);
                d.image[backup+680]^=1;
                d.cancelled=true;
                REQUIRE(driver.v->repair(v,0,&repairs)==IFS_FS_BUSY&&writes==d.io.writes);
                d.cancelled=false;
            }
            OK(driver.v->repair(v,0,&repairs));REQUIRE(repairs==(stop==5));
        }
        REQUIRE(expected==d.image);
        writes=d.io.writes;OK(driver.v->repair(v,0,&repairs));REQUIRE(!repairs&&d.io.writes==writes);
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
        OK(c->read(v,"/value",0,data,6));REQUIRE(!std::memcmp(data,"before",6));
        OK(c->read(v,"/value",512*1024,data,8));REQUIRE(!std::memcmp(data,"indirect",8));
        Entry e{};e.structure_bytes=sizeof e;REQUIRE(c->stat(v,"/later",&e)==IFS_FS_NOT_FOUND);
        IfsFsSnapshotV2 item{};REQUIRE(s->list(v,0,&item)==IFS_FS_END);
        u64 errors=1;OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
        OK(c->unmount(v));REQUIRE(!d.allocated&&!std::memcmp(before.data(),d.image.data(),8192));
    }
    std::printf("UFS1 snapshot restore six barriers and three interrupted writes, order %u sectors %u flags %u PASS\n",variant,sector,flags);
}
#include "resize.hpp"
#include "summary-growth.hpp"
#include "freebsd-placement.hpp"
#include "quotas.hpp"
#include "credentials.hpp"
#include "freebsd-access.hpp"
#include "attribute-admin.hpp"
#include "flags-time.hpp"
#include "berkeley-tail.hpp"
#include "berkeley-salvage.hpp"
#include "berkeley-clear.hpp"
#include "selected-super.hpp"
#include "tunefs.hpp"
#include "freebsd-tuning.hpp"
#include "journal-tuning.hpp"
#include "berkeley-limits.hpp"
#include "handles.hpp"
#include "freebsd-salvage.hpp"
#include "geometry.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==3);
    Driver driver(argv[1],argv[2]);
    for(u32 order:{1u,2u})geometry(driver,order);
    // The interface is a menu. Only advertise native operations.
    const u64 groups=IFS_FS_GROUP_BIT(IFS_FS_GROUP_CORE)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_VOLUME)|
        IFS_FS_GROUP_BIT(IFS_FS_GROUP_DEFRAG)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_ALLOCATION)|
        IFS_FS_GROUP_BIT(IFS_FS_GROUP_FORMAT_PROFILE)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_METADATA)|
        IFS_FS_GROUP_BIT(IFS_FS_GROUP_SNAPSHOTS)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_HANDLES);
    REQUIRE(driver.api->group_mask==groups);
    REQUIRE(driver.api->query_group(IFS_FS_GROUP_HANDLES,2,2));
    for(u32 variant:{1u,2u,3u,4u})handle_tests(driver,variant);
    REQUIRE(!driver.api->query_group(IFS_FS_GROUP_STREAMS,2,2));
    REQUIRE(driver.v->resize&&(driver.v->header.capabilities&IFS_FS_VOLUME_RESIZE));
    for(u32 sector:{512u,4096u})for(u32 variant:{1u,2u})for(u32 flags:{0u,2u}){
        Disk disk(sector,16u<<20);auto h=disk.host();
        OK(driver.v->format(&h,variant,"SALVAGE",flags));
        modern_salvage(driver,disk,variant==2,true);
    }
    test_resize(driver);
    for(u32 order:{1u,2u})for(u32 features:{0u,2u,10u})freebsd_placement(driver,order,features);
    for(u32 order:{1u,2u})for(u32 depth:{1u,2u,3u})indirect_growth(driver,order,depth);
    for(u32 order:{1u,2u})for(u32 features:{0u,2u,10u})summary_growth(driver,order,features);
    for(u32 variant:{3u,4u})berkeley_tail(driver,variant);
    for(u32 variant=3;variant<=14;variant++){
        Disk disk(512,15884u*512);auto h=disk.host();
        OK(driver.v->format(&h,variant,"",0));char file[48];
        berkeley_clear(driver,disk,h,variant<=4);
        OK(driver.v->format(&h,variant,"",0));
        select_backup(driver,disk,h,true);
        if(variant<=4)tune_berkeley(driver,disk,variant==4);
        salvage_combined(driver,disk,h,variant<=4,file);
        if(variant<=4){
            // Two prior directories on the same small geometry force
            // dirpref to wrap into group zero for the child.
            REQUIRE(std::strstr(file,"/down"));
            OK(driver.v->format(&h,variant,"",0));
            Info info{};info.structure_bytes=sizeof info;void*vol=nullptr;
            OK(driver.c->mount(&h,&vol,&info));
            for(auto name:{"/seed0","/seed1"})OK(driver.c->create(vol,name,IFS_FS_ENTRY_DIRECTORY));
            OK(driver.c->unmount(vol));
            salvage_combined(driver,disk,h,true,file);
            REQUIRE(!std::strstr(file,"/down"));
        }
    }
    for(u32 variant:{3u,4u}){
        Disk disk(512,1024u*1024);auto h=disk.host();
        OK(driver.v->format(&h,variant,"",0));
        REQUIRE(get(disk.image.data()+8192+44,4)==1);select_backup(driver,disk,h,true);
    }
    salvage_destination(driver);
    for(u32 sector:{512u,4096u})for(u32 variant:{1u,2u}){
        tune_modern(driver,variant,sector);
        Disk disk(sector,16ull<<20);tune_journal(driver,disk,variant);
    }
    for(u32 variant:{1u,2u,3u,4u})inode_limits(driver,variant);
    for(u32 variant:{1u,2u})attribute_admin(driver,variant);
    for(u32 variant:{1u,2u})for(u32 policy:{0u,16u,256u})freebsd_access(driver,variant,policy);
    for(u32 variant:{3u,4u})credentials_tests(driver,variant);
    for(u32 variant:{1u,2u,3u,4u}){test_quotas(driver,variant,false);if(variant<3)test_quotas(driver,variant,true);}
    for(u32 variant=3;variant<=14;variant++)berkeley_limits(driver,variant);
    for(u32 variant:{3u,4u})berkeley_links(driver,variant);
    for(u32 variant:{3u,4u})berkeley_reserve(driver,variant);
    auto meta_group=driver.api->query_group(IFS_FS_GROUP_METADATA,2,2);
    REQUIRE(meta_group&&meta_group->capabilities==(IFS_FS_META_ALL));
    maintenance(driver,512,1);maintenance(driver,4096,1);
    for(u32 order:{1u,2u})for(u32 fragments=0;fragments<4;fragments++){
        Disk d(512,(16ull<<20)+fragments*4096+512);auto h=d.host();
        auto c=driver.c;void*vol=nullptr;Info info{};info.structure_bytes=sizeof info;
        std::memset(d.image.data()+d.image.size()-512,0x6c,512);
        OK(driver.v->format(&h,order,"Partial",0));
        OK(c->mount(&h,&vol,&info));
        REQUIRE(info.total_bytes==d.image.size()-512);
        auto free=info.free_bytes;
        IfsFsAllocationRangeV2 r{};u32 used=0;
        OK(driver.space->map(vol,info.total_bytes,&r,1,&used));
        REQUIRE(used==1&&r.state==IFS_FS_SPACE_RESERVED&&r.length==512);
        OK(c->create(vol,"/last",IFS_FS_ENTRY_FILE));OK(c->write(vol,"/last",0,"end",3));
        OK(c->remove(vol,"/last"));
        OK(c->unmount(vol));OK(c->mount(&h,&vol,&info));REQUIRE(info.free_bytes==free);
        OK(c->unmount(vol));REQUIRE(!d.allocated);
        for(u32 j=1;j<=512;j++)REQUIRE(d.image[d.image.size()-j]==0x6c);
    }
    if(!std::strcmp(argv[2],"ufs1"))maintenance(driver,512,2);
    auto api=driver.api;
    REQUIRE(!ifs_fs_api_v2_valid(api,"other"));
    for(unsigned i=0;i<=10;i++){
        auto g=ifs_fs_group_v2(api,i);
        REQUIRE(!api->query_group(i,1,1)&&!api->query_group(i,3,4)&&!api->query_group(i,3,1));
        REQUIRE(api->query_group(i,2,2)==g&&api->query_group(i,1,3)==g);
    }
    for(u32 variant:{13u,14u})interrupted_berkeley(driver,variant);
    for(u32 variant:{1u,2u})for(u32 sector:{512u,4096u}){
        snapshot_space(driver,variant,sector);
        snapshot_transfer(driver,variant,sector,10,true);
        link_capacity(driver,variant,sector);
        for(u32 flags:{0u,10u})interrupted_restore(driver,variant,sector,flags);
    }
    auto f=(const IfsFsFormatProfileOpsV2*)ifs_fs_group_v2(api,9);
    IfsFsFormatProfileV2 p{};p.structure_bytes=sizeof p;
    REQUIRE(f);OK(f->get_default(&p));REQUIRE(ifs_fs_format_profile_v2_valid(&p));
    for(u32 s:{512u,4096u}){
        run(driver,s,1);
        if(!std::strcmp(argv[2],"ufs1"))run(driver,s,2);
    }
    for(u32 s:{512u,1024u,2048u,4096u}){
        bool ufs=!std::strcmp(argv[2],"ufs1");
        Disk d(s,p.minimum_bytes+(ufs?16384:0));auto h=d.host();
        OK(driver.v->format(&h,p.format_variant,"Min",0));
        void* vol=nullptr;Info info{};info.structure_bytes=sizeof info;
        OK(driver.c->mount(&h,&vol,&info));OK(driver.c->unmount(vol));REQUIRE(!d.allocated);
    }
}
