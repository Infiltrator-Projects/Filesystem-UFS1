// SPDX-License-Identifier: GPL-3.0-or-later
// FreeBSD UFS1 version 3 attribute files. All values in the headers, ACL
// records and inode table follow the filesystem byte order.
    static constexpr u32 attr_magic=0x00b5d5ec,old_acl_size=4+32*12;
    static constexpr char access_key[]="system.posix1e.acl_access";
    static constexpr char default_key[]="system.posix1e.acl_default";
    static constexpr u32 max_extattr=64*1024;
    struct Store {Node node;u32 width=0;bool fresh=false,external=false;char path[96]{};};
    static bool prefix(const char*s,const char*p){
        while(*p)if(*s++!=*p++)return false;
        return true;
    }
    static bool internal_path(const char*path){
        return path&&(equal(path,"/.attribute")||prefix(path,"/.attribute/"));
    }
    int backing(const char*key,u32 width,Store&b,bool create){
        if(!key)return invalid;
        // Resolve once. A registered key never redirects through a
        // second registration, even when both names resemble paths.
        if(auto source=alternate(key)){
            if(*source=='/')return external_store(source,b,true);
            key=source;
        }
        const bool user=prefix(key,"user.");
        if(!user&&!prefix(key,"system."))return unsupported;
        const char*name=key+(user?5:7);
        if(!*name||len(name)>64||equal(name,".")||equal(name,".."))return invalid;
        for(auto s=name;*s;s++)if(*s=='/')return invalid;
        const char*ns=user?"/.attribute/user":"/.attribute/system";
        auto path=b.path;const u32 count=len(ns);
        memcpy(path,ns,count);path[count]='/';memcpy(path+count+1,name,len(name)+1);
        const char*parts[]={"/.attribute",ns,path};
        for(unsigned i=0;i<3;++i){
            const u32 type=i<2?dir:file;
            int rc=find(parts[i],b.node,nullptr,false,true);
            if(rc==missing&&create){
                // Publish the v3 header in the same inode-table change as
                // its directory entry. A later failed slot write may leave
                // a valid empty store, never an uninitialised visible file.
                u8 head[12]{};w32(head,attr_magic);w32(head+4,3);w32(head+8,width);
                if(!width||width>max_extattr)return invalid;
                TRY(change({Edit::create,parts[i],nullptr,type,head,i==2?12u:0u},true));
                TRY(find(parts[i],b.node,nullptr,false,true));b.fresh=i==2;
            }else if(rc)return rc;
            if(b.node.type!=type||b.node.uid||b.node.mode&0022)return denied;
            if(create&&(b.node.attrs&(immutable|append_only)))return denied;
        }
        u8 inode_data[128];TRY(inode(b.node.id,inode_data));
        if(r16(inode_data+2)!=1)return denied;
        u8 head[12];
        if(b.node.size<12)return corrupt;
        TRY(data(b.node,0,head,sizeof head));
        if(r32(head)!=attr_magic||r32(head+4)!=3)return corrupt;
        b.width=r32(head+8);
        if(!b.width||b.width>max_extattr)return unsupported;
        return ok;
    }
    // Keep user attribute service state in the mount. Autostart uses
    // a deny list, explicit start uses an allow list. Entries are exact
    // names, never inode numbers which may be reused after a deletion.
    // Internal ACL stores are outside this administrative namespace.
    static constexpr char service_key[]="system.ufs1.extattr_service";
    static constexpr char enabled_prefix[]="system.ufs1.extattr_enabled.";
    static constexpr char file_prefix[]="system.ufs1.extattr_file.";
    static constexpr char user_dir[]="/.attribute/user/";
    // A manual registration may hold a complete UFS path plus its
    // on-disk inode number and generation. These fields are mount-local.
    static constexpr u32 key_bytes=70,path_bytes=1024,switch_bytes=key_bytes+path_bytes+8;
    u32 service=2,exceptions=0;
    Buffer switches;
    const char*exception(u32 index)const{
        return (const char*)switches.p+u64(index)*switch_bytes;
    }
    u32 exception_index(const char*key)const{
        for(u32 j=0;j<exceptions;j++)if(equal(exception(j),key))return j;
        return exceptions;
    }
    void forget_exception(u32 index){
        if(index==exceptions)return;
        --exceptions;
        if(index!=exceptions)
            memcpy(switches.p+u64(index)*switch_bytes,exception(exceptions),switch_bytes);
    }
    const char*alternate(const char*key)const{
        if(service!=1||!prefix(key,"user."))return nullptr;
        const auto index=exception_index(key);
        if(index==exceptions)return nullptr;
        auto target=exception(index)+key_bytes;
        return *target?target:nullptr;
    }
    bool bound(const char*key)const{
        if(service!=1||!prefix(key,"user."))return false;
        for(u32 j=0;j<exceptions;j++){
            const char*name=exception(j),*target=name+key_bytes;
            if(*target&&(equal(name,key)||equal(target,key)))return true;
        }
        return false;
    }
    static const u8*binding_id(const char*target){
        return (const u8*)target+path_bytes;
    }
    bool external_inode(u32 id=0)const{
        if(service!=1)return false;
        for(u32 j=0;j<exceptions;j++){
            const auto target=exception(j)+key_bytes;
            if(*target=='/'&&(!id||fs::r32(binding_id(target))==id))return true;
        }
        return false;
    }
    bool external_parent(const char*path)const{
        if(service!=1||!path)return false;
        for(u32 j=0;j<exceptions;j++){
            const auto target=exception(j)+key_bytes;
            if(*target=='/'&&prefix(target,path)&&target[len(path)]=='/')return true;
        }
        return false;
    }
    // Outside the automatic namespace require a private, single-link
    // regular file, reached without following links. Check the hierarchy
    // and the file again on every slot access. Never create a missing one.
    int external_store(const char*path,Store&b,bool registered,u32*generation=nullptr){
        if(internal_path(path))return invalid;
        TRY(find(path,b.node,nullptr,false,true,true));
        if(b.node.type!=file||b.node.size<12)return invalid;
        if(b.node.uid||(b.node.mode&07777)!=0600||b.node.attrs&(immutable|append_only|snapshot_flag)||
           b.node.id==journal||quota_inode(b.node.id))return denied;
        u8 p[128];TRY(inode(b.node.id,p));
        if(r16(p+2)!=1)return denied;
        const auto gen=r32(p+108);
        if(registered){
            const auto pin=binding_id(path);
            if(fs::r32(pin)!=b.node.id||fs::r32(pin+4)!=gen)return corrupt;
        }else if(held(b.node.id)||external_inode(b.node.id))return busy;
        u8 head[12];TRY(data(b.node,0,head,sizeof head));
        if(r32(head)!=attr_magic||r32(head+4)!=3)return corrupt;
        b.width=r32(head+8);
        if(!b.width||b.width>max_extattr)return unsupported;
        b.external=true;
        if(generation)*generation=gen;
        return ok;
    }
    int register_store(const char*key,const char*target=nullptr,u32 ino=0,u32 gen=0){
        if(exceptions>=slots()||len(key)>=key_bytes||(target&&len(target)>=path_bytes))return full;
        TRY(switches.reserve(h,u64(exceptions+1)*switch_bytes,u64(slots())*switch_bytes));
        auto dest=switches.p+u64(exceptions++)*switch_bytes;
        memcpy(dest,key,len(key)+1);dest[key_bytes]=0;
        if(target)memcpy(dest+key_bytes,target,len(target)+1);
        fs::w32(dest+key_bytes+path_bytes,ino);fs::w32(dest+key_bytes+path_bytes+4,gen);
        return ok;
    }
    // Accept v3 files in the automatic directory by their usual names.
    // Pin explicit external paths independently of the default namespace.
    int bind_store(const Node&n,const char*key,const void*input,u32 bytes){
        if(n.id!=2||!input)return invalid;
        if(service!=1)return unsupported;
        if(!prefix(key,"user."))return denied;
        if(!key[5]||len(key)>=key_bytes||equal(key+5,".")||equal(key+5,".."))return invalid;
        for(auto p=key+5;*p;p++)if(*p=='/')return invalid;
        constexpr u32 skip=sizeof(user_dir)-1;
        const auto path=(const char*)input;
        if(!bytes||bytes>=path_bytes||path[0]!='/')return invalid;
        if(bytes<skip||!same(path,user_dir,skip)){
            char name[path_bytes];
            for(u32 j=0;j<bytes;j++){if(!path[j])return invalid;name[j]=path[j];}
            name[bytes]=0;
            if(user_active(key))return exists;
            if(bound(key))return busy;
            Store b;u32 gen=0;TRY(external_store(name,b,false,&gen));
            return register_store(key,name,b.node.id,gen);
        }
        if(bytes==skip||bytes-skip>64)return invalid;
        char source[key_bytes]="user.";
        for(u32 i=skip;i<bytes;i++){
            if(!path[i]||path[i]=='/')return invalid;
            source[5+i-skip]=path[i];
        }
        if(user_active(key))return exists;
        if(user_active(source)||bound(source)||bound(key))return busy;
        Store b;TRY(backing(source,0,b,false));
        if(b.node.attrs&(immutable|append_only|snapshot_flag)||quota_inode(b.node.id))return denied;
        return register_store(key,equal(source,key)?nullptr:source);
    }
    int store_path(const Node&n,const char*key,void*out,u32 cap,u32*bytes){
        if(n.id!=2)return invalid;
        if(!prefix(key,"user."))return denied;
        if(!user_active(key))return service?missing:unsupported;
        Store b;TRY(backing(key,0,b,false));
        const auto target=alternate(key);
        const char*path=target&&*target=='/'?target:b.path;
        *bytes=len(path);if(cap<*bytes)return full;
        memcpy(out,path,*bytes);return ok;
    }
    bool user_active(const char*key)const{
        if(!prefix(key,"user."))return true;
        return service&&((service==2)!=(exception_index(key)!=exceptions));
    }
    int service_get(const Node&n,const char*key,void*out,u32 cap,u32*size){
        if(n.id!=2)return invalid;
        u32 value=service;
        if(key){
            if(!prefix(key,"user."))return denied;
            Store b;TRY(backing(key,0,b,false));value=user_active(key);
        }
        *size=4;if(cap<4)return full;
        fs::w32((u8*)out,value);return ok;
    }
    int service_set(const Node&n,const char*key,const void*data,u32 size){
        if(n.id!=2||size!=4||!data)return invalid;
        const auto value=fs::r32((const u8*)data);
        if(!key){
            if(value>2)return invalid;
            if(value&&service)return busy;
            switches.reset();exceptions=0;service=value;return ok;
        }
        if(!prefix(key,"user."))return denied;
        if(!service)return unsupported;
        if(value>1)return invalid;
        Store b;TRY(backing(key,0,b,false));
        if(user_active(key)==bool(value))return value?exists:missing;
        const auto index=exception_index(key);
        if(index==exceptions){
            if(bound(key))return busy;
            return register_store(key);
        }
        forget_exception(index);
        return ok;
    }
    int fetch_slot(const Node&n,const char*key,void*out,u32 cap,u32*size){
        *size=0;
        if(!key)return invalid;
        if(!user_active(key))return service?missing:unsupported;
        Store b;TRY(backing(key,0,b,false));
        if(n.id==b.node.id)return denied;
        const u64 off=12+u64(n.id)*(12+b.width);
        if(off>=b.node.size)return missing;
        if(b.node.size-off<12)return corrupt;
        u8 head[12],p[128];TRY(data(b.node,off,head,12));
        if(!r32(head))return missing;
        if(r32(head)!=1)return corrupt;
        TRY(inode(n.id,p));
        if(r32(head+8)!=r32(p+108))return missing;
        const u32 bytes=r32(head+4);
        if(bytes>b.width||b.node.size-off-12<bytes)return corrupt;
        *size=bytes;
        if(cap<bytes)return full;
        return bytes?data(b.node,off+12,out,bytes):ok;
    }
    // A newly created store is built as one sparse file. Existing stores
    // keep the exact stride chosen by extattrctl, including short values.
    int put_slot(Stage&s,u32 id,const Store&b,const void*value,u32 bytes,bool clear=false){
        if(id==b.node.id)return denied;
        if(bytes>b.width)return full;
        u8*p=s.table.p+128ull*b.node.id;
        u64 off=12+u64(id)*(12+b.width);
        if(b.external&&off<b.node.size){
            // A native writer may stop immediately after a short value.
            // Check the full declared payload before replacing the slot.
            const u64 remaining=b.node.size-off;
            if(remaining<12)return corrupt;
            u8 head[12];TRY(data(b.node,off,head,12));
            const auto flags=r32(head),n=r32(head+4);
            if(flags>1||(flags&&(n>b.width||n>remaining-12)))return corrupt;
        }
        Buffer payload;TRY(payload.alloc(h,12+b.width));
        if(!clear){
            w32(payload.p,1);w32(payload.p+4,bytes);
            w32(payload.p+8,r32(s.table.p+128ull*id+108));
            if(bytes)memcpy(payload.p+12,value,bytes);
        }
        return resize(s,b.node.id,max(r64(p+8),off+payload.size),
                      {Edit::write,nullptr,nullptr,off,payload.p,u32(payload.size)});
    }
    // FreeBSD's on-disk POSIX.1e oldacl uses a 32-bit tag, 32-bit ID
    // and 16-bit mode with two padding bytes. A mask replaces the owning
    // group's contribution to st_mode when named identities are present.
    int acl_mode(u8*a,u32&mode,bool from_mode)const{
        const u32 n=r32(a);
        if(n<3||n>32)return invalid;
        u32 prev=0,seen=0,rights=0;bool named=false;
        for(u32 i=0;i<n;i++){
            u8*e=a+4+i*12;
            const u32 tag=r32(e),id=r32(e+4),perm=r16(e+8);
            if(!power(tag)||tag>32||tag<prev||perm>7)return invalid;
            if(tag==2||tag==8){
                if(id==UINT32_MAX)return invalid;
                for(u32 j=0;j<i;j++)if(r32(a+4+12*j)==tag&&r32(a+8+12*j)==id)return invalid;
                named=true;
            }else{
                if(id!=UINT32_MAX||seen&tag)return invalid;
                seen|=tag;
                const u32 shift=tag==1?6:tag==32?0:3;
                if(tag!=4||!has_mask(a,n)){
                    if(from_mode)w16(e+8,(mode>>shift)&7);
                    else rights|=perm<<shift;
                }
            }
            prev=tag;
        }
        if((seen&37)!=37||(named&&!(seen&16)))return invalid;
        if(!from_mode)mode=(mode&~0777u)|rights;
        return ok;
    }
    bool has_mask(const u8*a,u32 count)const{
        for(u32 i=0;i<count;i++)if(r32(a+4+12*i)==16)return true;
        return false;
    }
