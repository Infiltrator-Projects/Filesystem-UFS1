    // SPDX-License-Identifier: GPL-3.0-or-later
    // An extension never moves an existing inode or an allocated block.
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
    u32 prior_end=0;
    void extend_group(u32 g,u32 start){
        const u32 end=limit(g);
        w32(cg(g)+20,end);
        if(field(1316))w32(cg(g)+112,end/R);
        auto map=avail(g);
        for(u32 i=start;i<end;i++)mark(map,i,true);
    }
    int joining_group(u32 g,u32 before){
        if(!growth_pending()||readonly(h)||cgbytes<174||prior_group.p||before<=dblk||before>=limit(g)||
           r32(cg(g)+96)!=174+ipg/8||174+ipg/8+ceildiv(fpg,8)>cgbytes||
           (field(1316)&&r32(cg(g)+112)!=before/R))return corrupt;
        TRY(prior_group.alloc(h,cgbytes,false));memcpy(prior_group.p,cg(g),cgbytes);
        prior_end=u64(g)*fpg+before;
        extend_group(g,before);
        return ok;
    }
    bool older_shape(const u8*alt,u32 g){
        const u32 before=r32(alt+36),n=r32(alt+44);
        if(!before||before>=total||!n||g>=n||ceildiv(before,fpg)!=n||
           before-u64(n-1)*fpg<=dblk||r64(alt+1080)!=before||
           r32(alt+40)!=before-first_data()-u64(n-1)*(dblk-sblk)||
           r64(alt+1088)!=r32(alt+40)||field(176)!=groups||field(180)!=1||
           r64(sb.p+872)!=total||r32(alt+176)!=n||field(1116))return false;
        if(!g&&(!prior_end||prior_end==before))prior_end=before;
        return prior_end==before;
    }
    int resize_volume(Volume&live,u64 bytes){
        if(classic||bytes%F||bytes/F<total||bytes/F>INT32_MAX||field(180)!=1||
           field(176)!=groups||field(1116)||shared_snapshot)return unsupported;
        if(!same(sb.p,live.sb.p,super)||cgs.size!=live.cgs.size||
           !same(cgs.p,live.cgs.p,cgs.size))return busy;
        if(bytes/F==total)return ok;
        const u32 was=groups,before=total,target=bytes/F,n=ceildiv(target,fpg);
        // The pinned summary area is followed by live data on some disks.
        if(align(16ull*n,F)!=field(156)||u64(n)*ipg>UINT32_MAX||
           target-u64(n-1)*fpg<=dblk)return unsupported;
        Buffer maps,table,summary;
        TRY(maps.alloc(h,u64(n)*cgbytes));memcpy(maps.p,cgs.p,cgs.size);
        cgs.reset();cgs.owner=&h;cgs.size=maps.size;cgs.p=maps.p;maps.p=nullptr;
        TRY(folder_counts.alloc(h,u64(n)*4));
        for(u32 g=0;g<was;g++)((u32*)folder_counts.p)[g]=r32(cg(g)+24);
        total=target;groups=n;
        const u32 usable=total-first_data()-u64(groups-1)*(dblk-sblk);
        w32(sb.p+36,total);w32(sb.p+40,usable);w32(sb.p+44,groups);
        w32(sb.p+176,groups);w64(sb.p+872,total);
        w64(sb.p+1080,total);w64(sb.p+1088,usable);
        extend_group(was-1,before-(was-1)*fpg);
        const auto stamp=now(h)/1000000000;
        for(u32 g=was;g<groups;g++){
            auto p=cg(g);w32(p+4,cg_magic);w32(p+8,stamp);w32(p+12,g);
            w16(p+16,1);w16(p+18,ipg);
            memcpy(p+84,cg()+84,28);w64(p+136,stamp);
            for(u32 i=0;i<sblk;i++)mark(avail(g),i,true);
            extend_group(g,dblk);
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
        TRY(flush());if(cancelled(h))return busy;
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
        TRY(write(u64(dblk)*F,summary.p,summary.size));TRY(flush());
        TRY(publish(true,false));TRY(publish(true,true));
        return ok;
    }
