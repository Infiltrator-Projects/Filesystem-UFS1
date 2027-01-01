    // SPDX-License-Identifier: GPL-3.0-or-later
    // Berkeley namei. The original MAXPATHLEN includes the NUL. The
    // symlink budget applies to the whole lookup, including expansions
    // in the middle of a relative target. The volume is the host root.
    int bsd_find(const char*path,Node&n,u32*parent,bool follow_last,bool nofollow=false)const{
        if(len(path)>=1024)return invalid;
        if(parent){
            const char*leaf=path+1;
            for(auto x=leaf;*x;x++)if(*x=='/')leaf=x+1;
            if(!*leaf||equal(leaf,".")||equal(leaf,".."))return invalid;
        }
        TRY(node(2,"/",n));
        char expanded[1024];
        u32 links=0;
        auto rest=path;
        for(;;){
            if(cancelled(h))return busy;
            if(*rest=='/'&&n.type!=dir)return invalid;
            while(*rest=='/')++rest;
            if(!*rest)return ok;
            if(n.type!=dir)return invalid;
            TRY(permission(n,1));
            char name[256];u32 count=0;
            while(*rest&&*rest!='/'){
                if(count==255)return invalid;
                name[count++]=*rest++;
            }
            name[count]=0;
            if(equal(name,"."))continue;
            if(equal(name,"..")){
                if(n.id==2)return invalid;
                u8 hdr[24];TRY(data(n,0,hdr,sizeof hdr));
                if(r16(hdr+4)!=12||(typed_names()?(hdr[18]!=4||hdr[19]!=2):r16(hdr+18)!=2)||
                   !same(hdr+20,"..",3))return corrupt;
                TRY(node(r32(hdr+12),"..",n));continue;
            }
            const u32 containing=n.id;
            if(!classic&&restricted()&&containing==2&&equal(name,".attribute"))return denied;
            u32 found=0;
            TRY(entries(n,[&](u32 ino,const char*s){
                if(equal(s,name)){if(found)return corrupt;found=ino;}
                return ok;
            }));
            if(parent)*parent=containing;
            if(!found)return *rest&&parent?invalid:missing;
            Node next;TRY(node(found,name,next));
            if(nofollow&&next.type==IFS_FS_ENTRY_LINK)return unsupported;
            if(next.type!=IFS_FS_ENTRY_LINK||(!*rest&&!follow_last)){
                n=next;continue;
            }
            const auto suffix=len(rest);
            if(++links>(classic?8u:32u)||!next.size||next.size>=1024||next.size+suffix>=1023)return invalid;
            // Keep the unresolved suffix before overwriting the prior
            // expansion. A relative link starts in its containing directory.
            memmove(expanded+next.size,rest,suffix+1);
            TRY(data(next,0,expanded,next.size));
            for(u32 i=0;i<next.size;i++)if(!expanded[i])return corrupt;
            if(*expanded=='/')TRY(node(2,"/",n));
            rest=expanded;
        }
    }
    // Check the real destination ancestry. A symlink or ".." component
    // can conceal a move below the directory being moved.
    int valid_parent(u32 child,u32 dest)const{
        for(u32 links=0;links<slots();links++){
            if(dest==child)return invalid;
            if(dest==2)return ok;
            if(cancelled(h))return busy;
            Node n;TRY(node(dest,"/",n));
            if(n.type!=dir)return corrupt;
            u8 hdr[24];TRY(data(n,0,hdr,sizeof hdr));
            if(r16(hdr+4)!=12||!same(hdr+20,"..",3))return corrupt;
            dest=r32(hdr+12);
        }
        return corrupt;
    }
