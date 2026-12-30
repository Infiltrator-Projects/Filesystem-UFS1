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
    // PSARC/2010/029. Deny rules before the inheritable portion stop
    // later everyone/group entries granting bits withheld by the mode.
    int make_nfs4(u8*out,u32 mode,bool folder,const u8*parent,bool&extended)const{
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
            bool ext=false;TRY(make_nfs4(a.p,mode,n.type==dir,nullptr,ext));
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
        bool extra=false;TRY(make_nfs4(result.p,r16(s.table.p+128ull*child),folder,a.p,extra));
        if(!extra)return ok;
        Store store;TRY(backing(nfs4_key,0,store,false));
        return put_slot(s,child,store,result.p,nfs4_bytes);
    }
