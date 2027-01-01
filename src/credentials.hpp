    // SPDX-License-Identifier: GPL-3.0-or-later
    // A trusted host may bind one BSD credential to this mount.
    // No process state, account database or on-disk identity marker.
    struct Credentials {
        u32 release=0,real=0,effective=0,primary=0,count=0,groups[16]{};
        bool system_flags=false,positive_level=false;
        u32 vfs_rights=0;
        bool member(u32 group)const{
            if(group==primary)return true;
            for(u32 j=0;j<count;j++)if(groups[j]==group)return true;
            return false;
        }
        bool parse(const char*p,u32 size){
            *this={};
            // An explicit trusted-host assertion of PRIV_VFS_SYSFLAGS
            // and the result of the securelevel > 0 test. No implicit
            // privilege for a plain root or maintenance mount.
            if(size>11&&same(p,"sysflags=",9)){
                if((p[9]!='0'&&p[9]!='1')||p[10]!=',')return false;
                system_flags=true;positive_level=p[9]=='1';p+=11;size-=11;
            }else if(size>6&&same(p,"vfs=",4)){
                // The trusted host, never a path or a disk attribute,
                // supplies already evaluated FreeBSD VFS privileges.
                if(p[4]<'1'||p[4]>'7'||p[5]!=',')return false;
                vfs_rights=p[4]-'0';p+=6;size-=6;
            }
            u32 at=6;
            if(size>=13&&same(p,"freebsd=",8)){release=14;at=8;}
            else if(size>=11&&(same(p,"bsd42=",6)||same(p,"bsd43=",6)))release=p[4]=='2'?42:43;
            else return false;
            u32 fields=0;
            for(;;){
                if(at==size||p[at]<'0'||p[at]>'9')return false;
                u64 value=0;
                do{
                    value=value*10+u32(p[at++]-'0');
                    if(value>(release==14?UINT32_MAX-1u:65535u))return false;
                }while(at<size&&p[at]>='0'&&p[at]<='9');
                if(!fields)real=value;
                else if(fields==1)effective=value;
                else if(fields==2)primary=value;
                else{
                    if(count==(release==42?8u:16u))return false;
                    groups[count++]=value;
                }
                ++fields;
                if(at==size)return fields>=3&&(!system_flags||(release==14&&!effective))&&
                                    (!vfs_rights||(release==14&&effective));
                if(p[at++]!=':')return false;
            }
        }
    } identity;
    bool restricted()const{return identity.effective!=0;}
#include "freebsd_access.hpp"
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
