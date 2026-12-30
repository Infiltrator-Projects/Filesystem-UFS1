// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "berkeley-orphan.hpp"
// Exercise Berkeley paths, record reuse, signed-size ceilings and rename
// semantics independently of the newer FreeBSD layouts.
static void berkeley_limits(Driver&d,u32 variant){
    Disk disk(512,15884u*512);auto h=disk.host(),ro=disk.host(true);
    auto c=d.c;auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    OK(d.v->format(&h,variant,"",0));
    auto sb=disk.image.data()+8192;
    auto word=[](const u8*p){u32 n;std::memcpy(&n,p,4);return n;};
    auto inodes=disk.image.data()+word(sb+16)*word(sb+52);
    const auto inode=inodes+4*128;
    REQUIRE(!word(inode));
    std::memset(inode+108,0xff,20);
    void*v=nullptr;Info info{sizeof(Info)};u64 errors=0;
    OK(c->mount(&h,&v,&info));
    OK(c->create(v,"/a",IFS_FS_ENTRY_FILE));REQUIRE(word(inode));
    IfsFsMetadataV2 meta{sizeof(meta)};
    meta.mask=IFS_FS_METADATA_ACCESSED|IFS_FS_METADATA_MODIFIED|IFS_FS_METADATA_CHANGED;
    meta.accessed_ns=int64_t(INT32_MIN)*1000000000;
    meta.modified_ns=int64_t(INT32_MAX)*1000000000;meta.changed_ns=-1000000000;
    OK(m->set(v,"/a",&meta));IfsFsMetadataV2 actual{sizeof(actual)};
    OK(m->get(v,"/a",&actual));
    REQUIRE(meta.accessed_ns==actual.accessed_ns&&meta.modified_ns==actual.modified_ns&&
            meta.changed_ns==actual.changed_ns);
    auto writes=disk.io.writes;
    meta.accessed_ns-=1000000000;REQUIRE(m->set(v,"/a",&meta)==IFS_FS_INVALID);
    meta.accessed_ns=0;meta.modified_ns+=1000000000;REQUIRE(m->set(v,"/a",&meta)==IFS_FS_INVALID);
    meta.modified_ns=1;REQUIRE(m->set(v,"/a",&meta)==IFS_FS_INVALID&&writes==disk.io.writes);
    const u64 B=word(sb+48),dbl=(12+B/4)*B,tri=dbl+(B/4)*(B/4)*B;
    REQUIRE(tri>INT32_MAX);
    OK(c->write(v,"/a",INT32_MAX-1,"Z",1));
    OK(c->write(v,"/a",dbl-1,"abc",3));OK(c->write(v,"/a",12*B-1,"ABC",3));
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    char data[5]{};OK(c->read(v,"/a",INT32_MAX-2,data,2));REQUIRE(!data[0]&&data[1]=='Z');
    OK(c->read(v,"/a",dbl-2,data,5));REQUIRE(!std::memcmp(data,"\0abc\0",5));
    writes=disk.io.writes;
    REQUIRE(c->truncate(v,"/a",INT32_MAX+1ull)==IFS_FS_NO_SPACE);
    REQUIRE(c->write(v,"/a",tri,"x",1)==IFS_FS_NO_SPACE&&disk.io.writes==writes);
    for(u64 boundary:{dbl,12*B}){
        OK(c->truncate(v,"/a",boundary));OK(c->truncate(v,"/a",boundary+4));
        OK(c->read(v,"/a",boundary-1,data,5));
        REQUIRE(data[0]==(boundary==dbl?'a':'A')&&!std::memcmp(data+1,"\0\0\0\0",4));
        OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    }
    // Exhaust space beyond the double-indirect boundary. Free scratch
    // blocks may have been written, but no partial tree may become live.
    std::vector<u8> too_large(disk.image.size(),0x81);
    REQUIRE(c->write(v,"/a",dbl,too_large.data(),too_large.size())==IFS_FS_NO_SPACE);
    OK(c->unmount(v));OK(c->mount(&h,&v,&info));
    Entry entry{sizeof(Entry)};OK(c->stat(v,"/a",&entry));REQUIRE(entry.size_bytes==12*B+4);
    OK(c->read(v,"/a",12*B-1,data,5));REQUIRE(!std::memcmp(data,"A\0\0\0\0",5));
    OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->remove(v,"/a"));OK(c->create(v,"/a",IFS_FS_ENTRY_FILE));
    for(u32 i=108;i<128;i++)REQUIRE(inode[i]==255);
    OK(c->create(v,"/b",IFS_FS_ENTRY_FILE));OK(c->write(v,"/a",0,"A",1));
    OK(c->write(v,"/b",0,"B",1));OK(m->hardlink(v,"/b","/keep"));
    OK(c->rename(v,"/a","/b"));OK(c->read(v,"/b",0,data,1));REQUIRE(data[0]=='A');
    OK(c->read(v,"/keep",0,data,1));REQUIRE(data[0]=='B');
    OK(c->create(v,"/sub",IFS_FS_ENTRY_DIRECTORY));OK(c->create(v,"/sub/old",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/move",IFS_FS_ENTRY_DIRECTORY));OK(c->create(v,"/move/k",IFS_FS_ENTRY_FILE));
    writes=disk.io.writes;
    REQUIRE(c->rename(v,"/sub/old","/move")&&c->rename(v,"/b","/move")&&
            c->rename(v,"/move","/keep")&&c->rename(v,"/move","/move/k"));
    REQUIRE(writes==disk.io.writes);
    OK(c->rename(v,"/move","/sub/old"));OK(c->rename(v,"/keep","/sub/old/k"));
    OK(c->create(v,"/walk",IFS_FS_ENTRY_DIRECTORY));
    OK(c->create(v,"/walk/child",IFS_FS_ENTRY_DIRECTORY));
    OK(m->symlink(v,"/walk/child/up","../."));
    OK(m->symlink(v,"/absolute","/walk/child"));
    OK(c->create(v,"/absolute/up/payload",IFS_FS_ENTRY_FILE));
    OK(m->symlink(v,"/absolute/item","up/payload"));
    OK(c->write(v,"/absolute/item",0,"linked",6));
    char target[32]{};u32 size=0;
    OK(m->readlink(v,"/absolute/item",target,sizeof target,&size));REQUIRE(!std::strcmp(target,"up/payload"));
    OK(c->read(v,"/walk//./child/../payload",0,target,6));REQUIRE(!std::memcmp(target,"linked",6));
    OK(c->truncate(v,"/absolute/item",3));OK(c->stat(v,"/walk/payload",&entry));REQUIRE(entry.size_bytes==3);
    OK(m->symlink(v,"/cycle","cycle"));OK(m->symlink(v,"/dangling","absent"));
    for(u32 i=0;i<9;i++){
        char name[8]={'/','z',char('1'+i),0},to[8]={'z',char('0'+i),0};
        OK(m->symlink(v,name,i?to:"/walk/payload"));
    }
    OK(c->read(v,"/z8",0,target,3));REQUIRE(!std::memcmp(target,"lin",3));
    writes=disk.io.writes;
    REQUIRE(c->read(v,"/z9",0,target,1)!=0&&c->read(v,"/cycle",0,target,1)!=0);
    REQUIRE(c->read(v,"/dangling",0,target,1)==IFS_FS_NOT_FOUND);
    REQUIRE(c->rename(v,"/walk","/absolute/below")!=0);
    REQUIRE(c->rename(v,"/walk/payload","/absolute/..")!=0&&disk.io.writes==writes);
    OK(c->remove(v,"/absolute/item"));OK(c->stat(v,"/walk/payload",&entry));
    char path[1026]{};u32 n=0;
    for(int i=0;i<4;i++){
        path[n++]='/';
        for(int j=0;j<(i==3?254:255);j++)path[n++]=char(128+(j+i)%128);
        OK(c->create(v,path,i==3?IFS_FS_ENTRY_FILE:IFS_FS_ENTRY_DIRECTORY));
    }
    REQUIRE(n==1023);OK(c->write(v,path,0,"p",1));
    path[n]='z';REQUIRE(c->create(v,path,IFS_FS_ENTRY_FILE)==IFS_FS_INVALID);path[n]=0;
    char over[258]{};over[0]='/';std::memset(over+1,'o',256);
    REQUIRE(c->create(v,over,IFS_FS_ENTRY_FILE)==IFS_FS_INVALID);
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));OK(c->read(v,path,0,data,1));REQUIRE(data[0]=='p');
    OK(c->read(v,"/sub/old/k",0,data,1));REQUIRE(data[0]=='B');
    OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("Berkeley %u signed limits, spare words, path bytes, sparse cutoffs and replacement PASS\n",variant);
}
// Generate a packed directory with 32765 distinct references without
// issuing 32765 quadratic full-directory rewrites. Exchange only the
// two block trees, sizes and accounting between the directory and slab.
static void berkeley_links(Driver&d,u32 variant){
    Disk disk(512,15884u*512);auto h=disk.host(),ro=disk.host(true);
    auto c=d.c;auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    OK(d.v->format(&h,variant,"",0));Info info{sizeof(Info)};void*v=nullptr;
    OK(c->mount(&h,&v,&info));OK(c->create(v,"/target",IFS_FS_ENTRY_FILE));
    OK(c->create(v,"/packed",IFS_FS_ENTRY_DIRECTORY));OK(c->create(v,"/slab",IFS_FS_ENTRY_FILE));
    std::vector<u8> records(1024*512);
    auto entry=[&](u32 off,u32 id,u32 len,const char*name){
        auto p=records.data()+off;
        std::memcpy(p,&id,4);std::memcpy(p+4,&len,2);p[6]=std::strlen(name);
        std::memcpy(p+8,name,p[6]);
    };
    char key[48];
    const auto packed=orphan_name(disk,"packed",key,2,false);
    const auto file=orphan_name(disk,"target",key,2,false);
    const auto data=orphan_name(disk,"slab",key,2,false);
    entry(0,packed,12,".");entry(12,2,20,"..");
    for(u32 j=0;j<32765;j++){
        char name[8];std::snprintf(name,sizeof name,"%05u",j);
        entry(32+j*16,file,j==32764?32:16,name);
    }
    OK(c->write(v,"/slab",0,records.data(),records.size()));OK(c->unmount(v));
    auto word=[](const u8*p){u32 n;std::memcpy(&n,p,4);return n;};
    auto inode=vax_inode(disk,file),folder=vax_inode(disk,packed),slab=vax_inode(disk,data);
    REQUIRE(word(slab+8)==records.size()&&word(folder+8)==512);
    for(u32 j=8;j<108;j++)if(j<16||j>=40)std::swap(folder[j],slab[j]);
    inode[2]=254;inode[3]=127;
    OK(c->mount(&h,&v,&info));
    OK(m->hardlink(v,"/target","/last"));REQUIRE(inode[2]==255&&inode[3]==127);
    auto before=disk.io.writes;REQUIRE(m->hardlink(v,"/target","/over")==IFS_FS_ACCESS);
    REQUIRE(disk.io.writes==before);OK(c->remove(v,"/last"));
    REQUIRE(inode[2]==254&&inode[3]==127);OK(m->hardlink(v,"/target","/again"));
    OK(c->unmount(v));OK(c->mount(&ro,&v,&info));
    u64 errors=0;OK(d.v->check(v,0,&errors));REQUIRE(!errors);OK(c->unmount(v));
    REQUIRE(!disk.allocated);std::printf("Berkeley %u signed link saturation and reuse PASS\n",variant);
}

