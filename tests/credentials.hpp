// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void credentials_tests(Driver&d,u32 variant){
    Disk disk(512,15884u*512);
    const bool later=variant==4;
    auto root=disk.host(),user=root;
    auto c=d.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    auto f=(const IfsFsHandlesV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_HANDLES);
    OK(d.v->format(&root,variant,"",0));
    Info info{sizeof(Info)};void*v=nullptr;
    user.options_format_id="ufs1";
    auto bind=[&](const char*p){
        user.options_data=p;user.options_bytes=std::strlen(p);v=nullptr;
        return c->mount(&user,&v,&info);
    };
    const auto original=disk.io.writes;
    for(auto bad:{"bsd42=0:0","bsd43=1:-1:2","bsd42=65536:0:1","bsd43=0:1:2:","bsd43=1:2:3:4x",
                  "bsd42=1:2:3:1:2:3:4:5:6:7:8:9","bsd43=1:2:3:1:2:3:4:5:6:7:8:9:10:11:12:13:14:15:16:17"})
        REQUIRE(bind(bad)==IFS_FS_UNSUPPORTED&&!v&&!disk.allocated&&disk.io.writes==original);
    OK(c->mount(&root,&v,&info));
    auto set=[&](const char*path,u32 mode,u32 uid=0,u32 gid=0,bool ids=false){
        IfsFsMetadataV2 meta{sizeof(meta)};meta.mask=IFS_FS_METADATA_MODE;meta.mode=mode;
        if(ids){meta.mask|=IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP;meta.owner=uid;meta.group=gid;}
        return m->set(v,path,&meta);
    };
    auto get=[&](const char*path){
        IfsFsMetadataV2 meta{sizeof(meta)};OK(m->get(v,path,&meta));return meta;
    };
    auto check=[&](const char*path,u32 mode,u32 uid,u32 gid){
        auto s=get(path);REQUIRE((s.mode&07777)==mode&&s.owner==uid&&s.group==gid);
    };
    const auto dir=IFS_FS_ENTRY_DIRECTORY,file=IFS_FS_ENTRY_FILE;
    OK(c->create(v,"/public",dir));OK(set("/public",01777,0,27,true));
    OK(c->create(v,"/public/owned",file));OK(c->create(v,"/public/keep",file));
    OK(c->create(v,"/private",dir));OK(set("/private",0700));
    OK(c->create(v,"/private/file",file));OK(m->symlink(v,"/loopback","/private/file"));
    OK(c->create(v,"/locked",dir));OK(set("/locked",0111));
    OK(c->create(v,"/shared",file));OK(c->write(v,"/shared",0,"X",1));
    OK(set("/shared",0660,8,37,true));
    OK(c->create(v,"/owner",file));OK(set("/owner",0077,7,37,true));
    OK(c->unmount(v));
    OK(bind(later?"bsd43=7:7:21:37":"bsd42=7:7:21:37"));
    u8 data[8]{};void*t=nullptr;Entry e{sizeof(Entry)};
    const auto before=disk.io.writes;
    REQUIRE(c->stat(v,"/private/file",&e)==IFS_FS_ACCESS);
    REQUIRE(c->stat(v,"/private/../shared",&e)==IFS_FS_ACCESS);
    REQUIRE(c->read(v,"/loopback",0,data,0)==IFS_FS_ACCESS);
    REQUIRE(c->read(v,"/owner",0,data,0)==IFS_FS_ACCESS);
    REQUIRE(c->write(v,"/owner",0,"X",1)==IFS_FS_ACCESS);
    REQUIRE(c->truncate(v,"/owner",0)==IFS_FS_ACCESS);
    REQUIRE(c->directory_entry(v,"/locked",0,&e)==IFS_FS_ACCESS);
    REQUIRE(f->open_dir(v,"/locked",&t)==IFS_FS_ACCESS&&!t);
    REQUIRE(f->open(v,"/owner",IFS_FS_OPEN_WRITE,&t)==IFS_FS_ACCESS&&!t);
    REQUIRE(c->create(v,"/other",file)==IFS_FS_ACCESS);
    REQUIRE(c->create(v,"/public/dev",IFS_FS_ENTRY_CHAR_DEVICE)==IFS_FS_ACCESS);
    REQUIRE(set("/public/owned",0600)==IFS_FS_ACCESS);
    REQUIRE(c->rename(v,"/public/owned","/locked/aa")==IFS_FS_ACCESS);
    REQUIRE(m->hardlink(v,"/shared","/locked/aa")==IFS_FS_ACCESS);
    REQUIRE(disk.io.writes==before);
    OK(c->read(v,"/shared",0,data,1));REQUIRE(data[0]=='X');
    OK(c->write(v,"/shared",0,"Y",1));
    OK(c->create(v,"/public/sub",dir));OK(set("/public/sub",03755));
    check("/public/sub",later?01755:0755,7,27);
    OK(c->create(v,"/public/my",file));check("/public/my",0644,7,27);
    OK(set("/public/my",07755));check("/public/my",04755,7,27);
    OK(c->write(v,"/public/my",0,"a",1));check("/public/my",0755,7,27);
    OK(set("/public/my",04755));OK(c->write(v,"/public/my",0,"b",1));
    check("/public/my",0755,7,27);
    IfsFsMetadataV2 ch{sizeof(ch)};ch.mask=IFS_FS_METADATA_OWNER;ch.owner=19;
    const auto denied=disk.io.writes;
    REQUIRE(m->set(v,"/public/my",&ch)==IFS_FS_ACCESS);
    ch.mask=IFS_FS_METADATA_GROUP;ch.group=18;
    REQUIRE(m->set(v,"/public/my",&ch)==IFS_FS_ACCESS);
    ch.group=21;
    REQUIRE(disk.io.writes==denied);
    if(later){
        REQUIRE(c->remove(v,"/public/owned")==IFS_FS_ACCESS);
        REQUIRE(c->rename(v,"/public/my","/public/keep")==IFS_FS_ACCESS);
        REQUIRE(disk.io.writes==denied);
        OK(m->set(v,"/public/my",&ch));OK(set("/public/my",06755));
        check("/public/my",06755,7,21);ch.group=37;OK(m->set(v,"/public/my",&ch));
        check("/public/my",0755,7,37);
    }else{
        REQUIRE(m->set(v,"/public/my",&ch)==IFS_FS_ACCESS);
        OK(c->remove(v,"/public/owned"));OK(c->rename(v,"/public/my","/public/keep"));
        OK(c->rename(v,"/public/keep","/public/my"));
    }
    OK(f->open(v,"/public/my",IFS_FS_OPEN_READ|IFS_FS_OPEN_WRITE,&t));
    OK(set("/public/my",0));u32 n=0;OK(f->pwrite(v,t,0,"c",1,&n));REQUIRE(n==1);
    OK(f->pread(v,t,0,data,1,&n));REQUIRE(n==1&&data[0]=='c');OK(f->close(v,t));
    REQUIRE(c->read(v,"/public/my",0,data,1)==IFS_FS_ACCESS);
    OK(c->unmount(v));
    OK(bind(later?"bsd43=7:0:0":"bsd42=7:0:0"));
    OK(set("/public/my",06755));OK(c->write(v,"/public/my",0,"d",1));
    REQUIRE((get("/public/my").mode&07777)==0755);
    OK(c->unmount(v));OK(c->mount(&root,&v,&info));OK(set("/public/my",06755));
    OK(c->write(v,"/public/my",0,"e",1));REQUIRE((get("/public/my").mode&07777)==06755);
    u64 issues=0;OK(d.v->check(v,0,&issues));REQUIRE(!issues);OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("Berkeley 4.%u identity, traversal, groups, sticky, ownership, set-ID, handles PASS\n",variant-1);
}
