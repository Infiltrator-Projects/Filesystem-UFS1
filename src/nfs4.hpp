// SPDX-License-Identifier: GPL-3.0-or-later
    // FreeBSD sys/sys/acl.h uses a six-word header and 254 16-byte
    // entries for NFSv4. All integer fields use the volume byte order.
    static constexpr char nfs4_key[]="system.nfs4.acl";
    static constexpr u32 nfs4_bytes=24+254*16;
    int validate_nfs4(const u8*a,u32 bytes,bool directory,u32&mode,bool setting)const{
        if(!a||bytes!=nfs4_bytes||r32(a)!=254)return invalid;
        u32 count=r32(a+4),seen=0,access=0;
        if(!count||count>(setting?124u:254u))return invalid;
        for(u32 j=0;j<count;j++){
            auto e=a+24+16*j;
            u32 tag=r32(e),uid=r32(e+4),perm=r32(e+8),kind=r16(e+12),flags=r16(e+14);
            const bool named=tag==2||tag==8;
            if((!named&&tag!=1&&tag!=4&&tag!=64)||named==(uid==UINT32_MAX)||
               (perm&~0xfff9u)||(kind!=256&&kind!=512)||(flags&~0x8fu)||
               (!directory&&(flags&15)))return invalid;
            // The first effective allow/deny decision for each of the
            // nine mode bits wins. A named ACE never changes st_mode.
            if(named||(flags&8))continue;
            u32 rwx=((perm&8)>>1)|((perm&16)>>3)|(perm&1);
            u32 bits=tag==1?rwx<<6:tag==4?rwx<<3:rwx*0111;
            if(kind==256)access|=bits&~seen;
            seen|=bits;
        }
        mode=(mode&~0777u)|access;
        return ok;
    }
    // FreeBSD vfs.acl_nfs4_old_semantics. Emit propagating and effective
    // entries separately, then apply the mode to the effective rules. Build
    // into a new slot so an expanding ACL cannot overwrite its input.
    int draft_nfs4(u8*out,u32 mode,u32 owner,bool folder,const u8*source,
                   bool inherit,bool&extended)const{
        const auto rights=[](u32 m){return (m&4?8u:0u)|(m&2?48u:0u)|(m&1);};
        constexpr u32 data=0x39,allow=256,deny=512;
        const u32 user=rights(mode>>6),group=rights(mode>>3);
        u32 count=0;
        auto entry=[&](u32 i){return out+24+16*i;};
        auto emit=[&](u32 tag,u32 id,u32 perm,u32 kind,u32 flags){
            if(count>=254)return full;
            auto e=entry(count++);
            w32(e,tag);w32(e+4,id);w32(e+8,perm);w16(e+12,kind);w16(e+14,flags);
            return ok;
        };
        const u32 n=source?r32(source+4):0;
        for(u32 i=0;i<n;i++){
            const auto e=source+24+16*i;
            const u32 tag=r32(e),who=r32(e+4),kind=r16(e+12);
            u32 perm=r32(e+8),flags=r16(e+14);
            if(inherit){
                if(!(flags&3)||(!folder&&!(flags&1))||
                   (folder&&!(flags&2)&&(flags&4)))continue;
                if(folder&&!(flags&4)){
                    TRY(emit(tag,who,perm,kind,flags|8));
                    if(!(flags&2))continue;
                }
                flags&=~15u;
                if(kind==allow)perm&=~0x6000u;
            }else if(flags&8){
                TRY(emit(tag,who,perm,kind,flags));continue;
            }else if(flags&3){
                TRY(emit(tag,who,perm,kind,flags|8));flags&=~7u;
            }
            if(tag!=2&&tag!=8)perm&=~data;
            else if(kind==allow){
                // Reuse only an immediately preceding matching deny covering
                // a subset of these data permissions. Other denies stand.
                auto prev=count?entry(count-1):nullptr;
                if(!prev||r32(prev)!=tag||r32(prev+4)!=who||r16(prev+12)!=deny||
                   r16(prev+14)||(r32(prev+8)&~(perm&data))){
                    TRY(emit(tag,who,0,deny,flags));prev=entry(count-1);
                }
                if(tag==8)perm&=~(group&~user);
                const u32 ceiling=tag==2&&who==owner?user:group;
                w32(prev+8,perm&data&~ceiling);
            }
            TRY(emit(tag,who,perm,kind,flags));
        }
        // Recognise the six mode entries after clearing data permissions.
        // Repeated chmod must not grow an already canonical tail.
        const u32 tags[]={1,1,4,4,64,64},base[]={0,0x6480,0,0,0x6480,0x9240};
        bool tail=count>=6;
        for(u32 j=0;tail&&j<6;j++){
            const auto e=entry(count-6+j);
            tail=r32(e)==tags[j]&&r32(e+4)==UINT32_MAX&&r32(e+8)==base[j]&&
                 r16(e+12)==(j%2?allow:deny)&&!r16(e+14);
        }
        if(tail)count-=6;
        extended=count!=0;
        for(u32 j=0;j<6;j++){
            const u32 bits=rights(mode>>(6-3*(j/2)));
            TRY(emit(tags[j],UINT32_MAX,base[j]|(j%2?bits:data&~bits),j%2?allow:deny,0));
        }
        w32(out,254);w32(out+4,count);return ok;
    }
    // PSARC/2010/029. Deny rules before the inheritable portion stop
    // later everyone/group entries granting bits withheld by the mode.
    int make_nfs4(u8*out,u32 mode,bool folder,const u8*parent,bool&extended,u32 uid)const{
        if(draft_acl)return draft_nfs4(out,mode,uid,folder,parent,true,extended);
        const auto allowed=[](u32 rwx){
            return 0x9240u|(rwx&4?8u:0u)|(rwx&2?48u:0u)|(rwx&1);
        };
        const u32 owner=allowed(mode>>6)|0x6480,group=allowed(mode>>3),all=allowed(mode);
        const u32 bar=(group|all)&~owner,restrict_group=all&~group;
        u32 count=0;w32(out,254);extended=false;
        auto append=[&](u32 tag,u32 perm,u32 kind,u32 who=UINT32_MAX,u32 flags=0){
            if(count>=254)return full;
            u8*e=out+24+16*count++;
            w32(e,tag);w32(e+4,who);w32(e+8,perm);w16(e+12,kind);w16(e+14,flags);
            return ok;
        };
        if(restrict_group&owner)TRY(append(1,restrict_group&owner,256));
        if(bar)TRY(append(1,bar,512));
        if(restrict_group)TRY(append(4,restrict_group,512));
        if(parent)for(u32 j=0;j<r32(parent+4);j++){
            auto e=parent+24+j*16;
            u32 tag=r32(e),perm=r32(e+8),kind=r16(e+12),fl=r16(e+14);
            if((tag!=2&&tag!=8)||!(fl&3)||(!folder&&!(fl&1))||
               (folder&&!(fl&2)&&(fl&4)))continue;
            fl=(fl&7)|128;
            if(!folder||(fl&4))fl=128;
            else if(!(fl&2))fl|=8;
            if(kind==256&&!(fl&8))perm&=~(0x6480u|(0x39u&~group));
            TRY(append(tag,perm,kind,r32(e+4),fl));extended=true;
        }
        TRY(append(1,owner,256));TRY(append(4,group,256));TRY(append(64,all,256));
        w32(out+4,count);return ok;
    }
    int read_nfs4(const Node&n,void*out,u32 cap,u32*size){
        Buffer a;TRY(a.alloc(h,nfs4_bytes));u32 bytes=0,mode=n.mode;
        int rc=fetch_slot(n,nfs4_key,a.p,nfs4_bytes,&bytes);
        if(rc==missing){
            bool ext=false;TRY(make_nfs4(a.p,mode,n.type==dir,nullptr,ext,n.uid));
        }else{
            if(rc)return rc==full?corrupt:rc;
            if(validate_nfs4(a.p,bytes,n.type==dir,mode,false))return corrupt;
        }
        *size=nfs4_bytes;if(cap<*size)return full;
        memcpy(out,a.p,*size);return ok;
    }
    int inherit_nfs4(Stage&s,u32 parent,u32 child,bool folder){
        Node src;TRY(node(parent,"/",src));u32 bytes=0,mode=src.mode;
        Buffer a;TRY(a.alloc(h,nfs4_bytes));
        int rc=fetch_slot(src,nfs4_key,a.p,nfs4_bytes,&bytes);
        if(rc==missing)return ok;
        if(rc)return rc==full?corrupt:rc;
        if(validate_nfs4(a.p,bytes,true,mode,false))return corrupt;
        Buffer result;TRY(result.alloc(h,nfs4_bytes));
        auto inode=s.table.p+128ull*child;u32 child_mode=r16(inode);
        bool extra=false;TRY(make_nfs4(result.p,child_mode,folder,a.p,extra,r32(inode+112)));
        if(!extra)return ok;
        TRY(validate_nfs4(result.p,nfs4_bytes,folder,child_mode,false));w16(inode,child_mode);
        Store store;TRY(backing(nfs4_key,0,store,false));
        return put_slot(s,child,store,result.p,nfs4_bytes);
    }
