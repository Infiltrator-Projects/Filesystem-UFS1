    // The historic compact layout and modern newfs UFS1 both keep
    // inode and free-fragment maps relative to the current cylinder group.
    u32 slots()const{return groups*ipg;}
    bool allocated(u32 i)const{return bit(used(i/ipg),i%ipg);}
    u32 limit(u32 g)const{return min(fpg,total-u64(g)*fpg);}
    // FreeBSD can place fs_csaddr immediately after the inode table
    // of a later group. Group zero then regains its old summary space.
    u32 summary_at()const{return field(152);}
    u32 group_data(u32 g)const{
        return dblk+(summary_at()==base(g)+dblk?field(156)/F:0);
    }
    u32 first_data()const{return group_data(0);}
    bool summary_layout(u32 at,u32 size,u32 end)const{
        return at<end&&at==base(at/fpg)+dblk&&size&&size%F==0&&
               size/F<=min(end-at,fpg-at%fpg);
    }
    // Native FreeBSD fs_flags, distinct from the byte order variant.
    static constexpr u32 softdep=0x2,suj=0x8,trim_flag=0x400,acl_flag=0x10,nfs4_flag=0x100;
    static constexpr u32 immutable=0x20002,append_only=0x40004,no_unlink=0x100010;
    // FreeBSD sys/stat.h and ufs_setattr. UF_COMPRESSED and UF_TRACKED
    // have names in stat.h but are not accepted for UFS inodes. Keep
    // privileged system flags and snapshot state outside the user mask.
    static constexpr u32 user_flags=0x9f9fu,known_flags=0x370000u|user_flags;
    static constexpr u32 journal_flags=0x120001;
    static constexpr u32 journal_bytes=4*MiB;
    static bool format_flags(u32 f){
        if((f&acl_flag)&&(f&nfs4_flag))return false;
        f&=~(trim_flag|acl_flag|nfs4_flag);
        return f==0||f==softdep||f==(softdep|suj);
    }
    u32 journal=0;
    u64 journal_epoch=0;
    bool journalled()const{return !classic&&(field(1312)&suj);}
