    // SPDX-License-Identifier: GPL-3.0-or-later
    // A trusted host may bind one Berkeley credential to this mount.
    // No process state, account database or on-disk identity marker.
    struct Credentials {
        u32 release=0,real=0,effective=0,primary=0,count=0,groups[16]{};
        bool member(u32 group)const{
            if(group==primary)return true;
            for(u32 j=0;j<count;j++)if(groups[j]==group)return true;
            return false;
        }
        bool parse(const char*p,u32 size){
            if(size<11||(!same(p,"bsd42=",6)&&!same(p,"bsd43=",6)))return false;
            release=p[4]=='2'?42:43;
            u32 fields=0,at=6;
            for(;;){
                if(at==size||p[at]<'0'||p[at]>'9')return false;
                u32 value=0;
                do{
                    value=value*10+u32(p[at++]-'0');
                    if(value>65535)return false;
                }while(at<size&&p[at]>='0'&&p[at]<='9');
                if(!fields)real=value;
                else if(fields==1)effective=value;
                else if(fields==2)primary=value;
                else{
                    if(count==(release==42?8u:16u))return false;
                    groups[count++]=value;
                }
                ++fields;
                if(at==size)return fields>=3;
                if(p[at++]!=':')return false;
            }
        }
    } identity;
    bool restricted()const{return identity.effective!=0;}
    int permission(const Node&n,u32 bits)const{
        if(!restricted())return ok;
        const u32 shift=identity.effective==n.uid?6:identity.member(n.gid)?3:0;
        return ((n.mode>>shift)&bits)==bits?ok:denied;
    }
    int permission_parent(u32 parent,const Node*victim=nullptr)const{
        if(!restricted())return ok;
        Node folder;TRY(node(parent,"",folder));
        if(folder.type!=dir)return invalid;
        TRY(permission(folder,3));
        // 4.3BSD ufs_namei.c and the separate rename replacement check.
        if(victim&&identity.release==43&&(folder.mode&01000)&&
           folder.uid!=identity.effective&&victim->uid!=identity.effective)return denied;
        return ok;
    }
    int permission_metadata(const Node&n,const Meta&m)const{
        if(!restricted())return ok;
        if(n.uid!=identity.effective||(m.mask&IFS_FS_METADATA_CHANGED))return denied;
        if(m.mask&(IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP)){
            if(identity.release==42)return denied;
            if((m.mask&IFS_FS_METADATA_OWNER)&&m.owner!=n.uid)return denied;
            if((m.mask&IFS_FS_METADATA_GROUP)&&m.group!=n.gid&&!identity.member(m.group))return denied;
        }
        return ok;
    }
    u32 permission_mode(const Node&n,u32 mode)const{
        if(restricted()){
            if(n.type!=dir||identity.release==42)mode&=~01000u;
            if(!identity.member(n.gid))mode&=~02000u;
        }
        return mode;
    }
    void clear_privilege(u8*p)const{
        if(identity.real)w16(p,r16(p)&~06000u);
    }
