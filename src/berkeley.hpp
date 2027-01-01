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
           !old_positions(sb.p+1320)||field(856)>32||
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
    // At format time both Berkeley releases write the first alternate
    // at 16 KB. Never follow offsets supplied by a damaged primary.
    Buffer damaged_header;
    u32 damaged_words=0;
#include "tunefs.hpp"
#include "alternate.hpp"
    int try_alternates(){
        if(readonly(h)||h.logical_sector_bytes!=512||h.volume_bytes<3*super)return missing;
        Buffer candidate,first;
        TRY(candidate.alloc(h,super,false));TRY(first.alloc(h,super,false));
        TRY(read(super,candidate.p,super));TRY(read(2*super,first.p,super));
        auto alt=first.p;
        // Derive byte order only from the independent copy. A recognised
        // primary with the opposite byte order cannot be its sibling.
        be=get(alt+1372,4,true)==magic;
        if(r32(alt+1372)!=magic||get(candidate.p+1372,4,!be)==magic||
           !old_positions(alt+1320)||!early_geometry(alt,be)||
           r32(alt+44)<2||u64(r32(alt+8))*r32(alt+52)!=2*super)return missing;
        // Keep the primary time, counts, mount and policy. Only these
        // geometry words can be reconstructed from a format-time copy.
        // Retain the exact prior bytes until the user requests repair.
        TRY(damaged_header.alloc(h,super,false));
        memcpy(damaged_header.p,candidate.p,super);
        u32 words=0;
        for(u32 off=8;off<1376;off+=4){
            if(off==32||(off>=192&&off<856)||same(candidate.p+off,alt+off,4))continue;
            if(tunable(off)&&tune_value(off,r32(candidate.p+off))&&tune_value(off,r32(alt+off)))continue;
            if(!(off<=28||off==36||off==40||off==44||off==48||off==52||off==56||
                       off==116||off==120||off==124||off==152||off==156||
                       (off>=160&&off<=188)||off==1372))return missing;
            memcpy(candidate.p+off,alt+off,4);++words;
        }
        if(!words)return missing;
        // Reconstruct the entire volume from this candidate and require
        // every cylinder group's own backup to corroborate it.
        TRY(open(candidate.p));
        if(!original_geometry()||groups<2||dirty||base(1)<=base(0))return corrupt;
        TRY(audit(false));
        damaged_words=words;dirty=true;return ok;
    }
    int restore_geometry(u64&number){
        if(!damaged_words||!damaged_header.p||!classic||groups<2)return corrupt;
        TRY(verify(super,damaged_header.p,super));
        for(u32 i=0;i<groups;i++)TRY(verify((base(i)+cblk)*F,cg(i),cgbytes));
        TRY(audit(false));
        if(cancelled(h))return busy;
        TRY(verify(super,damaged_header.p,super));
        failed=true;
        // Each completed sector is a subset of the original damage.
        // A cold retry can reconstruct the remaining words independently.
        for(u32 off=0;off<1376;off+=512){
            if(same(damaged_header.p+off,sb.p+off,512))continue;
            if(cancelled(h))return busy;
            TRY(verify(super+off,damaged_header.p+off,512));
            TRY(write(super+off,sb.p+off,512));
        }
        TRY(flush());TRY(verify(super,sb.p,super));TRY(check());
        number=damaged_words;damaged_header.reset();damaged_words=0;
        dirty=false;failed=false;return ok;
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
    int format_berkeley(BerkeleyLayout layout,bool bsd43,u32 optim,bool big=false){
        if(cancelled(h))return busy;
        const auto seconds=now(h)/1000000000;
        if(seconds>INT32_MAX||h.volume_bytes>INT32_MAX||h.volume_bytes%512||
           h.volume_bytes<2*super)return unsupported;
        const u32 stamp=seconds;
        classic=true;be=big;B=layout.block;F=layout.fragment;R=B/F;
        const u32 spf=F/512,spb=B/512,spc=layout.tracks*layout.sectors,cpg=layout.cylinders;
        const u32 stride=align(ceildiv(layout.sectors,spf),R);
        u32 heads=1;while(heads<layout.tracks)heads*=2;
        // Number of cylinders before block and track boundaries repeat.
        u32 cycle=spb;
        for(u32 n=spc;cycle>1&&!(n&1);n>>=1)cycle>>=1;
        if(cpg%cycle||cycle>32||u64(cpg)*spc/spf>8*(B-988))return unsupported;
        if(layout.tracks==1||spc*cycle/spb>super-1380||layout.sectors>256*spb)cycle=0;
        const u32 positions=spc*cycle/spb;
        fpg=cpg*spc/spf;cgbytes=align(988+ceildiv(fpg,8),F);
        sblk=2*super/F;cblk=sblk+super/F;iblk=cblk+R;
        total=h.volume_bytes/F;groups=ceildiv(total,fpg);
        const u32 inodes_per_block=B/128;
        const u64 overhead=u64(groups)*(iblk+2048*128/F);
        if(cgbytes>B||!total||!groups)return unsupported;
        // VAX mkfs rounds a nonpositive estimate up to one inode
        // block. Clamp before subtraction on very small partitions.
        const u64 space=total>overhead?total-overhead:0;
        const auto density=layout.density?layout.density:max(2048,F);
        const u64 estimate=max(1,space*F/density/inodes_per_block);
        ipg=min(2048,(estimate/groups+1)*inodes_per_block);
        dblk=iblk+ipg*128/F;
        u32 cylinders=ceildiv(u64(total)*spf,spc);
        if(layout.density&&groups>1&&limit(groups-1)<dblk+stride*((groups-1)%heads)){
            --groups;total=groups*fpg;cylinders=groups*cpg;
        }
        if(u64(groups)*ipg>UINT32_MAX)return unsupported;
        const u32 summary=align(groups*16,F);
        if(align(dblk+summary/F,R)+R+1>limit(0)||
           limit(groups-1)<=dblk+stride*((groups-1)%heads)||
           dblk+stride*min(heads-1,groups-1)>=fpg)return unsupported;
        TRY(sb.alloc(h,super));TRY(cgs.alloc(h,u64(groups)*cgbytes));
        TRY(folder_counts.alloc(h,groups*4));((u32*)folder_counts.p)[0]=2;
        auto set=[&](u32 off,u32 val){w32(sb.p+off,val);};
        set(8,sblk);set(12,cblk);set(16,iblk);set(20,dblk);
        set(24,stride);set(28,0u-heads);set(32,stamp);set(36,total);
        set(40,total-dblk-summary/F-(groups-1)*(dblk-sblk));set(44,groups);
        set(48,B);set(52,F);set(56,R);set(60,layout.minfree);set(64,4);set(68,layout.rps);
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
        if(cycle)memset(sb.p+860,255,512);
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
        u64 pos;
        u32 root,parent;
        u8 first[512];
    };
    struct Forest {
        Buffer pages,links;
        u32 count=0;
        DetachedTree*trees()const{return (DetachedTree*)pages.p;}
        u32*targets()const{return (u32*)links.p;}
        bool matches(const Forest&b)const{
            if(count!=b.count)return false;
            return !count||(links.size==b.links.size&&same(links.p,b.links.p,links.size)&&
                           same(pages.p,b.pages.p,u64(count)*sizeof(DetachedTree)));
        }
        void take(Forest&b){
            auto move=[](Buffer&dst,Buffer&src){
                dst.reset();dst.owner=src.owner;dst.p=src.p;dst.size=src.size;
                src.p=nullptr;src.size=0;
            };
            count=b.count;move(pages,b.pages);move(links,b.links);
        }
    } lost_trees;
    // Find all roots against the SAME reachable set. Arriving at a
    // disconnected child through its ".." alone cannot prove its name.
    // Queue only roots whose parent is live, then walk every interior
    // with the normal cycle, name, inode and shared-file checks.
    int disconnected_trees(const u8*table,u32*refs,u32*up,u32 lost,Forest&t,u32*order,u32&tail)const{
        const u32 start=tail;
        for(u32 i=3;i<slots();i++){
            const auto p=table+128ull*i;
            if(refs[i]||(r16(p)&0170000)!=0040000)continue;
            if(cancelled(h))return busy;
            u32 frag=0;TRY(pointer(p,0,frag));
            if(!frag||r64(p+8)<24)return corrupt;
            TRY(valid(frag,1));
            u8 header[24];TRY(read(u64(frag)*F,header,sizeof header));
            const auto parent=r32(header+12);
            if(parent<2||parent>=slots())return corrupt;
            if(!up[parent])continue;
            if(!lost||!up[lost]||tail>=slots())return corrupt;
            order[tail++]=i;
        }
        t.count=tail-start;
        if(!t.count)return ok;
        if(refs[lost]>32767||t.count>32767-refs[lost])return corrupt;
        TRY(t.pages.alloc(h,u64(t.count)*sizeof(DetachedTree)));
        TRY(t.links.alloc(h,u64(slots())*sizeof(u32)));
        for(u32 k=0;k<t.count;k++){
            auto&row=t.trees()[k];
            row.root=order[start+k];
            const auto p=table+128ull*row.root;
            row.pos=u64(r32(p+40))*F;
            TRY(read(row.pos,row.first,512));row.parent=r32(row.first+12);
            if(row.parent<2||row.parent>=slots()||!up[row.parent])return corrupt;
            ++t.targets()[row.parent];
        }
        // For each old parent allow only the original count or its
        // final value. The destination may already count all the trees
        // when a previous pass stopped before publishing their names.
        for(u32 i=2;i<slots();i++){
            u32&pending=t.targets()[i];
            if(!pending&&i!=lost)continue;
            const auto actual=r16(table+128ull*i+2);
            if(refs[i]>32767||pending>32767-refs[i])return corrupt;
            const u32 target=refs[i]+(i==lost?t.count:0);
            if(actual!=refs[i]+pending&&actual!=target&&!(i==lost&&actual==refs[i]))return corrupt;
            pending=target;refs[i]=actual;
        }
        for(u32 k=0;k<t.count;k++){
            const auto&r=t.trees()[k];up[r.root]=r.parent;refs[r.root]=2;
        }
        return ok;
    }
    Buffer lost_sectors;
    u32 lost_count=0,lost_changes=0,lost_folder=0;
    u64 lost_size=0;
    bool lost_empty=false;
    int reconnect(u32 folder,const u32*ids,u32 count,Buffer&inodes,bool rebuild,Forest&tree){
        if(!folder||h.logical_sector_bytes!=512)return corrupt;
        Node n;TRY(node(folder,"lost+found",n));
        if(n.type!=dir||!n.size||n.size%512)return corrupt;
        u32 width=0;
        for(u32 k=slots();k;k/=10)++width;
        const u32 minimum=align(10+width,4);
        Buffer wanted;TRY(wanted.alloc(h,ceildiv(slots(),8)));
        bool empty=false;
        for(u32 j=0;j<count;j++){
            mark(wanted.p,ids[j],true);
            if(!r64(inodes.p+128ull*ids[j]+8))empty=true;
        }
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
        // A 4.2BSD fsck can round the last directory block up to the
        // fragment boundary. Only expose sectors we completely initialize.
        // Each changed sector accommodates at least one new entry.
        const u64 capacity=min(align(n.size,F),0x7ffffe00ull);
        u64 extended=n.size;
        Buffer rows;TRY(rows.alloc(h,min(count,capacity/512)*sizeof(LinkSector)));
        auto sectors=(LinkSector*)rows.p;
        u32 changes=0,next=0;
        for(u64 off=0;off<capacity&&next<count;off+=512){
            if(cancelled(h))return busy;
            u32 frag=0;TRY(pointer(inodes.p+128ull*folder,off/B,frag));
            if(!frag)return corrupt;
            auto&row=sectors[changes];row.pos=u64(frag)*F+off%B;
            TRY(read(row.pos,row.before,512));
            if(off<n.size)memcpy(row.after,row.before,512);
            else{
                memset(row.after,0,512);w16(row.after+4,512);
                extended=off+512;
            }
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
            if(lost_count!=count||lost_changes!=changes||lost_folder!=folder||
               lost_size!=extended||lost_empty!=empty||!lost_trees.matches(tree)||
               !same(lost_sectors.p,rows.p,u64(changes)*sizeof(LinkSector)))return corrupt;
        }else{
            lost_size=extended;lost_empty=empty;
            lost_count=count;lost_changes=changes;lost_trees.take(tree);lost_folder=folder;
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
        // Publish final parent counts before changing "..". If only
        // some name sectors reach disk, their subtrees are now live.
        // The destination still counts exactly those plus the remainder.
        // With no surviving detached trees, a cold retry is ordinary fsck.
        auto&t=lost_trees;
        if(t.count){
            for(u32 i=2;i<slots();i++)if(i!=lost_folder&&t.targets()[i]){
                if(cancelled(h))return busy;
                TRY(repair_directory_links(i,t.targets()[i]));
            }
            TRY(repair_directory_links(lost_folder,t.targets()[lost_folder]));
            for(u32 k=0;k<t.count;k++){
                if(cancelled(h))return busy;
                const auto&r=t.trees()[k];
                if(r.parent==lost_folder)continue;
                u8 page[512];memcpy(page,r.first,512);w32(page+12,lost_folder);
                TRY(verify(r.pos,r.first,512));TRY(write(r.pos,page,512));TRY(flush());
            }
        }
        auto rows=(LinkSector*)lost_sectors.p;
        for(u32 i=0;i<lost_changes;i++){
            if(cancelled(h))return busy;
            auto&r=rows[i];TRY(verify(r.pos,r.before,512));TRY(write(r.pos,r.after,512));
        }
        TRY(flush());
        // Publish the initialized tail last. A retry sees any names
        // already reached through the old size and reconnects the rest.
        const auto before=verified_inodes.p+128ull*lost_folder;
        if(lost_size>r64(before+8)){
            u8 inode[128];memcpy(inode,before,128);
            if(t.count)w16(inode+2,t.targets()[lost_folder]);
            TRY(verify(ipos(lost_folder),inode,128));
            w64(inode+8,lost_size);TRY(write(ipos(lost_folder),inode,128));TRY(flush());
        }
        TRY(audit(false));
        lost_size=0;lost_empty=false;
        number=lost_count;lost_sectors.reset();lost_count=lost_changes=lost_folder=0;
        t.pages.reset();t.links.reset();t.count=0;
        verified_inodes.reset();verified_groups.reset();verified_summary.reset();
        dirty=failed=false;return ok;
    }