#include "berkeley.hpp"
    bool editable(bool retry=false,bool offline_rebuild=false)const{
        if(classic)return original_geometry();
        const u32 features=field(1312)&~(growth_pending()?needs_fsck:0u);
        if(!format_flags(features)||(field(1216)&&!(dirty&&journalled())))return false;
        if(!offline_rebuild&&(features&softdep)&&dirty&&!journalled()&&
           (!r64(sb.p+1208)||r64(sb.p+1208)>INT64_MAX))return false;
        if((r64(sb.p+1104)||field(1112))&&!(dirty&&(features&softdep)))return false;
        for(u32 off=1116;off<1196;off+=4){
            u32 ino=field(off);if(!ino)continue;
            if((dirty&&!retry)||ino<3||ino>=slots())return false;
            for(u32 j=1116;j<off;j+=4)if(!field(j)||field(j)==ino)return false;
        }
        const u32 contig=field(1316);
        // On a second OpenBSD FFS1 mount the signed legacy flags
        // byte (0x80) is widened into fs_flags at 1308. Preserve only
        // that exact conversion on the verified OpenBSD layout.
        const bool updated=vendor==openbsd&&sb.p[211]==0x80&&field(1308)==0xffffff80u;
        if(field(24)&&(vendor||field(24)%R||field(24)>INT32_MAX||
           ~field(28)>INT32_MAX||u64(field(24))*(~field(28))+dblk>=fpg))return false;
        if((field(1308)&&!updated)||contig>64||
           field(1324)!=2||field(1320)>60||ipg>UINT16_MAX||ipg%8||
           total>INT32_MAX||F<h.logical_sector_bytes||fpg%R||
           total>h.volume_bytes/F||h.volume_bytes%h.logical_sector_bytes||u64(sblk)*F<2*super||
           cblk<sblk+ceildiv(super,F)||iblk<cblk+ceildiv(cgbytes,F)||
           dblk!=iblk+ceildiv(u64(ipg)*128ull,F)||dblk%R||sblk%R||
           (vendor&&summary_at()!=dblk)||field(156)!=align(16ull*groups,F)||
           !summary_layout(summary_at(),field(156),total)||
           r64(sb.p+1000)!=super||r64(sb.p+1096)!=summary_at()||r64(sb.p+992)!=(vendor?0u:super)||
           r64(sb.p+1080)!=total||field(40)!=r64(sb.p+1088)||
           field(40)!=total-dblk-field(156)/F-u64(groups-1)*(dblk-sblk))return false;
        for(u32 g=0;g<groups;g++){
            auto p=cg(g);
            const u32 end=174+ipg/8+ceildiv(fpg,8);
            // OpenBSD records the final group as ncyl % cpg.
            const u32 cylinders=vendor==openbsd&&g+1==groups?0u:1u;
            if(fixed_group(p)||limit(g)<=dblk||r16(p+16)!=cylinders||r16(p+18)!=ipg||r32(p+84)!=168||
               r32(p+88)!=172||r32(p+92)!=174||r32(p+96)!=174+ipg/8||
               r32(p+100)>cgbytes||end>cgbytes)return false;
            if(contig){
                const u32 first=align(end,4),map=first+4*contig;
                if(r32(p+104)!=first-4||r32(p+108)!=map||r32(p+112)!=limit(g)/R||
                   r32(p+100)!=map+ceildiv(fpg/R,8))return false;
            }else if(r32(p+100)!=end||r32(p+104)||r32(p+108)||r32(p+112))return false;
        }
        return true;
    }
    static int format(const Host&host,const char*name,bool big_endian,u32 flags,u32 target=0,u32 block=0,u32 fragment=0,u32 stride=0,u32 period=1){
        const auto n=len(name);if(n>31)return invalid;
        for(unsigned i=0;i<n;i++)if(name[i]<32||name[i]>126||name[i]=='/')return invalid;
        Volume v(host);v.be=big_endian;
        // Vendor FFSv1 keeps 1024 inodes per group, including a short last group.
        // Place each area at a block boundary. The primary superblock
        // remains at byte 8192 regardless of fragment size.
        if(target){
            v.vendor=target;v.B=flags?flags:16384;
            v.F=fragment?fragment:v.B<=8192?2048:v.B==65536?8192:4096;
            v.R=v.B/v.F;v.ipg=1024;
            // Small fragments need more than one fragment for the maps.
            // Include the entire last cluster byte and the summary bins.
            v.fpg=min(16384,16*MiB/v.F);
            const u64 groups=ceildiv(host.volume_bytes,u64(v.fpg)*v.F);
            const u32 bitmap=174+v.ipg/8+ceildiv(v.fpg,8);
            const u32 maps=target==netbsd&&v.B<65536?
                align(bitmap,4)+4*(65536/v.B)+ceildiv(v.fpg/v.R,8):bitmap;
            v.cgbytes=align(maps,v.F);
            if(v.cgbytes>v.B)return unsupported;
            // A 4 KiB block is half of the reserved alternate area.
            v.sblk=align(2*super,v.B)/v.F;v.cblk=v.sblk+align(super,v.B)/v.F;
            v.iblk=v.cblk+v.R;v.dblk=v.iblk+128*v.ipg/v.F;
            if(!groups||host.volume_bytes%v.F||host.volume_bytes/v.F>INT32_MAX||
               v.dblk+ceildiv(groups*16,v.F)+1>=v.fpg)return unsupported;
            v.groups=groups;v.total=host.volume_bytes/v.F;
            // Never silently discard an incomplete group. Its inode
            // table and at least one full data block must fit.
            if(v.limit(v.groups-1)<v.dblk+v.R)return unsupported;
            return v.initialise(name,0);
        }
        const bool large=host.volume_bytes>128*MiB;
        v.B=block?block:large?65536:16384;v.F=fragment?fragment:large?8192:4096;v.R=v.B/v.F;
        v.ipg=max(256,v.B/128);v.total=host.volume_bytes/v.F;
        // The cylinder group maps must fit in one filesystem block.
        // Balance the groups while keeping fragment offsets aligned.
        // The native group-size check also reserves a 32-bit alignment
        // word after the fragment map, even without a cluster summary.
        const u32 capacity=(v.B-174-4-v.ipg/8)*8;
        const u32 maxgroup=min(2048*MiB/v.F,capacity-capacity%v.R);
        v.groups=block?ceildiv(v.total,maxgroup):ceildiv(host.volume_bytes,2048*MiB);
        v.fpg=align(ceildiv(v.total,v.groups),v.R);
        // A 4 KiB block contains only half of the reserved superblock.
        // Every alternate needs the full 8 KiB before its group map.
        v.sblk=align(2*super,v.B)/v.F;
        v.cblk=v.sblk+align(super,v.B)/v.F;v.iblk=v.cblk+v.R;
        v.dblk=v.iblk+v.ipg*128ull/v.F;
        v.cgbytes=align(174+v.ipg/8+ceildiv(v.fpg,8)+4,v.F);
        if(v.cgbytes>v.B||v.dblk+ceildiv(16ull*v.groups,v.F)+v.R>=v.limit(0)||
           v.dblk+v.R>=v.limit(v.groups-1))return unsupported;
        // Stride is in complete blocks and period is a power of two.
        // Check the maximum rotation and the short last group before I/O.
        const u64 step=u64(stride)*v.R;
        if(step>INT32_MAX||!power(period)||step*(period-1)+v.dblk>=v.fpg||
           step*((v.groups-1)&(period-1))+v.dblk+v.R>v.limit(v.groups-1))return unsupported;
        return v.initialise(name,flags,step,period);
    }
    int initialise(const char*name,u32 flags,u32 step=0,u32 period=1){
        u32 salt=0;
        if(h.random_bytes)TRY(ifs_fs_host_random_bytes_v2(&h,&salt,4));
        const u32 summary=align(16*groups,F);
        const auto ns=now(h);if(!clock_fits(ns))return invalid;
        const u32 stamp=ns/1000000000,root=dblk+summary/F,fan=B/4;
        const u32 usable=total-root-(groups-1)*(dblk-sblk);
        const u32 sectors=u64(fpg)*F/512;
        TRY(sb.alloc(h,super));TRY(cgs.alloc(h,u64(cgbytes)*groups));
        Buffer zero,table,dirent;
        TRY(zero.alloc(h,super));TRY(table.alloc(h,ipg*128ull));TRY(dirent.alloc(h,F));
        auto set=[&](u32 off,u64 v){w32(sb.p+off,v);};
        auto wide=[&](u32 off,u64 v){w64(sb.p+off,v);};
        set(8,sblk);set(12,cblk);set(16,iblk);set(20,dblk);
        set(24,step);set(28,~(period-1));set(32,stamp);set(36,total);set(40,usable);set(44,groups);
        set(48,B);set(52,F);set(56,R);set(60,8);set(68,60);set(72,1u+~B);set(76,1u+~F);
        set(80,__builtin_ctz(B));set(84,__builtin_ctz(F));set(88,1);set(92,fan);
        set(96,__builtin_ctz(R));set(100,__builtin_ctz(F/512));
        // The 1376-byte on-disk superblock may span several fragments.
        set(104,align(1376,F));
        set(116,fan);set(120,B/128);set(124,F/512);set(136,1);
        set(144,stamp);set(148,salt);set(152,dblk);set(156,summary);set(160,cgbytes);
        set(132,sectors);set(168,sectors);set(172,sectors);
        set(176,groups);set(180,1);set(184,ipg);set(188,fpg);
        sb.p[211]=0x80;memcpy(sb.p+680,name,len(name));
        set(860,B);wide(872,total);wide(1000,super);
        wide(1072,stamp);wide(1080,total);wide(1088,usable);wide(1096,dblk);
        set(1196,16384);set(1200,64);set(1320,60);set(1324,2);
        wide(1328,u64(B)*(12+u64(fan)*(1+u64(fan)*(1+fan)))-1);
        wide(1336,B-1);wide(1344,F-1);set(1352,0x7c269d38u-stamp);
        set(1356,1);set(1360,1);set(1372,magic);
        set(1312,flags);
        if(vendor){
            set(60,5);wide(872,0);set(1352,0);
            if(vendor==netbsd&&B<65536){set(88,65536/B);set(1316,65536/B);}
        }
        TRY(folder_counts.alloc(h,u64(groups)*4));((u32*)folder_counts.p)[0]=1;
        for(u32 group=0;group<groups;group++){
            if(cancelled(h))return busy;
            u8*g=cg(group);w32(g+4,cg_magic);w32(g+8,stamp);w32(g+12,group);
            w16(g+16,1);w16(g+18,ipg);
            const u32 end=limit(group);
            w32(g+20,end);w32(g+84,168);w32(g+88,172);w32(g+92,174);
            w32(g+96,174+ipg/8);w32(g+100,174+ipg/8+ceildiv(fpg,8));
            if(vendor){
                w64(g+136,stamp);
                if(vendor==openbsd&&group+1==groups)w16(g+16,0);
                if(vendor==netbsd&&field(1316)){
                    const u32 start=align(r32(g+100),4),map=start+4*field(1316);
                    w32(g+104,start-4);w32(g+108,map);w32(g+112,end/R);
                    w32(g+100,map+ceildiv(fpg/R,8));
                }
            }
            auto map=avail(group);
            if(!group)*used()=7;
            else for(u32 i=0;i<skew(group)+sblk;i++)mark(map,i,true);
            const u32 first=group?skew(group)+dblk:root+1,bulk=align(first,8);
            if(first>=end)return full;
            for(u32 i=first;i<min(bulk,end);i++)mark(map,i,true);
            if(end>=bulk){
                memset(map+bulk/8,255,end/8-bulk/8);
                for(u32 i=end-end%8;i<end;i++)mark(map,i,true);
            }
        }
        u8*i=table.p+256;
        w16(i,0040755);w16(i+2,2);w64(i+8,512);
        w32(i+16,stamp);w32(i+24,stamp);w32(i+32,stamp);w32(i+40,root);
        w32(i+104,F/512);w32(i+108,salt);
        directory_record(dirent.p,2,".",12,4);
        // The SUJ consists of an ordinary fully allocated root file
        // with a protected inode. Its minimum size needs one indirect page.
        const u32 start=align(root+1,R),blocks=journal_bytes/B;
        Buffer pointers,blank;
        if(journalled()){
            if(blocks<=12||blocks>12+B/4||start+(blocks+1)*R>limit(0))return full;
            TRY(pointers.alloc(h,B));TRY(blank.alloc(h,B));
            directory_record(dirent.p+12,2,"..",12,4);
            directory_record(dirent.p+24,3,".sujournal",488,8);
            mark(used(),3,true);
            u8*p=table.p+384;
            w16(p,0100400);w16(p+2,1);w64(p+8,journal_bytes);
            w32(p+16,stamp);w32(p+24,stamp);w32(p+32,stamp);
            w32(p+100,journal_flags);w32(p+104,(blocks+1)*(B/512));w32(p+108,salt|1);
            for(u32 j=0;j<blocks;j++)
                w32(j<12?p+40+4*j:pointers.p+4*(j-12),start+j*R);
            w32(p+88,start+blocks*R);
            for(u32 f=0;f<(blocks+1)*R;f++)mark(avail(),start+f,false);
            wide(1208,stamp);w64(p+120,stamp);
        }else directory_record(dirent.p+12,2,"..",500,4);
        if(cancelled(h))return busy;
        // Invalidate superblocks first. Never repurpose the boot area.
        TRY(write(super,zero.p,super));
        for(u32 group=0;group<groups;group++)
            TRY(write((base(group)+sblk)*F,zero.p,super));
        TRY(flush());
        for(u32 group=0;group<groups;group++){
            if(cancelled(h))return busy;
            if(group==1)memset(table.p,0,table.size);
            TRY(write(ipos(group*ipg),table.p,table.size));
        }
        if(journalled()){
            for(u32 j=0;j<blocks;j++){
                if(cancelled(h))return busy;
                TRY(write(u64(start+j*R)*F,blank.p,B));
            }
            TRY(write(u64(start+blocks*R)*F,pointers.p,B));
        }
        TRY(write(u64(root)*F,dirent.p,F));
        TRY(counts());TRY(flush());
        if(vendor){
            // Only the formatter publishes the geometry copies. OpenBSD
            // keeps its original pre-mount flags and block field there.
            sb.p[209]=1;
            if(vendor==netbsd){
                for(u32 j=0;j<4;j++)set(192+j*4,r64(sb.p+1008+j*8));
            }else{sb.p[211]=0;set(860,0);}
            for(u32 group=0;group<groups;group++){
                if(cancelled(h))return busy;
                TRY(write((base(group)+sblk)*F,sb.p,super));
            }
            TRY(flush());sb.p[211]=0x80;set(860,B);
        }else TRY(publish(true,false));
        TRY(publish(true,true));
        Volume fresh(h);return fresh.open();
    }
    void directory_record(u8*p,u32 ino,const char*name,u32 bytes,u8 type){
        auto n=len(name);memset(p,0,bytes);w32(p,ino);w16(p+4,bytes);
        if(!typed_names())w16(p+6,n);
        else{p[6]=type;p[7]=n;}
        memcpy(p+8,name,n);
    }
    // A whole block contributes to nbfree only. Partial fragments also
    // carry a histogram of maximal free runs inside each block.
    struct Totals {u32 numbers[4]{};u32 runs[9]{};};
    Buffer folder_counts;
    int count_directories(const u8*inodes){
        TRY(folder_counts.alloc(h,u64(groups)*4));
        for(u32 i=2;i<slots();i++)
            if(allocated(i)&&(r16(inodes+128ull*i)&0170000)==0040000)
                ++((u32*)folder_counts.p)[i/ipg];
        return ok;
    }
    Totals count(u32 g)const{
        Totals t;t.numbers[0]=folder_counts.p?((const u32*)folder_counts.p)[g]:1;
        t.numbers[2]=ipg-set_bits(used(g),ipg);
        const auto map=avail(g);
        const u32 end=limit(g);
        for(u32 first=0;first<end;first+=R){
            if(first%64==0&&end-first>=64&&r64(map+first/8)==UINT64_MAX){
                t.numbers[1]+=64/R;first+=64-R;continue;
            }
            const u32 mask=(1u<<R)-1;
            if(end-first>=R&&((map[first/8]>>(first%8))&mask)==mask){++t.numbers[1];continue;}
            u32 n=0;
            // A partial block at the end of a cylinder group has no
            // corresponding complete-block bit. Count its fragments only.
            for(u32 i=0;i<R&&i<end-first;i++){
                if(bit(map,first+i)){++n;++t.numbers[3];}
                else if(n){++t.runs[n];n=0;}
            }
            if(n)++t.runs[n];
        }
        return t;
    }
    // Free clusters are complete filesystem blocks. The last histogram
    // bucket counts all contiguous runs at least that long.
    int clusters(u32 g,bool update)const{
        if(classic)return rotations(g,update);
        u32 maximum=field(1316);if(!maximum)return ok;
        u8*p=cg(g),*map=p+r32(p+108),*sums=p+r32(p+104);
        const u32 blocks=limit(g)/R,mask=(1u<<R)-1;
        u32 run=0,hist[65]{};
        for(u32 j=0;j<blocks;++j){
            const u32 f=j*R;
            bool free=((avail(g)[f/8]>>(f%8))&mask)==mask;
            if(update)mark(map,j,free);
            else if(bit(map,j)!=free)return corrupt;
            if(free)++run;
            else if(run){++hist[min(run,maximum)];run=0;}
        }
        if(run)++hist[min(run,maximum)];
        for(u32 j=1;j<=maximum;j++){
            if(update)w32(sums+4*j,hist[j]);
            else if(r32(sums+4*j)!=hist[j])return corrupt;
        }
        return ok;
    }
    int counts(Buffer*destination=nullptr){
        Buffer storage;Buffer&summary=destination?*destination:storage;
        TRY(summary.alloc(h,field(156)));
        u32 all[4]{};
        for(u32 g=0;g<groups;g++){
            auto t=count(g);
            for(u32 j=0;j<4;j++){
                w32(cg(g)+24+j*4,t.numbers[j]);all[j]+=t.numbers[j];
            }
            for(u32 i=1;i<R;i++)w32(cg(g)+52+4*i,t.runs[i]);
            // NetBSD no longer updates the old per-cylinder rotational
            // counts on a live mount. Leave those original bytes alone
            // while repairing the current summary fields.
            if(!classic&&!(vendor==netbsd&&dirty)&&(vendor==netbsd||!field(1316))){
                w32(cg(g)+168,t.numbers[1]);w16(cg(g)+172,t.numbers[1]);
            }
            TRY(clusters(g,true));
            memcpy(summary.p+16*g,cg(g)+24,16);
            if(!destination)TRY(write((base(g)+cblk)*F,cg(g),cgbytes));
        }
        for(u32 j=0;j<4;j++){
            if(vendor!=netbsd)w32(sb.p+192+j*4,all[j]);
            if(!classic)w64(sb.p+1008+j*8,all[j]);
        }
        info.free_bytes=(u64(all[1])*R+all[3])*F;
        return destination?ok:write(u64(summary_at())*F,summary.p,summary.size);
    }
    int publish(bool clean,bool primary,u64 restore_epoch=0){
        // The clean, offline writer has no kernel dependency queue.
        // Invalidate the previous mount epoch before changing references.
        // FreeBSD will activate its journal again on the next clean mount.
        if(!clean&&primary&&journalled()){
            u64 epoch=restore_epoch?restore_epoch:now(h)/1000000000;
            if(!epoch)epoch=r64(sb.p+1208);
            if(epoch>INT64_MAX||(!restore_epoch&&epoch==INT64_MAX))return unsupported;
            w64(sb.p+1208,epoch+(!restore_epoch&&epoch==journal_epoch));
        }
        if(classic){
            // Preserve the original superblock format, including the
            // unused clean byte, rotational tables and mount name.
            if(clean&&primary){
                const auto ns=now(h);if(h.realtime_ns&&clock_fits(ns))w32(sb.p+32,ns/1000000000);
                TRY(write(super,sb.p,super));
            }
            return flush();
        }
        // Never advertise a clean FreeBSD unmount while a zero-link
        // inode still has a live descriptor. Berkeley has no such flag.
        sb.p[209]=clean&&!held_unlinked;
        if(vendor){
            // Both kernels keep the original geometry copies. Offset 992
            // is not FreeBSD fs_sblockactualloc on either layout.
            if(primary)TRY(write(super,sb.p,super));
            return flush();
        }
        for(u32 g=primary?1u:groups;g-->0;){
            const u64 pos=primary?super:(base(g)+sblk)*F;
            w64(sb.p+992,pos);TRY(write(pos,sb.p,super));
        }
        w64(sb.p+992,super);
        return flush();
    }
    u32 fragments(u64 size,u64 b)const{
        if(u64(b)*B>=size)return 0;
        return b>=12?R:ceildiv(min(B,size-u64(b)*B),F);
    }
    int table(Buffer&buf)const{
        TRY(buf.alloc(h,slots()*128ull,false));
        for(u32 g=0;g<groups;g++)
            TRY(read(ipos(g*ipg),buf.p+g*ipg*128ull,ipg*128ull));
        return ok;
    }
    // Keep a dense temporary map. Group boundaries may split a byte.
    void gather(u8*out)const{
        if(groups==1||fpg%8==0){
            for(u32 g=0;g<groups;g++)memcpy(out+u64(g)*(fpg/8),avail(g),ceildiv(limit(g),8));
            return;
        }
        if(total%8)out[total/8]=0;
        for(u32 i=0;i<total;++i)mark(out,i,isfree(i));
    }
    void scatter(const u8*map){
        if(groups==1||fpg%8==0){
            for(u32 g=0;g<groups;g++)memcpy(avail(g),map+u64(g)*(fpg/8),ceildiv(limit(g),8));
            return;
        }
        for(u32 i=0;i<total;++i)mark(avail(i/fpg),i%fpg,bit(map,i));
    }
    // One leaf callback for allocated ranges, one postorder callback for
    // each indirect block. Missing subtrees cost a single pointer lookup.
    template<class Leaf,class Index>
    int allocated_tree(u8*inode,u64 bytes,Leaf leaf,Index index,bool retry=false)const{
        const u64 fan=B/4,n=ceildiv(bytes,B);
        if(bytes>(classic?u64(INT32_MAX):r64(sb.p+1328))||n>12+fan+fan*fan+fan*fan*fan)return corrupt;
        auto branch=[&](auto&self,u8*ptr,u64 start,u64 span,unsigned level)->int{
            const u32 at=r32(ptr);
            if(!at)return ok;
            if(start>=n)return corrupt;
            if(!level)return leaf(ptr,start);
            // During a cold restore the new maps can already mark the
            // saved image free. In that one case require an aligned,
            // bounded address here and prove disjoint ownership in the
            // caller against the fully reconstructed destination.
            if(retry){if(at%R||at>total-R)return corrupt;}
            else TRY(valid(at,R));
            Buffer block;TRY(block.alloc(h,B,false));TRY(read(u64(at)*F,block.p,B));
            const u64 step=span/fan;
            for(u32 i=0;i<fan;i++){
                if(!r32(block.p+4*i))continue;
                TRY(self(self,block.p+4*i,start+i*step,step,level-1));
            }
            return index(ptr,block.p);
        };
        for(u32 i=0;i<12;i++)TRY(branch(branch,inode+40+i*4,i,1,0));
        u64 pos=12,span=fan;
        for(u32 level=1;level<=3;level++,pos+=span,span*=fan)
            TRY(branch(branch,inode+84+4*level,pos,span,level));
        return ok;
    }
