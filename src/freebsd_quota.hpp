    // SPDX-License-Identifier: GPL-3.0-or-later
    // Native Q_GETQUOTA and Q_SETQUOTA semantics. The host transports
    // eight little-endian 64-bit fields in FreeBSD dqblk order. The
    // database may use narrow native-order or wide network-order rows.
    static constexpr char quota_prefix[]="system.ufs1.quota.";
    int quota_request(const Node&n,const char*key,u32&kind,u32&owner)const{
        if(!quota_inode(n.id)||classic||!prefix(key,quota_prefix))return unsupported;
        kind=n.id==quotas[1].ino?1:0;
        auto p=key+sizeof(quota_prefix)-1;
        if(!*p||(*p=='0'&&p[1]))return invalid;
        u64 value=0;
        for(;*p;p++){
            if(*p<'0'||*p>'9')return invalid;
            value=value*10+(*p-'0');if(value>=UINT32_MAX)return invalid;
        }
        owner=value;
        if(restricted()&&(kind?!identity.member(owner):identity.effective!=owner))return denied;
        return ok;
    }
    int read_limits(const Node&n,const char*key,void*out,u32 cap,u32*length)const{
        u32 kind,owner;TRY(quota_request(n,key,kind,owner));
        auto&q=quotas[kind];if(owner>=q.rows())return missing;
        *length=64;if(cap<64)return full;
        const u32 size=q.width/8;
        u8 row[64];TRY(data(n,q.header+u64(owner)*q.width,row,q.width));
        for(u32 i=0;i<8;i++)put((u8*)out+8*i,get(row+size*i,size,q.header||be),8);
        return ok;
    }
    int write_limits(const Node&n,const char*key,const void*src,u32 bytes){
        if(!src||bytes!=64)return invalid;
        u32 kind,owner;TRY(quota_request(n,key,kind,owner));
        if(restricted())return denied;
        TRY(audit(false));Stage s;TRY(prepare(s));
        s.limit_file=n.id;s.limit_owner=owner;s.limits=(const u8*)src;
        return commit(s,false);
    }
    // Preserve measured usage. Only record zero can change grace durations.
    // If an existing charge crosses a newly lowered soft limit, start the
    // timer now, even if this request did not allocate another data block.
    int apply_limits(const Quota&q,const Stage&s,const u8*defaults,u8*row,Usage usage)const{
        const u32 width=q.width/8;const bool big=q.header||be;
        auto store=[&](u32 i,u64 value){
            auto p=row+i*width;
            for(u32 j=0;j<width;j++){p[big?width-j-1:j]=u8(value);value>>=8;}
        };
        for(u32 j=0;j<2;j++){
            const u32 index=3*j;
            const u64 hard=get(s.limits+8*index,8),soft=get(s.limits+8*(index+1),8);
            if(width==4&&(hard>UINT32_MAX||soft>UINT32_MAX))return invalid;
            const u64 prior=get(row+(index+1)*width,width,big);
            const u64 current=j?usage.inodes:usage.blocks;
            const u64 maximum=width==8?u64(INT64_MAX):u64(INT32_MAX);
            if(!s.limit_owner){
                const u64 duration=get(s.limits+(6+j)*8,8);if(duration>maximum)return invalid;
                store(6+j,duration);
            }else if(soft&&current>=soft&&(!prior||current<prior)){
                const u64 seconds=now(h)/1000000000;if(!seconds)return unsupported;
                const u64 duration=get(defaults+width*(6+j),width,big);
                const u64 grace=duration?duration:7*86400;
                if(seconds>maximum||grace>maximum-seconds)return unsupported;
                store(6+j,seconds+grace);
            }
            store(index,hard);store(index+1,soft);
        }
        return ok;
    }
