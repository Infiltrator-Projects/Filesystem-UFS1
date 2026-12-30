    // SPDX-License-Identifier: GPL-3.0-or-later
    // 4.2BSD FFS fixed cylinder groups. The field at 856 is fs_cpc,
    // followed by 32 by 8 rotational positions, not new UFS1 flags.
    bool original_geometry()const{
        const u32 tracks=field(164),sectors=field(168),spc=field(172);
        const u32 cpg=field(180),spf=field(124);
        if(!classic||sb.p[208]||sb.p[210]||sb.p[211]||!tracks||!sectors||!spc||u64(tracks)*sectors!=spc||
           spf!=F/512||!cpg||cpg>32||u64(cpg)*spc!=u64(fpg)*spf||
           !field(24)||field(24)%R||field(24)!=align(ceildiv(sectors,spf),R)||
           ipg>2048||ipg%8||ipg%(B/128)||B>8192||F<h.logical_sector_bytes||
           field(1324)!=UINT32_MAX||field(1320)!=UINT32_MAX||
           total>INT32_MAX||fpg%R||h.volume_bytes%h.logical_sector_bytes||
           u64(sblk)*F<2*super||sblk%R||cblk!=sblk+ceildiv(super,F)||
           iblk!=cblk+R||cgbytes>B||cgbytes<984+ceildiv(fpg,8)||
           dblk!=iblk+u64(ipg)*128/F||dblk%R||field(152)!=dblk||
           field(156)!=align(16ull*groups,F)||first_data()>=limit(0)||
           field(40)!=total-first_data()-u64(groups-1)*(dblk-sblk))return false;
        for(u32 g=0;g<groups;g++){
            const auto p=cg(g);
            if(!fixed_group(p)||r16(p+18)!=ipg||base(g)+dblk>=u64(g)*fpg+limit(g)||
               (base(g)-u64(g)*fpg)%R||r16(p+16)>cpg)return false;
        }
        return true;
    }
    // cbtocylno and cbtorpos use the sector within the *group*.
    // Regenerate both native tables from the free-fragment bitmap.
    int rotations(u32 g,bool update)const{
        const u32 spf=field(124),sectors=field(168),spc=field(172),cpg=field(180);
        u32 by_cylinder[32]{},positions[32][8]{};
        for(u32 j=0;j+R<=limit(g);j+=R){
            if(((avail(g)[j/8]>>(j%8))&((1u<<R)-1))!=((1u<<R)-1))continue;
            const u64 sector=u64(j)*spf;
            const u32 cyl=sector/spc,rot=sector%sectors*8/sectors;
            if(cyl>=cpg||cyl>=32||rot>=8)return corrupt;
            ++by_cylinder[cyl];
            if(++positions[cyl][rot]>32767)return unsupported;
        }
        for(u32 j=0;j<32;j++){
            auto sum=cg(g)+84+4*j;
            if(update)w32(sum,by_cylinder[j]);
            else if(r32(sum)!=by_cylinder[j])return corrupt;
            for(u32 k=0;k<8;k++){
                auto cell=cg(g)+212+2*(j*8+k);
                if(update)w16(cell,positions[j][k]);
                else if(r16(cell)!=positions[j][k])return corrupt;
            }
        }
        return ok;
    }

    // Original Berkeley VAX geometry. A separate explicit format choice
    // keeps modern UFS1 defaults and later feature fields out of this path.
    int format_berkeley(BerkeleyLayout layout,bool bsd43,u32 optim){
        if(cancelled(h))return busy;
        const auto seconds=now(h)/1000000000;
        if(seconds>INT32_MAX||h.volume_bytes>INT32_MAX||h.volume_bytes%512||
           h.volume_bytes<2*super)return unsupported;
        const u32 stamp=seconds;
        classic=true;B=layout.block;F=layout.fragment;R=B/F;
        const u32 spf=F/512,spb=B/512,spc=layout.tracks*layout.sectors,cpg=layout.cylinders;
        const u32 stride=align(ceildiv(layout.sectors,spf),R);
        u32 heads=1;while(heads<layout.tracks)heads*=2;
        // Number of cylinders before block and track boundaries repeat.
        u32 cycle=spb;
        for(u32 n=spc;cycle>1&&!(n&1);n>>=1)cycle>>=1;
        const u32 positions=spc*cycle/spb;
        if(cpg%cycle||cycle>32||positions>super-1380)return unsupported;
        fpg=cpg*spc/spf;cgbytes=align(988+ceildiv(fpg,8),F);
        sblk=2*super/F;cblk=sblk+super/F;iblk=cblk+R;
        total=h.volume_bytes/F;groups=ceildiv(total,fpg);
        const u32 inodes_per_block=B/128;
        const u64 overhead=u64(groups)*(iblk+2048*128/F);
        if(cgbytes>B)return unsupported;
        // VAX mkfs rounds a nonpositive estimate up to one inode
        // block. Clamp before subtraction on very small partitions.
        const u64 space=total>overhead?total-overhead:0;
        const u64 estimate=max(1,space*F/max(2048,F)/inodes_per_block);
        ipg=min(2048,(estimate/groups+1)*inodes_per_block);
        dblk=iblk+ipg*128/F;
        const u32 cylinders=ceildiv(u64(total)*spf,spc),summary=align(groups*16,F);
        if(align(dblk+summary/F,R)+R+1>limit(0)||
           limit(groups-1)<=dblk+stride*((groups-1)%heads)||
           dblk+stride*min(heads-1,groups-1)>=fpg)return unsupported;
        TRY(sb.alloc(h,super));TRY(cgs.alloc(h,u64(groups)*cgbytes));
        TRY(folder_counts.alloc(h,groups*4));((u32*)folder_counts.p)[0]=2;
        auto set=[&](u32 off,u32 val){w32(sb.p+off,val);};
        set(8,sblk);set(12,cblk);set(16,iblk);set(20,dblk);
        set(24,stride);set(28,0u-heads);set(32,stamp);set(36,total);
        set(40,total-dblk-summary/F-(groups-1)*(dblk-sblk));set(44,groups);
        set(48,B);set(52,F);set(56,R);set(60,10);set(64,4);set(68,60);
        set(72,0u-B);set(76,0u-F);set(80,__builtin_ctz(B));set(84,__builtin_ctz(F));set(88,1);
        set(92,F/4);set(96,__builtin_ctz(R));set(100,__builtin_ctz(spf));
        set(104,align(1380+positions,F));set(108,0u-B/16);
        set(112,__builtin_ctz(B/16));set(116,B/4);set(120,inodes_per_block);set(124,spf);
        if(bsd43)set(128,optim); // fs_optim, FS_OPTTIME or FS_OPTSPACE
        set(152,dblk);set(156,summary);set(160,cgbytes);
        set(164,layout.tracks);set(168,layout.sectors);set(172,spc);set(176,cylinders);
        set(180,cpg);set(184,ipg);set(188,fpg);set(856,cycle);set(1372,magic);
        // Chain the blocks by cylinder and eighth-track position. On
        // non-power-of-two geometries this covers several cylinders.
        memset(sb.p+860,255,512);
        for(u32 j=positions;j-->0;){
            const u32 sector=j*spb,cyl=sector/spc,rot=sector%layout.sectors*8/layout.sectors;
            auto head=sb.p+860+2*(8*cyl+rot);
            const u32 other=r16(head);
            if(other!=65535){
                if(other<=j||other-j>255)return unsupported;
                sb.p[1376+j]=other-j;
            }
            w16(head,j);
        }
        const u32 lost=align(first_data(),R),root=lost+R;
        for(u32 g=0;g<groups;g++){
            auto p=cg(g);
            w32(p+8,stamp);w32(p+12,g);w16(p+16,g+1==groups?cylinders%cpg:cpg);
            w16(p+18,ipg);w32(p+20,limit(g));w32(p+980,cg_magic);
            const u32 skew=base(g)-u64(g)*fpg;
            if(!g)*used()=15;
            else for(u32 j=0;j<skew+sblk;j++)mark(avail(g),j,true);
            for(u32 j=g?skew+dblk:first_data();j<limit(g);j++)
                if(g||j<lost||j>root)mark(avail(g),j,true);
        }
        if(!original_geometry())return unsupported;
        Buffer table,blank,dirent,summaries;
        TRY(table.alloc(h,ipg*128));TRY(blank.alloc(h,super));TRY(dirent.alloc(h,B));
        TRY(counts(&summaries));
        auto folder=[&](u32 ino,u32 links,u32 len,u32 addr){
            auto p=table.p+128*ino;
            w16(p,0040755);w16(p+2,links);w64(p+8,len);
            w32(p+16,stamp);w32(p+24,stamp);w32(p+32,stamp);
            w32(p+40,addr);w32(p+104,ceildiv(len,F)*(F/512));
        };
        // 4.2 records the bytes used by the three entries. 4.3
        // accounts for the complete first DIRBLKSIZ record.
        folder(2,3,bsd43?512:44,root);folder(3,2,B,lost);
        if(cancelled(h))return busy;
        TRY(write(super,blank.p,super));
        for(u32 g=0;g<groups;g++)TRY(write((base(g)+sblk)*F,blank.p,super));
        TRY(flush());
        for(u32 g=0;g<groups;g++){
            if(cancelled(h))return busy;
            if(g==1)memset(table.p,0,table.size);
            TRY(write(ipos(g*ipg),table.p,table.size));
            memcpy(blank.p,cg(g),cgbytes);
            TRY(write((base(g)+cblk)*F,blank.p,B));
        }
        TRY(write(u64(dblk)*F,summaries.p,summary));
        directory_record(dirent.p,3,".",12,4);directory_record(dirent.p+12,2,"..",500,4);
        for(u32 j=512;j<B;j+=512)w16(dirent.p+j+4,512);
        TRY(write(u64(lost)*F,dirent.p,B));
        directory_record(dirent.p,2,".",12,4);directory_record(dirent.p+12,2,"..",12,4);
        directory_record(dirent.p+24,3,"lost+found",488,4);
        TRY(write(u64(root)*F,dirent.p,F));TRY(flush());
        for(u32 g=0;g<groups;g++)TRY(write((base(g)+sblk)*F,sb.p,super));
        TRY(flush());TRY(write(super,sb.p,super));TRY(flush());
        Volume fresh(h);return fresh.open();
    }