#include "suj.hpp"
    Buffer rebuilt,verified_groups,verified_summary,verified_inodes;
    // Verify the two copies of each group total, the fragment histogram
    // and the rotational tables against the maps currently in memory.
    int accounting(const u8*summary,u32 (&all)[4],bool&stale)const{
        for(u32 g=0;g<groups;g++){
            const auto t=count(g);
            for(u32 i=0;i<4;i++){
                const auto v=t.numbers[i];all[i]+=v;
                if(v!=r32(summary+16*g+4*i)||v!=r32(cg(g)+24+4*i))stale=true;
            }
            for(u32 i=1;i<R;i++)if(t.runs[i]!=r32(cg(g)+52+4*i))stale=true;
            const int rc=clusters(g,false);
            if(rc==corrupt&&classic)stale=true;
            else if(rc)return rc;
        }
        return ok;
    }
    // On a fixed-group volume, reconstruct the inode and fragment maps
    // in a scratch copy. The observed bytes remain available for the
    // comparison and for a second independent walk at repair time.
    int phase5(const u8*observed,const Buffer&claims,const Buffer&summary,bool rebuild,bool adjust){
        scatter(claims.p);
        bool maps=false,inode_change=false;
        for(u32 g=0;g<groups;g++){
            const auto old=observed+u64(g)*cgbytes;
            inode_change|=!same(used(g),old+724,ipg/8);
            maps|=!same(avail(g),old+984,ceildiv(limit(g),8));
        }
        bool stale=false;
        u32 all[4]{};
        TRY(accounting(summary.p,all,stale));
        bool primary=false;
        for(u32 i=0;i<4;i++)primary|=all[i]!=field(192+4*i);
        // Never combine a count correction with an inference about which
        // storage or inodes are live. Every map and total must agree.
        if(adjust&&(maps||inode_change||stale||primary))return corrupt;
        if(!adjust&&!maps&&!inode_change&&!stale&&!primary)return rebuild?corrupt:ok;
        // If a map differs, the independent summaries must corroborate
        // the reconstruction. The sole exception is a staged relocation:
        // the old and new ranges are both reserved, group accounting
        // still describes the disk, and the primary counts one copy.
        if((maps||inode_change)&&(stale||primary)){
            // Moving a partial block can convert one full free block
            // into R free fragments or the reverse. Compare total space.
            if(inode_change||field(192)!=all[0]||field(200)!=all[2]||
               u64(field(196))*R+field(204)!=u64(all[1])*R+all[3])return corrupt;
            memcpy(cgs.p,observed,cgs.size);
            u32 disk[4]{};bool mismatch=false;
            TRY(accounting(summary.p,disk,mismatch));
            if(mismatch||u64(disk[1])*R+disk[3]>=u64(all[1])*R+all[3])return corrupt;
            for(u32 j=0;j<total;++j)if(isfree(j)&&!bit(claims.p,j))return corrupt;
            scatter(claims.p);
        }
        if(rebuild){
            if(verified_groups.size!=cgs.size||!same(verified_groups.p,cgs.p,cgs.size)||
               verified_summary.size!=summary.size||!same(verified_summary.p,summary.p,summary.size))return corrupt;
        }else{
            TRY(verified_groups.alloc(h,cgs.size,false));memcpy(verified_groups.p,cgs.p,cgs.size);
            TRY(verified_summary.alloc(h,summary.size,false));memcpy(verified_summary.p,summary.p,summary.size);
            dirty=true;
        }
        return ok;
    }
    // Reconstruct ownership from the directory, inode allocation and
    // all data and indirect addresses. Never silently resolve duplicates.
