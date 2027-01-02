// SPDX-License-Identifier: GPL-3.0-or-later
#include "volume.hpp"
#include "gpt.hpp"
#include "filesystem_identity_v2.h"
namespace fs {
// Non-blocking gate prevents a recursive host callback from invalidating
// an active lease. Never interpret a caller's opaque token as a pointer.
struct Gate {
    static inline bool held=false;
    bool entered=!__atomic_test_and_set(&held,__ATOMIC_ACQUIRE);
    ~Gate(){if(entered)__atomic_clear(&held,__ATOMIC_RELEASE);}
};
struct Slot {uintptr_t id;Volume*v;};
static Slot slots[32];
static uintptr_t next_id;
static Slot*find(void*handle){
    for(auto&s:slots)if(s.v&&s.id==uintptr_t(handle))return &s;
    return nullptr;
}
#define LOCK Gate gate; if(!gate.entered)return busy
#define LEASE LOCK;Slot*slot=find(handle);if(!slot)return invalid;Volume&v=*slot->v
#define ACTIVE LEASE;TRY(v.available())
static bool unsupported_target(const Host&h){
    // Only the provider interprets the optional mount policy.
    return ifs_fs_host_legacy_codepage_v2(&h) || (h.capabilities&IFS_FS_HOST_MEMBERS) ||
        Volume::mount_options(h)==UINT32_MAX;
}
static int probe(const Host*h,u32*variant){
    if(!variant)return invalid;
    *variant=0;
    LOCK;
    if(!ifs_fs_host_v2_valid(h))return invalid;
    if(unsupported_target(*h))return unsupported;
    return Volume::probe(*h,*variant);
}
static int mount(const Host*h,void**out,Info*info){
    if(!out)return invalid;
    *out=nullptr;
    if(!info||info->structure_bytes<sizeof(Info)||!ifs_fs_host_v2_valid(h))return invalid;
    LOCK;
    if(unsupported_target(*h))return unsupported;
    Slot*empty=nullptr;
    for(auto&s:slots){
        if(!s.v){if(!empty)empty=&s;continue;}
        if(!readonly(*h)||!readonly(s.v->h))return busy;
    }
    if(!empty||next_id==UINTPTR_MAX)return busy;
    void*p=h->allocate(h->context,sizeof(Volume));if(!p)return nomem;
    auto*v=new(p)Volume(*h);
    const u32 option=Volume::mount_options(*h);
    const bool selection=option==32;
    const bool vendor=option==Volume::netbsd||option==Volume::openbsd;
    int rc=selection?v->open_alternate():v->open();
    if(!selection&&!vendor&&!v->vendor&&!readonly(*h)&&
       (rc==missing||rc==unsupported||rc==corrupt||rc==denied)){
        v->~Volume();v=new(p)Volume(*h);
        const int alt=v->try_alternates();
        if(alt!=missing)rc=alt;
    }
    if(!rc)rc=v->configure_quotas();
    if(rc){v->~Volume();h->release(h->context,p);return rc;}
    *empty={++next_id,v};*out=(void*)next_id;*info=v->info;
    return ok;
}
static int unmount(void*handle){
    LEASE;
    if(v.opened)return busy;
    const Host h=v.h;int rc=v.failed?io:ok;
    *slot={};v.~Volume();h.release(h.context,&v);return rc;
}
static int describe(const Node&n,Entry*out){
    auto bytes=len(n.name);
    if(out->name){
        if(bytes>=out->name_capacity)return full;
        memcpy(out->name,n.name,bytes+1);
    }else if(out->name_capacity)return invalid;
    out->name_bytes=bytes;out->attributes=n.attrs;
    out->type=n.type;out->size_bytes=n.size;return ok;
}
static int stat(void*handle,const char*path,Entry*out){
    if(!out||out->structure_bytes<sizeof(Entry))return invalid;
    ACTIVE;Node n;TRY(v.find(path,n));return describe(n,out);
}
static int list(void*handle,const char*path,u32 index,Entry*out){
    if(!out||out->structure_bytes<sizeof(Entry))return invalid;
    ACTIVE;Node parent,n;TRY(v.find(path,parent,nullptr,true));
    if(parent.type!=dir)return invalid;
    TRY(v.permission(parent,4));
    TRY(v.list(parent,index,n));return describe(n,out);
}
static int read(void*handle,const char*path,u64 offset,void*p,u32 size){
    ACTIVE;Node n;TRY(v.find(path,n,nullptr,true));
    if(n.type!=file||offset>n.size||size>n.size-offset||(!p&&size))return invalid;
    TRY(v.permission(n,4));
    return size?v.data(n,offset,p,size):ok;
}
static int edit(void*handle,const Change&ch){
    ACTIVE;
    if(readonly(v.h))return denied;
    if(v.plan_id||cancelled(v.h))return busy;
    if(!ch.path||!ch.path[0]||(ch.op==Edit::write&&((!ch.data&&ch.count)||ch.offset>UINT64_MAX-ch.count)))return invalid;
    return v.change(ch);
}
static int write(void*h,const char*p,u64 at,const void*data,u32 count){return edit(h,{Edit::write,p,nullptr,at,data,count});}
static int make(void*h,const char*p,u32 type){return edit(h,{Edit::create,p,nullptr,type});}
static int remove(void*h,const char*p){return edit(h,{Edit::unlink,p});}
static int rename(void*h,const char*p,const char*t){return t?edit(h,{Edit::rename,p,t}):invalid;}
static int truncate(void*h,const char*p,u64 size){return edit(h,{Edit::shrink,p,nullptr,size});}
static int query(void*handle,Info*out){
    if(!out||out->structure_bytes<sizeof(Info))return invalid;
    ACTIVE;*out=v.info;return ok;
}
static int label(void*handle,char*out,u32 cap,u32*size){
    if(size)*size=0;
    ACTIVE;return v.classic||v.vendor?unsupported:text(out,cap,size,v.label);
}
static int set_label(void*handle,const char*name){
    if(!name)return invalid;
    ACTIVE;if(v.vendor)return unsupported;if(v.restricted())return denied;
    if(readonly(v.h))return denied;
    if(v.plan_id||cancelled(v.h))return busy;
    return v.set_label(name);
}
static int resize_volume(void*handle,u64 bytes,u32 flags){
    if(flags)return unsupported;
    ACTIVE;if(v.vendor)return unsupported;if(v.restricted())return denied;
    if(readonly(v.h))return denied;
    if(v.opened||v.plan_id||cancelled(v.h))return busy;
    if(!bytes||bytes>v.h.volume_bytes||bytes%v.h.logical_sector_bytes)return invalid;
    // Prepare and validate against fresh on-disk structures. Keep the
    // old session untouched until a new generation is durable.
    Volume edit(v.h);
    TRY(edit.open());TRY(edit.available());
    TRY(edit.resize_volume(v,bytes));
    if(!v.failed)return ok;
    const Host host=v.h;const auto identity=v.identity;const bool replace=v.replace_allowed,draft=v.draft_acl;
    const u32 policy=(v.quotas[0].ino?1u:0u)|(v.quotas[1].ino?2u:0u);
    // The attribute session survives the in-place mount reconstruction.
    const auto service=v.service,exceptions=v.exceptions;
    auto saved=v.switches.p;const auto bytes_saved=v.switches.size;v.switches.p=nullptr;
    v.~Volume();auto*next=new(&v)Volume(host);
    next->service=service;next->exceptions=exceptions;
    next->switches.p=saved;next->switches.size=bytes_saved;next->switches.owner=&next->h;
    int rc=next->open();
    if(!rc&&policy)rc=next->bind_quotas(policy);
    next->identity=identity;next->replace_allowed=replace;next->draft_acl=draft;
    if(!rc)rc=next->available();
    if(rc)next->failed=true;
    return rc;
}
static int sync(void*handle){
    ACTIVE;
    if(readonly(v.h))return denied;
    return v.flush();
}
static int format(const Host*h,u32 variant,const char*name,u32 flags){
    if(!ifs_fs_host_v2_valid(h))return invalid;
    if(readonly(*h))return denied;
    LOCK;
    for(auto&s:slots)if(s.v)return busy;
    if(ifs_fs_host_legacy_codepage_v2(h)||(h->capabilities&IFS_FS_HOST_MEMBERS))return unsupported;
    if(h->structure_bytes>=IFS_FS_HOST_V2_OPTIONS_BYTES&&h->options_bytes){
        auto vendor=Volume::mount_options(*h);
        u32 fragment=0;
        if(h->options_data&&ifs_fs_format_id_equal(h->options_format_id,"ufs1")&&h->options_bytes>16){
            auto p=(const char*)h->options_data;
            const u32 start=same(p,"netbsd,fragment=",16)?16:same(p,"openbsd,fragment=",17)?17:0;
            if(start){
                if(h->options_bytes<=start||p[start]=='0')return unsupported;
                for(u32 k=start;k<h->options_bytes;k++){
                    if(p[k]<'0'||p[k]>'9')return unsupported;
                    fragment=fragment*10+p[k]-'0';
                    if(fragment>8192)return unsupported;
                }
                const u32 block=flags?flags:16384;
                if(!power(fragment)||fragment<512||fragment>block||block>8*fragment)return unsupported;
                vendor=start==16?Volume::netbsd:Volume::openbsd;
            }
        }
        if(vendor==Volume::netbsd||vendor==Volume::openbsd){
            if((flags&&flags!=4096&&flags!=8192&&flags!=16384&&flags!=32768&&flags!=65536)||
               (name&&*name)||h->logical_sector_bytes!=512||
               (variant!=1&&(variant!=2||vendor==Volume::openbsd))||
               !Volume::fits(h->volume_bytes,512))return unsupported;
            if(cancelled(*h))return busy;
            Host plain{};memcpy(&plain,h,min(sizeof plain,h->structure_bytes));
            plain.options_bytes=vendor==Volume::netbsd?6:7;
            return Volume::format(plain,"",variant==2,flags,vendor,0,fragment);
        }
        // A format-only option. Never treat a mounted volume as having
        // geometry supplied by the host. Re-read all fields from disk.
        if(h->options_data&&ifs_fs_format_id_equal(h->options_format_id,"ufs1")&&
           h->options_bytes>6&&same(h->options_data,"newfs=",6)){
            if(!Volume::fits(h->volume_bytes,h->logical_sector_bytes)||
               !Volume::format_flags(flags)||(variant!=1&&variant!=2))return unsupported;
            const auto p=(const u8*)h->options_data;u32 pos=6;
            auto number=[&](u32&value,bool binary=true){
                if(pos>=h->options_bytes||p[pos]=='0')return false;
                value=0;
                while(pos<h->options_bytes&&p[pos]>='0'&&p[pos]<='9'){
                    value=value*10+p[pos++]-'0';
                    if(value>65536)return false;
                }
                return value&&(!binary||power(value));
            };
            u32 block,frag,stride=0,period=1;
            if(!number(block)||pos>=h->options_bytes||p[pos++]!='/'||!number(frag))return unsupported;
            if(pos!=h->options_bytes){
                if(h->options_bytes-pos<7||!same(p+pos,",skew=",6))return unsupported;
                pos+=6;
                if(!number(stride,false)||pos>=h->options_bytes||p[pos++]!='/'||
                   !number(period)||period<2)return unsupported;
            }
            if(pos!=h->options_bytes||block<4096||frag<512||frag>8192||
               frag<h->logical_sector_bytes||block<frag||block>8*frag||
               h->volume_bytes/frag>INT32_MAX)return unsupported;
            if(cancelled(*h))return busy;
            Host plain{};memcpy(&plain,h,min(sizeof plain,h->structure_bytes));
            plain.options_bytes=0;plain.options_data=nullptr;plain.options_format_id=nullptr;
            return Volume::format(plain,name?name:"",variant==2,flags,0,block,frag,stride,period);
        }
        Volume::BerkeleyLayout custom{};bool big=false;
        const bool newer=variant==Volume::berkeley43;
        if((!newer&&variant!=Volume::berkeley)||flags>u32(newer)||(name&&*name)||
           h->logical_sector_bytes!=512||!Volume::mkfs_parameters(*h,custom,big))return unsupported;
        return Volume(*h).format_berkeley(custom,newer,flags,big);
    }
    if(variant>=Volume::berkeley&&variant<Volume::berkeley_limit){
        const auto layout=(variant-Volume::berkeley)/2;
        const bool bsd43=variant==Volume::berkeley43+layout*2;
        if((name&&*name)||flags>u32(bsd43)||h->logical_sector_bytes!=512)return unsupported;
        return Volume(*h).format_berkeley(Volume::vax_layouts[layout],bsd43,flags);
    }
    if(!Volume::fits(h->volume_bytes,h->logical_sector_bytes)||
       !Volume::format_flags(flags)||(variant!=1&&variant!=2))return unsupported;
    if(cancelled(*h))return busy;
    return Volume::format(*h,name?name:"",variant==2,flags);
}
static int check(void*handle,u32 flags,u64*errors){
    if(!errors)return invalid;
    *errors=0;if(flags>1)return unsupported;
    ACTIVE;if(flags&&v.vendor)return unsupported;
    if(flags)return v.compatibility_times(false,*errors);
    int rc=v.check();
    if(rc==corrupt)*errors=1;
    return rc;
}
static int map(void*handle,const char*path,u64 first,Extent*out,u32 cap,u32*written){
    if(!written)return invalid;
    *written=0;if(!cap||!out)return invalid;
    ACTIVE;Node n;TRY(v.find(path,n));
    TRY(v.permission(n,4));
    Page page{first,out,cap};TRY(v.map(n,page));page.emit();*written=page.used;
    return page.used?ok:end;
}
static int allocation(void*handle,u64 at,Region*out,u32 cap,u32*written){
    if(!written)return invalid;
    *written=0;
    ACTIVE;
    if(!cap||!out||at>v.h.volume_bytes)return invalid;
    if(at==v.h.volume_bytes)return end;
    u32 used=0;
    while(at<v.h.volume_bytes&&used<cap){
        u64 stop=at;u32 type=v.region(at,stop);
        if(!type||stop<=at||stop>v.h.volume_bytes)return corrupt;
        out[used++]={at,stop-at,type,0};at=stop;
    }
    *written=used;return ok;
}
static int plan(void*handle,const char*path,u32 policy,void**out){
    if(!out)return invalid;
    *out=nullptr;if(policy!=0&&policy!=10)return invalid;
    ACTIVE;if(v.vendor)return unsupported;if(v.restricted())return denied;
    if(v.held_unlinked||v.plan_id||next_id==UINTPTR_MAX||cancelled(v.h))return busy;
    Node n;TRY(v.find(path,n));int rc=v.plan(n,policy);
    if(rc){v.clear_plan();return rc;}
    v.plan_id=++next_id;v.executed=false;*out=(void*)next_id;return ok;
}
static int execute(void*handle,void*token,u64*moved){
    if(!moved)return invalid;
    *moved=0;ACTIVE;if(v.restricted())return denied;
    if(!token||v.plan_id!=uintptr_t(token)||v.executed)return invalid;
    if(readonly(v.h)||v.shared_snapshot)return denied;
    if(cancelled(v.h))return busy;
    u64 count=0;TRY(v.execute(count));v.executed=true;*moved=count;return ok;
}
static int verify(void*handle,void*token){
    ACTIVE;
    if(!token||v.plan_id!=uintptr_t(token)||!v.executed)return invalid;
    return v.verify_plan();
}
static void release(void*handle,void*token){
    Gate gate;if(!gate.entered||!token)return;
    Slot*s=find(handle);if(!s||s->v->plan_id!=uintptr_t(token))return;
    s->v->clear_plan();s->v->plan_id=0;
}
static int recover(void*handle,u32 flags,u64*repaired){
    if(!repaired)return invalid;
    *repaired=0;
    if(flags)return unsupported;
    LEASE;if(v.restricted())return denied;
    if(readonly(v.h)||v.shared_snapshot)return denied;
    if(v.failed)return io;
    if(v.plan_id||cancelled(v.h))return busy;
    return v.dirty?v.recover(*repaired):ok;
}
// Repair uses only recovery states proved by the format-specific ownership
// audit. Flag 1 requests FreeBSD UFS1 legacy timestamp normalization.
static int repair(void*handle,u32 flags,u64*repairs){
    if(!repairs)return invalid;
    *repairs=0;if(flags>1)return unsupported;
    LEASE;if(v.restricted())return denied;
    if(readonly(v.h)||v.shared_snapshot)return denied;
    if(v.failed)return io;
    if(v.plan_id||cancelled(v.h))return busy;
    if(flags&&v.vendor)return unsupported;
    if(flags)return v.compatibility_times(true,*repairs);
    if(!v.dirty)return v.check();
    TRY(v.recover(*repairs,true));
    return v.check();
}
// Read every sector in this partition and verify the native metadata.
// Neither format supplies a general content checksum for ordinary files.
static int scrub(void*handle,u32 flags,u64*errors){
    if(!errors)return invalid;
    *errors=0;if(flags)return unsupported;
    ACTIVE;
    if(v.plan_id||cancelled(v.h))return busy;
    int rc=v.check();
    if(rc){if(rc==corrupt||rc==io)*errors=1;return rc;}
    Buffer data;TRY(data.alloc(v.h,256*1024,false));
    for(u64 pos=0;pos<v.h.volume_bytes;){
        if(cancelled(v.h))return busy;
        const u32 n=min(v.h.volume_bytes-pos,data.size);
        rc=v.read(pos,data.p,n);
        if(rc){if(rc==io||rc==corrupt)*errors=1;return rc;}
        pos+=n;
    }
    return ok;
}
static int trim(void*handle,u64 offset,u64 length){
    ACTIVE;if(v.vendor)return unsupported;
    const auto&h=v.h;
    if(v.classic)return unsupported;
    if(readonly(h)||v.shared_snapshot)return denied;
    if(!h.discard||!(h.capabilities&IFS_FS_HOST_DISCARD))return unsupported;
    if(!length||offset>h.volume_bytes||length>h.volume_bytes-offset)return invalid;
    if(v.plan_id||cancelled(h))return busy;
    const u64 unit=h.physical_sector_bytes;
    const u64 chunk=h.maximum_transfer_bytes/unit*unit;
    if(!chunk)return unsupported;
    TRY(v.flush());
    Volume snapshot(h);TRY(snapshot.open());
    if(snapshot.dirty)return busy;
    if(snapshot.F!=v.F||snapshot.total!=v.total||snapshot.fpg!=v.fpg||
       snapshot.groups!=v.groups||snapshot.be!=v.be)return corrupt;
    for(u32 i=0;i<v.groups;i++){
        if(!same(snapshot.avail(i),v.avail(i),ceildiv(v.limit(i),8)))return corrupt;
    }
    // Intersect with the requested byte range, rounding inward. Never
    // discard a partial physical sector or the reserved boot area.
    const auto limit=min(offset+length,h.volume_bytes);
    for(u64 pos=max(offset,8192);pos<limit;){
        if(cancelled(h))return busy;
        u64 end=0;
        const auto state=snapshot.region(pos,end);
        if(end<=pos||end>h.volume_bytes)return corrupt;
        if(state==IFS_FS_SPACE_FREE){
            u64 begin=align(pos,unit);
            const auto last=min(end,limit)/unit*unit;
            while(begin<last){
                if(cancelled(h))return busy;
                const u64 bytes=min(last-begin,chunk);
                if(h.discard(h.context,begin,bytes))return io;
                begin+=bytes;
            }
        }
        pos=end;
    }
    return v.flush();
}
static int profile(Profile*p){
    if(!p||p->structure_bytes<sizeof(Profile))return invalid;
    *p=Volume::defaults;
    return ok;
}
static int identify_format_v2(const IfsFsHostRuntimeV2 *h)
{
    static const uint64_t offsets[] = { 66908u, 9564u, 1372u, 263516u };
    uint8_t b[4];
    for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
        int rc = ifs_id_read(h, offsets[i], b, sizeof b);
        if (rc == IFS_FS_NOT_FOUND) continue;
        if (rc) return rc;
        if (ifs_id_le32(b) == 0x00011954u || ifs_id_be32(b) == 0x00011954u) return IFS_FS_OK;
    }
    return IFS_FS_NOT_FOUND;
}

