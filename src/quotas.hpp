    // SPDX-License-Identifier: GPL-3.0-or-later
    // Quotas are a mount policy. A regular file with a conventional name
    // is never interpreted as a database without an explicit host option.
    static u32 mount_options(const Host&host,Credentials*out=nullptr){
        if(host.structure_bytes<IFS_FS_HOST_V2_OPTIONS_BYTES||!host.options_bytes)return 0;
        if(!ifs_fs_format_id_equal(host.options_format_id,id))return UINT32_MAX;
        if(!host.options_data)return UINT32_MAX;
        const auto bytes=host.options_bytes;
        const auto data=(const char*)host.options_data;
        if(bytes==7&&same(data,"nfs4old",7))return draft_policy;
        if(bytes>8&&same(data,"nfs4old,",8)){
            Host rest{};memcpy(&rest,&host,min(host.structure_bytes,sizeof rest));
            rest.options_bytes-=8;rest.options_data=data+8;
            const auto other=standard_options(rest,out);
            if(other&~23u)return UINT32_MAX;
            return other|draft_policy;
        }
        return standard_options(host,out);
    }
    static constexpr u32 draft_policy=512;
    static u32 standard_options(const Host&host,Credentials*out){
        if(host.options_bytes==6&&same(host.options_data,"netbsd",6))return netbsd;
        if(host.options_bytes==7&&same(host.options_data,"openbsd",7))return openbsd;
        if(backup_sector(host))return 32;
        if(host.options_bytes==7&&same(host.options_data,"salvage",7))return 8;
        if(host.options_bytes==13&&same(host.options_data,"salvage,clear",13))return 72;
        const auto p=(const char*)host.options_data;
        const u32 start=host.options_bytes>=10&&same(p,"userquota,",10)?10:0;
        Credentials parsed{};
        if(parsed.parse(p+start,host.options_bytes-start)){
            if(out)*out=parsed;
            return start?17:16;
        }
        const char*options[]={"","userquota","groupquota","userquota,groupquota",
            "rename_replace","userquota,rename_replace","groupquota,rename_replace",
            "userquota,groupquota,rename_replace"};
        for(u32 i=1;i<8;i++){
            const u32 n=len(options[i]);
            if(host.options_bytes>n+1&&p[n]==','&&same(p,options[i],n)&&
               parsed.parse(p+n+1,host.options_bytes-n-1)&&parsed.release==14){
                if(out)*out=parsed;
                return i|16;
            }
        }
        for(u32 i=1;i<8;i++)
            if(host.options_bytes==len(options[i])&&same(host.options_data,options[i],host.options_bytes))return i;
        return UINT32_MAX;
    }
    struct Quota {
        u32 ino=0,header=0,width=0;u64 bytes=0;
        u64 rows()const{return (bytes-header)/width;}
    } quotas[2];
    bool accounting_enabled()const{return quotas[0].ino||quotas[1].ino;}
    bool quota_inode(u64 ino)const{return ino&&(ino==quotas[0].ino||ino==quotas[1].ino);}
    bool replace_allowed=false,draft_acl=false;
    int configure_quotas(){
        Credentials parsed{};
        const auto policy=mount_options(h,&parsed);if(policy==UINT32_MAX)return unsupported;
        if(vendor||policy==netbsd||policy==openbsd)
            return policy==vendor||(!policy&&readonly(h))?ok:unsupported;
        draft_acl=(policy&draft_policy)!=0;
        if(draft_acl&&(classic||!(field(1312)&nfs4_flag)))return unsupported;
        if(parsed.release){
            if(dirty)return unsupported;
            if(parsed.release==14){if(classic||!editable())return unsupported;}
            else if(!classic||!original_geometry())return unsupported;
        }
        replace_allowed=classic||(policy&4);
        const u32 options=policy&3;if(!options){identity=parsed;return ok;}
        // During a cold restore the live name and inode can be from
        // different generations. Bind only inside the proved saved view.
        if(dirty&&!classic&&(retry_rows.p||restore_primary.p)){
            restore_quotas=options;return ok;
        }
        if(dirty||(classic&&options!=1))return unsupported;
        TRY(bind_quotas(options));identity=parsed;return ok;
    }
    int bind_quotas(u32 options){
        quotas[0]={};quotas[1]={};
        for(u32 kind=0;kind<2;kind++){
            if(!(options&(1u<<kind)))continue;
            Node n;TRY(find(classic?"/quotas":kind?"/quota.group":"/quota.user",n));
            if(n.type!=file||n.uid||!n.size||(classic&&n.size>16*MiB)||n.id==journal||
               (n.attrs&~1u)||quota_inode(n.id))return unsupported;
            u8 inode_data[128];TRY(inode(n.id,inode_data));
            if(r16(inode_data+2)!=1)return denied;
            auto&q=quotas[kind];
            q.ino=n.id;q.bytes=n.size;q.width=classic?20:32;
            if(!classic&&n.size>=8){
                u8 header[64]{};TRY(data(n,0,header,min(n.size,sizeof header)));
                if(same(header,"QUOTA64",7)){
                    if(header[7]||get(header+8,4,true)!=0x20081104||get(header+12,4,true)!=64||
                       get(header+16,4,true)!=64)return corrupt;
                    q.header=q.width=64;
                }
            }
            if(q.bytes<=q.header||(q.bytes-q.header)%q.width||q.rows()>u64(UINT32_MAX)+1)return corrupt;
        }
        return ok;
    }
    struct Usage {u64 blocks,inodes;};
    // Count a hard-linked inode once. di_blocks includes indirect blocks
    // and is expressed in 512-byte sectors, independent of fragment size.
    int collect_usage(const u8*tab,const u8*imap,u32 kind,Usage*usage,u32 rows)const{
        for(u32 i=2;i<slots();i++){
            if(!(imap?bit(imap,i):allocated(i)))continue;
            const auto p=tab+128ull*i;
            const auto owner=classic?u32(r16(p+4)):r32(p+112+kind*4);
            if(owner>=rows)return full;
            usage[owner].inodes++;usage[owner].blocks+=r32(p+104);
        }
        return ok;
    }
    int quota_row(const Quota&q,u8*base,u32 id,Usage was,Usage next,u8*record=nullptr,bool*limit_hit=nullptr)const{
        // Distinguish a capacity denial from identity or file-policy
        // failures. Only a positioned data write can request a prefix.
        auto exhausted=[&](){
            if(limit_hit)*limit_hit=true;
            return denied;
        };
        auto p=record?record:base+u64(id)*q.width;
        const u32 field_bytes=q.header?8:4;
        const bool big=q.header||be;
        const auto current=now(h)/1000000000;
        for(u32 index=0;index<2;index++){
            const u64 old=index?was.inodes:was.blocks,value=index?next.inodes:next.blocks;
            const u32 size=classic&&index?2:field_bytes;
            auto row=p+3*index*field_bytes;
            const u64 hard=get(row,size,big),soft=get(row+size,size,big);
            auto put_count=[&](u8*dest,u64 n){
                for(u32 j=0;j<size;j++){dest[big?size-j-1:j]=u8(n);n>>=8;}
            };
            if((size==2&&value>UINT16_MAX)||(size==4&&value>UINT32_MAX))return full;
            if(id&&value>old&&hard&&value>=hard)return exhausted();
            if(classic){
                // VAX quotas store remaining login warnings, not expiry
                // timestamps. An offline filesystem edit is not a login.
                auto&warn=p[18+index];
                if(id&&soft&&old>=soft&&value>old&&!warn)return exhausted();
                if(id&&soft&&old>=soft&&value<soft)warn=3;
            }else if(id&&soft&&value>=soft&&value>old){
                if(!current)return unsupported;
                const u32 off=(6+index)*field_bytes;
                const auto expires=get(p+off,size,big);
                if(old<soft||!expires){
                    const auto duration=get(base+off,size,big);
                    const u64 grace=duration?duration:7*24*60*60;
                    const u64 maximum=size==8?u64(INT64_MAX):u64(INT32_MAX);
                    if(current>maximum||grace>maximum-current)return unsupported;
                    put_count(p+off,current+grace);
                }else if(current>expires)return exhausted();
            }
            put_count(row+2*size,value);
        }
        return ok;
    }
    // The largest supported table needs at most double indirection.
    // Include all indirect blocks in the database owner's own usage.
    u64 quota_sectors(u32 bytes)const{
        const u64 n=ceildiv(bytes,B),fan=B/4;
        if(n<=12)return ceildiv(bytes,F)*(F/512);
        const u64 indirect=1+(n>12+fan?1+ceildiv(n-12-fan,fan):0);
        return (n+indirect)*(B/512);
    }
