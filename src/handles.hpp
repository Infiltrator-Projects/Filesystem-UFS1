// SPDX-License-Identifier: GPL-3.0-or-later
// Mount-local tokens never contain host pointers. A rename or a new
// directory entry does not rebind an open inode to a different file.
using Open=Volume::Open;
static Open** handle_slot(Volume&v,void*token){
    auto p=&v.opened;
    while(*p&&(*p)->token!=uintptr_t(token))p=&(*p)->next;
    return p;
}
static int current_inode(Volume&v,const Open&f,Node&n){
    u8 p[128];TRY(v.inode(f.ino,p));
    if((!v.classic&&v.r32(p+108)!=f.generation)||bool(!v.r16(p+2))!=f.unlinked)return invalid;
    TRY(v.node(f.ino,"",n));
    return n.type==(f.directory?dir:file)?ok:invalid;
}
static int open_token(void*handle,const char*path,u32 flags,void**out,bool directory){
    if(!out)return invalid;
    *out=nullptr;
    if(!path||*path!='/'||!ifs_fs_open_flags_valid(flags))return invalid;
    ACTIVE;
    const bool writing=flags&IFS_FS_OPEN_WRITE,exclusive=flags&IFS_FS_OPEN_EXCLUSIVE;
    if(writing&&(readonly(v.h)||(!v.classic&&Volume::internal_path(path))))return denied;
    if(next_id==UINTPTR_MAX||cancelled(v.h)||(writing&&v.plan_id))return busy;
    Node n;
    int state=v.classic?v.bsd_find(path,n,nullptr,!exclusive,flags&IFS_FS_OPEN_NOFOLLOW):v.find(path,n);
    if(state&&!(state==missing&&(flags&IFS_FS_OPEN_CREATE)))return state;
    if(!state){
        if(exclusive)return exists;
        if(n.type==IFS_FS_ENTRY_LINK)return unsupported;
        if(n.type!=(directory?dir:file))return invalid;
        TRY(v.permission(n,((flags&IFS_FS_OPEN_READ)?4u:0u)|(writing?2u:0u)));
        if(writing&&(n.id==v.journal||v.quota_inode(n.id)||n.attrs&(v.immutable|v.snapshot_flag)))return denied;
    }
    void*raw=v.h.allocate(v.h.context,sizeof(Open));if(!raw)return nomem;
    int rc=ok;
    if(state==missing){
        rc=v.change({Edit::create,path,nullptr,file});
        if(!rc)rc=v.find(path,n);
    }else if(flags&IFS_FS_OPEN_TRUNCATE){
        rc=v.change({Edit::shrink,path});
    }
    u8 p[128];
    if(!rc)rc=v.inode(n.id,p);
    if(rc){v.h.release(v.h.context,raw);return rc;}
    v.opened=new(raw)Open{v.opened,++next_id,u32(n.id),v.classic?0u:v.r32(p+108),flags,0,directory,false};
    *out=(void*)next_id;return ok;
}
static int close_token(void*handle,void*token,bool directory){
    LEASE;
    auto p=handle_slot(v,token);auto f=*p;
    if(!f||f->directory!=directory)return invalid;
    int rc=ok;
    if(f->unlinked&&!v.held(f->ino,f)){
        rc=v.failed?io:v.release_inode(*f);
        if(rc&&!v.failed)return rc; // A recoverable error leaves the token available for retry.
    }
    *p=f->next;f->~Open();v.h.release(v.h.context,f);return rc;
}
static int file_open(void*h,const char*p,u32 f,void**out){return open_token(h,p,f,out,false);}
static int file_close(void*h,void*t){return close_token(h,t,false);}
static int dir_open(void*h,const char*p,void**out){return open_token(h,p,IFS_FS_OPEN_READ,out,true);}
static int dir_close(void*h,void*t){return close_token(h,t,true);}
static int dir_next(void*handle,void*token,Entry*out){
    if(!out||out->structure_bytes<sizeof(Entry))return invalid;
    ACTIVE;auto f=*handle_slot(v,token);
    if(!f||!f->directory)return invalid;
    Node parent,n;TRY(current_inode(v,*f,parent));
    if(f->unlinked)return end;
    TRY(v.list(parent,f->index,n));TRY(describe(n,out));
    ++f->index;return ok;
}
static int file_read(void*handle,void*token,u64 off,void*dst,u32 cap,u32*got){
    if(!got)return invalid;
    *got=0;if(cap&&!dst)return invalid;
    ACTIVE;auto f=*handle_slot(v,token);
    if(!f||f->directory)return invalid;
    if(!(f->flags&IFS_FS_OPEN_READ))return denied;
    Node n;TRY(current_inode(v,*f,n));
    if(off>=n.size||!cap)return ok;
    const u32 take=min(n.size-off,cap);
    TRY(v.data(n,off,dst,take));*got=take;return ok;
}
static int file_modify(void*handle,void*token,Change ch,u32*written=nullptr){
    ACTIVE;auto f=*handle_slot(v,token);
    if(!f||f->directory)return invalid;
    if(!(f->flags&IFS_FS_OPEN_WRITE)||readonly(v.h))return denied;
    if(v.plan_id||cancelled(v.h))return busy;
    Node n;TRY(current_inode(v,*f,n));
    for(;;){
        bool exhausted=false;
        const int rc=v.change(ch,false,f->ino,written?&exhausted:nullptr);
        if(rc==ok){if(written)*written=ch.count;return ok;}
        // Only an unpublished capacity failure can be retried. The inode
        // and generation stay pinned under the same mount guard. Never
        // retry an I/O failure, cancellation or interrupted publication.
        if(!written||(rc!=full&&!(rc==denied&&exhausted))||v.failed||ch.count<=1)return rc;
        if(cancelled(v.h))return busy;
        const u64 end=ch.offset+ch.count;
        if(ch.offset<n.size&&n.size<end)ch.count=n.size-ch.offset;
        else{
            const u64 half=ch.offset+ch.count/2;
            const u64 boundary=half-half%v.B;
            ch.count=boundary>ch.offset?boundary-ch.offset:ch.count/2;
        }
    }
}
static int file_write(void*h,void*t,u64 off,const void*src,u32 bytes,u32*done){
    if(!done)return invalid;
    *done=0;if((bytes&&!src)||off>UINT64_MAX-bytes)return invalid;
    return file_modify(h,t,{Edit::write,nullptr,nullptr,off,src,bytes},done);
}
static int file_resize(void*h,void*t,u64 size){return file_modify(h,t,{Edit::shrink,nullptr,nullptr,size});}
static int file_sync(void*handle,void*token,u32 flags){
    if(flags&~IFS_FS_SYNC_ALL)return invalid;
    ACTIVE;auto f=*handle_slot(v,token);
    if(!f||f->directory)return invalid;
    Node n;TRY(current_inode(v,*f,n));
    return readonly(v.h)?ok:v.flush();
}
constexpr IfsFsHandlesV2 handles{{2,sizeof(handles),IFS_FS_GROUP_HANDLES,0,IFS_FS_HANDLE_ALL},
    file_open,file_close,file_read,file_write,file_resize,file_sync,dir_open,dir_next,dir_close};