constexpr IfsFsIdentityCoreV2 core{
    {
        {2,sizeof(core),7,0,IFS_FS_CORE_ALL},probe,mount,unmount,stat,list,read,write,make,remove,rename,truncate
    },
    IFS_FS_IDENTITY_TAG_V2, identify_format_v2
};
constexpr IfsFsVolumeOpsV2 volume{
    {2,sizeof(volume),3,0,IFS_FS_VOLUME_QUERY|IFS_FS_VOLUME_LABEL_GET|IFS_FS_VOLUME_LABEL_SET|IFS_FS_VOLUME_SYNC|IFS_FS_VOLUME_RESIZE|IFS_FS_VOLUME_CHECK|IFS_FS_VOLUME_FORMAT|
     IFS_FS_VOLUME_REPAIR|IFS_FS_VOLUME_SCRUB|IFS_FS_VOLUME_TRIM},
    query,label,set_label,sync,resize_volume,check,repair,scrub,trim,format};
constexpr IfsFsDefragOpsV2 defrag{{2,sizeof(defrag),4,0,IFS_FS_DEFRAG_ALL},map,plan,execute,verify,recover,release};
constexpr IfsFsAllocationOpsV2 space{{2,sizeof(space),8,0,IFS_FS_ALLOCATION_MAP},allocation};
constexpr IfsFsFormatProfileOpsV2 geometry{{2,sizeof(geometry),9,0,IFS_FS_FORMAT_PROFILE_DEFAULT},profile};
#ifdef NATIVE_MODE
static int mode(void*handle,const char*path,Meta*m){
    if(!m||m->structure_bytes<sizeof(Meta))return invalid;
    ACTIVE;Node n;TRY(v.find(path,n));return v.get_meta(n,*m);
}
static int set_mode(void*handle,const char*path,const Meta*m){
    if(!m||m->structure_bytes<sizeof(Meta))return invalid;
    ACTIVE;if(v.vendor)return unsupported;
    if(readonly(v.h))return denied;
    if(v.plan_id||cancelled(v.h))return busy;
    if(!v.classic&&Volume::internal_path(path))return denied;
    const bool follow=v.identity.release&&!(m->mask&(IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP));
    Node n;TRY(v.find(path,n,nullptr,follow));return v.set_meta(n,*m);
}
static int symlink(void*h,const char*p,const char*t){return edit(h,{Edit::symlink,p,t});}
static int hardlink(void*h,const char*p,const char*t){return edit(h,{Edit::hardlink,p,t});}
static int readlink(void*handle,const char*path,char*out,u32 cap,u32*size){
    if(!size)return invalid;
    *size=0;
    ACTIVE;Node n;TRY(v.find(path,n));
    if(!out||n.type!=IFS_FS_ENTRY_LINK||!n.size)return invalid;
    if(cap<=n.size)return full;
    TRY(v.data(n,0,out,n.size));
    for(u32 i=0;i<n.size;i++)if(!out[i])return corrupt;
    out[n.size]=0;*size=n.size;return ok;
}
static int get_property(void*handle,const char*path,const char*key,void*out,u32 capacity,u32*size){
    if(!size)return invalid;
    *size=0;
    if(!key||(!out&&capacity))return invalid;
    ACTIVE;if(v.vendor)return unsupported;Node n;TRY(v.find(path,n));
    // A backup enumerator needs a stable identity across hard links.
    // Expose the inode number only within an unrestricted Berkeley lease.
    if(v.classic&&equal(key,"system.ufs1.inode")){
        if(v.restricted())return denied;
        *size=4;if(capacity<4)return full;
        w32((u8*)out,n.id);return ok;
    }
    if(Volume::tuning_key(key))return v.read_tuning(n,key,out,capacity,size);
    if(!equal(key,IFS_FS_DEVICE_PROPERTY)){
        if(v.classic&&v.restricted()){
            Volume::QuotaOp operation;u32 uid=0;
            TRY(v.quota_key(n,key,operation,uid));
            if(uid!=v.identity.effective)return denied;
        }
        if(v.classic)return v.get_quota(n,key,out,capacity,size);
        if(Volume::prefix(key,Volume::quota_prefix))return v.read_limits(n,key,out,capacity,size);
        if(v.restricted()){
            if(!Volume::prefix(key,"user."))return denied;
            if(v.field(1312)&Volume::nfs4_flag)TRY(v.nfs_permission(n,0x40));
            else TRY(v.permission(n,4));
        }
        if(equal(key,Volume::service_key))return v.service_get(n,nullptr,out,capacity,size);
        if(Volume::prefix(key,Volume::file_prefix))
            return v.store_path(n,key+sizeof(Volume::file_prefix)-1,out,capacity,size);
        if(Volume::prefix(key,Volume::enabled_prefix))
            return v.service_get(n,key+sizeof(Volume::enabled_prefix)-1,out,capacity,size);
        if(Volume::prefix(key,Volume::width_prefix))
            return v.attribute_width(n,key+sizeof(Volume::width_prefix)-1,out,capacity,size);
        if(equal(key,Volume::access_key)&&!(v.field(1312)&Volume::nfs4_flag))return v.read_acl(n,out,capacity,size);
        return v.fetch_slot(n,key,out,capacity,size);
    }
    IfsFsDeviceNumberV2 number{};TRY(v.device(n,number,false));*size=sizeof number;
    if(capacity<sizeof number)return full;
    memcpy(out,&number,sizeof number);return ok;
}
static int set_property(void*handle,const char*path,const char*key,const void*data,u32 size,u32 flags){
    if(!key||(!data&&size))return invalid;
    if(flags)return unsupported;
    ACTIVE;if(v.vendor)return unsupported;
    if(!v.classic&&Volume::internal_path(path))return denied;
    if(readonly(v.h))return denied;
    if(v.plan_id||cancelled(v.h))return busy;
    Node n;TRY(v.find(path,n));
    if(v.restricted()){
        if(v.classic)return denied;
        const bool remove=Volume::prefix(key,Volume::remove_prefix);
        const char*user=remove?key+sizeof(Volume::remove_prefix)-1:key;
        if(!Volume::prefix(user,"user."))return denied;
        if(v.field(1312)&Volume::nfs4_flag)TRY(v.nfs_permission(n,0x80));
        else TRY(v.permission(n,2));
        return remove?v.remove_attribute(n,user,size):v.put_property(n,user,data,size);
    }
    if(v.classic&&equal(key,"system.ufs1.inode"))return denied;
    if(!v.classic&&equal(key,Volume::service_key))return v.service_set(n,nullptr,data,size);
    if(!v.classic&&Volume::prefix(key,Volume::file_prefix))
        return v.bind_store(n,key+sizeof(Volume::file_prefix)-1,data,size);
    if(!v.classic&&Volume::prefix(key,Volume::enabled_prefix))
        return v.service_set(n,key+sizeof(Volume::enabled_prefix)-1,data,size);
    if(Volume::tuning_key(key))return v.write_tuning(n,key,data,size);
    if(!v.classic&&Volume::prefix(key,Volume::quota_prefix))return v.write_limits(n,key,data,size);
    if(!v.classic&&Volume::prefix(key,Volume::width_prefix))
        return v.resize_attribute(n,key+sizeof(Volume::width_prefix)-1,data,size);
    if(!v.classic&&Volume::prefix(key,Volume::reserve_prefix))
        return v.reserve_attribute(n,key+sizeof(Volume::reserve_prefix)-1,size);
    if(!v.classic&&Volume::prefix(key,Volume::drop_prefix))
        return v.drop_attribute(n,key+sizeof(Volume::drop_prefix)-1,size);
    if(!v.classic&&Volume::prefix(key,Volume::remove_prefix))
        return v.remove_attribute(n,key+sizeof(Volume::remove_prefix)-1,size);
    if(!equal(key,IFS_FS_DEVICE_PROPERTY))return v.classic?v.set_quota(n,key,data,size):v.put_property(n,key,data,size);
    if(!data||size!=sizeof(IfsFsDeviceNumberV2))return invalid;
    IfsFsDeviceNumberV2 number;memcpy(&number,data,sizeof number);
    return v.device(n,number,true);
}
static int get_acl(void*h,const char*p,void*out,u32 cap,u32*size){
    if(!size||(!out&&cap))return invalid;
    *size=0;auto handle=h;ACTIVE;Node n;TRY(v.find(p,n));
    if(!v.classic&&(v.field(1312)&Volume::nfs4_flag))TRY(v.nfs_permission(n,0x1000));
    return v.classic||v.vendor?unsupported:v.read_acl(n,out,cap,size);
}
static int set_acl(void*h,const char*p,const void*data,u32 bytes){
    if(!data&&bytes)return invalid;
    auto handle=h;ACTIVE;
    if(v.classic||v.vendor)return unsupported;
    if(v.restricted()||Volume::internal_path(p))return denied;
    if(readonly(v.h))return denied;
    if(v.plan_id||cancelled(v.h))return busy;
    Node n;TRY(v.find(p,n));
    return v.put_property(n,v.field(1312)&Volume::nfs4_flag?Volume::nfs4_key:Volume::access_key,data,bytes);
}
constexpr IfsFsMetadataOpsV2 metadata{{2,sizeof(metadata),2,0,
    IFS_FS_META_GET_MODE|IFS_FS_META_SET_MODE|IFS_FS_META_GET_TIMES|IFS_FS_META_SET_TIMES|
    IFS_FS_META_HARDLINK|IFS_FS_META_SYMLINK|IFS_FS_META_READLINK|IFS_FS_META_GET_XATTR|IFS_FS_META_SET_XATTR|IFS_FS_META_GET_ACL|IFS_FS_META_SET_ACL},
    mode,set_mode,symlink,readlink,hardlink,get_property,set_property,get_acl,set_acl};
