    // SPDX-License-Identifier: GPL-3.0-or-later
    // The Berkeley standalone tunefs programs normally update only the
    // primary. A subsequent fsck comparison excludes these tunable words.
    // Offset 128 is reserved on 4.2BSD and fs_optim on 4.3BSD.
    static bool features_key(const char*key){
        return equal(key,"system.ufs1.features")||equal(key,"system.ufs1.features_all");
    }
    static bool tuning_key(const char*key){
        return features_key(key)||equal(key,"system.ufs1.tunefs")||equal(key,"system.ufs1.tunefs_all");
    }
    static constexpr u32 tune_offsets[5]={60,64,88,92,128};
    static bool tunable(u32 off){
        for(auto o:tune_offsets)if(off==o)return true;
        return false;
    }
    static bool tune_value(u32 off,u32 n){
        if(n>INT32_MAX)return false;
        if(off==60)return n<=99;
        if(off==88||off==92)return n!=0;
        if(off==128)return n<=1;
        return off==64;
    }
    bool agrees(const u8*other,bool historical)const{
        if(!same(sb.p+8,other+8,24)||!same(sb.p+856,other+856,520))return false;
        for(u32 i=36;i<192;i+=4){
            if(same(sb.p+i,other+i,4))continue;
            if(!historical||!tunable(i)||!tune_value(i,field(i))||
               !tune_value(i,r32(other+i)))return false;
        }
        return true;
    }
    // FreeBSD sbin/tunefs: -m -e -o -f -s. The locations of the two
    // allocation hints differ from the Berkeley rotational parameters.
    static constexpr u32 modern_offsets[5]={60,92,128,1196,1200};
    static bool modern_tune_value(u32 off,u32 value){
        if(off==60)return value<=99;
        if(off==128)return value<=1;
        return (off==92||off==1196||off==1200)&&value&&value<=INT32_MAX;
    }
    bool alternate_features(const u8*other)const{
        // A primary-only tunefs operation can leave the original flags
        // on older copies. The inverse SUJ transition is never inferred.
        const u32 before=r32(other+1312),now=field(1312);
        return format_flags(before)&&format_flags(now)&&
               !((before^now)&~(softdep|trim_flag|suj|acl_flag|nfs4_flag))&&(!(before&suj)||(now&suj));
    }
    bool tune_difference(u32 at,const u8*other)const{
        const auto off=at&~3u;
        return modern_tune_value(off,field(off))&&modern_tune_value(off,r32(other+off));
    }
    bool tuning_supported(const Node&n)const{
        return n.id==2&&(classic?(!be&&original_geometry()):editable());
    }
    u32 tuning_size()const{return classic&&identity.release!=43?16:20;}
    int read_tuning(const Node&n,const char*key,void*out,u32 capacity,u32*size)const{
        if(!tuning_supported(n))return unsupported;
        if(features_key(key)){
            if(classic)return unsupported;
            *size=4;if(capacity<4)return full;
            fs::w32((u8*)out,field(1312));return ok;
        }
        *size=tuning_size();if(capacity<*size)return full;
        for(u32 k=0;k<*size/4;k++)fs::w32((u8*)out+k*4,field(classic?tune_offsets[k]:modern_offsets[k]));
        return ok;
    }
    int write_modern_tuning(const char*key,const u8*input){
        if(field(1116)||shared_snapshot||dirty)return busy;
        const bool features=features_key(key);
        if(features){
            // tunefs -n, -t, -a and -N. Refuse to change a journal or
            // reinterpret existing access, default or NFSv4 ACL stores.
            const u32 desired=fs::r32(input),changed=desired^field(1312);
            if(!format_flags(desired)||(changed&~(softdep|trim_flag|acl_flag|nfs4_flag)))
                return invalid;
            if(changed&(acl_flag|nfs4_flag)){
                const char*keys[]={access_key,default_key,nfs4_key};
                for(auto name:keys){
                    Store store;const int rc=backing(name,0,store,false);
                    if(!rc)return busy;
                    if(rc!=missing)return rc;
                }
            }
        }else for(u32 k=0;k<5;k++)if(!modern_tune_value(modern_offsets[k],fs::r32(input+4*k)))return invalid;
        TRY(verify(super,sb.p,super));TRY(audit(false));
        for(u32 g=0;g<groups;g++)TRY(verify((base(g)+cblk)*F,cg(g),cgbytes));
        Buffer prior,image;TRY(prior.alloc(h,super,false));TRY(image.alloc(h,super,false));
        const bool all=equal(key,"system.ufs1.tunefs_all")||equal(key,"system.ufs1.features_all");
        for(u32 copy=0;copy<=(all?groups:0u);copy++){
            if(cancelled(h))return busy;
            const u64 pos=copy?(base(copy-1)+sblk)*F:super;
            if(copy)TRY(read(pos,prior.p,super));else memcpy(prior.p,sb.p,super);
            // Keep each copy's own fs_sblockactualloc, counters and time.
            memcpy(image.p,prior.p,super);
            if(features){
                const u32 old=r32(prior.p+1312);
                const u32 mask=trim_flag|acl_flag|nfs4_flag|(journalled()?0u:softdep);
                w32(image.p+1312,(old&~mask)|(fs::r32(input)&mask));
            }else for(u32 k=0;k<5;k++)w32(image.p+modern_offsets[k],fs::r32(input+4*k));
            if(same(prior.p,image.p,super))continue;
            TRY(verify(pos,prior.p,super));failed=true;
            TRY(write(pos,image.p,super));TRY(flush());TRY(verify(pos,image.p,super));
            if(!copy)memcpy(sb.p,image.p,super);
        }
        TRY(check());failed=false;return ok;
    }
    int write_tuning(const Node&n,const char*key,const void*data,u32 length){
        if(!tuning_supported(n))return unsupported;
        if(opened||held_unlinked)return busy;
        if(classic&&features_key(key))return unsupported;
        if(!data||length!=(features_key(key)?4:tuning_size()))return invalid;
        if(!classic)return write_modern_tuning(key,(const u8*)data);
        const bool all=equal(key,"system.ufs1.tunefs_all");
        Buffer next,backup;TRY(next.alloc(h,super,false));memcpy(next.p,sb.p,super);
        for(u32 k=0;k<length/4;k++){
            const auto off=tune_offsets[k],value=fs::r32((const u8*)data+4*k);
            if(!tune_value(off,value))return invalid;
            w32(next.p+off,value);
        }
        if(all)TRY(backup.alloc(h,super,false));
        TRY(verify(super,sb.p,super));TRY(audit(false));
        for(u32 g=0;g<groups;g++)TRY(verify((base(g)+cblk)*F,cg(g),cgbytes));
        if(cancelled(h))return busy;
        TRY(verify(super,sb.p,super));
        // tunefs -A publishes the current complete superblock at every
        // alternate address, even if the primary already has these values.
        // A retry is safe after any completed write or flush.
        failed=true;
        auto put_copy=[&](u64 pos,const u8*previous){
            if(same(previous,next.p,super))return ok;
            if(cancelled(h))return busy;
            TRY(verify(pos,previous,super));TRY(write(pos,next.p,super));
            TRY(flush());return verify(pos,next.p,super);
        };
        TRY(put_copy(super,sb.p));
        if(all)for(u32 g=0;g<groups;g++){
            const auto pos=(base(g)+sblk)*F;
            TRY(read(pos,backup.p,super));
            if(!agrees(backup.p,true))return corrupt;
            TRY(put_copy(pos,backup.p));
        }
        TRY(check());memcpy(sb.p,next.p,super);failed=false;return ok;
    }