#include "growth.hpp"
    int audit(bool rebuild,bool saved_view=false,bool opening_original=false,bool prior_restore=false){
        if(!editable())return unsupported;
        if(!classic||(!opening_original&&!rebuild))
            return audit_tree(rebuild,saved_view,prior_restore,nullptr);
        Buffer scratch;TRY(scratch.alloc(h,cgs.size,false));
        auto observed=cgs.p;
        memcpy(scratch.p,observed,cgs.size);cgs.p=scratch.p;
        const int rc=audit_tree(rebuild,saved_view,prior_restore,observed);
        cgs.p=observed;
        return rc;
    }
    int audit_tree(bool rebuild,bool saved_view,bool prior_restore,const u8*observed){
        Buffer inodes,claims,links,queue,parents,names,buckets;
        TRY(table(inodes));TRY(links.alloc(h,u64(slots())*4));TRY(queue.alloc(h,u64(slots())*4));TRY(parents.alloc(h,u64(slots())*4));
        if(observed){
            if(rebuild&&verified_inodes.p&&
               (verified_inodes.size!=inodes.size||!same(verified_inodes.p,inodes.p,inodes.size)))return corrupt;
            // Treat no fragment as free during this walk. Bounds, block
            // alignment, protected areas, duplicate ownership, directory
            // reachability, link counts and sector totals are still checked.
            for(u32 g=0;g<groups;g++){
                memset(avail(g),0,ceildiv(limit(g),8));
                for(u32 k=0;k<ipg;k++){
                    const u32 ino=g*ipg+k;
                    mark(used(g),k,ino<2||r16(inodes.p+128ull*ino)!=0);
                }
            }
        }
        if((*used()&7)!=7)return corrupt;
        auto refs=(u32*)links.p,order=(u32*)queue.p,up=(u32*)parents.p;
        TRY(claims.alloc(h,ceildiv(total,8),false));
        memset(claims.p,255,claims.size);
        for(u32 g=0;g<groups;g++){
            for(u32 i=g?sblk:0;i<group_data(g);i++)mark(claims.p,base(g)+i,false);
        }
        for(u32 i=total;i<claims.size*8;++i)mark(claims.p,i,false);
        auto claim=[&](u32 f,u32 count){
            TRY(valid(f,count));
            for(u32 i=0;i<count;i++){
                if(!bit(claims.p,f+i))return corrupt;
                mark(claims.p,f+i,false);
            }
            return ok;
        };
        // Traverse every directory exactly once. Count each name of a
        // hard-linked inode, but account for its storage just once.
        journal=0;shared_snapshot=false;
        u32 lost=0,detached=0;
        Forest tree;
        u32 tail=1;order[0]=2;refs[2]=2;up[2]=2;
        for(u32 head=0;head<tail;head++){
            u32 d=order[head];
            Node folder;TRY(node(d,"/",folder));
            if(folder.type!=dir||!folder.size||folder.size>max_directory)return corrupt;
            // A sparse directory's length is not a useful estimate of
            // live entries. Double the index only at half occupancy.
            u32 count=0,used_names=0,capacity=16;
            TRY(buckets.alloc(h,u64(capacity)*4));
            auto hash_name=[](const char*name){
                u32 hash=2166136261u;
                for(auto p=name;*p;++p)hash=(hash^u8(*p))*16777619u;
                return hash;
            };
            TRY(entries(folder,[&](u32 i,const char*name){
                if(d==2&&journalled()&&equal(name,".sujournal"))journal=i;
                if(observed&&d==2&&equal(name,"lost+found"))lost=i;
                if(used_names==capacity/2){
                    capacity*=2;
                    TRY(buckets.alloc(h,u64(capacity)*4));
                    auto next=(u32*)buckets.p;
                    for(u32 off=0;off<count;){
                        const auto key=(const char*)names.p+off;
                        u32 j=hash_name(key)&(capacity-1);
                        while(next[j])j=(j+1)&(capacity-1);
                        next[j]=off+1;off+=len(key)+1;
                    }
                }
                auto indices=(u32*)buckets.p;
                u32 k=hash_name(name)&(capacity-1);
                while(indices[k]){
                    if(equal((const char*)names.p+indices[k]-1,name))return corrupt;
                    k=(k+1)&(capacity-1);
                }
                const u32 size=len(name)+1;
                if(count+size>folder.size)return corrupt;
                TRY(names.reserve(h,count+size,folder.size));
                ++used_names;indices[k]=count+1;
                memcpy(names.p+count,name,size);count+=size;
                if((r16(inodes.p+i*128ull)&0170000)==0040000){
                    if(refs[i]||tail==slots())return corrupt;
                    up[i]=d;order[tail++]=i;refs[i]=2;++refs[d];
                }else if(++refs[i]>65500)return corrupt;
                return ok;
            },inodes.p,up[d]));
            if(observed&&head+1==tail&&!tree.count)
                TRY(disconnected_trees(inodes.p,refs,up,lost,tree,order,tail));
        }
        for(u32 k=0;k<tree.count;k++)order[detached++]=tree.trees()[k].root;
        if(journalled()&&!journal)return corrupt;
        for(u32 off=1116;!classic&&off<1196&&field(off);off+=4)
            if(!allocated(field(off))||refs[field(off)]!=1)return corrupt;
        const bool resizing=rebuild&&growth_pending();
        if(resizing&&journalled()&&(!r64(sb.p+1208)||r64(sb.p+1208)==r64(inodes.p+128ull*journal+120)))return corrupt;
        const bool replay=rebuild&&dirty&&journalled()&&!resizing;
        const bool soft=rebuild&&dirty&&!resizing&&!classic&&!journalled()&&(field(1312)&softdep);
        Replay proof;bool correcting=false;
        // Save the full observed inode table only when a discrepancy is
        // found. A second walk must reproduce both the input and output.
        auto adjust_counts=[&](){
            if(!correcting&&!rebuild){
                TRY(verified_inodes.alloc(h,inodes.size,false));
                memcpy(verified_inodes.p,inodes.p,inodes.size);
            }
            correcting=true;return ok;
        };
        if(replay){
            TRY(scan_journal(proof,inodes.p));
            TRY(find_orphans(proof,inodes.p,refs));
            shrinks.reset();
        }else if(soft)TRY(pending_inodes(inodes.p,refs,proof));
        TRY(count_directories(inodes.p));
        for(u32 i=2;i<slots();i++){
            const bool orphan=(replay||soft)&&orphans.p&&bit(orphans.p,i);
            u8*p=inodes.p+i*128ull;
            if(observed&&allocated(i)&&!refs[i]){
                // Examine files only after accounting for all names in
                // all detached subtrees, including cross-tree hard links.
                const u32 mode=r16(p)&0170000;
                const bool device=mode==0020000||mode==0060000;
                const bool special=device||mode==0140000;
                if(!lost||(!special&&mode!=0100000&&mode!=0120000)||r16(p+2)!=1)return corrupt;
                if(!r64(p+8)){
                    if(mode==0120000||r32(p+104))return corrupt;
                    // The first word of a device is its native dev_t.
                    for(u32 j=device?44:40;j<100;j+=4)if(r32(p+j))return corrupt;
                }else if(special)return corrupt;
                order[detached++]=i;refs[i]=1;
            }
            if(soft&&orphan&&i==proof.cleared_dir)continue;
            const bool held_here=held_unlinked&&!refs[i]&&held_without_name(i);
            if(held_here){
                const auto kind=r16(p)&0170000;
                if(r16(p+2)||(kind!=0100000&&kind!=0040000))return corrupt;
                if(kind==0040000&&(r64(p+8)||r32(p+104)))return corrupt;
                for(auto f=opened;f;f=f->next)if(f->ino==i&&
                    (!f->unlinked||f->directory!=(kind==0040000)))return corrupt;
            }
            if(allocated(i)!=bool(refs[i]||orphan||held_here))return corrupt;
            if(!allocated(i)){if(r16(p))return unsupported;continue;}
            if(observed&&r16(p+2)!=refs[i]){
                if(!refs[i]||refs[i]>32767||r16(p+2)>32767)return corrupt;
                TRY(adjust_counts());w16(p+2,refs[i]);
            }else if(replay&&r16(p+2)!=refs[i]){
                TRY(reconcile_refs(proof,i,p,refs[i]));correcting=true;
            }else if(soft&&r16(p+2)!=refs[i]){
                // A link increment can be durable before its name. A
                // link deficit violates that ordering and needs fsck.
                if(!refs[i]||r16(p+2)<refs[i]||r16(p+2)>65500)return corrupt;
                w16(p+2,refs[i]);correcting=true;
            }
            const u32 type=r16(p)&0170000;
            const u32 flags=r32(p+100);
            if(vendor&&(flags||r32(p+4)||r64(p+120)))return unsupported;
            if(classic){
                if(flags||r64(p+8)>INT32_MAX||type==0010000||r16(p+2)>32767)return unsupported;
            }else if((type!=0040000&&!orphan&&r32(p+4))||(flags&~known_flags))return unsupported;
            const bool snapshot=flags&snapshot_flag;
            if(snapshot!=has_snapshot(i))return corrupt;
            if(snapshot&&(type!=0100000||r64(p+8)%B||r64(p+8)<(ceildiv(total,R)+1)*B))return corrupt;
            if(i==journal)journal_epoch=r64(p+120);
            if(i==journal&&(type!=0100000||refs[i]!=1||
               (saved_view?r64(p+8)!=0:r64(p+8)<journal_bytes)||
               r64(p+8)%B||(flags&0x120000)!=0x120000))return corrupt;
            // Device nodes store the device number in di_db[0]. It is
            // not a fragment address. FIFOs and sockets have no data.
            if(type==0010000||type==0020000||type==0060000||type==0140000){
                if(r64(p+8)||r32(p+104))return corrupt;
                for(u32 k=(type==0020000||type==0060000)?44:40;k<100;k+=4)
                    if(r32(p+k))return corrupt;
                if(r16(p+2)!=refs[i])return corrupt;
                continue;
            }
            if(r16(p+2)!=refs[i])return corrupt;
            if(type==0120000){
                if(!r64(p+8)||r64(p+8)>=1024)return unsupported;
                if(short_link(r64(p+8))){
                    if(r32(p+104))return corrupt;
                    continue;
                }
            }else if(type!=0100000&&type!=0040000)return unsupported;
            const u64 bytes=r64(p+8);u64 units=0,leaves=0,last=0;
            TRY(allocated_tree(inodes.p+i*128ull,bytes,[&](u8*ptr,u64 j){
                if(snapshot&&r32(ptr)<=2){
                    if(j>=ceildiv(total,R))return corrupt;
                    ++leaves;return ok;
                }
                const u32 cnt=fragments(bytes,j);TRY(claim(r32(ptr),cnt));
                units+=cnt;++leaves;last=j;return ok;
            },[&](u8*ptr,u8*){
                TRY(claim(r32(ptr),R));units+=R;return ok;
            }));
            const u64 accounted=units*(F/512),recorded=r32(p+104);
            if(observed&&accounted!=recorded){
                if(accounted>INT32_MAX)return corrupt;
                TRY(adjust_counts());w32(p+104,accounted);
            }else if(accounted!=recorded&&replay&&i==2&&type==0040000&&!flags){
                TRY(journal_root_count(p,accounted,recorded));
                w32(p+104,accounted);correcting=true;
            }else if(accounted!=recorded){
                // Soft updates can write di_blocks before or after the
                // corresponding pointer. Limit adjustments to journalled
                // activity for this inode, after verifying its whole tree.
                if(!replay||type!=0100000||flags||accounted>UINT32_MAX||recorded%(F/512))return corrupt;
                const auto&ev=proof.entry(i);
                const bool fresh=ev.adds&&!ev.before&&!bytes&&!units&&recorded<=B/512;
                const u64 delta=max(accounted,recorded)-min(accounted,recorded);
                if(!fresh&&delta>u64(ev.changed_frags)*(F/512))return corrupt;
                w32(p+104,accounted);correcting=true;
            }
            if(replay&&!orphan&&proof.entry(i).shrink&&proof.entry(i).shrink-1<bytes){
                if(type!=0100000||flags||i==journal||!refs[i])return unsupported;
                // Some tail pointers may already have been removed.
                // fsck_ffs caps the new EOF at the last remaining data
                // block below the requested boundary, without allocating
                // a hole. Revisit sparse trees only if the cutoff precedes
                // the final live block.
                const u64 requested=proof.entry(i).shrink-1;
                if(last*B>=requested&&requested){
                    last=0;
                    TRY(allocated_tree(p,bytes,[&](u8*,u64 j){
                        if(j*B<requested)last=j;
                        return ok;
                    },[](u8*,u8*){return ok;}));
                }
                if(!shrinks.p)TRY(shrinks.alloc(h,u64(slots())*sizeof(u64)));
                ((u64*)shrinks.p)[i]=min(requested,(last+1)*B)+1;
                correcting=true;
            }
            if((type!=0100000||i==journal)&&leaves!=ceildiv(bytes,B))return corrupt;
            if(snapshot){
                shared_snapshot|=leaves!=ceildiv(bytes,B);
                u32 tail=0;TRY(pointer(p,ceildiv(total,R),tail));
                if(tail<=2)return corrupt;
                u8 header[8];TRY(read(u64(tail)*F,header,8));
                if(!r64(header)||r64(header)>(bytes-align(u64(total)*F,B))/8)return corrupt;
            }
        }
        Buffer backup;TRY(backup.alloc(h,super,false));
        for(u32 g=0;g<groups;g++){
            const u64 pos=(base(g)+sblk)*F;
            TRY(read(pos,backup.p,super));
            if(classic){
                // Original Berkeley backups describe the mkfs geometry.
                // Free-space totals and the time on the primary can age.
                if(!agrees(backup.p,early_geometry(sb.p,be)&&old_positions(sb.p+1320)))return corrupt;
                continue;
            }
            if(vendor){
                // Original alternates predate the first kernel mount.
                // Exclude only time, counters, mount path, in-core pointer
                // slots and the old OpenBSD feature/max-block fields.
                if(backup.p[209]!=1||backup.p[211]!=(vendor==netbsd?0x80:0)||
                   (vendor==openbsd&&(r32(backup.p+860)||r32(backup.p+1308))))return corrupt;
                for(u32 k=0;k<1376;k++){
                    if((k>=32&&k<36)||(k>=192&&k<208)||(k>=212&&k<680)||(rebuild&&dirty&&k==209)||
                       (k>=824&&k<848)||(k>=1008&&k<1040)||(k>=1072&&k<1080)||
                       (vendor==openbsd&&(k==211||(k>=860&&k<864)||(k>=1308&&k<1312))))continue;
                    if(sb.p[k]!=backup.p[k])return corrupt;
                }
                continue;
            }
            // FreeBSD newfs writes one final copy of the primary at
            // SBLOCK_UFS2 for 64 KiB UFS1. It retains the primary's
            // fs_sblockactualloc and may carry an in-core fs_si value.
            const bool primary_copy=!g&&B==65536&&pos==65536&&r64(backup.p+992)==super;
            if(backup.p[209]>1||(!primary_copy&&r64(backup.p+992)!=pos)||r64(sb.p+992)!=super)return corrupt;
            const bool growing=resizing&&r32(backup.p+36)!=total&&older_shape(backup.p,g);
            if(!g&&prior_group.p&&!growing)return corrupt;
            // Only age-dependent fields and the copy's own address may differ.
            for(u32 k=0;k<1376;k++){
                auto inside=[&](u32 lo,u32 end){return k>=lo&&k<end;};
                if(resizing&&inside(1312,1316)&&r32(backup.p+1312)==(field(1312)&~needs_fsck))continue;
                if(growing&&(inside(36,48)||inside(152,160)||inside(176,180)||inside(872,880)||inside(1080,1104)))continue;
                if((primary_copy&&inside(848,856))||(prior_restore&&k==209))continue;
                if((replay||soft)&&inside(1104,1116))continue;
                if(replay&&inside(1216,1220))continue;
                if(inside(32,36)||inside(192,208)||(rebuild&&(k==209||inside(680,712)))||
                   inside(212,680)||inside(888,896)||inside(992,1000)||inside(1008,1040)||
                   inside(1072,1080)||inside(1116,1196)||inside(1208,1216)||inside(1352,1356))continue;
                if(inside(1312,1316)&&alternate_features(backup.p))continue;
                // Only recognised tunable values may vary independently.
                if(backup.p[k]!=sb.p[k]&&!tune_difference(k,backup.p))return corrupt;
            }
        }
        if(rebuild&&!classic){
            if(vendor){
                // The dirty flag permits rebuilding accounting only.
                // Never infer a free, a new owner or an unrecorded link.
                Buffer current;TRY(current.alloc(h,claims.size));gather(current.p);
                if(!same(current.p,claims.p,claims.size)||correcting||detached||resizing||
                   replay||soft||orphans.p||shrinks.p)return corrupt;
            }
            if(resizing){
                // An older alternate proves exactly how much of the
                // expanded summary was still marked free before group
                // zero was published. The inode audit above has excluded
                // every live reference to these fragments.
                Buffer current;TRY(current.alloc(h,claims.size));gather(current.p);
                if(prior_end){
                    const u32 previous=align(16ull*ceildiv(prior_end,fpg),F)/F;
                    if(!prior_summary||previous>field(156)/F)return corrupt;
                    if(prior_summary==summary_at()){
                        for(u32 j=previous;j<field(156)/F;j++)mark(current.p,prior_summary+j,false);
                    }else{
                        if(summary_at()<prior_end){
                            // Only an occupied suffix can justify an alternate
                            // old group. Recover the old free-space choice
                            // independently of the partially published maps.
                            const u32 dest=summary_at(),size=field(156);
                            bool clear=summary_layout(prior_summary,size,prior_end);
                            for(u32 j=previous;clear&&j<size/F;j++)
                                clear=bit(claims.p,prior_summary+j);
                            if(clear)return corrupt;
                            const bool unclaimed=bit(current.p,dest);
                            for(u32 j=0;j<size/F;j++){
                                if(bit(current.p,dest+j)!=unclaimed)return corrupt;
                                mark(current.p,dest+j,false);
                                mark(claims.p,dest+j,true);
                            }
                            const auto chosen=spare_summary(prior_summary,size,prior_end,claims.p);
                            for(u32 j=0;j<size/F;j++)mark(claims.p,dest+j,false);
                            if(chosen!=dest)return corrupt;
                        }
                        // The joining maps can still reserve the old copy.
                        // Require the entire old extent to be unreferenced
                        // and uniformly claimed or uniformly released.
                        const bool state=bit(current.p,prior_summary);
                        for(u32 j=0;j<previous;j++){
                            const auto f=prior_summary+j;
                            if(!bit(claims.p,f)||bit(current.p,f)!=state)return corrupt;
                            mark(current.p,f,true);
                        }
                    }
                }
                Buffer saved;TRY(saved.alloc(h,current.size));gather(saved.p);
                Buffer staged_summary;
                if(prior_end&&prior_summary!=summary_at()&&summary_at()<prior_end){
                    TRY(staged_summary.alloc(h,field(156),false));
                    TRY(read(u64(summary_at())*F,staged_summary.p,staged_summary.size));
                }
                auto totals_match=[&](){
                    bool match=true;
                    scatter(current.p);u32 totals[4]{};
                    for(u32 g=0;g<groups;g++){
                        auto t=count(g);for(u32 i=0;i<4;i++){
                            totals[i]+=t.numbers[i];
                            if(staged_summary.p&&r32(staged_summary.p+16*g+4*i)!=t.numbers[i])match=false;
                        }
                    }
                    scatter(saved.p);if(!match)return false;
                    for(u32 i=0;i<4;i++)
                        if(totals[i]!=field(192+i*4)||totals[i]!=r64(sb.p+1008+i*8))return false;
                    return true;
                };
                if(!same(current.p,claims.p,claims.size)||!totals_match()){
                    bool moving=false;TRY(verify_summary_move(inodes.p,claims.p,current.p,moving));
                    if(!moving||!totals_match())return corrupt;
                }
            }
            if(replay||soft){
                if(replay)TRY(detached_trees(proof,claims.p));
                if((proof.cleared_dir||proof.counters_only)&&correcting)return corrupt;
                if(!proof.counters_only)TRY(reclaim_orphans(inodes.p,claims.p,proof));
                if(orphans.p){TRY(count_directories(inodes.p));correcting=true;}
                u64 pending=0;u32 last=0;
                for(u32 j=0;j<total;j++)if(isfree(j)!=bit(claims.p,j)){
                    last=j;
                    if(isfree(j)||(replay&&!bit(proof.blocks.p,j)))return corrupt;
                    pending+=F/512;
                }
                // Without a journal require exact accounting for all
                // outstanding frees, including detached inode storage.
                if(soft&&(proof.cleared_dir||proof.counters_only)){
                    TRY(resume_rmdir(proof,inodes.p,refs,claims.p,pending,last));
                }else if(soft&&pending!=r64(sb.p+1104))return corrupt;
                corrections.reset();
                if(correcting){
                    corrections.owner=&h;corrections.p=inodes.p;corrections.size=inodes.size;inodes.p=nullptr;
                }
            }
            TRY(rebuilt.alloc(h,claims.size,false));memcpy(rebuilt.p,claims.p,claims.size);
            return ok;
        }
        Buffer summary;TRY(summary.alloc(h,field(156),false));
        TRY(read(u64(summary_at())*F,summary.p,summary.size));
        if(observed){
            if(detached&&correcting)return corrupt;
            TRY(phase5(observed,claims,summary,rebuild,correcting||detached));
            if(detached)return reconnect(lost,order,detached,inodes,rebuild,tree);
            if(rebuild&&lost_count)return corrupt;
            if(rebuild){
                if(correcting!=bool(verified_inodes.p))return corrupt;
                if(correcting&&(corrections.size!=inodes.size||
                   !same(corrections.p,inodes.p,inodes.size)))return corrupt;
            }else if(correcting){
                corrections.owner=&h;corrections.p=inodes.p;corrections.size=inodes.size;inodes.p=nullptr;
            }
            return ok;
        }
        Buffer current;TRY(current.alloc(h,claims.size));gather(current.p);
        if(!same(current.p,claims.p,claims.size))return corrupt;
        u32 all[4]{};bool stale=false;TRY(accounting(summary.p,all,stale));
        for(u32 i=0;i<4;i++)
            if((vendor!=netbsd&&all[i]!=field(192+4*i))||(!classic&&all[i]!=r64(sb.p+1008+8*i)))stale=true;
        return stale?corrupt:ok;
    }
    int check(){
        // A fresh mount cannot know which zero-link inodes this lease
        // holds. Recheck all references and block claims with its pins.
        if(held_unlinked)return audit(false);
        Host ro=h;ro.capabilities=(h.capabilities&~(IFS_FS_HOST_DURABLE|IFS_FS_HOST_DISCARD))|IFS_FS_HOST_READ_ONLY;
        ro.write_at=nullptr;ro.flush=nullptr;ro.discard=nullptr;
        Volume image(ro);if(alternate_view)return image.open_alternate();
        TRY(image.open());return image.audit(false);
    }
    // FreeBSD 14.5 ffs_oldfscompat_inode_read treats unsigned UFS1
    // seconds beyond the current time as possible signed legacy dates.
    // Run only on explicit request with a clock, after structural checks.
    // In particular, an ordinary open must not reinterpret a future date.
    int compatibility_times(bool repair,u64&number){
        if(classic||!h.realtime_ns)return unsupported;
        const u64 seconds=now(h)/1000000000;
        if(!seconds||seconds>UINT32_MAX)return unsupported;
        if(dirty||plan_id||cancelled(h))return busy;
        TRY(check());TRY(verify(super,sb.p,super));
        for(u32 g=0;g<groups;g++)TRY(verify((base(g)+cblk)*F,cg(g),cgbytes));
        Stage stage;
        if(repair)TRY(prepare(stage));else TRY(table(stage.table));
        u64 changes=0;
        for(u32 i=2;i<slots();i++){
            if(!(i%256)&&cancelled(h))return busy;
            if(!allocated(i))continue;
            auto p=stage.table.p+128ull*i;
            bool changed=false;
            for(u32 at=16;at<=32;at+=8){
                if(r32(p+at+4)>=1000000000)return corrupt;
                if(r32(p+at)>seconds){w32(p+at,seconds);changed=true;}
            }
            if(!changed)continue;
            if(repair&&(i==journal||quota_inode(i)||(r32(p+100)&(immutable|append_only|snapshot_flag))))
                return denied;
            w32(p+32,seconds);changes++;
        }
        if(!changes)return ok;
        if(!repair){number=changes;return corrupt;}
        TRY(commit(stage,false));TRY(check());number=changes;return ok;
    }
    // A pending free can touch inode sectors, allocation maps, group
    // summaries and both superblocks. Stage the entire repair while the
    // exclusive host is present. Even a reported partial write needs its
    // own preimage. Keep the original dirty marker until rollback ends.
    int recover_pending(u64&number,bool explicit_repair){
        Trial changes;
        auto view=changes.shadow(h);
        if(vendor){
            view.options_format_id="ufs1";
            view.options_data=vendor==netbsd?"netbsd":"openbsd";
            view.options_bytes=vendor==netbsd?6:7;
        }
        Volume plan(view);
        TRY(plan.open());
        auto unchanged=[](const Buffer&a,const Buffer&b){
            return a.size==b.size&&(!a.size||same(a.p,b.p,a.size));
        };
        if(!plan.dirty||plan.classic||plan.vendor!=vendor||plan.journalled()!=journalled()||
           journal!=plan.journal||journal_epoch!=plan.journal_epoch||
           !unchanged(sb,plan.sb)||!unchanged(cgs,plan.cgs)||!unchanged(orphans,plan.orphans)||
           !unchanged(corrections,plan.corrections)||!unchanged(rebuilt,plan.rebuilt))return corrupt;
        u64 count=0;
        const int rc=plan.recover(count,explicit_repair,true);
        if(rc)return changes.error?changes.error:rc;
        if(!count||!changes.writes)return corrupt;
        TRY(plan.check());TRY(changes.confirm());
        u32 attempted=0;
        auto install=[&](){
            while(attempted<changes.writes){
                if(cancelled(h))return busy;
                auto&out=changes.output(attempted++);
                const auto pos=changes.input(out.input).pos;
                TRY(write(pos,out.bytes,512));TRY(flush());TRY(verify(pos,out.bytes,512));
            }
            Volume fresh(h);TRY(fresh.open());
            if(fresh.dirty||fresh.cgs.size!=cgs.size||!same(fresh.cgs.p,plan.cgs.p,cgs.size)||
               !same(fresh.sb.p,plan.sb.p,super))return corrupt;
            TRY(fresh.check());info=fresh.info;return ok;
        };
        auto rollback=[&](){
            if(!attempted)return ok;
            TRY(write(super,sb.p,512));TRY(flush());
            while(attempted){
                auto&old=changes.input(changes.output(--attempted).input);
                if(old.pos!=super)TRY(write(old.pos,old.bytes,512));
            }
            TRY(flush());return changes.confirm();
        };
        const int status=install();
        if(status){
            if(rollback())failed=true;
            return status;
        }
        memcpy(sb.p,plan.sb.p,super);memcpy(cgs.p,plan.cgs.p,cgs.size);
        recent.ino=0;folder_counts.reset();corrections.reset();rebuilt.reset();orphans.reset();
        dirty=false;number=count;return ok;
    }
    int recover(u64&number,bool explicit_repair=false,bool staged=false){
        if(trial.writes)return explicit_repair?apply_salvage(number):unsupported;
        // Preen cannot decide whether to preserve an empty orphan.
        if(classic&&lost_empty&&!explicit_repair)return unsupported;
        if(replace_primary)return explicit_repair?restore_primary_copy(number):unsupported;
        if(damaged_words){
            if(!explicit_repair&&damaged_words>1)return unsupported;
            return restore_geometry(number);
        }
        // Never publish cached free-space decisions over a changed
        // superblock or cylinder group. Re-read the inode trees below.
        TRY(verify(super,sb.p,super));
        for(u32 g=0;g<groups;g++){
            auto disk=prior_group.p&&g==(prior_end-1)/fpg?prior_group.p:cg(g);
            TRY(verify((base(g)+cblk)*F,disk,cgbytes));
        }
        if(retry_rows.p)return busy;
        if(restore_primary.p)return complete_restore(number);
        if(!staged&&dirty&&vendor)return recover_pending(number,explicit_repair);
        if(!staged&&dirty&&!classic&&(field(1312)&softdep)&&!growth_pending()&&
           (journalled()?(orphans.p&&!shrinks.p):(field(1112)||r64(sb.p+1104))))
            return recover_pending(number,explicit_repair);
        recent.ino=0;TRY(audit(true));if(cancelled(h))return busy;
        failed=true;
        if(classic&&lost_count)return publish_links(number);
        if(classic&&verified_inodes.p){
            // Each adjustment is independently retryable. Leave allocation,
            // timestamps, superblocks and unrelated inode bytes untouched.
            for(u32 i=2;i<slots();i++){
                const u8*before=verified_inodes.p+128ull*i;
                const u8*after=corrections.p+128ull*i;
                if(same(before,after,128))continue;
                TRY(verify(ipos(i),before,128));TRY(write(ipos(i),after,128));
            }
            TRY(flush());TRY(audit(false));
            corrections.reset();verified_inodes.reset();verified_groups.reset();verified_summary.reset();
            dirty=failed=false;number=1;return ok;
        }
        if(shrinks.p)TRY(apply_shrinks());
        if(corrections.p){
            // Each link correction is idempotent. Leave the original
            // epoch active until the full replay has reached the media.
            u8 old[128];
            for(u32 i=2;i<slots();i++)if(allocated(i)){
                TRY(read(ipos(i),old,128));auto p=corrections.p+128ull*i;
                if(!same(old,p,128))TRY(write(ipos(i),p,128));
            }
            TRY(flush());corrections.reset();
        }
        if(orphans.p){
            for(u32 i=3;i<slots();i++)if(bit(orphans.p,i))
                mark(used(i/ipg),i%ipg,false);
            w64(sb.p+1104,0);w32(sb.p+1112,0);w32(sb.p+1216,0);
            orphans.reset();
        }
        if(!classic&&!journalled()&&(field(1312)&softdep)){
            w64(sb.p+1104,0);w32(sb.p+1112,0);
        }
        if(classic)memcpy(cgs.p,verified_groups.p,cgs.size);
        else scatter(rebuilt.p);
        TRY(counts());TRY(flush());
        if(journalled()){
            w64(sb.p+1208,journal_epoch+1);
        }
        if(growth_pending())w32(sb.p+1312,field(1312)&~needs_fsck);
        // Publish all corrected totals while the primary is still dirty.
        // The final changed sector holds the clean byte. Original vendor
        // alternates and NetBSD's old counter fields are immutable.
        if(vendor)TRY(publish(false,true));
        TRY(publish(true,false));
        if(staged&&!vendor){
            // The pending counters and journal epoch are beyond byte
            // 512. Commit them before the sector containing fs_clean.
            // The shadow records only changes, even on 4 KiB hosts.
            TRY(write(super+512,sb.p+512,super-512));TRY(flush());
        }
        TRY(publish(true,true));
        prior_group.reset();prior_end=0;
        TRY(audit(false));rebuilt.reset();verified_groups.reset();verified_summary.reset();
        dirty=failed=false;number=1;return ok;
    }
    // All edits stage a new inode table and reserve the destination
    // fragments in memory before modifying the live allocation map.
    struct Stage {
        Buffer table,map,inodes,retire,small_root,snapshot_pages,rotors;
        u32 group=0,free_blocks=0,created_group=UINT32_MAX,optim=0;
        bool created_dir=false,retained_shares=false;
        u32 retain_inode=0,release_inode=0;
        bool quota_edit=false;
        bool*limit_hit=nullptr;
        u32 limit_file=0,limit_owner=0;const u8*limits=nullptr;
    };
