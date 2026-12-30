    // Soft updates journals describe dependencies. Directory entries and
    // inode pointers decide which side reached the disk. Reconcile only
    // differences covered by a record from this mount instance.
    struct RefProof {u16 before,kind;u32 adds,drops;u64 shrink;};
    struct Replay {
        Buffer refs,blocks;
        RefProof&entry(u32 i){return ((RefProof*)refs.p)[i];}
    };
    Buffer corrections,orphans,shrinks;
    // UFS1 stores the next SUJ orphan in the di_freelink union.
    // Trust no link until the independent name walk, allocated inode
    // map and zero link count all agree. Never reclaim a directory.
    int find_orphans(const Replay&proof,const u8*table,const u32*refs){
        orphans.reset();
        auto admit=[&](u32 id){
            if(id<3||id>=slots()||id==journal||!allocated(id)||refs[id])return corrupt;
            auto p=table+128ull*id;
            if((r16(p)&0170000)!=0100000||r16(p+2)||r32(p+100))return unsupported;
            if(!orphans.p)TRY(orphans.alloc(h,ceildiv(slots(),8)));
            if(bit(orphans.p,id))return corrupt;
            mark(orphans.p,id,true);return ok;
        };
        for(u32 id=field(1216);id;){
            TRY(admit(id));
            id=r32(table+128ull*id+4);
        }
        for(u32 id=3;id<slots();id++){
            if(!allocated(id)||refs[id]||(orphans.p&&bit(orphans.p,id)))continue;
            const auto&ev=((const RefProof*)proof.refs.p)[id];
            if(ev.before!=1||ev.adds||ev.drops!=1||ev.kind!=0100000||r32(table+128ull*id+4))
                return unsupported;
            TRY(admit(id));
        }
        return ok;
    }
    // Only enter this pass after all live and orphan trees have been
    // checked for overlap, including indirect blocks and metadata.
    int reclaim_orphans(u8*table,u8*claims,Replay&proof){
        u64 sectors=0;u32 count=0;
        if(orphans.p)for(u32 id=3;id<slots();id++)if(bit(orphans.p,id)){
            auto p=table+128ull*id;
            const u64 bytes=r64(p+8);
            auto release=[&](u32 f,u32 n){
                for(u32 k=0;k<n;k++){
                    if(isfree(f+k)||bit(claims,f+k))return corrupt;
                    mark(claims,f+k,true);mark(proof.blocks.p,f+k,true);
                }
                sectors+=u64(n)*(F/512);return ok;
            };
            TRY(allocated_tree(p,bytes,[&](u8*ptr,u64 block){
                return release(r32(ptr),fragments(bytes,block));
            },[&](u8*ptr,u8*){return release(r32(ptr),R);}));
            const u32 gen=r32(p+108);memset(p,0,128);w32(p+108,gen);++count;
        }
        if((field(1112)&&field(1112)!=count)||
           (r64(sb.p+1104)&&r64(sb.p+1104)!=sectors))return unsupported;
        return ok;
    }
    int journal_record(Replay&proof,const u8*p,const u8*table){
        const u32 op=r32(p),i=r32(p+4);
        if(i<2||i>=slots()||i==journal)return corrupt;
        const u8*inode=table+128ull*i;
        auto&ev=proof.entry(i);
        if(op==1||op==2||op==5){
            const u32 d=r32(p+8);const u64 off=r64(p+16);
            if(d<2||d>=slots()||d==journal||off%4||off>=max_directory)return corrupt;
            const auto parent=table+128ull*d;
            if(!allocated(d)||(r16(parent)&0170000)!=0040000)return unsupported;
            if(op==5){
                const u64 dest=r64(p+24);
                if(dest%4||dest>=max_directory||off/512!=dest/512)return corrupt;
                return ok;
            }
            const u16 type=r16(p+14)&0170000;
            if(!type||type==0030000||type==0050000||
               (allocated(i)&&r16(inode)&&(r16(inode)&0170000)!=type))return corrupt;
            if(!ev.kind){ev.before=r16(p+12);ev.kind=type;}
            if(ev.kind!=type)return unsupported;
            if(op==1)++ev.adds;else ++ev.drops;
            return ok;
        }
        if(op==3||op==4){
            const u64 block=r64(p+8);
            const u32 frags=r16(p+24),skip=r16(p+26);
            if(!block||block>=total||!frags||block%R+skip+frags>R||block+skip+frags>total)return corrupt;
            const u32 group=block/fpg,offset=block%fpg;
            if((!group&&offset<first_data())||(group&&offset>=sblk&&offset<dblk))return corrupt;
            for(u32 j=0;j<frags;j++)mark(proof.blocks.p,block+skip+j,true);
            return ok;
        }
        if(op==6||op==7){
            const u64 size=r64(p+8);
            if(size>r64(sb.p+1328)||r32(p+16))return unsupported;
            // Keep the smallest outstanding size since the last fsync.
            // Store size plus one to distinguish a truncate to zero.
            if(op==7)ev.shrink=0;
            else if(!ev.shrink||size+1<ev.shrink)ev.shrink=size+1;
            return ok;
        }
        return unsupported;
    }
    int scan_journal(Replay&proof,const u8*table){
        const u64 epoch=r64(sb.p+1208);
        const auto p=table+128ull*journal;
        if(!epoch||epoch>=INT64_MAX||r64(p+120)!=epoch||r16(p)!=0100400||(r32(p+100)&0x120000)!=0x120000)return corrupt;
        Node n;TRY(node(journal,".sujournal",n));
        if(n.size<journal_bytes||n.size>256*MiB||n.size%B)return unsupported;
        const u32 sector=h.logical_sector_bytes;
        if(sector<512||sector>B||sector%32)return unsupported;
        Buffer file;TRY(file.alloc(h,n.size,false));TRY(data(n,0,file.p,n.size));
        u64 oldest=0,latest=0;u32 seen=0;
        const u32 per=sector/32-1;
        auto scan=[&](u32*positions){
            for(u32 at=0;at<n.size;){
                auto header=file.p+at;
                if(r64(header+24)!=epoch){at+=sector;continue;}
                const u64 seq=r64(header),first=r64(header+8);
                const u32 count=r16(header+16),blocks=r16(header+18);
                if(!blocks||!count||blocks>B/sector||count>per*blocks||first>seq||
                   blocks*sector>n.size-at||r32(header+20))return corrupt;
                for(u32 j=1;j<blocks;j++){
                    auto rest=header+j*sector;
                    if(r64(rest)!=seq||r64(rest+24)!=epoch)return corrupt;
                }
                if(!positions){oldest=max(oldest,first);latest=max(latest,seq);++seen;}
                else if(seq>=oldest){
                    if(positions[seq-oldest])return corrupt;
                    positions[seq-oldest]=at+1;
                }
                at+=blocks*sector;
            }
            return ok;
        };
        TRY(scan(nullptr));
        if(!seen||latest-oldest>=seen)return corrupt;
        Buffer positions;TRY(positions.alloc(h,4*(latest-oldest+1)));
        auto pos=(u32*)positions.p;TRY(scan(pos));
        TRY(proof.refs.alloc(h,u64(slots())*sizeof(RefProof)));
        TRY(proof.blocks.alloc(h,ceildiv(total,8)));
        for(u32 k=0;k<=latest-oldest;k++){
            if(cancelled(h))return busy;
            if(!pos[k])return corrupt;
            auto header=file.p+(pos[k]-1);
            const u32 count=r16(header+16);
            for(u32 j=0;j<count;j++)
                TRY(journal_record(proof,header+(j/per)*sector+(j%per+1)*32,table));
        }
        return ok;
    }
    int reconcile_refs(Replay&proof,u32 i,u8*inode,u32 links){
        auto&ev=proof.entry(i);u32 current=r16(inode+2);
        if(!ev.kind||ev.kind!=(r16(inode)&0170000)||links>65500)return corrupt;
        auto possible=[&](u32 count){
            return count+ev.drops>=ev.before&&count<=ev.before+ev.adds;
        };
        if(!possible(current)||!possible(links))return corrupt;
        w16(inode+2,links);return ok;
    }
