// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
static void attribute_admin(Driver&d,u32 variant){
    Disk disk(512,32u<<20);auto host=disk.host(),ro=disk.host(true);
    auto c=d.c;auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    Info info{sizeof(Info)};void*v=nullptr;OK(d.v->format(&host,variant,"SLOTS",0));
    const char*key="user.notes",*width="system.ufs1.extattr_size.user.notes";
    const char*remove="system.ufs1.extattr_remove.user.notes";
    OK(c->mount(&host,&v,&info));u32 used=0;
    auto resize=[&](u32 count){return m->set_xattr(v,"/",width,&count,4,0);};
    for(auto name:{"/a","/b","/c","/d"})OK(c->create(v,name,IFS_FS_ENTRY_FILE));
    OK(m->hardlink(v,"/b","/link"));
    OK(m->set_xattr(v,"/a",key,"first",5,0));OK(m->set_xattr(v,"/b",key,"last",4,0));
    OK(m->set_xattr(v,"/c",key,nullptr,0,0));OK(m->set_xattr(v,"/d",key,"stale",5,0));
    OK(c->remove(v,"/d"));OK(c->create(v,"/reuse",IFS_FS_ENTRY_FILE));
    const auto control="system.ufs1.extattr_service";
    const auto enabled="system.ufs1.extattr_enabled.user.notes";
    const auto other="system.ufs1.extattr_enabled.user.extra";
    OK(m->set_xattr(v,"/b","user.extra","ok",2,0));
    auto toggle=[&](const char*name,u32 mode){return m->set_xattr(v,"/",name,&mode,4,0);};
    auto state=[&](const char*name,u32 expected){
        u32 value=99;OK(m->get_xattr(v,"/",name,&value,4,&used));REQUIRE(value==expected&&used==4);
    };
    const auto initial=disk.io.writes;
    state(control,2);state(enabled,1);
    REQUIRE(toggle(control,1)==IFS_FS_BUSY&&toggle(control,3)==IFS_FS_INVALID);
    REQUIRE(toggle(enabled,1)==IFS_FS_EXISTS);
    REQUIRE(toggle("system.ufs1.extattr_enabled.system.posix1e.acl_access",0)==IFS_FS_ACCESS);
    OK(toggle(enabled,0));OK(toggle(other,0));state(enabled,0);state(other,0);
    REQUIRE(m->set_xattr(v,"/b",key,"no",2,0)==IFS_FS_NOT_FOUND);
    REQUIRE(m->set_xattr(v,"/b",remove,nullptr,0,0)==IFS_FS_NOT_FOUND);
    REQUIRE(m->get_xattr(v,"/link",key,nullptr,0,&used)==IFS_FS_NOT_FOUND);
    OK(toggle(enabled,1));state(other,0);state(enabled,1);
    OK(toggle(control,0));state(control,0);state(enabled,0);
    REQUIRE(toggle(enabled,1)==IFS_FS_UNSUPPORTED);
    REQUIRE(m->get_xattr(v,"/link",key,nullptr,0,&used)==IFS_FS_UNSUPPORTED);
    OK(toggle(control,1));state(other,0);state(enabled,0);
    REQUIRE(toggle(enabled,0)==IFS_FS_NOT_FOUND);
    OK(toggle(enabled,1));state(enabled,1);
    char preserved[4];OK(m->get_xattr(v,"/link",key,preserved,4,&used));
    REQUIRE(used==4&&!std::memcmp(preserved,"last",4));
    OK(toggle(enabled,0));REQUIRE(initial==disk.io.writes);
    OK(c->unmount(v));OK(c->mount(&host,&v,&info));state(control,2);state(enabled,1);
    OK(m->get_xattr(v,"/link",key,preserved,4,&used));REQUIRE(!std::memcmp(preserved,"last",4));
    std::printf("UFS1 %u user attribute start, stop, selective enable, disable, persistence and remount PASS\n",variant);
    auto before=disk.io.writes;
    REQUIRE(resize(0)==IFS_FS_INVALID&&resize(65537)==IFS_FS_INVALID&&resize(3)==IFS_FS_NO_SPACE);
    REQUIRE(before==disk.io.writes);
    auto verify=[&](u32 want){
        OK(c->unmount(v));OK(c->mount(&ro,&v,&info));u32 capacity=0;
        OK(m->get_xattr(v,"/",width,&capacity,4,&used));REQUIRE(capacity==want&&used==4);
        char out[8]{};OK(m->get_xattr(v,"/a",key,out,8,&used));REQUIRE(!std::memcmp(out,"first",5)&&used==5);
        OK(m->get_xattr(v,"/link",key,out,8,&used));REQUIRE(!std::memcmp(out,"last",4)&&used==4);
        OK(m->get_xattr(v,"/c",key,nullptr,0,&used));REQUIRE(!used);
        REQUIRE(m->get_xattr(v,"/reuse",key,out,8,&used)==IFS_FS_NOT_FOUND);
        REQUIRE(resize(7)==IFS_FS_ACCESS);
        u64 issues=1;OK(d.v->check(v,0,&issues));REQUIRE(!issues);
        OK(c->unmount(v));OK(c->mount(&host,&v,&info));
    };
    disk.fail_write=before+1;REQUIRE(resize(4096)==IFS_FS_IO_ERROR);disk.fail_write=0;verify(256);
    for(u32 width:{5u,65536u,513u}){OK(resize(width));verify(width);}
    std::vector<u8> text(513,42);OK(m->set_xattr(v,"/link",key,text.data(),text.size(),0));
    REQUIRE(resize(512)==IFS_FS_NO_SPACE);
    OK(m->set_xattr(v,"/b",remove,nullptr,0,0));
    OK(m->set_xattr(v,"/c",remove,nullptr,0,0));OK(resize(5));
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    for(auto path:{"/b","/link","/c"})REQUIRE(m->get_xattr(v,path,key,nullptr,0,&used)==IFS_FS_NOT_FOUND);
    u64 errors=2;OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));
    OK(c->mount(&host,&v,&info));
    auto drop=[&](){return m->set_xattr(v,"/","system.ufs1.extattr_drop.user.notes",nullptr,0,0);};
    before=disk.io.writes;
    REQUIRE(drop()==IFS_FS_BUSY&&disk.io.writes==before);
    REQUIRE(m->set_xattr(v,"/","system.ufs1.extattr_drop.system.nfs4.acl",nullptr,0,0)==IFS_FS_ACCESS);
    OK(m->set_xattr(v,"/a",remove,nullptr,0,0));OK(drop());
    REQUIRE(drop()==IFS_FS_NOT_FOUND);
    OK(resize(11));OK(c->unmount(v));OK(c->mount(&host,&v,&info));
    u32 value=0;OK(m->get_xattr(v,"/",width,&value,4,&used));REQUIRE(value==11);
    REQUIRE(m->get_xattr(v,"/a",key,nullptr,0,&used)==IFS_FS_NOT_FOUND);
    before=disk.io.writes;
    REQUIRE(m->set_xattr(v,"/a",key,"123456789012",12,0)==IFS_FS_NO_SPACE&&disk.io.writes==before);
    OK(m->set_xattr(v,"/a",key,nullptr,0,0));
    REQUIRE(drop()==IFS_FS_BUSY); // zero-length value is live
    OK(c->remove(v,"/a"));OK(c->create(v,"/new",IFS_FS_ENTRY_FILE));
    OK(drop());OK(c->unmount(v));OK(c->mount(&host,&v,&info));
    REQUIRE(m->get_xattr(v,"/",width,&value,4,&used)==IFS_FS_NOT_FOUND);
    // Discover the number of writes for header publication only. Fail the
    // first slot staging write of an ordinary implicit create on the same
    // earlier image. The published store must still be valid after restart.
    const auto blank=disk.image;
    before=disk.io.writes;OK(resize(256));const auto writes=disk.io.writes-before;
    OK(c->unmount(v));disk.image=blank;OK(c->mount(&host,&v,&info));
    disk.fail_write=disk.io.writes+writes+1;
    REQUIRE(m->set_xattr(v,"/new",key,"try",3,0)==IFS_FS_IO_ERROR);
    disk.fail_write=0;OK(c->unmount(v));OK(c->mount(&host,&v,&info));
    OK(m->get_xattr(v,"/",width,&value,4,&used));REQUIRE(value==256);
    REQUIRE(m->get_xattr(v,"/new",key,nullptr,0,&used)==IFS_FS_NOT_FOUND);
    OK(m->set_xattr(v,"/new",key,"retry",5,0));OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    char retry[5];OK(m->get_xattr(v,"/new",key,retry,5,&used));
    REQUIRE(used==5&&!std::memcmp(retry,"retry",5));
    REQUIRE(drop()==IFS_FS_ACCESS);OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));
    std::printf("UFS1 %u initialise, protect live slots, drop stale store, failed first write and retry PASS\n",variant);
    REQUIRE(!disk.allocated);std::printf("UFS1 %u extattr grow, shrink, generation, links, zero and removal PASS\n",variant);
}
