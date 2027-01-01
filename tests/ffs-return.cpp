// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
#include <sys/stat.h>
int main(int argc,char**argv){
    REQUIRE(argc>=6&&argc<=9);
    const u32 block=argc>=7?std::atoi(argv[6]):16384;
    REQUIRE(block==4096||block==8192||block==16384||block==32768||block==65536);
    const u32 first=block>=32768?block:16384;
    const u32 fragment=argc==9?std::atoi(argv[8]):0;
    const u32 bytes=argc>=8?std::atoi(argv[7]):64u<<20;
    REQUIRE(bytes>=(16u<<20)&&bytes<=(128u<<20));
    const u32 summary=first+(block<8192?8192:block)+block+128*1024;
    Driver d(argv[1],"ufs1");
    Disk disk(512,bytes);
    FILE *f=nullptr;
    const bool net=!std::strcmp(argv[3],"NetBSD");
    const bool format=!std::strcmp(argv[2],"format");
    auto h=disk.host(true);
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);REQUIRE(m);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    char expected[32]{};
    int size=std::snprintf(expected,sizeof expected,"native-%s",argv[3]);REQUIRE(size>0&&size<32);
    if(format){
        auto builder=disk.host();builder.options_format_id="ufs1";
        builder.options_data=net?"netbsd":"openbsd";builder.options_bytes=net?6:7;
        const u32 variant=!std::strcmp(argv[4],"sparc64")?2u:1u;
        auto bad=builder;bad.volume_bytes-=512;
        REQUIRE(d.v->format(&bad,variant,"",0)==IFS_FS_UNSUPPORTED);
        REQUIRE(d.v->format(&builder,variant,"label",0)==IFS_FS_UNSUPPORTED);
        REQUIRE(d.v->format(&builder,variant,"",2)==IFS_FS_UNSUPPORTED);
        if(!net)REQUIRE(d.v->format(&builder,2,"",0)==IFS_FS_UNSUPPORTED);
        REQUIRE(!disk.io.writes&&!disk.allocated);
        std::memset(disk.image.data(),0xa5,8192);
        REQUIRE(d.v->format(&builder,variant,"",131072)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
        bad.volume_bytes=(16u<<20)+summary;
        REQUIRE(d.v->format(&bad,variant,"",block)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
        char options[64];
        auto maker=builder;
        if(fragment){
            for(auto suffix:{"", "0","0512","1025","256","16384","4096x"}){
                maker.options_bytes=std::snprintf(options,sizeof options,"%s,fragment=%s",net?"netbsd":"openbsd",suffix);
                maker.options_data=options;
                REQUIRE(d.v->format(&maker,variant,"",block)==IFS_FS_UNSUPPORTED&&!disk.io.writes);
            }
            maker.options_bytes=std::snprintf(options,sizeof options,"%s,fragment=%u",net?"netbsd":"openbsd",fragment);
            maker.options_data=options;
        }
        OK(d.v->format(&maker,variant,"",argc>=7?block:0));
        if(fragment){
            const u8*p=disk.image.data()+8192;
            auto field=[&](u32 k){
                u32 x=0;for(u32 i=0;i<4;i++)x=x*256+p[k+(variant==2?i:3-i)];
                return x;
            };
            REQUIRE(field(52)==fragment&&field(56)==block/fragment);
            REQUIRE(field(160)%fragment==0&&field(160)<=block);
            if(fragment<2048)REQUIRE(field(160)>fragment);
            REQUIRE(d.c->mount(&maker,&v,&info)!=0&&!v);
        }
        for(u32 j=0;j<8192;j++)REQUIRE(disk.image[j]==0xa5);
        OK(d.c->mount(&builder,&v,&info));REQUIRE(info.total_bytes==bytes);
        if(bytes%(16u<<20)){
            // Force real allocation in the short final group. Verify its
            // last data after a cold mount before returning to the guest.
            OK(d.c->create(v,"/end-of-volume",IFS_FS_ENTRY_FILE));
            std::vector<u8>fill((bytes/(16u<<20))*(16u<<20),'E');
            OK(d.c->write(v,"/end-of-volume",0,fill.data(),fill.size()));
            OK(d.c->unmount(v));OK(d.c->mount(&builder,&v,&info));
            char end=0;OK(d.c->read(v,"/end-of-volume",fill.size()-1,&end,1));REQUIRE(end=='E');
        }
        OK(d.c->create(v,"/vendor",IFS_FS_ENTRY_DIRECTORY));
        OK(d.c->create(v,"/vendor/text",IFS_FS_ENTRY_FILE));
        OK(d.c->write(v,"/vendor/text",0,expected,size));
        OK(m->hardlink(v,"/vendor/text","/second"));
        OK(m->symlink(v,"/link","vendor/text"));
        OK(d.c->create(v,"/vendor/large",IFS_FS_ENTRY_FILE));
        OK(d.c->write(v,"/vendor/large",14*block,"indirect",8));
        OK(d.c->unmount(v));REQUIRE(!disk.allocated&&disk.io.writes);
        disk.io={};
    }else{
        struct stat st{};
        REQUIRE(!lstat(argv[2],&st)&&S_ISREG(st.st_mode)&&u64(st.st_size)==disk.image.size());
        f=std::fopen(argv[2],"rb");REQUIRE(f);
        REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    }
    if(!format&&!std::strcmp(argv[5],"returned")){
        if(!net){
            const auto p=disk.image.data()+8192;u32 flags=0;std::memcpy(&flags,p+1308,4);
            std::printf("OpenBSD block=%u clean=%u legacy=%02x flags=%08x\n",block,p[209],p[211],flags);
            std::fflush(stdout);
        }
        OK(d.c->mount(&h,&v,&info));REQUIRE(info.total_bytes==bytes&&info.block_bytes==block);
        REQUIRE(info.variant==(!std::strcmp(argv[4],"sparc64")?2u:1u));
        char out[8];
        for(auto path:{"/provider-link","/exchange/renamed"}){
            OK(d.c->read(v,path,0,out,8));REQUIRE(!std::memcmp(out,"returned",8));
        }
        OK(d.c->read(v,"/exchange/large",14*block,out,8));REQUIRE(!std::memcmp(out,"boundary",8));
        if(bytes%(16u<<20)){
            const u32 fill=bytes/(16u<<20)*(16u<<20);
            OK(d.c->read(v,"/end-of-volume",fill-8,out,8));REQUIRE(!std::memcmp(out,"EEEEEEEE",8));
        }
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
        OK(d.c->unmount(v));REQUIRE(!disk.allocated&&!disk.io.writes);
        if(!net){
            auto rw=disk.host();rw.options_format_id="ufs1";rw.options_data="openbsd";rw.options_bytes=7;
            for(u32 pos:{8192u+1308,8192u+1310,first+1308}){
                disk.image[pos]^=1;
                REQUIRE(d.c->mount(&h,&v,&info)!=0&&!v);
                REQUIRE(d.c->mount(&rw,&v,&info)!=0&&!v&&!disk.io.writes&&!disk.allocated);
                disk.image[pos]^=1;
            }
            const auto flags=disk.image.data()+8192+1308;
            u8 saved[4];std::memcpy(saved,flags,4);
            OK(d.c->mount(&rw,&v,&info));
            OK(d.c->write(v,"/exchange/renamed",0,"verified",8));OK(d.c->unmount(v));
            REQUIRE(!std::memcmp(saved,flags,4));
            OK(d.c->mount(&h,&v,&info));OK(d.c->read(v,"/provider-link",0,out,8));
            REQUIRE(!std::memcmp(out,"verified",8));
            OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(d.c->unmount(v));REQUIRE(!disk.allocated);
        }
        std::printf("Cold %s %s %u bytes, %u byte blocks, kernel edits and ownership PASS\n",argv[3],argv[4],bytes,block);
        return 0;
    }
    for(int i=0;i<2;i++){
        OK(d.c->mount(&h,&v,&info));
        REQUIRE(info.variant==(!std::strcmp(argv[4],"sparc64")?2u:1u)&&info.block_bytes==block);
        char out[32]{};u32 got=0;
        for(auto path:{"/vendor/text","/second"}){
            OK(d.c->read(v,path,0,out,size));REQUIRE(!std::memcmp(out,expected,size));
        }
        OK(m->readlink(v,"/link",out,sizeof out,&got));
        REQUIRE(got==11&&!std::memcmp(out,"vendor/text",11));
        OK(d.c->read(v,"/vendor/large",14*block-8,out,16));
        REQUIRE(!std::memcmp(out,"\0\0\0\0\0\0\0\0indirect",16));
        OK(d.c->unmount(v));REQUIRE(!disk.io.writes&&!disk.allocated);
    }
    auto rw=disk.host();REQUIRE(d.c->mount(&rw,&v,&info)!=0&&!v);
    rw.options_format_id="ufs1";
    rw.options_data=net?"openbsd":"netbsd";rw.options_bytes=net?7:6;
    REQUIRE(d.c->mount(&rw,&v,&info)!=0&&!v);
    rw.options_data=net?"netbsd":"openbsd";rw.options_bytes=net?6:7;
    REQUIRE(!disk.io.writes&&!disk.allocated);
    // No preference may excuse an inconsistent current total, summary
    // or alternate geometry. Check the primary in both byte orders.
    const auto original=disk.image;
    for(u32 pos:{8192u+1016,8192u+1024,first+52,summary+4}){
        disk.image[pos]^=1;
        REQUIRE(d.c->mount(&rw,&v,&info)!=0&&!v&&!disk.io.writes&&!disk.allocated);
        disk.image[pos]^=1;
    }
    // Damage accounting only. Demand a complete ownership proof on
    // both origins, and feed the repaired image to the real guest.
    const bool big=!std::strcmp(argv[4],"sparc64");
    auto field=[&](const u8*p){
        u32 x=0;for(u32 j=0;j<4;j++)x=x*256+p[big?j:3-j];return x;
    };
    const auto sb=original.data()+8192;
    const auto F=field(sb+52),cg=field(sb+12)*F,cs=field(sb+152)*F;
    REQUIRE(u64(cg)+160<bytes&&u64(cs)+16<bytes);
    auto repair=[&](){
        disk.io={};OK(d.c->mount(&rw,&v,&info));REQUIRE(!disk.io.writes);
        Entry held{};held.structure_bytes=sizeof held;
        REQUIRE(d.c->stat(v,"/second",&held)==IFS_FS_BUSY);
        u64 fixed=0;OK(d.v->repair(v,0,&fixed));REQUIRE(fixed==1);
        const auto cost=disk.io;REQUIRE(cost.writes&&cost.flushes);
        OK(d.v->repair(v,0,&fixed));REQUIRE(!fixed&&disk.io.writes==cost.writes);
        OK(d.c->unmount(v));REQUIRE(!disk.allocated);
        OK(d.c->mount(&h,&v,&info));char text[32]{};
        OK(d.c->read(v,"/second",0,text,size));REQUIRE(!std::memcmp(expected,text,size));
        OK(d.c->unmount(v));REQUIRE(!disk.allocated);
        return cost;
    };
    u64 interrupted=0,cuts=0;
    for(u8 state:{0,2}){
        disk.image=original;disk.image[8192+209]=state;
        disk.image[8192+1016]^=1;disk.image[cg+28]^=1;disk.image[cs+4]^=1;
        if(!net)disk.image[8192+196]^=1;
        const auto broken=disk.image;
        disk.io={};REQUIRE(d.c->mount(&h,&v,&info)!=0&&!v&&!disk.io.writes&&!disk.allocated);
        auto reject=[&](u32 pos){
            disk.image[pos]^=1;disk.io={};
            REQUIRE(d.c->mount(&rw,&v,&info)!=0&&!v&&!disk.io.writes&&!disk.allocated);
            disk.image[pos]^=1;REQUIRE(disk.image==broken);
        };
        reject(first+52);reject(8192+1112);reject(cg+field(original.data()+cg+96));
        reject(cg+field(original.data()+cg+92));
        const auto cost=repair();
        const auto result=disk.image;REQUIRE(result==original);
        if(block==16384&&bytes==(64u<<20)&&!fragment)for(u32 mode:{0u,1u,2u,3u}){
            for(u64 k=1;k<=(mode==2?cost.flushes:cost.writes);k++){
                disk.image=broken;disk.io={};auto trial=rw;
                if(mode==1)trial.write_at=[](void*ctx,u64 off,const void*src,u32 n){
                    auto&store=*static_cast<Disk*>(ctx);REQUIRE(store.valid(off,n));
                    const bool fail=++store.io.writes==store.fail_write;
                    std::memcpy(store.image.data()+off,src,fail?n/2:n);return fail?-1:0;
                };
                // Disappear immediately after a sector reaches storage.
                // Keep refusing rollback writes until a new attachment.
                if(mode==3)trial.write_at=[](void*ctx,u64 off,const void*src,u32 n){
                    auto&store=*static_cast<Disk*>(ctx);REQUIRE(store.valid(off,n));
                    if(++store.io.writes>store.fail_write)return -1;
                    std::memcpy(store.image.data()+off,src,n);
                    return store.io.writes==store.fail_write?-1:0;
                };
                OK(d.c->mount(&trial,&v,&info));disk.io={};
                (mode==2?disk.fail_flush:disk.fail_write)=k;
                u64 fixed=0;REQUIRE(d.v->repair(v,0,&fixed)==IFS_FS_IO_ERROR&&!fixed);
                disk.fail_write=disk.fail_flush=0;
                REQUIRE(d.c->unmount(v)==(mode==3?IFS_FS_IO_ERROR:IFS_FS_OK));
                if(mode==3){
                    REQUIRE(!disk.allocated);
                    if(disk.image[8192+209]==1)REQUIRE(disk.image==result);
                    else{repair();REQUIRE(disk.image==result);}
                    ++cuts;continue;
                }
                REQUIRE(!disk.allocated&&disk.image==broken);
                repair();REQUIRE(disk.image==result);++interrupted;
            }
        }
    }
    std::printf("Recovered %s %s, both dirty flags, eight contradictions, %llu retries and %llu storage cuts PASS\n",
                argv[3],argv[4],(unsigned long long)interrupted,(unsigned long long)cuts);
    disk.io={};
    OK(d.c->mount(&rw,&v,&info));
    u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    REQUIRE(d.v->resize(v,disk.image.size(),0)==IFS_FS_UNSUPPORTED);
    const u32 flags=2;
    REQUIRE(m->set_xattr(v,"/","system.ufs1.features",&flags,4,0)==IFS_FS_UNSUPPORTED);
    OK(d.c->write(v,"/second",0,"shared",6));
    OK(d.c->create(v,"/exchange",IFS_FS_ENTRY_DIRECTORY));
    OK(d.c->create(v,"/exchange/temp",IFS_FS_ENTRY_FILE));
    OK(d.c->write(v,"/exchange/temp",0,"provider",8));
    OK(m->hardlink(v,"/exchange/temp","/provider-link"));
    OK(m->symlink(v,"/provider-sym","exchange/renamed"));
    OK(d.c->rename(v,"/exchange/temp","/exchange/renamed"));
    OK(d.c->create(v,"/exchange/large",IFS_FS_ENTRY_FILE));
    std::vector<u8> payload(14*block+8,'x');
    std::memcpy(payload.data()+14*block,"boundary",8);
    OK(d.c->write(v,"/exchange/large",0,payload.data(),payload.size()));
    OK(d.c->truncate(v,"/vendor/large",block+1));
    OK(d.c->create(v,"/gone",IFS_FS_ENTRY_FILE));OK(d.c->remove(v,"/gone"));
    OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    OK(d.c->unmount(v));REQUIRE(disk.io.writes&&!disk.allocated);
    for(u32 g=0;g*16777216u<bytes;g++){
        u32 pos=g*16777216+first;
        REQUIRE(!std::memcmp(original.data()+pos,disk.image.data()+pos,8192));
    }
    OK(d.c->mount(&h,&v,&info));char out[16]{};
    OK(d.c->read(v,"/exchange/large",14*block,out,8));REQUIRE(!std::memcmp(out,"boundary",8));
    OK(d.c->read(v,"/provider-link",0,out,8));REQUIRE(!std::memcmp(out,"provider",8));
    OK(d.c->read(v,"/vendor/text",0,out,6));REQUIRE(!std::memcmp(out,"shared",6));
    OK(d.c->unmount(v));REQUIRE(!disk.allocated);
    f=std::fopen(argv[5],"wbx");REQUIRE(f);
    REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    std::printf("Read %s %s %s UFS1 block %u, hard link, short symlink and indirect data twice PASS\n",format?"provider-formatted":"native",argv[3],argv[4],block);
}
