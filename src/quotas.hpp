    // SPDX-License-Identifier: GPL-3.0-or-later
    // Quotas are a mount policy. A regular file with a conventional name
    // is never interpreted as a database without an explicit host option.
    static u32 mount_options(const Host&host){
        if(host.structure_bytes<IFS_FS_HOST_V2_OPTIONS_BYTES||!host.options_bytes)return 0;
        if(!ifs_fs_format_id_equal(host.options_format_id,id))return UINT32_MAX;
        if(host.options_bytes==7&&same(host.options_data,"salvage",7))return 8;
        const char*options[]={"","userquota","groupquota","userquota,groupquota",
            "rename_replace","userquota,rename_replace","groupquota,rename_replace",
            "userquota,groupquota,rename_replace"};
        for(u32 i=1;i<8;i++)
            if(host.options_bytes==len(options[i])&&same(host.options_data,options[i],host.options_bytes))return i;
        return UINT32_MAX;
    }
    struct Quota {
        u32 ino=0,bytes=0,header=0,width=0;
        u32 rows()const{return (bytes-header)/width;}
    } quotas[2];
    bool accounting_enabled()const{return quotas[0].ino||quotas[1].ino;}
    bool quota_inode(u64 ino)const{return ino&&(ino==quotas[0].ino||ino==quotas[1].ino);}
    bool replace_allowed=false;
    int configure_quotas(){
        const auto policy=mount_options(h);if(policy==UINT32_MAX)return unsupported;
        replace_allowed=classic||(policy&4);
        const u32 options=policy&3;if(!options)return ok;
        if(dirty||(classic?(options!=1):field(1116)!=0))return unsupported;
        for(u32 kind=0;kind<2;kind++){
            if(!(options&(1u<<kind)))continue;
            Node n;TRY(find(classic?"/quotas":kind?"/quota.group":"/quota.user",n));
            if(n.type!=file||n.uid||!n.size||n.size>16*MiB||n.id==journal||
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
            if(q.bytes<=q.header||(q.bytes-q.header)%q.width)return corrupt;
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
    int quota_row(const Quota&q,u8*base,u32 id,Usage was,Usage next)const{
        auto p=base+u64(id)*q.width;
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
            if(id&&value>old&&hard&&value>=hard)return denied;
            if(classic){
                // VAX quotas store remaining login warnings, not expiry
                // timestamps. An offline filesystem edit is not a login.
                auto&warn=p[18+index];
                if(id&&soft&&old>=soft&&value>old&&!warn)return denied;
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
                }else if(current>expires)return denied;
            }
            put_count(row+2*size,value);
        }
        return ok;
    }
    // Plan both limits before publishing either database. The file must
    // be preallocated and retain its block charge when repacked.
    int charge_quotas(Stage&s){
        Buffer prior;TRY(table(prior));
        Buffer images[2];bool changed[2]{};
        for(u32 kind=0;kind<2;kind++){
            auto&q=quotas[kind];if(!q.ino)continue;
            auto p=s.table.p+128ull*q.ino;
            if(!bit(s.inodes.p,q.ino)||!same(p,prior.p+128ull*q.ino,128))return denied;
            Buffer usage;TRY(usage.alloc(h,2ull*q.rows()*sizeof(Usage)));
            auto before=(Usage*)usage.p,after=before+q.rows();
            TRY(collect_usage(prior.p,nullptr,kind,before,q.rows()));
            TRY(collect_usage(s.table.p,s.inodes.p,kind,after,q.rows()));
            Node n;TRY(node(q.ino,"",n));
            if(n.size!=q.bytes)return corrupt;
            auto&img=images[kind];TRY(img.alloc(h,q.bytes,false));TRY(data(n,0,img.p,q.bytes));
            for(u32 i=0;i<q.rows();i++){
                if(!(i%4096)&&cancelled(h))return busy;
                u8 original[64];auto row=img.p+q.header+i*q.width;
                memcpy(original,row,q.width);
                TRY(quota_row(q,img.p+q.header,i,before[i],after[i]));
                changed[kind]|=!same(original,row,q.width);
            }
        }
        for(u32 k=0;k<2;k++)if(changed[k]){
            auto&q=quotas[k];auto p=s.table.p+128ull*q.ino;
            const u32 blocks=r32(p+104);
            TRY(resize(s,p,q.bytes,{Edit::write,nullptr,nullptr,0,images[k].p,q.bytes}));
            if(r32(p+104)!=blocks)return unsupported;
        }
        return ok;
    }