#include "placement.hpp"
#include "journal-tuning.hpp"
#include "quotas.hpp"
#include "salvage.hpp"
    int prepare(Stage&s){
        TRY(table(s.table));TRY(s.map.alloc(h,ceildiv(total,8)));
        TRY(s.inodes.alloc(h,slots()/8,false));gather(s.map.p);
        for(u32 g=0;g<groups;g++)
            memcpy(s.inodes.p+g*(ipg/8),used(g),ipg/8);
        TRY(placement_start(s));
        return s.retire.alloc(h,ceildiv(total,8));
    }
    u8* bitmap(Stage&s)const{return s.map.p;}
    u32 take(u8*map,u32 n,u32 gap=0)const{
        if(!n||u64(n)+gap>total)return 0;
        const u32 step=n>=R?R:1;
        for(u32 start=align(dblk+1,step);start<=total-n-gap;start+=step){
            if(n<R&&start%R+n>R)continue;
            u32 j=0;while(j<n+gap&&bit(map,start+j))++j;
            if(j==n+gap){
                for(j=0;j<n+gap;j++)mark(map,start+j,false);
                return start;
            }
            start+=j/step*step;
        }
        return 0;
    }
    void retire(Stage&s,u32 f,u32 count){
        for(u32 i=0;i<count;i++)mark(s.retire.p,f+i,true);
    }
    int commit(Stage&s,bool relocation,bool move_root=false){
        if(cancelled(h))return busy;
        // Freezing kernel-owned holes changes the snapshot inode's sector
        // count. Include those sectors in both quotas and the reserve check.
        if(shared_snapshot&&field(1116)){
            if(relocation)return unsupported;
            TRY(freeze_snapshot(s));if(cancelled(h))return busy;
        }
        if(accounting_enabled()&&!relocation&&!s.quota_edit)TRY(charge_quotas(s));
        if(restricted()){
            // Count the final map. A copy of an unchanged block in free
            // staging space must not consume the superuser reserve.
            const u64 reserve=u64(field(40))*field(60)/100;
            u64 remaining=0;
            for(u32 j=0;j<s.map.size;j++){
                const u8 bits=s.map.p[j]|s.retire.p[j];
                for(u32 mask=1;mask<256;mask<<=1)if(bits&mask)++remaining;
            }
            if(remaining<reserve&&remaining<info.free_bytes/F)return full;
        }
        recent.ino=0; // No positive lookup survives an inode-table replacement.
        TRY(flush()); // Staged data and indirect pointers are durable.
        failed=true;
        if(move_root){
            // Keep the old geometry authoritative while the root
            // pointer switches. A kernel must first check this image.
            if(!journalled()){const auto epoch=now(h)/1000000000;w64(sb.p+1208,epoch?epoch:1);}
            w32(sb.p+1312,field(1312)|needs_fsck);
        }
        TRY(publish(false,true));
        if(move_root)w32(sb.p+1312,field(1312)&~needs_fsck);
        TRY(publish(false,false));
        if(relocation){
            scatter(s.map.p);
            TRY(counts());TRY(flush()); // Both sets reserved.
        }
        for(u64 off=0;off<s.snapshot_pages.size;off+=B+4){
            auto page=s.snapshot_pages.p+off;
            const u64 pos=u64(r32(page))*F;
            TRY(write(pos,page+4,B));TRY(verify(pos,page+4,B));
        }
        if(s.small_root.p)TRY(write(u64(first_data())*F,s.small_root.p,s.small_root.size));
        for(u32 g=0;g<groups;g++)
            TRY(write(ipos(g*ipg),s.table.p+g*ipg*128ull,ipg*128ull));
        TRY(flush());
        if(!relocation){
            for(u32 g=0;g<groups;g++)
                memcpy(used(g),s.inodes.p+g*(ipg/8),ipg/8);
            TRY(count_directories(s.table.p));
        }
        for(u32 j=0;j<ceildiv(total,8);j++)s.map.p[j]|=s.retire.p[j];
        placement_save(s);scatter(s.map.p);
        TRY(counts());TRY(flush());
        if(s.retain_inode){
            ++held_unlinked;
            for(auto f=opened;f;f=f->next)if(f->ino==s.retain_inode)f->unlinked=true;
        }
        if(s.release_inode)--held_unlinked;
        TRY(publish(true,false));TRY(publish(true,true));
        for(auto&q:quotas)if(q.ino)q.bytes=r64(s.table.p+128ull*q.ino+8);
        shared_snapshot=s.retained_shares;failed=false;return ok;
    }
    // Berkeley keeps a reserved word after each signed second. FreeBSD
    // uses that word for nanoseconds and the seconds field is unsigned.
    bool clock_fits(u64 ns)const{return ns/1000000000<=((classic||vendor)?u64(INT32_MAX):u64(UINT32_MAX));}
    void inode_clock(u8*p,u32 first,u64 ns)const{
        if(!h.realtime_ns||!clock_fits(ns))return;
        for(u32 offset=first;offset<=32;offset+=8){
            w32(p+offset,ns/1000000000);
            if(!classic)w32(p+offset+4,ns%1000000000);
        }
    }
    // Repack a BSD directory in 512-byte records. Its first sector may
    // fill long before the cylinder group runs out of inodes or data.
    int names(Stage&s,u32 folder,const char*omit,u32 add,const char*new_name,
              u32 changed_parent=0,bool fresh=false,const char*replace=nullptr){
        u8*root=s.table.p+128ull*folder;
        if(!fresh&&((r32(root+100)&immutable)||((omit||replace)&&(r32(root+100)&append_only))))return denied;
        u32 parent=changed_parent;
        Node n;
        if(!fresh){
            TRY(node(folder,"/",n));
            if(!parent){
                u8 hdr[16];TRY(data(n,0,hdr,sizeof hdr));parent=r32(hdr+12);
            }
        }
        if(parent<2||parent>=slots()||n.size>max_directory)return corrupt;
        // Repacking preserves order. A new name needs at most one extra
        // 512-byte record, even when it has the maximum component length.
        const u64 capacity=min(max_directory,align(n.size,512)+512);
        // A long directory may consist almost entirely of free entries.
        // Grow with the live names, keeping the final sector zero padded.
        Buffer packed;
        u32 at=0,last=0,links=2;
        auto append=[&](u32 i,const char*name){
            const u32 rec=align(9+len(name),4);
            if(at%512+rec>512){
                w16(packed.p+last+4,align(at,512)-last);at=align(at,512);
            }
            if(at+rec>capacity)return full;
            TRY(packed.reserve(h,align(at+rec,512),capacity));
            const u32 type=r16(s.table.p+128ull*i)>>12;
            if(at>=24&&type==4&&++links>(classic?32767u:65500u))return full;
            directory_record(packed.p+at,i,name,rec,type);
            last=at;at+=rec;return ok;
        };
        TRY(append(folder,"."));TRY(append(parent,".."));
        if(!fresh)TRY(entries(n,[&](u32 i,const char*name){
            return (omit&&equal(name,omit))||(replace&&equal(name,replace))?ok:append(i,name);
        }));
        if(add)TRY(append(add,new_name));
        const u32 bytes=align(at,512);
        w16(packed.p+last+4,bytes-last);w16(root+2,links);
        if(folder==2&&r32(root+40)==first_data()&&n.size==512&&bytes==512){
            TRY(s.small_root.alloc(h,512,false));memcpy(s.small_root.p,packed.p,512);
            inode_clock(root,24,now(h));return ok;
        }
        return resize(s,folder,bytes,{Edit::write,nullptr,nullptr,0,packed.p,bytes});
    }
    // SUJ replay edits the audited corrections table. Normal writes
    // use the staged table. A pointer difference between those unrelated
    // buffers cannot identify the allocation group.
    int resize(Stage&s,u32 ino,u64 bytes,const Change&ch,Buffer*corrected=nullptr){
        auto&table=corrected?*corrected:s.table;
        if(ino>=slots()||!table.p||table.size<128ull*(ino+1ull))return corrupt;
        auto p=table.p+128ull*ino;
        const u64 old=r64(p+8),n=ceildiv(bytes,B),old_n=ceildiv(old,B),fan=B/4;
        if(bytes>(classic?u64(INT32_MAX):r64(sb.p+1328))||n>12+fan+fan*fan+fan*fan*fan)return full;
        u64 units=r32(p+104)/(F/512);
        Buffer data;TRY(data.alloc(h,B));
        u32 after_indirect=0;
        // Copy only branches intersecting the change, the old partial tail
        // or the new end. Empty subtrees consume no indirect blocks.
        auto update=[&](auto&self,u8*ptr,u64 j,u64 span,unsigned level,u32 index)->int{
            const u32 f=r32(ptr);
            const u64 start=j*B,stop=start+span*B;
            const bool reserve=ch.op==Edit::reserve_slots;
            // Materialise holes using one zeroed block at a time. Data
            // already visible through a live leaf must never be zeroed.
            if(reserve&&!level&&f&&(old==bytes||stop<=old))return ok;
            const u64 lo=max(ch.offset,start),hi=min(reserve?bytes:ch.offset+ch.count,stop);
            if(!f&&lo>=hi&&!(j<n&&n<=j+span))return ok;
            if(f&&lo>=hi&&stop<=min(old,bytes))return ok;
            if(j>=max(n,old_n))return f?corrupt:ok;
            if(cancelled(h))return busy;
            if(level){
                Buffer page;TRY(page.alloc(h,B,!f));
                if(f){
                    TRY(read(u64(f)*F,page.p,B));retire(s,f,R);units-=R;
                }
                // A write into the first single-indirect range must leave a
                // live page. Reserve it in the private map before its leaves,
                // so the last direct block, index and first leaf can be
                // adjacent. Only write the index once its children are ready.
                u32 dst=0;
                if(!classic&&!vendor&&s.rotors.p&&level==1&&j==12&&hi>lo&&ch.data){
                    const u32 last=r32(p+84);
                    const u32 next=last&&u64(last)+R<total?last+R:0;
                    dst=placed_block(s,ino,r16(p),j,ptr,0,R,true,next);
                    if(!dst)return full;
                    const u32 home=ino/ipg;
                    if(dst/fpg==home&&dst%fpg>=data_start(home)&&u64(dst)+R<total)
                        after_indirect=dst+R;
                }
                bool live=false;
                const u64 step=span/fan;
                for(u32 i=0;i<fan&&j+i*step<max(n,old_n);i++){
                    TRY(self(self,page.p+4*i,j+i*step,step,level-1,i));
                    if(r32(page.p+4*i))live=true;
                }
                if(!live){if(dst)return corrupt;w32(ptr,0);return ok;}
                if(!dst)dst=placed_block(s,ino,r16(p),j,ptr,0,R,true);
                if(!dst)return full;
                TRY(write(u64(dst)*F,page.p,B));w32(ptr,dst);units+=R;
                return ok;
            }
            const u32 was=fragments(old,j),need=fragments(bytes,j);
            // Append only beyond the published EOF. A sector shared
            // with visible data, a saved view or a recovery edit still
            // takes the replacement path. No old pointer changes here.
            if(!classic&&!vendor&&!corrected&&!shared_snapshot&&s.rotors.p&&j<12&&
               (r16(p)&0170000)==0100000&&bytes>old&&old>start&&old<stop&&
               old%h.logical_sector_bytes==0&&(lo>=hi||lo>=old)&&extend_fragment(s,f,was,need)){
                const auto skip=old-start;
                const u32 extra=need*F-skip;
                memset(data.p,0,extra);
                if(hi>lo)memcpy(data.p+(lo-old),(const u8*)ch.data+(lo-ch.offset),hi-lo);
                const u64 where=u64(f)*F+skip;
                TRY(write(where,data.p,extra));TRY(verify(where,data.p,extra));
                units+=need-was;return ok;
            }
            if(f){retire(s,f,was);units-=was;}
            if(!need){w32(ptr,0);return ok;}
            const bool whole=f&&need>was&&was<R&&grow_fragment(s,f,was,need);
            u32 cluster=1;
            if(!classic&&!vendor&&!f&&need==R&&j>=old_n&&lo==start&&hi==stop&&
               (r16(p)&0170000)==0100000&&field(1316)>1){
                const u32 window=min(field(1316),field(88));
                if(window>1&&index%window==0){
                    const u64 remaining=(ch.offset+ch.count-start)/B;
                    cluster=min(window,min(remaining,(j<12?12:fan)-index));
                }
            }
            u32 dst=placed_block(s,ino,r16(p),j,ptr,index,need,false,j==12?after_indirect:0,whole,cluster);
            if(!dst&&whole)dst=placed_block(s,ino,r16(p),j,ptr,index,need);
            if(!dst)return full;
            memset(data.p,0,need*F);
            const u64 preserve=f?min(min(bytes,old)-start,B):0;
            if(f&&was&&(reserve||lo>start||hi<start+preserve))TRY(read(u64(f)*F,data.p,preserve));
            if(!reserve&&hi>lo)memcpy(data.p+(lo-start),(const u8*)ch.data+(lo-ch.offset),hi-lo);
            TRY(write(u64(dst)*F,data.p,need*F));w32(ptr,dst);units+=need;
            return ok;
        };
        for(u32 j=0;j<12;j++)TRY(update(update,p+40+j*4,j,1,0,j));
        u64 pos=12,span=fan;
        for(u32 level=1;level<=3;level++,pos+=span,span*=fan)
            TRY(update(update,p+84+4*level,pos,span,level,0));
        if(units>UINT32_MAX/(F/512))return full;
        w64(p+8,bytes);w32(p+104,units*(F/512));
        inode_clock(p,24,now(h));return ok;
    }
    // Resolve every old pointer and prove unique ownership in audit()
    // first. Rebuild changed indirect paths in genuinely free storage.
    // A future orphan reclamation must never fund a current allocation.
    int apply_shrinks(){
        if(!corrections.p||!rebuilt.p||!journalled())return corrupt;
        Stage s;TRY(prepare(s));
        for(u32 i=3;i<slots();i++){
            u64 request=((u64*)shrinks.p)[i];if(!request)continue;
            auto p=corrections.p+128ull*i;
            const u64 bytes=request-1;
            if(!allocated(i)||bytes>=r64(p+8))return corrupt;
            u8 times[16];memcpy(times,p+24,16);
            TRY(resize(s,i,bytes,{Edit::shrink,nullptr,nullptr,bytes},&corrections));
            memcpy(p+24,times,16);
        }
        if(cancelled(h))return busy;
        for(u32 j=0;j<total;j++){
            if(isfree(j)&&!bit(s.map.p,j))mark(rebuilt.p,j,false);
            if(bit(s.retire.p,j))mark(rebuilt.p,j,true);
        }
        // Reserve the replacement blocks before any inode switches.
        // Publish the retired blocks only after the switches are durable.
        TRY(flush());scatter(s.map.p);TRY(counts());TRY(flush());
        shrinks.reset();return ok;
    }
    // No pointer or free-space changes when the write is inside a file.
    // The exclusive mount has already verified all inode block ownership.
    int overwrite(const Node&node,const Change&ch,u8*p,u64 stamp){
        if(node.type!=file||(!r16(p+2)&&!held_without_name(node.id)))return unsupported;
        if(cancelled(h))return busy;
        failed=true;TRY(publish(false,true));
        u64 at=ch.offset;
        for(u32 done=0;done<ch.count;){
            u32 f;TRY(pointer(p,at/B,f));
            const u32 skip=at%B,n=min(B-skip,ch.count-done);
            TRY(valid(f,ceildiv(skip+n,F)));
            TRY(write(u64(f)*F+skip,(const u8*)ch.data+done,n));
            done+=n;at+=n;
        }
        if(h.realtime_ns||(identity.real&&(node.mode&06000))){
            clear_privilege(p);
            if(h.realtime_ns)inode_clock(p,24,stamp);
            TRY(write(ipos(node.id),p,128));
        }
        TRY(flush());TRY(publish(true,true));failed=false;return ok;
    }
    // Update the depth hint throughout a moved subtree. A bounded queue
    // avoids recursive calls on the firmware stack.
    int reparent(Stage&s,u32 root,u32 parent){
        if(classic||vendor)return names(s,root,nullptr,0,nullptr,parent);
        Buffer ordered;TRY(ordered.alloc(h,u64(slots())*4));
        auto q=(u32*)ordered.p;u32 tail=1;q[0]=root;
        w32(s.table.p+128ull*root+4,r32(s.table.p+128ull*parent+4)+1);
        for(u32 pos=0;pos<tail;pos++){
            Node n;TRY(node(q[pos],"/",n));
            TRY(entries(n,[&](u32 ino,const char*){
                u8*p=s.table.p+128ull*ino;
                if((r16(p)&0170000)==0040000){
                    if(tail>=slots())return corrupt;
                    q[tail++]=ino;
                    w32(p+4,r32(s.table.p+128ull*n.id+4)+1);
                }
                return ok;
            }));
        }
        return names(s,root,nullptr,0,nullptr,parent);
    }
