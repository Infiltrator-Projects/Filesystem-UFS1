// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==3||argc==4);
    Driver d(argv[1],"ufs1");auto c=d.c;
    auto snap=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_SNAPSHOTS);
    Disk disk(512);auto h=disk.host();
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    auto f=std::fopen(argv[2],"rb");REQUIRE(f);
    REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&
            std::fgetc(f)==EOF&&!std::ferror(f)&&!std::fclose(f));
    auto origin=disk.image;const bool pair=argc==4;
    auto check=[&](const char*word,const char*shared){
        char b[7]{};
        OK(c->read(v,"/plain",0,b,6));REQUIRE(!std::memcmp(b,word,6));
        OK(c->read(v,"/shared",524288,b,7));REQUIRE(!std::memcmp(b,shared,7));
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    };
    auto examine=[&](const char*path,const char*word){
        Disk view(512);auto ro=view.host(true);void*o=nullptr;
        for(u32 k=0;k<view.image.size();k+=65536)
            OK(c->read(v,path,k,view.image.data()+k,65536));
        OK(c->unmount(v));OK(c->mount(&ro,&o,&info));char b[7]{};
        OK(c->read(o,"/plain",0,b,6));REQUIRE(!std::memcmp(b,word,6));
        OK(c->read(o,"/shared",524288,b,7));REQUIRE(!std::memcmp(b,"olddata",7));
        OK(c->unmount(o));REQUIRE(!view.allocated);OK(c->mount(&h,&v,&info));
    };
    for(int route=0;route<(pair?4:1);route++){
        std::memcpy(disk.image.data(),origin.data(),origin.size());
        OK(c->mount(&h,&v,&info));
        IfsFsSnapshotV2 a{},b{},last{};OK(snap->list(v,0,&a));
        if(pair)OK(snap->list(v,1,&b));
        u64 new_id=0;
        if(!pair||route==1){
            OK(snap->create(v,pair?"third":"second",&new_id));
            OK(snap->list(v,pair?2:1,&last));REQUIRE(new_id==last.id);
            if(!pair)b=last;
        }
        if(route==2)OK(snap->remove(v,a.id));
        if(route==3)OK(snap->remove(v,b.id));
        OK(c->write(v,"/plain",0,"edited",6));OK(c->write(v,"/shared",524288,"newdata",7));
        OK(c->unmount(v));OK(c->mount(&h,&v,&info));check("edited","newdata");
        if(route!=2)examine("/point","before");
        if(route!=3)examine("/second","after!");
        if(pair&&route==1)examine("/third","latest");
        if(pair&&!route){
            auto fp=std::fopen(argv[3],"wbx");REQUIRE(fp);
            REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),fp)==disk.image.size()&&!std::fclose(fp));
        }
        if(route!=2)OK(snap->remove(v,a.id));
        if(route!=3)OK(snap->remove(v,b.id));
        if(pair&&route==1)OK(snap->remove(v,new_id));
        REQUIRE(snap->list(v,0,&last)==IFS_FS_END);check("edited","newdata");
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    }
    std::printf("Shared FreeBSD snapshots, indirect data, freeze, append and removal %s PASS\n",pair?"pair":"single");
}