#endif
static int snapshot_list(void*handle,u32 index,IfsFsSnapshotV2*out){
    if(!out)return invalid;
    ACTIVE;if(v.vendor)return unsupported;return v.snapshot_at(index,*out);
}
static int snapshot_create(void*handle,const char*name,u64*id){
    if(!id)return invalid;
    *id=0;ACTIVE;if(v.vendor)return unsupported;if(v.restricted())return denied;
    if(readonly(v.h))return denied;
    if(v.opened||v.plan_id||cancelled(v.h))return busy;
    return v.snapshot_create(name,id);
}
static int snapshot_remove(void*handle,u64 id){
    ACTIVE;if(v.vendor)return unsupported;if(v.restricted())return denied;
    if(readonly(v.h))return denied;
    if(v.opened||v.plan_id||cancelled(v.h))return busy;
    return v.snapshot_remove(id);
}
static int snapshot_revert(void*handle,u64 id,u32 flags){
    if(flags)return unsupported;
    LEASE;if(v.vendor)return unsupported;if(v.restricted())return denied;
    if(v.failed)return io;
    if(!v.retry_rows.p)TRY(v.available());
    if(readonly(v.h))return denied;
    if(v.opened||v.plan_id||cancelled(v.h))return busy;
    return v.snapshot_revert(id);
}
constexpr IfsFsSnapshotOpsV2 snapshots{{2,sizeof(snapshots),IFS_FS_GROUP_SNAPSHOTS,0,IFS_FS_SNAPSHOT_ALL},
    snapshot_list,snapshot_create,snapshot_remove,snapshot_revert};
#include "handles.hpp"
constexpr const Group*groups[]={&handles.header,&snapshots.header,&core.base.header,&volume.header,&defrag.header,&space.header,&geometry.header,
#ifdef NATIVE_MODE
 &metadata.header
#endif
};
constexpr u64 mask(){
    u64 m=0;for(auto*g:groups)m|=IFS_FS_GROUP_BIT(g->group_id);return m;
}
const Group*group(u32 id,u32 lo,u32 hi){
    if(lo>2||hi<2)return nullptr;
    for(auto*g:groups)if(g->group_id==id)return g;
    return nullptr;
}
constexpr IfsPartitionModuleV2 api{{2,sizeof(IfsPartitionModuleV2),Volume::id,
    IFS_FS_PROFILE_HOSTED|IFS_FS_PROFILE_FREESTANDING|IFS_FS_PROFILE_FIRMWARE,mask(),group},
    IFS_PARTITION_V2_TAG,gpt::plan,gpt::create};
}
extern "C" __attribute__((visibility("default")))
const IfsFsModuleApiV2* infiltrator_filesystem_api_v2(){return &fs::api.base;}