#include "attributes.hpp"
    // Berkeley ic_spare[5] has no generation field. Keep these words
    // independent of the later FreeBSD generation/uid/gid layout.
    void clear_inode(u8*p){
        if(classic){memset(p,0,108);return;}
        const auto gen=r32(p+108);memset(p,0,128);w32(p+108,gen);
    }
    int retire_name(Stage&s,const Node&n,u64 stamp){
        u8*p=s.table.p+n.id*128ull;
        if(n.type==dir){
            TRY(entries(n,[](u32,const char*){return denied;}));
        }
        if(n.type!=dir&&r16(p+2)>1){
            w16(p+2,r16(p+2)-1);inode_clock(p,32,stamp);
        }else if((n.type==file||n.type==dir)&&held(n.id)){
            if(r16(p+2)!=(n.type==dir?2:1)||s.retain_inode)return corrupt;
            // rmdir removes both dot entries immediately. A live
            // descriptor still owns the inode until its last close.
            if(n.type==dir)TRY(resize(s,n.id,0,{Edit::unlink,nullptr}));
            s.retain_inode=n.id;
            w16(p+2,0);inode_clock(p,32,stamp);
        }else{
            if(n.type==file||n.type==dir||(n.type==IFS_FS_ENTRY_LINK&&!short_link(n.size)))
                TRY(resize(s,n.id,0,{Edit::unlink,nullptr}));
            drop_inode(s,n.id);clear_inode(p);
        }
        return ok;
    }
    int release_inode(const Open&f){
        if(!held_unlinked||!f.unlinked||held(f.ino,&f)||!allocated(f.ino))return corrupt;
        if(plan_id||cancelled(h))return busy;
        Stage s;TRY(prepare(s));
        auto p=s.table.p+128ull*f.ino;
        if((r16(p)&0170000)!=(f.directory?0040000:0100000)||r16(p+2)||
           (!classic&&r32(p+108)!=f.generation))return corrupt;
        if(f.directory&&(r64(p+8)||r32(p+104)))return corrupt;
        TRY(resize(s,f.ino,0,{Edit::unlink,nullptr}));
        drop_inode(s,f.ino);clear_inode(p);
        s.release_inode=f.ino;return commit(s,false);
    }
    int change(const Change&ch,bool internal=false,u32 ino=0,bool*limit_hit=nullptr){
        if(vendor&&(internal||(ch.op==Edit::create&&ch.offset!=dir&&ch.offset!=file)))return unsupported;
        if(!classic&&!internal&&((ch.op==Edit::rename&&(external_parent(ch.path)||external_parent(ch.to)))||
           (ch.op==Edit::unlink&&external_parent(ch.path))))return busy;
        if(!classic&&!internal&&(internal_path(ch.path)||((ch.op==Edit::rename||ch.op==Edit::hardlink)&&internal_path(ch.to))))return denied;
        const u64 stamp=now(h);if(!clock_fits(stamp))return invalid;
        const bool symbolic=ch.op==Edit::symlink;
        const bool create=ch.op==Edit::create||symbolic;
        const bool folder=ch.op==Edit::create&&ch.offset==dir;
        u16 mode=symbolic?0120777:0100644;
        if(ch.op==Edit::create&&restricted()&&
           (ch.offset==IFS_FS_ENTRY_CHAR_DEVICE||ch.offset==IFS_FS_ENTRY_BLOCK_DEVICE))return denied;
        if(ch.op==Edit::create)switch(ch.offset){
        case file:break;
        case dir:mode=0040755;break;
        // These are inert directory entries. A device starts with no
        // permissions and the caller supplies its native number separately.
        case IFS_FS_ENTRY_CHAR_DEVICE:mode=0020000;break;
        case IFS_FS_ENTRY_BLOCK_DEVICE:mode=0060000;break;
        case IFS_FS_ENTRY_FIFO:if(classic)return unsupported;mode=0010600;break;
        case IFS_FS_ENTRY_SOCKET:mode=0140600;break;
        default:return unsupported;
        }
        if(internal)mode=folder?0040700:0100600;
        if(symbolic&&(!ch.to||!*ch.to||len(ch.to)>=1024))return invalid;
        if(ino){
            if(!held(ino)||(ch.op!=Edit::write&&ch.op!=Edit::shrink))return invalid;
        }else if(!ch.path||*ch.path!='/'||!ch.path[1])return invalid;
        u32 parent=0;
        Node n;int status=ino?node(ino,"",n):find(ch.path,n,&parent,ch.op==Edit::write||ch.op==Edit::shrink);
        const char*leaf=ino?"":ch.path+1;
        for(const char*t=leaf;*t;t++)if(*t=='/')leaf=t+1;
        if(create){
            if(!status)return exists;
            if(status!=missing)return status;
        }else if(status)return status;
        if(!create){
            if(quota_inode(n.id)||n.id==journal||n.attrs&(immutable|snapshot_flag))return denied;
            if((n.attrs&append_only)&&(ch.op!=Edit::write||ch.offset!=n.size))return denied;
            if((n.attrs&no_unlink)&&(ch.op==Edit::rename||ch.op==Edit::unlink))return denied;
        }
        if(create)TRY(permission_parent(parent,nullptr,folder));
        if(ch.op==Edit::unlink||ch.op==Edit::rename)TRY(permission_parent(parent,&n));
        if(ch.op==Edit::write||ch.op==Edit::shrink){
            if(n.type!=file)return invalid;
            if(!ino)TRY(permission(n,2));
            if(ch.op==Edit::write){
                if(!ch.count)return ok;
                if(ch.offset+ch.count<=n.size){
                    // Prove that every part of an in-place overwrite maps
                    // to existing data before modifying its first block.
                    u8 p[128];TRY(inode(n.id,p));bool backed=true;
                    for(u64 j=ch.offset/B;j<ceildiv(ch.offset+ch.count,B);++j){
                        u32 f;TRY(pointer(p,j,f));
                        if(!f){backed=false;break;}
                    }
                    if(backed&&!shared_snapshot)return overwrite(n,ch,p,stamp);
                }
            }
        }
        Stage s;TRY(prepare(s));
        u8*imap=s.inodes.p;
        if(create){
            const u32 i=pick_inode(s,parent,folder);if(!i)return full;
            u8*p=s.table.p+i*128ull;const u32 gen=r32(p+108)+1;
            clear_inode(p);w16(p,mode);w16(p+2,1);
            if(classic){
                w16(p+4,identity.effective);
                w16(p+6,r16(s.table.p+parent*128ull+6));
            }else if(!internal){
                w32(p+112,identity.effective);
                w32(p+116,r32(s.table.p+parent*128ull+116));
            }
            inode_clock(p,16,stamp);if(!classic)w32(p+108,gen?gen:1);
            mark(imap,i,true);
            // Validate ACL expansion before even writing an unpublished
            // directory block. A failed inheritance leaves the image intact.
            if(!classic&&!internal&&!symbolic&&(field(1312)&nfs4_flag))
                TRY(inherit_nfs4(s,parent,i,folder));
            if(folder){
                if(!classic&&!vendor)w32(p+4,r32(s.table.p+parent*128ull+4)+1);
                TRY(names(s,i,nullptr,0,nullptr,parent,true));
            }else if(internal&&ch.count){
                if(ch.offset!=file||!ch.data)return invalid;
                TRY(resize(s,i,ch.count,{Edit::write,ch.path,nullptr,0,ch.data,ch.count}));
            }else if(symbolic){
                const u32 bytes=len(ch.to);
                if(short_link(bytes)){w64(p+8,bytes);memcpy(p+40,ch.to,bytes);}
                else TRY(resize(s,i,bytes,{Edit::write,ch.path,nullptr,0,ch.to,bytes}));
            }
            if(!classic&&!internal&&!symbolic){
                if(field(1312)&acl_flag)TRY(inherit_acl(s,parent,i,folder));
            }
            TRY(names(s,parent,nullptr,i,leaf));
        }else{
            u8*p=s.table.p+n.id*128ull;
            if(ch.op==Edit::rename||ch.op==Edit::hardlink){
                const bool link=ch.op==Edit::hardlink;
                if(!ch.to||*ch.to!='/'||!ch.to[1])return invalid;
                if(link&&(n.type==dir||r16(p+2)>=(classic?32767u:65500u)))return denied;
                Node other;u32 dest=0;int rc=find(ch.to,other,&dest);
                if(rc!=ok&&rc!=missing)return rc;
                const bool replace=rc==ok;
                TRY(permission_parent(dest,replace?&other:nullptr,n.type==dir));
                if(n.type==dir&&parent!=dest)TRY(permission(n,2));
                if(!classic&&link&&restricted()&&identity.effective!=n.uid)return denied;
                if(!classic&&replace&&n.type==dir&&restricted())TRY(permission_parent(dest,nullptr,true));
                if(replace){
                    if(link)return exists;
                    if(other.id==n.id)return ok;
                    if(!replace_allowed)return exists;
                    if(other.id==journal||other.attrs&(immutable|append_only|no_unlink|snapshot_flag))return denied;
                    if(other.id==2||quota_inode(other.id)||(other.type==dir)!=(n.type==dir))return denied;
                }
                if(n.type==dir&&classic)TRY(valid_parent(n.id,dest));
                if(n.type==dir&&!classic){
                    const char*a=ch.path,*b=ch.to;
                    while(*a&&*a==*b){++a;++b;}
                    if(!*a&&*b=='/')return invalid;
                }
                const char*target=ch.to+1;
                for(const char*t=target;*t;t++)if(*t=='/')target=t+1;
                // Build the source and destination records together. Never
                // publish a separate delete if the replacement cannot fit.
                if(replace)TRY(retire_name(s,other,stamp));
                if(link)w16(p+2,r16(p+2)+1);
                else if(parent!=dest){
                    if(n.type==dir)TRY(reparent(s,n.id,dest));
                    TRY(names(s,parent,leaf,0,nullptr));
                }
                TRY(names(s,dest,!link&&parent==dest?leaf:nullptr,n.id,target,0,false,replace?target:nullptr));
                inode_clock(p,32,stamp);
            }else if(ch.op==Edit::unlink){
                TRY(retire_name(s,n,stamp));
                TRY(names(s,parent,leaf,0,nullptr));
            }else{
                const u64 size=ch.op==Edit::write?max(n.size,ch.offset+ch.count):ch.offset;
                if(size==n.size&&ch.op==Edit::shrink)return ok;
                if(ch.op==Edit::write)clear_privilege(p);
                TRY(resize(s,n.id,size,ch));
            }
        }
        s.limit_hit=limit_hit;
        return commit(s,false);
    }
    int set_label(const char*name){
        if(classic)return unsupported;
        const auto bytes=len(name);
        if(bytes>31)return invalid;
        for(u32 i=0;i<bytes;i++)if(name[i]<32||name[i]>126||name[i]=='/')return invalid;
        if(equal(name,label))return ok;
        if(shared_snapshot){Stage s;TRY(prepare(s));TRY(commit(s,false));}
        failed=true;TRY(publish(false,true));
        memset(sb.p+680,0,32);memcpy(sb.p+680,name,bytes);
        TRY(publish(true,false));TRY(publish(true,true));
        memcpy(label,name,bytes+1);failed=false;return ok;
    }
    static constexpr u32 attributes=IFS_FS_METADATA_MODE|IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP;
    static constexpr u32 times=IFS_FS_METADATA_ACCESSED|IFS_FS_METADATA_MODIFIED|IFS_FS_METADATA_CHANGED;
    static constexpr u32 time_bits[3]={IFS_FS_METADATA_ACCESSED,IFS_FS_METADATA_MODIFIED,IFS_FS_METADATA_CHANGED};
    int get_meta(const Node&n,Meta&m)const{
        u8 p[128];TRY(inode(n.id,p));
        m={sizeof(Meta),attributes|times|IFS_FS_METADATA_ATTRIBUTES};m.attributes=n.attrs;
        m.mode=n.mode;m.owner=n.uid;m.group=n.gid;
        if(classic)m.mask&=~IFS_FS_METADATA_ATTRIBUTES;
        int64_t*values[]={&m.accessed_ns,&m.modified_ns,&m.changed_ns};
        for(u32 i=0;i<3;i++){
            auto a=p+16+8*i;
            if(classic){*values[i]=int64_t(int32_t(r32(a)))*1000000000;continue;}
            if(r32(a+4)>=1000000000)return corrupt;
            *values[i]=int64_t(r32(a))*1000000000+r32(a+4);
        }
        return ok;
    }
    int store_inode(const Node&n,const u8*p){
        if(quota_inode(n.id))return denied;
        if(shared_snapshot||accounting_enabled()){
            Stage s;TRY(prepare(s));memcpy(s.table.p+128ull*n.id,p,128);
            return commit(s,false);
        }
        recent.ino=0;failed=true;TRY(publish(false,true));
        TRY(write(ipos(n.id),p,128));TRY(flush());TRY(publish(true,true));failed=false;return ok;
    }
    // UFS1 stores a single signed 32-bit di_rdev. FreeBSD major occupies
    // bits 8..15. Reject values needing any of the newer dev_t high bytes.
    int device(const Node&n,IfsFsDeviceNumberV2&number,bool set){
        if(n.type!=IFS_FS_ENTRY_CHAR_DEVICE&&n.type!=IFS_FS_ENTRY_BLOCK_DEVICE)return unsupported;
        u8 p[128];TRY(inode(n.id,p));
        if(!set){
            const u32 raw=r32(p+40);
            if(raw>INT32_MAX||(classic&&raw>65535))return unsupported;
            number={(raw>>8)&255,raw&0xffff00ffu};return ok;
        }
        if(n.attrs&(immutable|append_only))return denied;
        if((classic&&number.minor_number>255)||number.major_number>255||(number.minor_number&0x8000ff00u))return invalid;
        w32(p+40,(number.major_number<<8)|number.minor_number);
        return store_inode(n,p);
    }
    int set_meta(const Node&n,const Meta&m){
        TRY(permission_metadata(n,m));
        if(quota_inode(n.id)||n.id==journal||n.attrs&snapshot_flag)return denied;
        const bool privileged=identity.system_flags&&identity.release==14&&!restricted()&&
                              m.mask==IFS_FS_METADATA_ATTRIBUTES;
        if((n.attrs&0x60000u)&&!privileged)return denied;
        if(!m.mask||(m.mask&~(attributes|times|IFS_FS_METADATA_ATTRIBUTES)))return unsupported;
        // Only a separate flag operation can remove a user lock.
        if((n.attrs&6)&&m.mask!=IFS_FS_METADATA_ATTRIBUTES)return denied;
        if(classic&&(m.mask&IFS_FS_METADATA_ATTRIBUTES))return unsupported;
        if(classic&&(((m.mask&IFS_FS_METADATA_OWNER)&&m.owner>65535)||
           ((m.mask&IFS_FS_METADATA_GROUP)&&m.group>65535)))return invalid;
        if(m.mask&IFS_FS_METADATA_ATTRIBUTES){
            const u32 delta=n.attrs^m.attributes;
            if(privileged){
                if(delta&snapshot_flag)return denied;
                if(m.attributes&~known_flags)return unsupported;
                if(identity.positive_level&&(n.attrs&0x160000u))return denied;
            }else{
                if(delta&~user_flags)return unsupported;
                if(n.attrs&0x100000u)return denied;
                if((n.attrs&6)&&(delta&~6u))return denied;
            }
        }
        u8 p[128];TRY(inode(n.id,p));
        if(m.mask&IFS_FS_METADATA_MODE){
            if(m.mode>0177777||((m.mode&0170000)&&(m.mode&0170000)!=(n.mode&0170000)))return invalid;
            w16(p,(n.mode&0170000)|permission_mode(n,m.mode&07777));
        }
        if(m.mask&IFS_FS_METADATA_ATTRIBUTES)w32(p+100,m.attributes);
        if(m.mask&IFS_FS_METADATA_OWNER){if(classic)w16(p+4,m.owner);else w32(p+112,m.owner);}
        if(m.mask&IFS_FS_METADATA_GROUP){if(classic)w16(p+6,m.group);else w32(p+116,m.group);}
        if(m.mask&(IFS_FS_METADATA_OWNER|IFS_FS_METADATA_GROUP))clear_privilege(p);
        const int64_t*values[]={&m.accessed_ns,&m.modified_ns,&m.changed_ns};
        for(u32 i=0;i<3;i++)if(m.mask&time_bits[i]){
            const auto ns=*values[i];
            if(classic){
                if(ns%1000000000||ns/1000000000>INT32_MAX||ns/1000000000<INT32_MIN)return invalid;
                w32(p+16+8*i,ns/1000000000);continue;
            }
            if(ns<0||ns/1000000000>UINT32_MAX)return invalid;
            w32(p+16+8*i,ns/1000000000);w32(p+20+8*i,ns%1000000000);
        }
        if(!(m.mask&IFS_FS_METADATA_CHANGED)){
            const u64 ns=now(h);if(!clock_fits(ns))return invalid;
            inode_clock(p,32,ns);
        }
        if(!classic&&(m.mask&IFS_FS_METADATA_MODE)&&(field(1312)&nfs4_flag)){
            // FreeBSD's default PSARC chmod replaces an extended ACL
            // with the trivial ACL synthesised from the new mode.
            u32 bytes=0;
            int rc=fetch_slot(n,nfs4_key,nullptr,0,&bytes);
            if(rc!=missing){
                if(rc!=full||bytes!=nfs4_bytes)return rc&&rc!=full?rc:corrupt;
                Store b;TRY(backing(nfs4_key,0,b,false));
                Buffer result;bool extra=false;
                if(draft_acl){
                    Buffer prior;TRY(prior.alloc(h,nfs4_bytes));
                    TRY(read_nfs4(n,prior.p,nfs4_bytes,&bytes));TRY(result.alloc(h,nfs4_bytes));
                    u32 mode=r16(p);
                    TRY(draft_nfs4(result.p,mode,r32(p+112),n.type==dir,prior.p,false,extra));
                    TRY(validate_nfs4(result.p,nfs4_bytes,n.type==dir,mode,false));w16(p,mode);
                }
                Stage s;TRY(prepare(s));memcpy(s.table.p+n.id*128ull,p,128);
                TRY(put_slot(s,n.id,b,extra?result.p:nullptr,extra?nfs4_bytes:0,!extra));
                return commit(s,false);
            }
        }
        return store_inode(n,p);
    }
    struct Move {u32 ino,place,units,indirect,addresses,gap;u64 size;};
    Buffer moves;
    u32 count_moves=0;
    void clear_plan(){moves.reset();count_moves=0;}
    int plan(const Node&n,u32 policy){
        // A read-only preview cannot be executed on the reader mount.
        if(shared_snapshot)return denied;
        if(n.type!=file&&n.id!=2)return unsupported;
        if(quota_inode(n.id)||n.id==journal||n.attrs&(immutable|append_only))return denied;
        TRY(audit(false));
        Buffer work,tab;TRY(work.alloc(h,ceildiv(total,8),false));gather(work.p);
        TRY(table(tab));TRY(moves.alloc(h,slots()*sizeof(Move)));
        for(u32 i=3;i<slots();i++){
            if(!allocated(i)||(n.id!=2&&i!=n.id))continue;
            if(quota_inode(i)||i==journal||(r32(tab.p+i*128ull+100)&(immutable|append_only|snapshot_flag))||
               (r16(tab.p+i*128ull)&0170000)!=0100000)continue;
            const u64 size=r64(tab.p+i*128ull+8);if(!size)continue;
            if(cancelled(h))return busy;
            u32 units=0,next=0,addresses=0;bool packed=true;
            TRY(allocated_tree(tab.p+i*128ull,size,[&](u8*ptr,u64 j){
                u32 at=r32(ptr);
                if(next&&at!=next)packed=false;
                const u32 f=fragments(size,j);units+=f;next=at+f;
                return ok;
            },[&](u8*,u8*){addresses+=R;return ok;}));
            if(!units||(!policy&&packed))continue;
            const u32 gap=policy?ceildiv(units,10*R)*R:0;
            u32 target=take(work.p,units,gap);
            if(!target)return full;
            const u32 indirect=addresses?take(work.p,addresses):0;
            if(addresses&&!indirect)return full;
            ((Move*)moves.p)[count_moves++]={i,target,units,indirect,addresses,gap,size};
        }
        return ok;
    }
    int execute(u64&moved){
        if(!count_moves)return ok;
        TRY(audit(false));
        Stage s;TRY(prepare(s));Buffer block;
        TRY(block.alloc(h,B));
        auto reserve=[&](u32 dest,u32 n){
            for(u32 k=0;k<n;k++){
                if(!bit(bitmap(s),dest+k))return corrupt;
                mark(bitmap(s),dest+k,false);
            }
            return ok;
        };
        for(u32 i=0;i<count_moves;i++){
            const auto&m=((Move*)moves.p)[i];u8*p=s.table.p+m.ino*128ull;
            if(r64(p+8)!=m.size)return corrupt;
            TRY(reserve(m.place,m.units));TRY(reserve(m.indirect,m.addresses));
            u32 dst=m.place,ind=m.indirect;
            TRY(allocated_tree(p,m.size,[&](u8*ptr,u64 j){
                if(cancelled(h))return busy;
                u32 old=r32(ptr);
                const u32 fr=fragments(m.size,j);
                if(dst+fr>m.place+m.units)return corrupt;
                TRY(read(u64(old)*F,block.p,fr*F));
                TRY(write(u64(dst)*F,block.p,fr*F));
                TRY(verify(u64(dst)*F,block.p,fr*F));
                w32(ptr,dst);dst+=fr;
                retire(s,old,fr);return ok;
            },[&](u8*ptr,u8*page){
                if(ind+R>m.indirect+m.addresses)return corrupt;
                retire(s,r32(ptr),R);
                TRY(write(u64(ind)*F,page,B));TRY(verify(u64(ind)*F,page,B));
                w32(ptr,ind);ind+=R;return ok;
            }));
            if(dst!=m.place+m.units||ind!=m.indirect+m.addresses)return corrupt;
            moved+=m.size;
        }
        return commit(s,true);
    }
    int verify_plan(){
        TRY(check());
        for(u32 i=0;i<count_moves;i++){
            const auto&m=((Move*)moves.p)[i];u8 p[128];TRY(inode(m.ino,p));
            if(r64(p+8)!=m.size)return corrupt;
            u32 dst=m.place,ind=m.indirect;
            TRY(allocated_tree(p,m.size,[&](u8*ptr,u64 j){
                if(r32(ptr)!=dst)return corrupt;
                dst+=fragments(m.size,j);return ok;
            },[&](u8*ptr,u8*){
                if(r32(ptr)!=ind)return corrupt;
                ind+=R;return ok;
            }));
            if(dst!=m.place+m.units||ind!=m.indirect+m.addresses)return corrupt;
            for(u32 j=0;j<m.gap;j++)if(!isfree(m.place+m.units+j))return corrupt;
        }
        return ok;
    }
