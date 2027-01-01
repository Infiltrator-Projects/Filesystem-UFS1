// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.hpp"
#include <map>
#include <string>

// Install an archived Berkeley root using filesystem operations only.
// The boot prefix and the other partitions belong to the boot loader
// and the emulator. Never execute device nodes on the build machine.
struct RootEntry {
    u32 type{};
    IfsFsMetadataV2 meta{};
    IfsFsDeviceNumberV2 number{};
    std::string link,alias;
    std::vector<u8> contents;
    bool device()const{return type==IFS_FS_ENTRY_BLOCK_DEVICE||type==IFS_FS_ENTRY_CHAR_DEVICE;}
    bool operator==(const RootEntry&b)const{
        return type==b.type&&link==b.link&&alias==b.alias&&contents==b.contents&&
            number.major_number==b.number.major_number&&number.minor_number==b.number.minor_number&&
            meta.mode==b.meta.mode&&meta.owner==b.meta.owner&&meta.group==b.meta.group&&
            meta.accessed_ns==b.meta.accessed_ns&&meta.modified_ns==b.meta.modified_ns&&
            meta.changed_ns==b.meta.changed_ns;
    }
};
using RootTree=std::map<std::string,RootEntry>;
static RootTree inventory(Driver&d,Disk&disk){
    RootTree files;
    auto h=disk.host(true);auto c=d.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(c->mount(&h,&v,&info));
    std::vector<std::string> pending{"/"};
    while(!pending.empty()){
        auto path=pending.back();pending.pop_back();
        REQUIRE(files.emplace(path,RootEntry{}).second);
        auto&item=files.at(path);
        Entry status{};status.structure_bytes=sizeof status;
        OK(c->stat(v,path.c_str(),&status));item.type=status.type;
        if(item.type!=IFS_FS_ENTRY_DIRECTORY)continue;
        for(u32 j=0;;j++){
            char name[256];Entry child{};child.structure_bytes=sizeof child;
            child.name=name;child.name_capacity=sizeof name;
            int rc=c->directory_entry(v,path.c_str(),j,&child);
            if(rc==IFS_FS_END)break;
            REQUIRE(!rc&&child.name_bytes&&child.name_bytes<sizeof name);
            pending.push_back((path=="/"?path:path+"/")+name);
        }
    }
    // Canonicalise hard links by path, independent of actual placement.
    std::map<u32,std::string> ids;
    for(auto&[path,item]:files){
        auto p=path.c_str();u32 id=0,size=0;
        REQUIRE(m->get_xattr(v,p,"system.ufs1.inode",nullptr,0,&size)==IFS_FS_NO_SPACE&&size==4);
        OK(m->get_xattr(v,p,"system.ufs1.inode",&id,4,&size));REQUIRE(size==4&&id>=2);
        auto [it,primary]=ids.emplace(id,path);
        if(!primary){REQUIRE(item.type!=IFS_FS_ENTRY_DIRECTORY);item.alias=it->second;continue;}
        item.meta.structure_bytes=sizeof item.meta;OK(m->get(v,p,&item.meta));
        if(item.type==IFS_FS_ENTRY_LINK){
            char target[1024];OK(m->readlink(v,p,target,sizeof target,&size));item.link.assign(target,size);
        }else if(item.device()){
            OK(m->get_xattr(v,p,IFS_FS_DEVICE_PROPERTY,&item.number,sizeof item.number,&size));
            REQUIRE(size==sizeof item.number);
        }else if(item.type==IFS_FS_ENTRY_FILE){
            Entry status{};status.structure_bytes=sizeof status;OK(c->stat(v,p,&status));
            REQUIRE(status.size_bytes<=disk.image.size());
            item.contents.resize(status.size_bytes);
            if(status.size_bytes)OK(c->read(v,p,0,item.contents.data(),status.size_bytes));
        }else REQUIRE(item.type==IFS_FS_ENTRY_DIRECTORY||item.type==IFS_FS_ENTRY_SOCKET);
    }
    u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    return files;
}
static void install_root(Driver&d,Disk&disk,int version){
    auto files=inventory(d,disk);
    auto c=d.c;auto h=disk.host();
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    // Keep the archive's hardware clock through the mkfs operation.
    static u32 epoch=0;
    std::memcpy(&epoch,disk.image.data()+8192+32,4);
    h.realtime_ns=[](void*)->u64{return epoch*1000000000ull;};
    std::memset(disk.image.data()+8192,0,disk.image.size()-8192);
    OK(d.v->format(&h,version==42?13:14,"",0));
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(c->mount(&h,&v,&info));
    if(!files.count("/lost+found"))OK(c->remove(v,"/lost+found"));
    u32 aliases=0,nodes=0,links=0;
    for(auto&[path,item]:files){
        auto p=path.c_str();
        if(path=="/"||path=="/lost+found")continue;
        if(!item.alias.empty()){
            OK(m->hardlink(v,item.alias.c_str(),p));++aliases;
        }else if(item.type==IFS_FS_ENTRY_LINK){
            OK(m->symlink(v,p,item.link.c_str()));++links;
        }else{
            OK(c->create(v,p,item.type));
            if(item.device()){
                OK(m->set_xattr(v,p,IFS_FS_DEVICE_PROPERTY,&item.number,sizeof item.number,0));++nodes;
            }else if(!item.contents.empty())OK(c->write(v,p,0,item.contents.data(),item.contents.size()));
        }
    }
    // Apply metadata after all child insertions and link count changes.
    for(auto&[path,item]:files)if(item.alias.empty())OK(m->set(v,path.c_str(),&item.meta));
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    const auto installed=inventory(d,disk);
    for(auto&[path,item]:files){
        if(!installed.count(path)||!(item==installed.at(path))){
            std::fprintf(stderr,"Root installation differs at %s\n",path.c_str());
            REQUIRE(false);
        }
    }
    REQUIRE(files.size()==installed.size());
    std::printf("Fresh 4.%dBSD root, %zu entries, %u hard links, %u device nodes and %u symlinks verified PASS\n",
                version%10,files.size(),aliases,nodes,links);
}
