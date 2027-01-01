    // SPDX-License-Identifier: GPL-3.0-or-later
    // Berkeley fsck -b uses a DEV_BSIZE sector address. Never use an
    // offset found in the bad primary to locate the requested copy.
    static u32 backup_sector(const Host&host){
        if(host.structure_bytes<IFS_FS_HOST_V2_OPTIONS_BYTES||host.options_bytes<4||
           host.options_bytes>13||!same(host.options_data,"sb=",3))return 0;
        u64 n=0;auto s=(const char*)host.options_data;
        for(u32 i=3;i<host.options_bytes;i++){
            if(s[i]<'0'||s[i]>'9')return 0;
            n=n*10+s[i]-'0';
        }
        return n>=32&&n<=INT32_MAX?u32(n):0;
    }
    bool alternate_view=false,replace_primary=false;
    Buffer chosen_header;
    int open_alternate(){
        const u64 start=512ull*backup_sector(h);
        if(!start||h.logical_sector_bytes!=512||start+super>h.volume_bytes)return invalid;
        TRY(chosen_header.alloc(h,super,false));TRY(read(start,chosen_header.p,super));
        auto alt=chosen_header.p;
        be=get(alt+1372,4,true)==magic;
        if(r32(alt+1372)!=magic||!old_positions(alt+1320)||!early_geometry(alt,be))return unsupported;
        TRY(open(alt,false,true));
        if(!original_geometry()||dirty||!groups||(groups>1&&base(1)<=base(0)))return unsupported;
        bool match=false;
        u32 size=field(104);
        if(size<1376||size>super)return corrupt;
        u64 sums[4]{};
        Buffer page;TRY(page.alloc(h,super,false));
        for(u32 g=0;g<groups;g++){
            if(cancelled(h))return busy;
            const auto pos=(base(g)+sblk)*F;
            if(pos==start)match=true;
            TRY(read(pos,page.p,super));
            if(!same(alt+8,page.p+8,24)||!same(alt+36,page.p+36,156)||
               !same(alt+856,page.p+856,size-856))return corrupt;
            for(u32 k=0;k<4;k++)sums[k]+=r32(cg(g)+24+4*k);
        }
        if(!match)return invalid;
        // Backups can predate all filesystem activity. The group records
        // supply candidate totals. The independent namespace, block,
        // fragment, inode and summary walks must then reproduce them.
        for(u32 k=0;k<4;k++){
            if(sums[k]>INT32_MAX)return corrupt;
            w32(sb.p+192+4*k,sums[k]);
        }
        TRY(audit(false));
        if(readonly(h)){alternate_view=true;return ok;}
        TRY(damaged_header.alloc(h,super,false));
        TRY(read(super,damaged_header.p,super));
        // Do not replace live policy, label or time fields on mere
        // disagreement. Each different sector must be entirely erased.
        // A partial publication must already match the recovered image.
        for(u32 at=0;at<super;at+=512){
            auto prior=damaged_header.p+at;
            if(same(prior,sb.p+at,512))continue;
            for(u32 k=0;k<512;k++)if(prior[k])return corrupt;
            ++damaged_words;
        }
        if(damaged_words){replace_primary=dirty=true;}
        return ok;
    }
    int restore_primary_copy(u64&number){
        // Repeat the complete selection, including the byte comparison,
        // before publishing any sector. Write the magic sector last.
        Volume again(h);TRY(again.open_alternate());
        if(!again.replace_primary||damaged_words!=again.damaged_words||
           !same(chosen_header.p,again.chosen_header.p,super)||
           !same(sb.p,again.sb.p,super)||!same(damaged_header.p,again.damaged_header.p,super)||
           cgs.size!=again.cgs.size||!same(cgs.p,again.cgs.p,cgs.size))return corrupt;
        if(cancelled(h))return busy;
        failed=true;
        auto publish=[&](u32 off){
            if(same(damaged_header.p+off,sb.p+off,512))return ok;
            if(cancelled(h))return busy;
            TRY(verify(super+off,damaged_header.p+off,512));
            TRY(write(super+off,sb.p+off,512));TRY(flush());
            return verify(super+off,sb.p+off,512);
        };
        for(u32 off=0;off<super;off+=512)if(off!=1024)TRY(publish(off));
        TRY(publish(1024));TRY(verify(super,sb.p,super));TRY(check());
        number=damaged_words;damaged_words=0;failed=dirty=replace_primary=false;
        chosen_header.reset();damaged_header.reset();return ok;
    }
