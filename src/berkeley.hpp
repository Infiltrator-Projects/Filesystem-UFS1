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

    // A Berkeley fsck recovery name is '#' followed by the inode
    // number, padded to the decimal width of fs_ncg * fs_ipg.
    struct LinkSector {u64 pos;u8 before[512],after[512];};
    struct DetachedTree {
        u64 pos=0;
        u32 root=0,parent=0,folder=0,old_links=0,new_links=0;
        u8 first[512]{};
        bool matches(const DetachedTree&b)const{
            return pos==b.pos&&root==b.root&&parent==b.parent&&folder==b.folder&&
                old_links==b.old_links&&new_links==b.new_links&&same(first,b.first,512);
        }
    } lost_tree;
    // Find one unreachable subtree whose ".." still leads to a live
    // directory. Its entire interior must then pass the usual breadth
    // first walk, including names, parentage and hard links to live files.
    int disconnected_tree(const u8*table,const u32*refs,const u32*up,u32 lost,DetachedTree&t)const{
        for(u32 i=3;i<slots();i++){
            const auto p=table+128ull*i;
            if(refs[i]||(r16(p)&0170000)!=0040000)continue;
            u32 frag=0;TRY(pointer(p,0,frag));
            if(!frag||r64(p+8)<24)return corrupt;
            u8 first[512];TRY(read(u64(frag)*F,first,512));
            const auto parent=r32(first+12);
            if(parent<2||parent>=slots())return corrupt;
            if(!up[parent])continue;
            if(t.root||!lost||!up[lost]||refs[lost]>=32767)return corrupt;
            t.root=i;t.pos=u64(frag)*F;t.parent=parent;t.folder=lost;
            t.old_links=refs[parent];t.new_links=refs[lost]+1;
            memcpy(t.first,first,512);
        }
        return ok;
    }
    Buffer lost_sectors;
    u32 lost_count=0,lost_changes=0;
    int reconnect(u32 folder,const u32*ids,u32 count,Buffer&inodes,bool rebuild,const DetachedTree&tree){
        if(!folder||h.logical_sector_bytes!=512)return corrupt;
        Node n;TRY(node(folder,"lost+found",n));
        if(n.type!=dir||!n.size||n.size%512)return corrupt;
        u32 width=0;
        for(u32 k=slots();k;k/=10)++width;
        const u32 minimum=align(10+width,4);
        Buffer wanted;TRY(wanted.alloc(h,ceildiv(slots(),8)));
        for(u32 j=0;j<count;j++)mark(wanted.p,ids[j],true);
        // Never overwrite an existing name, including an alias of a
        // different inode. Check the entire directory before publishing.
        TRY(entries(n,[&](u32,const char*name){
            if(*name!='#'||len(name)!=width+1)return ok;
            u64 id=0;
            for(u32 i=1;i<=width;i++){
                if(name[i]<'0'||name[i]>'9')return ok;
                id=id*10+name[i]-'0';
            }
            return id<slots()&&bit(wanted.p,id)?corrupt:ok;
        },inodes.p,2));
        // Use only the preallocated directory slack. A changed sector
        // contains at least one new entry, so the plan has a tight bound.
        Buffer rows;TRY(rows.alloc(h,min(count,n.size/512)*sizeof(LinkSector)));
        auto sectors=(LinkSector*)rows.p;
        u32 changes=0,next=0;
        for(u64 off=0;off<n.size&&next<count;off+=512){
            if(cancelled(h))return busy;
            u32 frag=0;TRY(pointer(inodes.p+128ull*folder,off/B,frag));
            if(!frag)return corrupt;
            auto&row=sectors[changes];row.pos=u64(frag)*F+off%B;
            TRY(read(row.pos,row.before,512));memcpy(row.after,row.before,512);
            const auto start=next;
            for(u32 at=0;at<512&&next<count;){
                auto p=row.after+at;
                if(512-at<8)return corrupt;
                const u32 span=r16(p+4);
                if(span<8||span%4||span>512-at)return corrupt;
                u32 used=r32(p)?align(9+r16(p+6),4):0;
                if(used>span)return corrupt;
                if(span-used>=minimum&&used)w16(p+4,used);
                while(span-used>=minimum&&next<count){
                    u32 id=ids[next++],k=id;
                    char name[12]={'#'};
                    for(u32 j=width;j;j--){name[j]=char('0'+k%10);k/=10;}
                    const u32 bytes=next<count&&span-used>=minimum*2?minimum:span-used;
                    directory_record(p+used,id,name,bytes,0);used+=bytes;
                }
                at+=span;
            }
            if(start!=next)++changes;
        }
        if(next!=count)return full;
        if(rebuild){
            if(lost_count!=count||lost_changes!=changes||!lost_tree.matches(tree)||
               !same(lost_sectors.p,rows.p,u64(changes)*sizeof(LinkSector)))return corrupt;
        }else{
            lost_count=count;lost_changes=changes;lost_tree=tree;
            lost_sectors.owner=&h;lost_sectors.p=rows.p;lost_sectors.size=rows.size;rows.p=nullptr;
            verified_inodes.owner=&h;verified_inodes.p=inodes.p;verified_inodes.size=inodes.size;inodes.p=nullptr;
        }
        return ok;
    }
    int repair_directory_links(u32 ino,u32 links){
        const auto before=verified_inodes.p+128ull*ino;
        if(r16(before+2)==links)return ok;
        u8 inode[128];memcpy(inode,before,128);w16(inode+2,links);
        TRY(verify(ipos(ino),before,128));TRY(write(ipos(ino),inode,128));
        return flush();
    }
    int publish_links(u64&number){
        // Retire the old parent's reference before switching "..".
        // Until the name exists, a retry recognises either parent and
        // either side of the count update. Once the name is durable,
        // only an ordinary directory link-count correction can remain.
        const auto&t=lost_tree;
        if(t.root&&t.parent!=t.folder){
            TRY(repair_directory_links(t.parent,t.old_links));
            u8 page[512];memcpy(page,t.first,512);w32(page+12,t.folder);
            TRY(verify(t.pos,t.first,512));TRY(write(t.pos,page,512));TRY(flush());
        }
        auto rows=(LinkSector*)lost_sectors.p;
        for(u32 i=0;i<lost_changes;i++){
            if(cancelled(h))return busy;
            auto&r=rows[i];TRY(verify(r.pos,r.before,512));TRY(write(r.pos,r.after,512));
        }
        TRY(flush());
        if(t.root)TRY(repair_directory_links(t.folder,t.new_links));
        TRY(audit(false));
        number=lost_count;lost_sectors.reset();lost_count=lost_changes=0;
        verified_inodes.reset();verified_groups.reset();verified_summary.reset();
        dirty=failed=false;return ok;
    }