// Force the same near-full edit through ordinary and privileged mounts.
// The new block tree is published only for the privileged writer.
static void berkeley_reserve(Driver&d,u32 variant){
    Disk disk(512,15884u*512);auto root=disk.host(),user=root,ro=disk.host(true);
    const auto c=d.c;auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    OK(d.v->format(&root,variant,"",0));
    user.options_format_id="ufs1";user.options_data=variant==3?"bsd42=7:7:9":"bsd43=7:7:9";
    user.options_bytes=11;
    Info info{sizeof(Info)};void*v=nullptr;
    OK(c->mount(&root,&v,&info));OK(c->create(v,"/payload",IFS_FS_ENTRY_FILE));
    IfsFsMetadataV2 owner{sizeof(owner)};owner.mask=IFS_FS_METADATA_OWNER;owner.owner=7;
    OK(m->set(v,"/payload",&owner));OK(c->unmount(v));
    OK(c->mount(&user,&v,&info));const u64 available=info.free_bytes;
    const u32 length=available/100*94;
    std::vector<u8> source(length,0xb5);
    REQUIRE(c->write(v,"/payload",0,source.data(),length)==IFS_FS_NO_SPACE);
    OK(c->unmount(v));OK(c->mount(&root,&v,&info));REQUIRE(info.free_bytes==available);
    Entry e{sizeof(e)};OK(c->stat(v,"/payload",&e));REQUIRE(!e.size_bytes);
    OK(c->write(v,"/payload",0,source.data(),length));
    u64 issues=0;OK(d.v->check(v,0,&issues));REQUIRE(!issues);OK(c->unmount(v));
    OK(c->mount(&user,&v,&info));REQUIRE(info.free_bytes<available/10);
    REQUIRE(c->write(v,"/payload",length+8192,"x",1)==IFS_FS_NO_SPACE);
    OK(c->write(v,"/payload",0,"Y",1));OK(c->unmount(v));
    OK(c->mount(&ro,&v,&info));OK(c->stat(v,"/payload",&e));REQUIRE(e.size_bytes==length);
    u8 end[2]{};OK(c->read(v,"/payload",length-2,end,2));REQUIRE(end[0]==0xb5&&end[1]==0xb5);
    OK(c->read(v,"/payload",0,end,2));REQUIRE(end[0]=='Y'&&end[1]==0xb5);OK(c->unmount(v));
    OK(c->mount(&user,&v,&info));OK(c->truncate(v,"/payload",0));OK(c->unmount(v));
    OK(c->mount(&ro,&v,&info));REQUIRE(info.free_bytes==available);
    OK(d.v->check(v,0,&issues));REQUIRE(!issues);OK(c->unmount(v));REQUIRE(!disk.allocated);
    std::printf("Berkeley %u reserved space, full indirect tree, overwrite and reclamation PASS\n",variant);
}
