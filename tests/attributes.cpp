// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.hpp"
#include <array>
using ACL=std::array<u8,388>;
static ACL record(bool be){
    ACL a{};
    auto put=[&](u32 at,u32 width,u32 x){
        for(u32 i=0;i<width;i++){a[at+(be?width-i-1:i)]=x;x>>=8;}
    };
    put(0,4,5);
    const int tags[]={1,2,4,16,32},perms[]={7,4,5,4,0};
    for(int i=0;i<5;i++){
        put(4+i*12,4,tags[i]);put(8+i*12,4,i==1?1234:UINT32_MAX);put(12+i*12,2,perms[i]);
    }
    return a;
}
int main(int argc,char**argv){
    REQUIRE(argc==4||argc==5);
    const bool be=std::atoi(argv[2])==2;
    Driver drv(argv[1],"ufs1");Disk disk(std::atoi(argv[3]));
    auto h=disk.host(),ro=disk.host(true);auto c=drv.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(drv.api,IFS_FS_GROUP_METADATA);
    REQUIRE(m&&m->set_acl&&m->get_acl&&m->get_xattr&&m->set_xattr);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(drv.v->format(&h,be?2:1,"EA",16));
    OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/folder",IFS_FS_ENTRY_DIRECTORY));
    auto a=record(be);ACL buf{};u32 got=0;
    auto bad=a;bad[12+be]=8;
    const u64 writes=disk.io.writes;
    REQUIRE(m->set_acl(v,"/folder",bad.data(),bad.size())==IFS_FS_INVALID);
    REQUIRE(m->set_xattr(v,"/folder","user../x",a.data(),2,0)==IFS_FS_INVALID);
    REQUIRE(writes==disk.io.writes);
    OK(m->set_xattr(v,"/folder","system.posix1e.acl_default",a.data(),a.size(),0));
    OK(c->create(v,"/folder/sub",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/folder/sub/test",IFS_FS_ENTRY_FILE));
    IfsFsMetadataV2 meta{};meta.structure_bytes=sizeof meta;
    OK(m->get(v,"/folder/sub/test",&meta));REQUIRE((meta.mode&0777)==0640);
    OK(m->get_acl(v,"/folder/sub/test",buf.data(),buf.size(),&got));
    REQUIRE(got==a.size()&&buf[12+be]==6&&buf[24+be]==4);
    OK(m->set_acl(v,"/folder/sub/test",a.data(),a.size()));
    OK(m->get(v,"/folder/sub/test",&meta));REQUIRE((meta.mode&0777)==0740);
    OK(m->hardlink(v,"/folder/sub/test","/alias"));
    u32 width=1023;
    OK(m->set_xattr(v,"/","system.ufs1.extattr_size.user.prepared",&width,4,0));
    const auto reserve="system.ufs1.extattr_preallocate.user.prepared";
    REQUIRE(m->set_xattr(v,"/alias",reserve,nullptr,0,0)==IFS_FS_INVALID);
    REQUIRE(m->set_xattr(v,"/",reserve,&width,4,0)==IFS_FS_INVALID);
    REQUIRE(m->set_xattr(v,"/","system.ufs1.extattr_preallocate.user.missing",nullptr,0,0)==IFS_FS_NOT_FOUND);
    REQUIRE(m->set_xattr(v,"/","system.ufs1.extattr_preallocate.system.posix1e.acl_access",nullptr,0,0)==IFS_FS_ACCESS);
    disk.fail_write=disk.io.writes+2;
    REQUIRE(m->set_xattr(v,"/",reserve,nullptr,0,0)==IFS_FS_IO_ERROR);
    disk.fail_write=0;
    OK(m->set_xattr(v,"/",reserve,nullptr,0,0));
    auto count=disk.io.writes;OK(m->set_xattr(v,"/",reserve,nullptr,0,0));REQUIRE(count==disk.io.writes);
    OK(m->set_xattr(v,"/","system.ufs1.extattr_size.user.gone",&width,4,0));
    OK(m->set_xattr(v,"/","system.ufs1.extattr_drop.user.gone",nullptr,0,0));
    // Bind user.hue to an existing file without changing its on-disk
    // name. The hard link and the long path refer to the same slot.
    const auto service="system.ufs1.extattr_service",file="system.ufs1.extattr_file.user.hue";
    const auto target="/.attribute/user/palette",toggle="system.ufs1.extattr_enabled.user.hue";
    auto mode=[&](const char*name,u32 value){return m->set_xattr(v,"/",name,&value,4,0);};
    auto bind=[&](const char*name,const char*path){
        return m->set_xattr(v,"/",name,path,std::strlen(path),0);
    };
    OK(m->set_xattr(v,"/alias","user.palette","old",3,0));
    auto before=disk.io.writes;
    REQUIRE(bind(file,target)==IFS_FS_UNSUPPORTED);
    OK(mode(service,0));OK(mode(service,1));
    for(auto bad:{"/.attribute/system/posix1e.acl_access","/.attribute/user/../system/x",
                  "/.attribute/user/", "/.attribute/user/.","/.attribute/user/..","/folder/sub/test"})
        REQUIRE(bind(file,bad)==IFS_FS_INVALID);
    REQUIRE(m->set_xattr(v,"/",file,target,std::strlen(target)+1,0)==IFS_FS_INVALID);
    REQUIRE(bind("system.ufs1.extattr_file.system.hue",target)==IFS_FS_ACCESS);
    REQUIRE(bind(file,"/.attribute/user/absent")==IFS_FS_NOT_FOUND);
    OK(mode("system.ufs1.extattr_enabled.user.prepared",1));
    OK(bind(file,target));REQUIRE(bind(file,target)==IFS_FS_EXISTS);
    REQUIRE(bind("system.ufs1.extattr_file.user.alt",target)==IFS_FS_BUSY);
    REQUIRE(mode("system.ufs1.extattr_enabled.user.palette",1)==IFS_FS_BUSY);
    REQUIRE(mode("system.ufs1.extattr_size.user.hue",32)==IFS_FS_BUSY);
    REQUIRE(mode("system.ufs1.extattr_size.user.palette",32)==IFS_FS_BUSY);
    REQUIRE(m->set_xattr(v,"/","system.ufs1.extattr_drop.user.hue",nullptr,0,0)==IFS_FS_BUSY);
    REQUIRE(m->set_xattr(v,"/","system.ufs1.extattr_preallocate.user.palette",nullptr,0,0)==IFS_FS_BUSY);
    OK(mode("system.ufs1.extattr_enabled.user.prepared",0));
    REQUIRE(m->get_xattr(v,"/",file,nullptr,0,&got)==IFS_FS_NO_SPACE&&got==std::strlen(target));
    OK(m->get_xattr(v,"/",file,buf.data(),buf.size(),&got));
    REQUIRE(got==std::strlen(target)&&!std::memcmp(buf.data(),target,got));
    REQUIRE(m->get_xattr(v,"/alias","user.palette",buf.data(),buf.size(),&got)==IFS_FS_NOT_FOUND);
    OK(m->get_xattr(v,"/alias","user.hue",buf.data(),buf.size(),&got));
    REQUIRE(got==3&&!std::memcmp(buf.data(),"old",3)&&disk.io.writes==before);
    OK(m->set_xattr(v,"/folder/sub/test","user.hue","amber",5,0));
    OK(m->set_xattr(v,"/alias","system.ufs1.extattr_remove.user.hue",nullptr,0,0));
    REQUIRE(m->get_xattr(v,"/alias","user.hue",buf.data(),buf.size(),&got)==IFS_FS_NOT_FOUND);
    OK(m->set_xattr(v,"/folder/sub/test","user.hue","green",5,0));
    OK(mode(toggle,0));OK(mode("system.ufs1.extattr_enabled.user.palette",1));
    OK(m->get_xattr(v,"/alias","user.palette",buf.data(),buf.size(),&got));
    REQUIRE(got==5&&!std::memcmp(buf.data(),"green",5));
    const auto external="/stores/private/pigment",custom="system.ufs1.extattr_file.user.paint";
    const auto enabled="system.ufs1.extattr_enabled.user.paint";
    OK(c->create(v,"/stores",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/stores/private",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,external,IFS_FS_ENTRY_FILE));
    u8 header[12]{};
    auto word=[&](u32 offset,u32 value){
        for(u32 i=0;i<4;i++)header[offset+(be?3-i:i)]=u8(value>>(8*i));
    };
    word(0,0x00b5d5ec);word(4,3);word(8,64);
    OK(c->write(v,external,0,header,sizeof header));
    REQUIRE(bind(custom,external)==IFS_FS_ACCESS);
    meta.mask=IFS_FS_METADATA_MODE;meta.mode=0600;OK(m->set(v,external,&meta));
    OK(m->hardlink(v,external,"/second"));
    REQUIRE(bind(custom,external)==IFS_FS_ACCESS);
    OK(c->remove(v,"/second"));
    word(4,2);OK(c->write(v,external,0,header,sizeof header));
    REQUIRE(bind(custom,external)==IFS_FS_CORRUPT);
    word(4,3);OK(c->write(v,external,0,header,sizeof header));
    meta.mode=0777;OK(m->set(v,"/stores/private",&meta));
    REQUIRE(bind(custom,external)==IFS_FS_ACCESS);
    meta.mode=0700;OK(m->set(v,"/stores/private",&meta));
    OK(m->symlink(v,"/store-link","stores/private/pigment"));
    REQUIRE(bind(custom,"/store-link")==IFS_FS_INVALID);
    auto handles=(const IfsFsHandlesV2*)ifs_fs_group_v2(drv.api,IFS_FS_GROUP_HANDLES);
    void*token=nullptr;
    OK(handles->open(v,external,IFS_FS_OPEN_WRITE,&token));
    REQUIRE(bind(custom,external)==IFS_FS_BUSY);OK(handles->close(v,token));
    before=disk.io.writes;
    for(auto bad:{"stores/private/pigment","/stores//pigment","/stores/./pigment","/stores/private/../pigment"})
        REQUIRE(bind(custom,bad)==IFS_FS_INVALID);
    REQUIRE(m->set_xattr(v,"/",custom,external,std::strlen(external)+1,0)==IFS_FS_INVALID);
    OK(bind(custom,external));REQUIRE(bind(custom,external)==IFS_FS_EXISTS);
    REQUIRE(bind(file,external)==IFS_FS_BUSY);
    OK(m->get_xattr(v,"/",custom,buf.data(),buf.size(),&got));
    REQUIRE(got==std::strlen(external)&&!std::memcmp(external,buf.data(),got));
    REQUIRE(c->write(v,external,0,"x",1)==IFS_FS_ACCESS);
    REQUIRE(c->truncate(v,external,0)==IFS_FS_ACCESS);
    REQUIRE(handles->open(v,external,IFS_FS_OPEN_WRITE,&token)==IFS_FS_ACCESS);
    REQUIRE(c->read(v,"/store-link",0,buf.data(),12)==IFS_FS_ACCESS);
    REQUIRE(m->set(v,external,&meta)==IFS_FS_ACCESS);
    REQUIRE(c->remove(v,external)==IFS_FS_ACCESS);
    REQUIRE(c->rename(v,external,"/newlocation")==IFS_FS_ACCESS);
    REQUIRE(m->hardlink(v,external,"/alias2")==IFS_FS_ACCESS);
    REQUIRE(c->rename(v,"/stores","/move")==IFS_FS_BUSY);
    REQUIRE(c->rename(v,"/stores/private","/store2")==IFS_FS_BUSY);
    REQUIRE(mode("system.ufs1.extattr_size.user.paint",128)==IFS_FS_BUSY);
    REQUIRE(disk.io.writes==before);
    OK(m->set_xattr(v,"/alias","user.paint","pink",4,0));
    OK(m->get_xattr(v,"/folder/sub/test","user.paint",buf.data(),buf.size(),&got));
    REQUIRE(got==4&&!std::memcmp(buf.data(),"pink",4));
    OK(m->set_xattr(v,"/alias","system.ufs1.extattr_remove.user.paint",nullptr,0,0));
    REQUIRE(m->get_xattr(v,"/alias","user.paint",buf.data(),buf.size(),&got)==IFS_FS_NOT_FOUND);
    OK(m->set_xattr(v,"/folder/sub/test","user.paint","purple",6,0));
    OK(mode(enabled,0));OK(c->read(v,external,0,buf.data(),12));REQUIRE(!std::memcmp(buf.data(),header,12));
    Entry entry{};entry.structure_bytes=sizeof entry;OK(c->stat(v,external,&entry));
    REQUIRE(entry.size_bytes>=88&&(entry.size_bytes-12)%76==0);
    const u64 offset=entry.size_bytes-76;
    u8 slot[76];OK(c->read(v,external,offset,slot,sizeof slot));
    for(u32 fault=0;fault<4;fault++){
        if(fault<2){
            std::memcpy(header,slot,12);word(4*fault,fault?65:2);
            OK(c->write(v,external,offset,header,12));
        }else OK(c->truncate(v,external,offset+(fault==2?11:17)));
        OK(bind(custom,external));before=disk.io.writes;
        REQUIRE(m->set_xattr(v,"/alias","user.paint","new",3,0)==IFS_FS_CORRUPT);
        REQUIRE(m->get_xattr(v,"/alias","user.paint",buf.data(),buf.size(),&got)==IFS_FS_CORRUPT);
        REQUIRE(before==disk.io.writes);OK(mode(enabled,0));
        OK(c->write(v,external,offset,slot,sizeof slot));
    }
    // A legal short final slot need not include the unused capacity.
    OK(c->truncate(v,external,offset+18));
    OK(bind(custom,external));
    OK(m->get_xattr(v,"/alias","user.paint",buf.data(),buf.size(),&got));
    REQUIRE(got==6&&!std::memcmp(buf.data(),"purple",6));
    OK(m->set_xattr(v,"/alias","user.paint","purple",6,0));
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    REQUIRE(m->get_xattr(v,"/alias","user.paint",buf.data(),buf.size(),&got)==IFS_FS_NOT_FOUND);
    OK(mode(service,0));OK(mode(service,1));OK(bind(custom,external));
    OK(m->get_xattr(v,"/alias","user.paint",buf.data(),buf.size(),&got));
    REQUIRE(got==6&&!std::memcmp(buf.data(),"purple",6));
    std::printf("UFS1 external v3 registration, protected file, shared slot and cold rebind PASS\n");
    OK(mode(service,0));OK(mode(service,2));
    REQUIRE(m->get_xattr(v,"/alias","user.hue",buf.data(),buf.size(),&got)==IFS_FS_NOT_FOUND);
    OK(m->set_xattr(v,"/alias","user.colour","cerulean",8,0));
    REQUIRE(m->get_xattr(v,"/folder/sub/test","user.colour",nullptr,0,&got)==IFS_FS_NO_SPACE&&got==8);
    OK(m->set_xattr(v,"/folder/sub/test","user.colour","blue",4,0));
    OK(m->set_xattr(v,"/","system.ufs1.extattr_preallocate.user.colour",nullptr,0,0));
    OK(m->set_xattr(v,"/alias","system.note","note",4,0));
    OK(m->set_xattr(v,"/alias","user.empty",nullptr,0,0));
    OK(m->get_xattr(v,"/alias","user.empty",nullptr,0,&got));REQUIRE(!got);
    std::vector<u8> large(42000,0x67),out(large.size());
    OK(m->set_xattr(v,"/alias","user.long",large.data(),large.size(),0));
    OK(c->create(v,"/retired",IFS_FS_ENTRY_FILE));
    OK(m->set_xattr(v,"/retired","user.colour","stale",5,0));
    OK(m->set_acl(v,"/retired",a.data(),a.size()));
    OK(c->remove(v,"/retired"));
    OK(c->create(v,"/replacement",IFS_FS_ENTRY_FILE));
    REQUIRE(m->get_xattr(v,"/replacement","user.colour",buf.data(),buf.size(),&got)==IFS_FS_NOT_FOUND);
    OK(m->get_acl(v,"/replacement",buf.data(),buf.size(),&got));REQUIRE(buf[be?3:0]==3);
    REQUIRE(c->write(v,"/.attribute/user/colour",0,"x",1)==IFS_FS_ACCESS);
    u64 errors=1;OK(drv.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    OK(m->get_xattr(v,"/alias","user.palette",buf.data(),buf.size(),&got));
    REQUIRE(got==5&&!std::memcmp(buf.data(),"green",5));
    OK(m->get_xattr(v,"/alias","user.long",out.data(),out.size(),&got));REQUIRE(got==out.size()&&out==large);
    OK(m->get_xattr(v,"/folder/sub/test","user.colour",buf.data(),buf.size(),&got));REQUIRE(got==4&&!std::memcmp(buf.data(),"blue",4));
    OK(m->get_acl(v,"/alias",buf.data(),buf.size(),&got));REQUIRE(got==a.size()&&buf==a);
    REQUIRE(m->set_xattr(v,"/",reserve,nullptr,0,0)==IFS_FS_ACCESS);
    REQUIRE(m->set_acl(v,"/alias",a.data(),a.size())==IFS_FS_ACCESS);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(argc==5){
        auto f=std::fopen(argv[4],"wbx");REQUIRE(f);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    }
    std::printf("UFS1 native attributes, inode reuse and inherited POSIX ACLs order %d sector %u PASS\n",1+be,disk.sector);
}
