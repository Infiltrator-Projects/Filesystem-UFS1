    // SPDX-License-Identifier: GPL-3.0-or-later
    // FreeBSD sys/kern/subr_acl_posix1e.c. A matching user entry is
    // decisive. Each matching group must be considered with the mask.
    int posix_permission(const Node&n,u32 bits)const{
        u8 entries[old_acl_size];u32 length=0;
        TRY(const_cast<Volume*>(this)->read_acl(n,entries,sizeof entries,&length));
        if(length!=old_acl_size)return corrupt;
        const auto count=r32(entries);
        u32 mask=7,other=0;
        auto permits=[&](u32 rights){return (rights&bits)==bits?ok:denied;};
        for(u32 k=0;k<count;k++){
            auto p=entries+4+12*k;
            if(r32(p)==16)mask=r16(p+8);
            if(r32(p)==32)other=r16(p+8);
        }
        bool matched=false;
        for(u32 k=0;k<count;k++){
            auto p=entries+4+12*k;
            const u32 tag=r32(p),who=r32(p+4),rights=r16(p+8);
            if(tag==1&&identity.effective==n.uid)return permits(rights);
            if(tag==2&&identity.effective==who)return permits(rights&mask);
            if((tag==4&&identity.member(n.gid))||(tag==8&&identity.member(who))){
                if(!permits(rights&mask))return ok;
                matched=true;
            }
        }
        return matched?denied:permits(other);
    }
    // FreeBSD sys/kern/subr_acl_nfs4.c. Only the first matching decision
    // on each requested bit counts. Directory inheritance is separate.
    int nfs_decision(const Node&n,u32 pending,bool*explicit_denial)const{
        if(explicit_denial)*explicit_denial=false;
        if(!restricted())return ok;
        if(n.uid==identity.effective)pending&=~0x3600u;
        if(!pending)return ok;
        Buffer acl;TRY(acl.alloc(h,nfs4_bytes));u32 size=0;
        TRY(const_cast<Volume*>(this)->read_nfs4(n,acl.p,nfs4_bytes,&size));
        if(size!=nfs4_bytes)return corrupt;
        for(u32 k=0;k<r32(acl.p+4);k++){
            auto p=acl.p+24+k*16;
            if(r16(p+14)&8)continue;
            const auto tag=r32(p),who=r32(p+4),affected=pending&r32(p+8);
            if(!affected)continue;
            if(tag==1&&identity.effective!=n.uid)continue;
            if(tag==2&&identity.effective!=who)continue;
            if(tag==4&&!identity.member(n.gid))continue;
            if(tag==8&&!identity.member(who))continue;
            if(r16(p+12)==512){
                if(explicit_denial)*explicit_denial=true;
                return denied;
            }
            pending&=~affected;
            if(!pending)return ok;
        }
        return denied;
    }
    // FreeBSD checks the complete requested operation when ordinary
    // access was denied. A read/write grant cannot change an ACL, set
    // ownership, authorise a named-attribute ACE or execute a file.
    int nfs_permission(const Node&n,u32 pending,bool*explicit_denial=nullptr)const{
        const int rc=nfs_decision(n,pending,explicit_denial);
        if(rc!=denied||!identity.vfs_rights)return rc;
        const auto rights=identity.vfs_rights;
        const u32 allowed=((rights&1)&&n.type==dir?1u:0u)|
                          (rights&2?0x130u:0u)|(rights&4?8u:0u);
        if(pending&~allowed)return denied;
        if(explicit_denial)*explicit_denial=false;
        return ok;
    }
    int permission(const Node&n,u32 bits)const{
        if(!restricted())return ok;
        if(!classic&&(field(1312)&nfs4_flag))
            return nfs_permission(n,(bits&4?8u:0u)|(bits&2?16u:0u)|(bits&1));
        const u32 shift=identity.effective==n.uid?6:identity.member(n.gid)?3:0;
        const int rc=!classic&&(field(1312)&acl_flag)?posix_permission(n,bits):
                     ((n.mode>>shift)&bits)==bits?ok:denied;
        if(rc!=denied||classic||(bits&~identity.vfs_rights))return rc;
        return (bits&1)&&n.type!=dir?denied:ok;
    }
    int permission_parent(u32 parent,const Node*victim=nullptr,bool folder_create=false)const{
        if(!restricted())return ok;
        Node folder;TRY(node(parent,"",folder));
        if(folder.type!=dir)return invalid;
        if(!classic&&(field(1312)&nfs4_flag)){
            TRY(nfs_permission(folder,1));
            if(!victim)return nfs_permission(folder,folder_create?32u:16u);
            // ufs_lookup.c: DELETE on the target, then DELETE_CHILD in
            // its parent. A missing rule falls back to the sticky check.
            int rc=nfs_permission(*victim,0x800);if(rc!=denied)return rc;
            bool explicit_deny=false;
            rc=nfs_permission(folder,0x100,&explicit_deny);
            if(rc!=denied||explicit_deny)return rc;
        }
        TRY(permission(folder,3));
        if(victim&&identity.release!=42&&(folder.mode&01000)&&
           folder.uid!=identity.effective&&victim->uid!=identity.effective)return denied;
        return ok;
    }