#include "freebsd_quota.hpp"
#include "sparse_quotas.hpp"
    int charge_quotas(Stage&s){
        Buffer prior;TRY(table(prior));
        if(s.limits)return sparse_quota_edit(s,prior);
        Buffer images[2];bool changed[2]{};u32 sizes[2]{};
        // Determine both final database sizes before computing either
        // set of charges. The group of a quota file need not be zero.
        for(u32 k=0;k<2;k++){
            auto&q=quotas[k];if(!q.ino)continue;
            auto p=s.table.p+128ull*q.ino;
            if(!bit(s.inodes.p,q.ino)||!same(p,prior.p+128ull*q.ino,128))return denied;
            if(!classic&&q.bytes>16*MiB)return sparse_quota_edit(s,prior);
            sizes[k]=q.bytes;
            for(u32 i=2;i<slots();i++)for(u32 pass=0;pass<2;pass++){
                if(!(pass?bit(s.inodes.p,i):allocated(i)))continue;
                auto inode=(pass?s.table.p:prior.p)+128ull*i;
                u64 id=classic?r16(inode+4):r32(inode+112+4*k);
                const u64 end=q.header+(id+1)*q.width;
                if(end>16*MiB)return classic?full:sparse_quota_edit(s,prior);
                if(end>sizes[k])sizes[k]=end;
            }
            changed[k]=sizes[k]!=q.bytes||quota_sectors(sizes[k])!=r32(p+104);
        }
        for(u32 kind=0;kind<2;kind++){
            auto&q=quotas[kind];if(!q.ino)continue;
            const u32 rows=(sizes[kind]-q.header)/q.width;
            Buffer usage;TRY(usage.alloc(h,2ull*rows*sizeof(Usage)));
            auto before=(Usage*)usage.p,after=before+rows;
            TRY(collect_usage(prior.p,nullptr,kind,before,rows));
            TRY(collect_usage(s.table.p,s.inodes.p,kind,after,rows));
            for(u32 k=0;k<2;k++)if(quotas[k].ino){
                auto p=s.table.p+128ull*quotas[k].ino;
                u32 id=classic?r16(p+4):r32(p+112+4*kind);
                if(id>=rows||after[id].blocks<r32(p+104))return corrupt;
                after[id].blocks-=r32(p+104);
                after[id].blocks+=quota_sectors(sizes[k]);
            }
            Node n;TRY(node(q.ino,"",n));if(n.size!=q.bytes)return corrupt;
            auto&img=images[kind];TRY(img.alloc(h,sizes[kind]));TRY(data(n,0,img.p,q.bytes));
            for(u32 i=0;i<rows;i++){
                if(!(i%4096)&&cancelled(h))return busy;
                u8 original[64];auto row=img.p+q.header+i*q.width;
                memcpy(original,row,q.width);
                if(classic&&i>=q.rows())row[18]=row[19]=3;
                TRY(quota_row(q,img.p+q.header,i,before[i],after[i],nullptr,s.limit_hit));
                changed[kind]|=!same(original,row,q.width);
            }
        }
        for(u32 k=0;k<2;k++)if(changed[k]){
            auto&q=quotas[k];auto p=s.table.p+128ull*q.ino;
            TRY(resize(s,q.ino,sizes[k],{Edit::write,nullptr,nullptr,0,images[k].p,sizes[k]}));
            if(r32(p+104)!=quota_sectors(sizes[k]))return corrupt;
        }
        return ok;
    }
    // Original VAX quota operations. These names are request parameters
    // only. No extended attribute or private state is written to disk.
    enum class QuotaOp { limits,usage,warnings,login };
    int quota_key(const Node&n,const char*key,QuotaOp&op,u32&uid)const{
        if(!classic||n.id!=quotas[0].ino||!prefix(key,"system.ufs1."))return unsupported;
        auto p=key+12;
        if(prefix(p,"quota.")){op=QuotaOp::limits;p+=6;}
        else if(prefix(p,"setduse.")){op=QuotaOp::usage;p+=8;}
        else if(prefix(p,"setwarn.")){op=QuotaOp::warnings;p+=8;}
        else if(prefix(p,"dowarn.")){op=QuotaOp::login;p+=7;}
        else return unsupported;
        if(!*p||(*p=='0'&&p[1]))return invalid;
        uid=0;
        for(;*p;p++){
            if(*p<'0'||*p>'9')return invalid;
            uid=uid*10+(*p-'0');if(uid>65535)return invalid;
        }
        return ok;
    }
    int get_quota(const Node&n,const char*key,void*out,u32 cap,u32*length)const{
        QuotaOp op;u32 uid;TRY(quota_key(n,key,op,uid));
        if(op!=QuotaOp::limits)return unsupported;
        if(uid>=quotas[0].rows())return missing;
        *length=20;if(cap<20)return full;
        return data(n,uid*20,out,20);
    }
    int set_quota(const Node&n,const char*key,const void*src,u32 bytes){
        QuotaOp op;u32 uid;TRY(quota_key(n,key,op,uid));
        if((op==QuotaOp::limits&&bytes!=20)||(op==QuotaOp::usage&&bytes!=8)||
           (op==QuotaOp::warnings&&bytes!=2)||(op==QuotaOp::login&&bytes))return invalid;
        const u32 at=20*uid;u8 row[20]{};
        const auto input=(const u8*)src;
        if(op==QuotaOp::limits)memcpy(row,input,20);
        else{
            if(uid>=quotas[0].rows())return missing;
            TRY(data(n,at,row,20));
            if(op==QuotaOp::warnings)memcpy(row+18,input,2);
            else{
                if(op==QuotaOp::usage){memcpy(row+16,input,2);memcpy(row+8,input+4,4);}
                for(u32 k=0;k<2;k++){
                    const u32 current=k?r16(row+16):r32(row+8);
                    const u32 soft=k?r16(row+14):r32(row+4);
                    auto&warn=row[18+k];
                    if(current<soft||(op==QuotaOp::login&&!soft))warn=3;
                    else if(op==QuotaOp::login&&warn)--warn;
                }
            }
        }
        Stage s;TRY(prepare(s));s.quota_edit=true;
        auto p=s.table.p+128ull*n.id;
        if(r64(p+8)!=n.size||r16(p+2)!=1)return corrupt;
        TRY(resize(s,n.id,max(n.size,at+20),{Edit::write,nullptr,nullptr,at,row,20}));
        return commit(s,false);
    }
