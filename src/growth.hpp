    // SPDX-License-Identifier: GPL-3.0-or-later
    // A separate relocation may free direct data after the pinned summary.
    // The geometry switch never moves a live inode or data block.
    // Stage the new groups past the old end, then publish a dirty primary.
    // Group zero keeps its old alternate until the joining map, summaries
    // and all other replicas are durable. A cold repair can therefore
    // validate both geometries without a private on-disk intent record.
    static constexpr u32 needs_fsck=0x4;
    bool growth_pending()const{
        return !classic&&dirty&&(field(1312)&needs_fsck)&&r64(sb.p+872)==total&&
               !field(1116)&&!field(1216)&&!field(1112)&&!r64(sb.p+1104);
    }
    Buffer prior_group;
    u32 prior_end=0,prior_summary=0;
    void extend_group(u32 g,u32 start){
        const u32 end=limit(g);
        w32(cg(g)+20,end);
        if(field(1316))w32(cg(g)+112,end/R);
        auto map=avail(g);
        for(u32 i=start;i<end;i++)mark(map,i,true);
    }
    int joining_group(u32 g,u32 before){
        if(!growth_pending()||readonly(h)||cgbytes<174||prior_group.p||before<=skew(g)+dblk||before>=limit(g)||
           r32(cg(g)+96)!=174+ipg/8||174+ipg/8+ceildiv(fpg,8)>cgbytes||
           (field(1316)&&r32(cg(g)+112)!=before/R))return corrupt;
        TRY(prior_group.alloc(h,cgbytes,false));memcpy(prior_group.p,cg(g),cgbytes);
        prior_end=u64(g)*fpg+before;
        extend_group(g,before);
        return ok;
    }
    // A short joining group may fit only the inode table and a single
    // fragment. Prefer the old suffix, then the first whole free extent
    // at a group data boundary. The original summary is never a candidate.
    u32 spare_summary(u32 prior,u32 size,u32 before,const u8*free_map=nullptr)const{
        const u32 original=ceildiv(before,fpg);
        for(u32 g=0;g<original;g++){
            const auto at=base(g)+dblk;
            if(at>=before||at==prior||!summary_layout(at,size,before))continue;
            u32 i=0;
            while(i<size/F&&(free_map?bit(free_map,at+i):isfree(at+i)))++i;
            if(i==size/F)return at;
        }
        return 0;
    }
    bool older_shape(const u8*alt,u32 g){
        const u32 before=r32(alt+36),n=r32(alt+44);
        if(!before||before>=total||!n||g>=n||ceildiv(before,fpg)!=n||
           before<=base(n-1)+dblk||r64(alt+1080)!=before||
           r32(alt+156)!=align(16ull*n,F)||r32(alt+156)>field(156)||
           r32(alt+40)!=before-dblk-r32(alt+156)/F-u64(n-1)*(dblk-sblk)||
           r64(alt+1088)!=r32(alt+40)||field(176)!=groups||field(180)!=1||
           r64(sb.p+872)!=total||r32(alt+176)!=n||field(1116))return false;
        const auto at=r32(alt+152),size=r32(alt+156);
        if(r64(alt+1096)!=at||!summary_layout(at,size,before))return false;
        if(at!=summary_at()){
            if(size>=field(156)||n>=groups)return false;
            const auto next=base(n)+dblk;
            if(summary_at()!=next){
                // Only a short joining group permits an old-space move.
                // The full ownership walk proves the choice below.
                if((next<total&&summary_layout(next,field(156),total))||
                   !summary_layout(summary_at(),field(156),before))return false;
            }
        }
        if(!g&&(!prior_end||prior_end==before)){prior_end=before;prior_summary=at;}
        return prior_end==before&&prior_summary==at;
    }
    // A soft-updates root relocation can have both copies reserved
    // across one barrier. Only the first root extent at the old summary
    // boundary is eligible. Verify every byte and reproduce the old
    // ownership map for comparison with the dirty primary totals.
    int verify_summary_move(const u8*table,const u8*claims,u8*observed,bool&matched)const{
        matched=false;
        if(prior_end||summary_at()!=dblk||!(field(1312)&softdep)||
           align(16*ceildiv(h.volume_bytes,u64(F)*fpg),F)<=field(156))return ok;
        const auto root=table+256;
        if((r16(root)&0170000)!=0040000||!r64(root+8))return corrupt;
        const u32 from=first_data(),live=r32(root+40),n=fragments(r64(root+8),0);
        if(!live||!n||from>total-n||n>R-from%R)return corrupt;
        u32 extra=0,amount=0;
        for(u32 f=0;f<total;f++){
            if(bit(observed,f)==bit(claims,f))continue;
            if(bit(observed,f))return corrupt;
            if(!amount)extra=f;
            if(f!=extra+amount||++amount>n)return corrupt;
        }
        if(!amount&&live==from)return ok;
        if(amount&&(amount!=n||(live!=from&&extra!=from)))return corrupt;
        const u32 to=live==from?extra:live;
        if(to<from+n||to>total-n||n>R-to%R)return corrupt;
        for(u32 k=0;k<n;k++){
            if(bit(claims,live+k)||!bit(claims,(live==from?to:from)+k))return corrupt;
        }
        Buffer block;TRY(block.alloc(h,n*F,false));TRY(read(u64(from)*F,block.p,n*F));
        TRY(verify(u64(to)*F,block.p,n*F));
        for(u32 k=0;k<n;k++){mark(observed,from+k,false);mark(observed,to+k,true);}
        matched=true;return ok;
    }
    // Move complete extents in a separate, verifiable relocation
    // before increasing fs_cssize. No data from a retired extent may fund
    // its own replacement. Reject unresolved special or soft-update claims.
    int clear_summary_tail(u32 stop){
        const auto start=first_data();
        const bool synchronous=field(1312)&softdep;
        if(synchronous&&r64(sb.p+872)!=total)return unsupported;
        Stage move;TRY(prepare(move));
        for(u32 f=start;f<stop;f++)mark(move.map.p,f,false);
        Buffer block;TRY(block.alloc(h,B,false));
        for(u32 i=2;i<slots();i++)if(allocated(i)){
            if(cancelled(h))return busy;
            auto p=move.table.p+128ull*i;
            const u32 type=r16(p)&0170000;
            const u64 bytes=r64(p+8);
            if(type!=0100000&&type!=0040000&&!(type==0120000&&!short_link(bytes)))continue;
            for(u32 j=0;j<12&&j*B<bytes;j++){
                auto ptr=p+40+4*j;const u32 f=r32(ptr);
                if(!f||f>=stop)continue;
                const u32 count=fragments(bytes,j);
                if(f+count<=start)continue;
                if(f<start||i==journal||quota_inode(i)||(r32(p+100)&snapshot_flag))return unsupported;
                if(synchronous&&(i!=2||j||f!=start||f+count<stop))return unsupported;
                TRY(valid(f,count));
                const auto dst=take(move.map.p,count);if(!dst)return full;
                TRY(read(u64(f)*F,block.p,count*F));
                TRY(write(u64(dst)*F,block.p,count*F));TRY(verify(u64(dst)*F,block.p,count*F));
                w32(ptr,dst);retire(move,f,count);
            }
            if(synchronous||i==journal||quota_inode(i)||(r32(p+100)&snapshot_flag))continue;
            // A descendant can occupy the new summary even if every
            // ancestor is elsewhere. Copy changed pointer paths bottom
            // up, retaining the entire old tree until the inode switch.
            auto relocate=[&](auto&self,u8*ptr,u32 level)->int{
                const u32 old=r32(ptr);if(!old)return ok;
                if(cancelled(h))return busy;
                bool changed=old<stop&&u64(old)+R>start;
                if(!level&&!changed)return ok;
                if(changed&&old<start)return unsupported;
                TRY(valid(old,R));
                Buffer page;TRY(page.alloc(h,B,false));TRY(read(u64(old)*F,page.p,B));
                if(level)for(u32 k=0;k<B;k+=4){
                    const auto child=r32(page.p+k);
                    if(!child)continue;
                    TRY(self(self,page.p+k,level-1));
                    if(r32(page.p+k)!=child)changed=true;
                }
                if(!changed)return ok;
                const u32 replacement=take(move.map.p,R);if(!replacement)return full;
                TRY(write(u64(replacement)*F,page.p,B));TRY(verify(u64(replacement)*F,page.p,B));
                w32(ptr,replacement);retire(move,old,R);
                return ok;
            };
            for(u32 depth=1;depth<=3;depth++)TRY(relocate(relocate,p+84+depth*4,depth));
        }
        for(u32 f=start;f<stop;f++){
            if(isfree(f))mark(move.map.p,f,true);
            else if(!bit(move.retire.p,f))return unsupported;
        }
        TRY(commit(move,true,synchronous));
        for(u32 f=start;f<stop;f++)if(!isfree(f))return corrupt;
        return ok;
    }
    int resize_volume(Volume&live,u64 bytes,bool relocated=false){
        if(classic||bytes%F||bytes/F<total||bytes/F>INT32_MAX||field(180)!=1||
           field(176)!=groups||field(1116)||shared_snapshot)return unsupported;
        if(!same(sb.p,live.sb.p,super)||cgs.size!=live.cgs.size||
           !same(cgs.p,live.cgs.p,cgs.size))return busy;
        if(bytes/F==total)return ok;
        const u32 was=groups,before=total,target=bytes/F,n=ceildiv(target,fpg);
        const auto needed=align(16ull*n,F);
        if(needed>UINT32_MAX||needed<field(156)||dblk+needed/F>=limit(0)||
           u64(n)*ipg>UINT32_MAX||target<=base(n-1)+dblk)return unsupported;
        const bool expand=needed!=field(156);
        const auto prior=summary_at(),old_size=field(156);
        // When soft updates would require relocating more than the
        // single root fragment, stage the summary in the first new
        // group instead. No live data or indirect pointer changes.
        bool move=expand&&(prior!=dblk||((field(1312)&softdep)&&needed-old_size>F));
        // An exhausted old filesystem can still grow. Reserve the new
        // summary in added space before attempting any data migration.
        // A copy-on-write indirect path can need four whole blocks.
        if(expand&&!move&&current_total(1)<4ull*((needed-old_size)/F)){
            for(u32 f=first_data();f<dblk+needed/F;f++)
                if(!isfree(f)){move=true;break;}
        }
        if(expand&&!move&&(field(1312)&softdep)&&!isfree(first_data())){
            // Even one additional fragment may collide with a file or
            // metadata once the original root has moved. Leave its owner
            // in place. Only the original root has a relocation proof.
            u8 root[128];TRY(inode(2,root));
            move=r32(root+40)!=first_data()||r64(sb.p+872)!=total;
        }
        u64 next=base(was)+dblk;
        const bool short_group=move&&(was>=n||next>=target||!summary_layout(next,needed,target));
        if(short_group){
            bool clear=summary_layout(prior,needed,before);
            for(u32 j=old_size/F;clear&&j<needed/F;j++)clear=isfree(prior+j);
            if(clear){
                for(u32 j=old_size/F;j<needed/F;j++)mark(avail(prior/fpg),prior%fpg+j,false);
                w32(sb.p+156,needed);move=false;
            }else{
                next=spare_summary(prior,needed,before);
                if(!next)return full;
                for(u32 j=0;j<needed/F;j++)mark(avail(next/fpg),next%fpg+j,false);
            }
        }
        if(move){
            for(u32 j=0;j<old_size/F;j++){
                if(isfree(prior+j))return corrupt;
                mark(avail(prior/fpg),prior%fpg+j,true);
            }
            w32(sb.p+152,next);w64(sb.p+1096,next);w32(sb.p+156,needed);
        }else if(expand&&!short_group){
            const auto stop=dblk+needed/F;
            for(u32 f=first_data();f<stop;f++)if(!isfree(f)){
                if(relocated)return corrupt;
                TRY(live.clear_summary_tail(stop));
                Volume fresh(live.h);TRY(fresh.open());TRY(fresh.available());
                return fresh.resize_volume(live,bytes,true);
            }
            for(u32 f=first_data();f<stop;f++)mark(avail(0),f,false);
            w32(sb.p+156,needed);
        }
        Buffer maps,table,summary;
        TRY(maps.alloc(h,u64(n)*cgbytes));memcpy(maps.p,cgs.p,cgs.size);
        cgs.reset();cgs.owner=&h;cgs.size=maps.size;cgs.p=maps.p;maps.p=nullptr;
        TRY(folder_counts.alloc(h,u64(n)*4));
        for(u32 g=0;g<was;g++)((u32*)folder_counts.p)[g]=r32(cg(g)+24);
        total=target;groups=n;
        const u32 usable=total-dblk-needed/F-u64(groups-1)*(dblk-sblk);
        w32(sb.p+36,total);w32(sb.p+40,usable);w32(sb.p+44,groups);
        w32(sb.p+176,groups);w64(sb.p+872,total);
        w64(sb.p+1080,total);w64(sb.p+1088,usable);
        extend_group(was-1,before-(was-1)*fpg);
        const auto stamp=now(h)/1000000000;
        for(u32 g=was;g<groups;g++){
            auto p=cg(g);w32(p+4,cg_magic);w32(p+8,stamp);w32(p+12,g);
            w16(p+16,1);w16(p+18,ipg);
            memcpy(p+84,cg()+84,28);w64(p+136,stamp);
            for(u32 i=0;i<skew(g)+sblk;i++)mark(avail(g),i,true);
            extend_group(g,skew(g)+group_data(g));
        }
        if(!editable())return unsupported;
        TRY(counts(&summary));TRY(table.alloc(h,u64(ipg)*128));
        for(u32 g=was;g<groups;g++){
            if(cancelled(h))return busy;
            if(h.random_bytes){
                TRY(ifs_fs_host_random_bytes_v2(&h,table.p,ipg*4));
                for(u32 i=ipg;i-->0;){
                    const u32 generation=r32(table.p+i*4);
                    w32(table.p+i*4,0);w32(table.p+128ull*i+108,generation);
                }
            }
            TRY(write(ipos(g*ipg),table.p,table.size));
            TRY(write((base(g)+cblk)*F,cg(g),cgbytes));
            const u64 pos=(base(g)+sblk)*F;
            w64(sb.p+992,pos);TRY(write(pos,sb.p,super));
        }
        w64(sb.p+992,super);
        // Recheck the live destination before using pre-existing free
        // space. Only the new geometry will claim these fragments.
        if(short_group&&move){
            TRY(verify(super,live.sb.p,super));
            TRY(verify((base(next/fpg)+cblk)*F,live.cg(next/fpg),cgbytes));
        }
        if(move)TRY(write(u64(summary_at())*F,summary.p,summary.size));
        TRY(flush());if(cancelled(h))return busy;
        if(move)TRY(verify(u64(summary_at())*F,summary.p,summary.size));
        TRY(verify(super,live.sb.p,super));
        for(u32 g=0;g<was;g++)TRY(verify((base(g)+cblk)*F,live.cg(g),cgbytes));
        live.failed=true;
        // Require a synchronous native check during the switch. The
        // primary uses a new epoch so no historical SUJ can be replayed.
        if((field(1312)&softdep)&&!journalled())w64(sb.p+1208,stamp?stamp:1);
        w32(sb.p+1312,field(1312)|needs_fsck);
        TRY(publish(false,true));
        w32(sb.p+1312,field(1312)&~needs_fsck);
        TRY(write((base(was-1)+cblk)*F,cg(was-1),cgbytes));
        if(expand&&prior/fpg!=was-1)TRY(write((base(prior/fpg)+cblk)*F,cg(prior/fpg),cgbytes));
        if(short_group&&move&&next/fpg!=was-1)
            TRY(write((base(next/fpg)+cblk)*F,cg(next/fpg),cgbytes));
        if(!move)TRY(write(u64(summary_at())*F,summary.p,summary.size));
        TRY(flush());
        TRY(publish(true,false));TRY(publish(true,true));
        return ok;
    }
