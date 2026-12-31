// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void test_quotas(Driver&driver,u32 variant,bool wide){
    const bool classic=variant>2,big=wide||variant==2;
    const u32 width=classic?20:wide?64:32,header=wide?64:0,size=wide?8:4;
    Disk disk(512,classic?15884u*512:16u<<20);
    auto c=driver.c;auto ops=driver.v;auto h=disk.host();
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_METADATA);
    OK(ops->format(&h,variant,"",0));
    Info info{sizeof(Info)};void*v=nullptr;OK(c->mount(&h,&v,&info));
    const char*accounts=classic?"/quotas":"/quota.user";
    const char*groups="/quota.group";
    auto set=[&](u8*p,u64 value,u32 bytes){
        for(u32 i=0;i<bytes;i++){p[big?bytes-i-1:i]=value;value>>=8;}
    };
    auto read=[&](const u8*p,u32 bytes){
        u64 n=0;for(u32 i=0;i<bytes;i++)n=n*256+p[big?i:bytes-i-1];return n;
    };
    auto setup=[&](const char*path,bool group){
        std::vector<u8> file(header+16*width);
        if(wide){
            std::memcpy(file.data(),"QUOTA64",8);
            set(file.data()+8,0x20081104,4);set(file.data()+12,64,4);set(file.data()+16,64,4);
        }
        auto base=file.data()+header;
        if(!classic)set(base+6*size,60,size);
        auto user=base+width*7;
        set(user,1000,size);set(user+size,1,size);set(user+3*size,3,classic?2:size);
        if(classic){user[18]=1;user[19]=2;}
        if(group)set(base+4*width+3*size,1,size);
        OK(c->create(v,path,IFS_FS_ENTRY_FILE));OK(c->write(v,path,0,file.data(),file.size()));
    };
    setup(accounts,false);if(!classic)setup(groups,true);
    OK(c->create(v,"/file",IFS_FS_ENTRY_FILE));OK(c->unmount(v));
    auto quota=h;quota.options_format_id="ufs1";
    const char*mode=classic?"userquota":"userquota,groupquota";
    quota.options_data=mode;quota.options_bytes=std::strlen(mode);
    quota.realtime_ns=[](void*)->u64{return 400000000ull*1000000000;};
    OK(c->mount(&quota,&v,&info));
    auto assign=[&](const char*name,u32 user,u32 group){
        IfsFsMetadataV2 meta{sizeof(IfsFsMetadataV2)};
        meta.mask=IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP;meta.owner=user;meta.group=group;
        return m->set(v,name,&meta);
    };
    auto record=[&](const char*path,u32 id,u32 off,u32 len){
        u8 buf[8]{};OK(c->read(v,path,header+u64(width)*id+off,buf,len));return read(buf,len);
    };
    auto blocks=[&](const char*path,u32 id){return record(path,id,2*size,size);};
    auto files=[&](const char*path,u32 id){return record(path,id,classic?16:5*size,classic?2:size);};
    REQUIRE(c->remove(v,accounts)==IFS_FS_ACCESS);
    REQUIRE(c->write(v,accounts,0,"z",1)==IFS_FS_ACCESS);
    if(classic)REQUIRE(ops->resize(v,quota.volume_bytes,0)==IFS_FS_UNSUPPORTED);
    else{
        auto written=disk.io.writes;OK(ops->resize(v,quota.volume_bytes,0));REQUIRE(disk.io.writes==written);
    }
    if(!classic){
        REQUIRE(assign("/file",7,4)==IFS_FS_ACCESS);
        REQUIRE(!files(accounts,7)&&!files(groups,4));
    }
    OK(assign("/file",7,7));REQUIRE(files(accounts,7)==1);
    OK(c->write(v,"/file",0,"A",1));
    const u64 charge=blocks(accounts,7);REQUIRE(charge&&charge<=info.block_bytes/512);
    if(!classic){
        REQUIRE(files(groups,7)==1&&blocks(groups,7)==charge);
        REQUIRE(record(accounts,7,6*size,size)==400000060);
    }
    if(!classic){
        auto snap=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_SNAPSHOTS);
        const u64 root_blocks=blocks(accounts,0),root_files=files(accounts,0);u64 id=0;
        OK(snap->create(v,"frozen",&id));REQUIRE(id&&files(accounts,0)==root_files+1);
        REQUIRE(blocks(accounts,0)>root_blocks&&blocks(groups,0)>root_blocks);
        OK(assign("/file",129,130));OK(c->unmount(v));OK(c->mount(&quota,&v,&info));
        REQUIRE(files(accounts,129)==1&&files(groups,130)==1&&!files(accounts,7));
        OK(snap->revert(v,id,0));REQUIRE(files(accounts,7)==1&&blocks(groups,7)==charge);
        REQUIRE(blocks(accounts,0)==root_blocks&&files(groups,0)==root_files);
        OK(snap->create(v,"first",&id));u64 second=0;OK(snap->create(v,"second",&second));
        OK(snap->remove(v,second));OK(snap->remove(v,id));
        OK(c->unmount(v));const auto starting=disk.image;OK(c->mount(&quota,&v,&info));
        REQUIRE(files(accounts,0)==root_files&&blocks(accounts,0)==root_blocks);
        OK(snap->create(v,"older",&id));OK(snap->create(v,"middle",&second));
        OK(assign("/file",129,130));
        u64 newest=0;OK(snap->create(v,"newest",&newest));OK(c->unmount(v));
        const auto prior=disk.image;
        for(u32 fault=0;fault<=6;fault++){
            disk.image=prior;OK(c->mount(&quota,&v,&info));
            if(!fault)OK(snap->revert(v,second,0));
            else{
                disk.fail_flush=disk.io.flushes+fault;
                REQUIRE(snap->revert(v,second,0)==IFS_FS_IO_ERROR);
                REQUIRE(c->unmount(v)==IFS_FS_IO_ERROR&&!disk.allocated);disk.fail_flush=0;
                OK(c->mount(&quota,&v,&info));
                if(fault<5)OK(snap->revert(v,second,0));
                else{u64 fixed=0;OK(ops->repair(v,0,&fixed));REQUIRE(fixed==(fault==5?1u:0u));}
            }
            REQUIRE(files(accounts,7)==1&&blocks(groups,7)==charge);
            REQUIRE(blocks(accounts,0)==root_blocks&&files(groups,0)==root_files+1);
            REQUIRE(record(accounts,7,6*size,size)==400000060);
            REQUIRE(c->write(v,accounts,0,"a",1)==IFS_FS_ACCESS);
            Entry empty{sizeof(Entry)};OK(c->stat(v,"/older",&empty));REQUIRE(!empty.size_bytes);
            OK(c->remove(v,"/older"));OK(c->unmount(v));REQUIRE(!disk.allocated);
        }
        disk.image=prior;OK(c->mount(&quota,&v,&info));OK(snap->revert(v,newest,0));
        REQUIRE(files(accounts,129)==1&&files(groups,130)==1&&!files(accounts,7));
        const auto sectors=[&](u32 rows){return ((header+rows*width+4095)/4096)*8;};
        const auto enlarged=root_blocks+sectors(130)+sectors(131)-2*sectors(16);
        REQUIRE(files(accounts,0)==root_files+2&&blocks(accounts,0)==enlarged);
        REQUIRE(files(groups,0)==root_files+2&&blocks(groups,0)==enlarged);
        OK(c->remove(v,"/older"));OK(c->remove(v,"/middle"));OK(assign("/file",7,7));
        REQUIRE(files(accounts,0)==root_files&&blocks(accounts,0)==enlarged);
        OK(c->unmount(v));disk.image=starting;OK(c->mount(&quota,&v,&info));
        std::puts("Quota restore from middle and newest snapshots and six cold interruptions PASS");
        OK(c->unmount(v));OK(c->mount(&quota,&v,&info));
        REQUIRE(files(accounts,0)==root_files&&blocks(accounts,0)==root_blocks);
    }
    OK(m->hardlink(v,"/file","/alias"));REQUIRE(files(accounts,7)==1);
    OK(c->remove(v,"/file"));REQUIRE(files(accounts,7)==1);
    OK(c->create(v,"/two",IFS_FS_ENTRY_FILE));OK(assign("/two",7,7));
    OK(c->create(v,"/three",IFS_FS_ENTRY_FILE));REQUIRE(assign("/three",7,7)==IFS_FS_ACCESS);
    REQUIRE(files(accounts,7)==2);
    // Grow beyond twelve direct blocks and include the indirect page
    // in the root charge. A denied group transfer cannot grow either table.
    const u32 next=8192;
    if(!classic){
        const auto before=disk.image;REQUIRE(assign("/three",next,4)==IFS_FS_ACCESS);
        REQUIRE(before==disk.image);
        REQUIRE(assign("/three",UINT32_MAX,0)==IFS_FS_NO_SPACE);
    }
    OK(assign("/three",next,next));REQUIRE(files(accounts,next)==1);
    if(!classic)REQUIRE(files(groups,next)==1);
    Entry quota_file{sizeof(Entry)};OK(c->stat(v,accounts,&quota_file));
    REQUIRE(quota_file.size_bytes==header+u64(next+1)*width);
    OK(c->write(v,"/three",0,"x",1));REQUIRE(blocks(accounts,next)==charge);
    OK(assign("/three",16,0));REQUIRE(files(accounts,16)==1&&!files(accounts,next));
    if(classic){
        u8 limits[20]{};set(limits,500,4);set(limits+4,1,4);set(limits+14,1,2);
        limits[18]=1;limits[19]=2;
        auto op=[&](const char*key,const void*p,u32 bytes){
            return m->set_xattr(v,accounts,key,p,bytes,0);
        };
        auto fetch=[&](u8*row){
            u32 n=0;OK(m->get_xattr(v,accounts,"system.ufs1.quota.16",row,20,&n));REQUIRE(n==20);
        };
        u32 needed=0;
        REQUIRE(m->get_xattr(v,accounts,"system.ufs1.quota.16",nullptr,0,&needed)==IFS_FS_NO_SPACE&&needed==20);
        REQUIRE(op("system.ufs1.quota.65536",limits,20)==IFS_FS_INVALID);
        REQUIRE(op("system.ufs1.quota.16",limits,19)==IFS_FS_INVALID);
        OK(op("system.ufs1.quota.16",limits,20));
        u8 usage[8]={1},row[20];set(usage+4,charge,4);
        OK(op("system.ufs1.setduse.16",usage,8));
        OK(op("system.ufs1.dowarn.16",nullptr,0));fetch(row);
        REQUIRE(!row[18]&&row[19]==1&&read(row+8,4)==charge);
        OK(op("system.ufs1.dowarn.16",nullptr,0));fetch(row);
        REQUIRE(!row[18]&&!row[19]);
        REQUIRE(c->write(v,"/three",info.block_bytes,"x",1)==IFS_FS_ACCESS);
        const u8 warnings[2]={2,1};OK(op("system.ufs1.setwarn.16",warnings,2));fetch(row);
        REQUIRE(row[18]==2&&row[19]==1);
        OK(c->write(v,"/three",info.block_bytes,"x",1));OK(c->truncate(v,"/three",0));
        fetch(row);REQUIRE(row[18]==3);
        OK(op("system.ufs1.quota.65535",limits,20));
        OK(c->stat(v,accounts,&quota_file));REQUIRE(quota_file.size_bytes==65536*20);
    }
    OK(c->unmount(v));
    if(classic){
        OK(c->mount(&h,&v,&info));u8 none=0;
        OK(c->write(v,accounts,7*width+18,&none,1));OK(c->unmount(v));
    }
    quota.realtime_ns=[](void*)->u64{return 400000061ull*1000000000;};
    OK(c->mount(&quota,&v,&info));
    REQUIRE(c->write(v,"/alias",info.block_bytes,"B",1)==IFS_FS_ACCESS);
    Entry e{sizeof(Entry)};OK(c->stat(v,"/alias",&e));REQUIRE(e.size_bytes==1);
    REQUIRE(blocks(accounts,7)==charge);
    OK(c->truncate(v,"/alias",0));REQUIRE(!blocks(accounts,7));
    if(classic)REQUIRE(record(accounts,7,18,1)==3);
    OK(c->write(v,"/alias",0,"C",1));
    OK(assign("/alias",8,8));REQUIRE(!blocks(accounts,7)&&blocks(accounts,8)==charge);
    if(!classic)REQUIRE(!blocks(groups,7)&&blocks(groups,8)==charge);
    OK(c->remove(v,"/two"));OK(c->unmount(v));OK(c->mount(&quota,&v,&info));
    REQUIRE(!files(accounts,7)&&files(accounts,8)==1&&files(accounts,16)==1&&!files(accounts,next));
    if(classic)REQUIRE(record(accounts,65535,4,4)==1);
    else{
        u64 limit[8]={1000,1,999999,3,0,999999,5,6},report[8]{};u32 got=0;
        const char*key="system.ufs1.quota.8";
        auto write_quota=[&](){return m->set_xattr(v,accounts,key,limit,64,0);};
        auto read_quota=[&](){return m->get_xattr(v,accounts,key,report,64,&got);};
        REQUIRE(m->get_xattr(v,accounts,key,report,32,&got)==IFS_FS_NO_SPACE&&got==64);
        REQUIRE(m->set_xattr(v,groups,"system.ufs1.quota.4294967295",limit,64,0)==IFS_FS_INVALID);
        OK(write_quota());OK(read_quota());
        REQUIRE(got==64&&report[0]==1000&&report[1]==1&&report[2]==charge&&report[3]==3&&
                report[5]==1&&report[6]==400000121);
        if(!wide){limit[0]=u64(UINT32_MAX)+1;REQUIRE(write_quota()==IFS_FS_INVALID);limit[0]=1000;}
        limit[0]=0;limit[1]=0;OK(write_quota());OK(read_quota());REQUIRE(!report[0]&&report[2]==charge);
        // More than four GB of logical rows, even on a 16 MB volume.
        // Both IDs are beyond the first double-indirect subtree.
        const u32 high=0x10000005,other=0x10000011;
        const auto before=disk.image;
        REQUIRE(assign("/alias",high,4)==IFS_FS_ACCESS&&before==disk.image);
        limit[0]=charge;
        OK(m->set_xattr(v,accounts,"system.ufs1.quota.268435461",limit,64,0));
        REQUIRE(assign("/alias",high,other)==IFS_FS_ACCESS);
        limit[0]=charge+1;OK(m->set_xattr(v,accounts,"system.ufs1.quota.268435461",limit,64,0));
        OK(assign("/alias",high,other));OK(c->unmount(v));OK(c->mount(&quota,&v,&info));
        OK(c->stat(v,accounts,&quota_file));
        REQUIRE(quota_file.size_bytes==header+(u64(high)+1)*width);
        REQUIRE(files(accounts,high)==1&&blocks(accounts,high)==charge&&files(groups,other)==1);
        REQUIRE(!files(accounts,8)&&!files(groups,8)&&!files(accounts,high-1));
        REQUIRE(record(accounts,7,0,size)==1000);
        OK(assign("/alias",8,8));REQUIRE(!files(accounts,high)&&!files(groups,other));
        REQUIRE(files(accounts,8)==1&&blocks(groups,8)==charge);
    }
    char byte=0;OK(c->read(v,"/alias",0,&byte,1));REQUIRE(byte=='C');
    // A physical disk with space can still hit a user or group quota.
    // Exercise the legacy warning format and both sparse FreeBSD widths.
    auto io=(const IfsFsHandlesV2*)ifs_fs_group_v2(driver.api,IFS_FS_GROUP_HANDLES);
    const u32 B=info.block_bytes;
    std::vector<u8> data(4*B),back(4*B);
    for(u32 j=0;j<data.size();j++)data[j]=u8(j^(j>>9));
    auto cap=[&](const char*file,u32 sectors){
        if(classic){
            u8 limits[20]{};set(limits,sectors,4);limits[18]=limits[19]=3;
            return m->set_xattr(v,file,"system.ufs1.quota.8",limits,sizeof limits,0);
        }
        u64 limits[8]={sectors,0,0,0,0,0,0,0};
        return m->set_xattr(v,file,"system.ufs1.quota.8",limits,sizeof limits,0);
    };
    for(u32 k=0;k<(classic?1u:2u);k++){
        const char*file=k?groups:accounts;
        OK(cap(file,2*B/512+1));
        void*t=nullptr;u32 n=0;
        OK(io->open(v,"/alias",IFS_FS_OPEN_WRITE|IFS_FS_OPEN_READ|IFS_FS_OPEN_TRUNCATE,&t));
        OK(io->pwrite(v,t,0,data.data(),data.size(),&n));REQUIRE(n==2*B);
        REQUIRE(blocks(accounts,8)==2*B/512);
        if(!classic)REQUIRE(blocks(groups,8)==2*B/512);
        REQUIRE(io->pwrite(v,t,2*B,"x",1,&n)==IFS_FS_ACCESS&&!n);
        OK(io->pwrite(v,t,2*B-3,"last",4,&n));REQUIRE(n==3);
        OK(io->close(v,t));OK(c->unmount(v));OK(c->mount(&quota,&v,&info));
        OK(io->open(v,"/alias",IFS_FS_OPEN_READ,&t));
        OK(io->pread(v,t,0,back.data(),back.size(),&n));REQUIRE(n==2*B);
        REQUIRE(!std::memcmp(back.data(),data.data(),2*B-3)&&!std::memcmp(back.data()+2*B-3,"las",3));
        OK(io->close(v,t));OK(cap(file,0));
        OK(c->write(v,"/alias",2*B,"t",1));REQUIRE(blocks(file,8)>2*B/512);
    }
    u64 errors=1;OK(ops->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("UFS1 quota format %u width %u, limits, hard links, transfers, expiration and short quota writes PASS\n",variant,width);
}
