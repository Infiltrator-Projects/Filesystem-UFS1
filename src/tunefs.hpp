    // SPDX-License-Identifier: GPL-3.0-or-later
    // The Berkeley standalone tunefs programs normally update only the
    // primary. A subsequent fsck comparison excludes these tunable words.
    // Offset 128 is reserved on 4.2BSD and fs_optim on 4.3BSD.
    static bool tuning_key(const char*key){
        return equal(key,"system.ufs1.tunefs")||equal(key,"system.ufs1.tunefs_all");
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
    bool tune_difference(u32 at,const u8*other)const{
        const auto off=at&~3u;
        return modern_tune_value(off,field(off))&&modern_tune_value(off,r32(other+off));
    }
    bool tuning_supported(const Node&n)const{
        return n.id==2&&(classic?(!be&&original_geometry()):editable());
    }
    u32 tuning_size()const{return classic&&identity.release!=43?16:20;}
    int read_tuning(const Node&n,void*out,u32 capacity,u32*size)const{
        if(!tuning_supported(n))return unsupported;
        *size=tuning_size();if(capacity<*size)return full;
        for(u32 k=0;k<*size/4;k++)fs::w32((u8*)out+k*4,field(classic?tune_offsets[k]:modern_offsets[k]));
        return ok;
    }
    int write_modern_tuning(const char*key,const u8*input){
        if(field(1116)||shared_snapshot||dirty)return busy;
        for(u32 k=0;k<5;k++)if(!modern_tune_value(modern_offsets[k],fs::r32(input+4*k)))return invalid;
        TRY(verify(super,sb.p,super));TRY(audit(false));
        for(u32 g=0;g<groups;g++)TRY(verify((base(g)+cblk)*F,cg(g),cgbytes));
        Buffer prior,image;TRY(prior.alloc(h,super,false));TRY(image.alloc(h,super,false));
        const bool all=equal(key,"system.ufs1.tunefs_all");
        for(u32 copy=0;copy<=(all?groups:0u);copy++){
            if(cancelled(h))return busy;
            const u64 pos=copy?(base(copy-1)+sblk)*F:super;
            if(copy)TRY(read(pos,prior.p,super));else memcpy(prior.p,sb.p,super);
            // Keep each copy's own fs_sblockactualloc, counters and time.
            memcpy(image.p,prior.p,super);
            for(u32 k=0;k<5;k++)w32(image.p+modern_offsets[k],fs::r32(input+4*k));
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
        if(!data||length!=tuning_size())return invalid;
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
