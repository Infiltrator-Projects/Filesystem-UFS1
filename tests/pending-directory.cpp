// SPDX-License-Identifier: GPL-3.0-or-later
// Test pending frees on a private image. No journal block can be used
// to explain an extra live name in a removed directory.
#include "host.hpp"
static void exercise(Driver&driver,bool be,u32 sector){
    Disk disk(sector,24u<<20);auto h=disk.host(),ro=disk.host(true);
    auto c=driver.c;Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(driver.v->format(&h,be?2:1,"EMPTY",2));
    OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/kept",IFS_FS_ENTRY_FILE));OK(c->write(v,"/kept",0,"data",4));
    OK(c->create(v,"/gone",IFS_FS_ENTRY_DIRECTORY));OK(c->unmount(v));
    auto get=[&](const u8*p,u32 n=4){
        u32 x=0;for(u32 i=0;i<n;i++)x|=u32(p[be?n-i-1:i])<<(8*i);
        return x;
    };
    auto put=[&](u8*p,u64 value,u32 n=4){
        for(u32 i=0;i<n;i++)p[be?n-i-1:i]=u8(value>>(8*i));
    };
    auto raw=disk.image.data(),sb=raw+8192;
    const u32 F=get(sb+52),ipg=get(sb+184),fpg=get(sb+188);
    auto inode=[&](u32 ino){return raw+(u64(ino/ipg)*fpg+get(sb+16))*F+128ull*(ino%ipg);};
    auto row=[&](const char*name)->u8*{
        auto p=raw+u64(get(inode(2)+40))*F;
        for(u32 at=0;at<512;){
            auto q=p+at;u32 span=get(q+4,2);REQUIRE(span>=8&&span<=512-at);
            if(get(q)&&q[7]==std::strlen(name)&&!std::memcmp(q+8,name,q[7]))return q;
            at+=span;
        }
        REQUIRE(false);return nullptr;
    };
    const u32 file=get(row("kept")),id=get(row("gone"));
    auto p=inode(id),index=raw+u64(get(p+40))*F;
    const auto generation=get(p+108),links=get(inode(2)+2,2),blocks=get(p+104);
    REQUIRE(blocks&&get(index)==id&&get(index+12)==2);
    put(row("gone"),0);put(p+2,0,2);
    sb[209]=0;put(sb+1208,1700000001,8);put(sb+1112,1);put(sb+1104,blocks,8);
    const auto damaged=disk.image;
    auto reset=[&](){std::memcpy(raw,damaged.data(),damaged.size());disk.io={};};
    auto reject=[&](){
        const auto writes=disk.io.writes;
        REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&disk.io.writes==writes&&!disk.allocated);reset();
    };
    put(p+2,1,2);reject();put(p+100,2);reject();
    put(index,file);reject();put(index+12,id);reject();put(index+12,file);reject();
    index[6]=8;reject();index[18]=8;reject();
    put(sb+1104,blocks+1,8);reject();put(sb+1112,2);reject();
    put(index+16,12,2);put(index+24,file);put(index+28,488,2);
    index[30]=8;index[31]=1;index[32]='z';index[33]=0;reject();
    u64 fixed=0;
    auto verify=[&](){
        REQUIRE(sb[209]&&!get(sb+1112)&&!get(sb+1104,4)&&!get(sb+1108));
        REQUIRE(!get(p,2)&&get(p+108)==generation&&get(inode(2)+2,2)==links-1);
        OK(c->mount(&ro,&v,&info));char data[4];OK(c->read(v,"/kept",0,data,4));
        REQUIRE(!std::memcmp(data,"data",4));
        Entry ent{};ent.structure_bytes=sizeof ent;
        REQUIRE(c->stat(v,"/gone",&ent)==IFS_FS_NOT_FOUND);
        OK(driver.v->check(v,0,&fixed));REQUIRE(!fixed);OK(c->unmount(v));REQUIRE(!disk.allocated);
    };
    auto repair=[&](){
        OK(c->mount(&h,&v,&info));disk.io={};
        OK(driver.v->repair(v,0,&fixed));REQUIRE(fixed);
        auto cost=disk.io;
        OK(driver.v->repair(v,0,&fixed));REQUIRE(!fixed&&disk.io.writes==cost.writes);
        OK(c->unmount(v));verify();return cost;
    };
    reset();const auto cost=repair();REQUIRE(cost.writes&&cost.flushes);
    const auto expected=disk.image;
    for(u32 mode=0;mode<3;mode++)for(u64 k=1;k<=(mode==2?cost.flushes:cost.writes);k++){
        reset();auto trial=h;
        if(mode==1)trial.write_at=[](void*ctx,u64 off,const void*bytes,u32 n){
            auto&d=*(Disk*)ctx;REQUIRE(d.valid(off,n));bool fail=++d.io.writes==d.fail_write;
            std::memcpy(d.image.data()+off,bytes,fail?n/2:n);return fail?-1:0;
        };
        OK(c->mount(&trial,&v,&info));disk.io={};
        (mode==2?disk.fail_flush:disk.fail_write)=k;
        REQUIRE(driver.v->repair(v,0,&fixed)==IFS_FS_IO_ERROR&&!fixed);
        disk.fail_flush=disk.fail_write=0;
        OK(c->unmount(v));REQUIRE(disk.image==damaged&&!disk.allocated);
        repair();
    }
    // After a simulated storage cut every later write fails too. Retry
    // the exact saved bytes without retaining the former repair plan.
    u32 cuts=0,contradictions=0;
    for(u64 cut=0;cut<=cost.writes;++cut){
        reset();auto stop=h;
        stop.write_at=[](void*ctx,u64 off,const void*bytes,u32 n){
            auto&host=*(Disk*)ctx;REQUIRE(host.valid(off,n));
            if(++host.io.writes>host.fail_write)return -1;
            std::memcpy(host.image.data()+off,bytes,n);return 0;
        };
        OK(c->mount(&stop,&v,&info));disk.io={};disk.fail_write=cut;
        const int rc=driver.v->repair(v,0,&fixed);disk.fail_write=0;
        REQUIRE(rc==(cut==cost.writes?0:IFS_FS_IO_ERROR));
        c->unmount(v);REQUIRE(!disk.allocated);
        if(cut!=cost.writes){
            REQUIRE(!sb[209]&&c->mount(&ro,&v,&info)!=0&&!v);
            if(!get(p,2)&&get(sb+1112)){
                auto disagree=[&](u8*where){
                    const auto writes=disk.io.writes;
                    *where^=1;
                    REQUIRE(c->mount(&h,&v,&info)!=0&&!v&&!disk.allocated&&disk.io.writes==writes);
                    *where^=1;++contradictions;
                };
                for(u32 offset:{192u,196u,200u,204u,1104u,1112u})disagree(sb+offset);
                const auto cg=raw+(u64(id/ipg)*fpg+get(sb+12))*F;
                if(cg[get(cg+92)+(id%ipg)/8]&(1u<<(id%8))){
                    for(u32 delta:{0u,6u,12u,16u,18u,21u})disagree(index+delta);
                    disagree(p+40);
                    const auto writes=disk.io.writes;
                    OK(c->mount(&h,&v,&info));index[12]^=1;
                    REQUIRE(driver.v->repair(v,0,&fixed)!=0&&!fixed&&writes==disk.io.writes);
                    index[12]^=1;OK(c->unmount(v));++contradictions;
                }
            }
            repair();
        }
        REQUIRE(disk.image==expected);verify();++cuts;
    }
    REQUIRE(contradictions>=8);
    std::printf("UFS1 pending rmdir sector %u big endian %u, %u simulated storage cuts and %u contradictions PASS\n",
                sector,u32(be),cuts,contradictions);
    reset();put(p+8,0,8);reject();
    put(p+8,0,8);put(p+40,0);put(p+104,0);repair();
    std::printf("UFS1 pending rmdir sector %u big endian %u, 11 refusals, %llu cold retries and truncated directory PASS\n",
        sector,u32(be),(unsigned long long)(cost.writes*2+cost.flushes));
}
int main(int argc,char**argv){
    REQUIRE(argc==2);Driver d(argv[1],"ufs1");
    for(bool be:{false,true})for(u32 s:{512u,4096u})exercise(d,be,s);
}
