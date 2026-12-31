// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==2||argc==3);Driver d(argv[1],"ufs1");
    auto c=d.c;auto snap=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_SNAPSHOTS);
    for(bool shared:{false,true})for(u32 variant:{1,2}){
        Disk disk(512);auto h=disk.host();void*v=nullptr;
        Info info{};info.structure_bytes=sizeof info;
        OK(d.v->format(&h,variant,"HISTORY",shared?10:0));OK(c->mount(&h,&v,&info));
        OK(c->create(v,"/value",IFS_FS_ENTRY_FILE));
        constexpr u32 mb=1u<<20;
        if(shared){
            std::vector<u8> bulk(35*mb,'*');
            OK(c->create(v,"/bulk",IFS_FS_ENTRY_FILE));OK(c->write(v,"/bulk",0,bulk.data(),bulk.size()));
        }
        u64 ids[20]{},errors=1;IfsFsSnapshotV2 entry{};
        char name[24];char data=0;
        for(int j=0;j<20;j++){
            data='A'+j;
            OK(c->write(v,"/value",0,&data,1));
            std::snprintf(name,sizeof name,"point%02d",j);
            OK(snap->create(v,name,&ids[j]));OK(snap->list(v,j,&entry));
            REQUIRE(ids[j]==entry.id);
            OK(d.v->check(v,0,&errors));REQUIRE(!errors);
            if(!shared&&argc==3&&variant==1&&j==1){
                auto fp=std::fopen(argv[2],"wbx");REQUIRE(fp);
                REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),fp)==disk.image.size()&&!std::fclose(fp));
            }
        }
        auto writes=disk.io.writes;u64 id=0;
        REQUIRE(snap->create(v,"overflow",&id)==IFS_FS_NO_SPACE&&!id&&disk.io.writes==writes);
        OK(c->write(v,"/value",0,"Z",1));
        if(shared)OK(c->truncate(v,"/bulk",mb));
        OK(c->unmount(v));
        auto saved=disk.image;
        for(int j:{0,9,19}){
            disk.image=saved;
            OK(c->mount(&h,&v,&info));OK(snap->revert(v,ids[j],0));
            OK(c->unmount(v));const auto clean=disk.image;
            disk.image=saved;
            OK(c->mount(&h,&v,&info));disk.fail_flush=disk.io.flushes+3;
            REQUIRE(snap->revert(v,ids[j],0)!=0&&c->unmount(v)!=0);disk.fail_flush=0;
            OK(c->mount(&h,&v,&info));writes=disk.io.writes;
            u64 fixed=1;
            REQUIRE(d.v->repair(v,0,&fixed)==IFS_FS_BUSY&&!fixed&&writes==disk.io.writes);
            OK(snap->revert(v,ids[j],0));REQUIRE(clean==disk.image);
            OK(c->read(v,"/value",0,&data,1));REQUIRE(data=='A'+j);
            if(shared){OK(c->read(v,"/bulk",35*mb-1,&data,1));REQUIRE(data=='*');}
            REQUIRE(snap->list(v,0,&entry)==IFS_FS_END);
            if(j){
                Entry e{};e.structure_bytes=sizeof e;
                OK(c->stat(v,"/point00",&e));REQUIRE(!e.size_bytes);
            }
            OK(d.v->check(v,0,&errors));REQUIRE(!errors);
            OK(c->unmount(v));
        }
        disk.image=saved;OK(c->mount(&h,&v,&info));
        OK(snap->remove(v,ids[5]));OK(snap->list(v,5,&entry));REQUIRE(entry.id==ids[6]);
        OK(snap->remove(v,ids[0]));OK(snap->list(v,0,&entry));REQUIRE(entry.id==ids[1]);
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));
        for(int j=17;j>=0;j--){
            OK(snap->list(v,j,&entry));OK(snap->remove(v,entry.id));OK(d.v->check(v,0,&errors));REQUIRE(!errors);
            REQUIRE(snap->list(v,j,&entry)==IFS_FS_END);
        }
        OK(c->read(v,"/value",0,&data,1));REQUIRE(data=='Z');
        OK(c->unmount(v));REQUIRE(!disk.allocated);
        std::printf("UFS1 twenty snapshots, restore at three ages, removal and remount order %u shared SUJ %d PASS\n",variant,shared);
    }
}