#include "nfs4.hpp"
    int read_acl(const Node&n,void*out,u32 cap,u32*size){
        if(field(1312)&nfs4_flag)return read_nfs4(n,out,cap,size);
        // ufs_getacl refuses a volume with neither ACL policy enabled.
        if(!(field(1312)&acl_flag))return unsupported;
        u8 a[old_acl_size]{};u32 bytes=0;
        int rc=fetch_slot(n,access_key,a,sizeof a,&bytes);
        if(rc==missing){
            w32(a,3);
            for(int j=0;j<3;j++){w32(a+4+12*j,j==0?1:j==1?4:32);w32(a+8+12*j,UINT32_MAX);}
        }else if(rc||bytes!=sizeof a)return rc&&rc!=full?rc:corrupt;
        u32 mode=n.mode;if(acl_mode(a,mode,true))return corrupt;
        *size=sizeof a;if(cap<*size)return full;
        memcpy(out,a,*size);return ok;
    }
    int put_property(const Node&n,const char*key,const void*value,u32 bytes){
        if(quota_inode(n.id)||n.id==journal||n.attrs&(immutable|append_only|snapshot_flag))return denied;
        if(bytes>max_extattr)return full;
        const bool access=equal(key,access_key),def=equal(key,default_key);
        const bool nf=equal(key,nfs4_key);
        if(nf&&(!(field(1312)&nfs4_flag)||n.type==IFS_FS_ENTRY_LINK))return unsupported;
        u8 acl[old_acl_size];u32 mode=n.mode;
        if(nf)TRY(validate_nfs4((const u8*)value,bytes,n.type==dir,mode,true));
        if(access||def){
            if(!(field(1312)&acl_flag)||n.type==IFS_FS_ENTRY_LINK)return unsupported;
            if(def&&n.type!=dir)return invalid;
            if(bytes!=sizeof acl)return invalid;
            memcpy(acl,value,sizeof acl);TRY(acl_mode(acl,mode,false));
        }
        Store b;
        const u32 stride=access||def?old_acl_size:max(256,bytes);
        if(def){
            Store base;TRY(backing(access_key,old_acl_size,base,true));
            if(base.fresh){
                Stage init;TRY(prepare(init));
                TRY(put_slot(init,n.id,base,nullptr,0,true));TRY(commit(init,false));
            }else if(base.width<old_acl_size)return full;
        }
        if(!user_active(key))return service?missing:unsupported;
        // Only an administrator may initialise a backing store. A
        // restricted writer must use an existing writable user store.
        TRY(backing(key,stride,b,!restricted()));
        if(b.node.attrs&(immutable|append_only|snapshot_flag)||quota_inode(b.node.id))return denied;
        Stage s;TRY(prepare(s));TRY(put_slot(s,n.id,b,value,bytes));
        auto p=s.table.p+128ull*n.id;
        if(access||nf)w16(p,mode);
        w32(p+32,now(h)/1000000000);w32(p+36,0);
        return commit(s,false);
    }
    int inherit_acl(Stage&s,u32 parent,u32 child,bool folder){
        Node src;TRY(node(parent,"/",src));
        u8 original[old_acl_size];u32 bytes=0;
        int rc=fetch_slot(src,default_key,original,sizeof original,&bytes);
        if(rc==missing)return ok;
        if(rc||bytes!=sizeof original)return rc&&rc!=full?rc:corrupt;
        u8*p=s.table.p+128ull*child;
        u32 rights=0;TRY(acl_mode(original,rights,false));
        const u32 mode=r16(p)&(~0777u|rights);w16(p,mode);
        if(folder){
            Store b;TRY(backing(default_key,0,b,false));
            TRY(put_slot(s,child,b,original,bytes));
        }
        u32 temp=mode;TRY(acl_mode(original,temp,true));
        Store b;TRY(backing(access_key,0,b,false));
        return put_slot(s,child,b,original,bytes);
    }
    // V3 extattr administration. The width is a property of a whole
    // backing file, so a width change must migrate every live generation.
    static constexpr char width_prefix[]="system.ufs1.extattr_size.";
    static constexpr char reserve_prefix[]="system.ufs1.extattr_preallocate.";
    // Match the number of file slots reported by FreeBSD statfs.
    // Preserve every existing slot, including live empty values. A
    // backing file may already extend past the last preallocated slot.
    int reserve_attribute(const Node&n,const char*key,u32 bytes){
        if(n.id!=2||bytes)return invalid;
        if(acl_backing(key))return denied;
        if(opened||held_unlinked||bound(key))return busy;
        Store b;TRY(backing(key,0,b,false));
        if(b.node.attrs&(immutable|append_only|snapshot_flag)||quota_inode(b.node.id))return denied;
        const u64 target=max(b.node.size,12+u64(slots()-2)*(12+b.width));
        if(target>u64(total)*F||target>r64(sb.p+1328))return full;
        Stage s;TRY(prepare(s));
        u64 leaves=0;
        TRY(allocated_tree(s.table.p+128ull*b.node.id,b.node.size,[&](u8*,u64){
            ++leaves;return cancelled(h)?busy:ok;
        },[](u8*,u8*){return ok;}));
        if(target==b.node.size&&leaves==ceildiv(target,B))return ok;
        TRY(resize(s,b.node.id,target,{Edit::reserve_slots,nullptr}));
        return commit(s,false);
    }
    static constexpr char remove_prefix[]="system.ufs1.extattr_remove.";
    static constexpr char drop_prefix[]="system.ufs1.extattr_drop.";
    static bool acl_backing(const char*key){
        return equal(key,access_key)||equal(key,default_key)||equal(key,nfs4_key);
    }
    int attribute_width(const Node&n,const char*key,void*out,u32 cap,u32*size){
        if(n.id!=2)return invalid;
        Store b;TRY(backing(key,0,b,false));
        *size=4;if(cap<4)return full;
        fs::w32((u8*)out,b.width);return ok;
    }
    int resize_attribute(const Node&n,const char*key,const void*value,u32 bytes){
        if(n.id!=2||!value||bytes!=4)return invalid;
        const u32 width=fs::r32((const u8*)value);
        if(!width||width>max_extattr)return invalid;
        if(acl_backing(key))return denied;
        if(opened||held_unlinked||bound(key))return busy;
        Store b;TRY(backing(key,width,b,true));
        if(b.node.attrs&(immutable|append_only|snapshot_flag)||quota_inode(b.node.id))return denied;
        if(b.width==width)return ok;
        Stage s;TRY(prepare(s));
        Buffer entry;TRY(entry.alloc(h,12+width));
        // Validate the old stride and every retained value before writing
        // a new header. A failure leaves the old inode and map in place.
        auto walk=[&](bool copy){
            for(u32 i=2;i<slots();++i){
                const u64 at=12+u64(i)*(12+b.width);
                if(at>=b.node.size)break;
                if(!allocated(i))continue;
                if(cancelled(h))return busy;
                if(b.node.size-at<12)return corrupt;
                TRY(data(b.node,at,entry.p,12));
                if(!r32(entry.p))continue;
                if(r32(entry.p)!=1)return corrupt;
                if(r32(entry.p+8)!=r32(s.table.p+128ull*i+108))continue;
                const u32 used=r32(entry.p+4);
                if(i==b.node.id||used>b.width||used>b.node.size-at-12)return corrupt;
                if(used>width)return full;
                if(!copy)continue;
                if(used)TRY(data(b.node,at+12,entry.p+12,used));
                memset(entry.p+12+used,0,width-used);
                const u64 offset=12+u64(i)*(12+width);
                TRY(resize(s,b.node.id,offset+entry.size,{Edit::write,nullptr,nullptr,offset,entry.p,u32(entry.size)}));
            }
            return ok;
        };
        TRY(walk(false));TRY(resize(s,b.node.id,0,{Edit::shrink,nullptr}));
        u8 head[12]{};w32(head,attr_magic);w32(head+4,3);w32(head+8,width);
        TRY(resize(s,b.node.id,12,{Edit::write,nullptr,nullptr,0,head,12}));
        TRY(walk(true));return commit(s,false);
    }
    // Removing the backing file is separate from removing one value.
    // An empty value still belongs to its inode. Only unused slots or
    // generations proved stale by the current inode table can be dropped.
    int drop_attribute(const Node&n,const char*key,u32 bytes){
        if(n.id!=2||bytes)return invalid;
        if(acl_backing(key))return denied;
        if(opened||held_unlinked||bound(key))return busy;
        Store b;TRY(backing(key,0,b,false));
        if(b.node.attrs&(immutable|append_only|no_unlink|snapshot_flag)||quota_inode(b.node.id))return denied;
        Buffer inodes;TRY(table(inodes));
        const u64 stride=b.width+12;
        if(b.node.size>12+stride*slots())return unsupported;
        for(u32 i=0;i<slots();++i){
            const u64 offset=12+u64(i)*stride;
            if(offset>=b.node.size)break;
            if(cancelled(h))return busy;
            if(b.node.size-offset<12)return corrupt;
            u8 hdr[12];TRY(data(b.node,offset,hdr,12));
            if(!r32(hdr))continue;
            if(i<2||r32(hdr)!=1||r32(hdr+4)>b.width||r32(hdr+4)>b.node.size-offset-12)return corrupt;
            if(allocated(i)&&r32(hdr+8)==r32(inodes.p+128ull*i+108))return busy;
        }
        TRY(change({Edit::unlink,b.path},true));
        forget_exception(exception_index(key));
        return ok;
    }
    int remove_attribute(const Node&n,const char*key,u32 bytes){
        if(bytes)return invalid;
        if(acl_backing(key)||n.id==journal||quota_inode(n.id)||
           n.attrs&(immutable|append_only|snapshot_flag))return denied;
        u32 used=0;int rc=fetch_slot(n,key,nullptr,0,&used);
        if(rc&&rc!=full)return rc;
        Store b;TRY(backing(key,0,b,false));
        if(b.node.attrs&(immutable|append_only|snapshot_flag)||quota_inode(b.node.id))return denied;
        Stage s;TRY(prepare(s));TRY(put_slot(s,n.id,b,nullptr,0,true));
        inode_clock(s.table.p+128ull*n.id,32,now(h));return commit(s,false);
    }
