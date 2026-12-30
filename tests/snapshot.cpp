// SPDX-License-Identifier: GPL-3.0-or-later
// Read the filesystem image represented by an actual FreeBSD snapshot.
#include "host.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==3);
    Driver d(argv[1],"ufs1");Disk disk(512),saved(512);
    auto snap=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_SNAPSHOTS);
    REQUIRE(snap&&snap->list);
    FILE*f=std::fopen(argv[2],"rb");REQUIRE(f);
    REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&
            std::fgetc(f)==EOF&&!std::ferror(f)&&!std::fclose(f));
    auto c=d.c;void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    auto ro=disk.host(true),nested=saved.host(true);
    OK(c->mount(&ro,&v,&info));
    IfsFsSnapshotV2 item{};OK(snap->list(v,0,&item));
    REQUIRE(item.id>2&&item.created_ns&&snap->list(v,1,&item)==IFS_FS_END);
    char data[8]{};OK(c->read(v,"/plain",0,data,6));REQUIRE(!std::memcmp(data,"after!",6));
    for(u32 pos=0;pos<saved.image.size();pos+=65536)
        OK(c->read(v,"/point",pos,saved.image.data()+pos,65536));
    OK(c->unmount(v));
    OK(c->mount(&nested,&v,&info));
    OK(c->read(v,"/plain",0,data,6));REQUIRE(!std::memcmp(data,"before",6));
    OK(c->read(v,"/stable",0,data,6));REQUIRE(!std::memcmp(data,"steady",6));
    OK(c->unmount(v));REQUIRE(!disk.allocated&&!saved.allocated&&!disk.io.writes&&!saved.io.writes);
    std::puts("FreeBSD UFS1 snapshot enumeration, saved blocks, live blocks and independent image remount PASS");
}
