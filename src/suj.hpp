    // Soft updates journals describe dependencies. Directory entries and
    // inode pointers decide which side reached the disk. Reconcile only
    // differences covered by a record from this mount instance.
    struct RefProof {
        u16 before,kind;
        u32 adds,drops;
        u64 shrink,remove_offset;
        u32 parent,up;
        u32 changed_frags,subdirs;
        u16 dots,names;
    };
    struct Replay {
        Buffer refs,blocks,latest;
        u32 cleared_dir=0;
        bool counters_only=false;
        RefProof&entry(u32 i){return ((RefProof*)refs.p)[i];}
    };
    Buffer corrections,orphans,shrinks;
    // FreeBSD can publish the initial journal directory block with
    // a full-block sector count after releasing the unused fragments.
    // The directory walk proves the live names. Require the original
    // journal dirent, an aligned pointer, free suffix and empty records
    // throughout the padding. No allocation or pointer can change here.
    int journal_root_count(const u8*p,u64 sectors,u32 recorded)const{
        const u32 start=r32(p+40);
        if(!journal||r64(p+8)!=1024||F<1024||R<2||!start||start%R||
           start>total-R||sectors!=F/512||recorded!=B/512)return corrupt;
        for(u32 j=1;j<R;j++)if(!isfree(start+j)||protected_fragment(start+j))return corrupt;
        Buffer original;TRY(original.alloc(h,B,false));TRY(read(u64(start)*F,original.p,B));
        const auto entry=original.p+512;
        if(r32(entry)!=journal||r16(entry+4)!=512||(typed_names()?(entry[6]!=8||entry[7]!=10):r16(entry+6)!=10)||
           !same(entry+8,".sujournal",11))return corrupt;
        u8 empty[512]{};w16(empty+4,512);
        for(u32 pos=1024;pos<B;pos+=512)if(!same(original.p+pos,empty,512))return corrupt;
        return ok;
    }
    // UFS1 stores the next SUJ orphan in the di_freelink union.
    // Trust no link until the independent name walk, allocated inode
    // map and link count all agree. For a detached directory, require
    // either a zero-link chain member or the matched rmdir records for
    // its name, dot and dotdot. A remaining child also needs its own
    // matching unlink, including the exact parent and directory offset.
    int find_orphans(const Replay&proof,const u8*table,const u32*refs){
        orphans.reset();
        const auto events=(const RefProof*)proof.refs.p;
        auto removed_dir=[&](u32 id){
            const auto&ev=events[id];
            return !refs[id]&&ev.kind==0040000&&ev.before==2+ev.subdirs&&
                   !ev.adds&&ev.drops==2+ev.subdirs&&ev.names==1&&ev.dots==1&&
                   ev.parent>=2&&ev.parent==ev.up;
        };
        auto admit=[&](u32 id,bool chain){
            if(id<3||id>=slots()||id==journal||!allocated(id)||refs[id])return corrupt;
            auto p=table+128ull*id;
            const auto&ev=events[id];u32 type=r16(p)&0170000;
            if(r32(p+100)||(chain&&r16(p+2)))return unsupported;
            // With a final REMREF the directory block may have reached
            // disk before the inode link count. Require independent proof
            // of the parent and the absence of live names.
            if(!chain&&type!=0040000&&(!ev.parent||(!refs[ev.parent]&&!removed_dir(ev.parent))||
               ev.kind!=type||r16(p+2)>1))return unsupported;
            if(type==0040000){
                const bool rmdir=removed_dir(id);
                if(!chain&&!rmdir)return unsupported;
                if(r64(p+8)){
                    Node folder;TRY(node(id,"/",folder));
                    u8 names[24];TRY(data(folder,0,names,sizeof names));
                    const u32 up=r32(names+12);
                    if(up<2||up>=slots()||(!refs[up]&&(!rmdir||!removed_dir(up)))||
                       (r16(table+128ull*up)&0170000)!=0040000||(rmdir&&ev.parent!=up))return corrupt;
                    TRY(entries(folder,[&](u32 child,const char*,u64 off){
                        if(!rmdir||child==id||child==journal)return unsupported;
                        const auto&link=events[child];
                        if(link.parent!=id||link.remove_offset!=off||link.adds||
                           (r16(table+128ull*child)&0170000)!=link.kind)return corrupt;
                        if(link.kind==0040000)return removed_dir(child)?ok:unsupported;
                        // Only the stale name disappears. Any live hard
                        // link remains reachable and retains the data.
                        return link.drops==1&&link.before==refs[child]+1?ok:unsupported;
                    },table,up));
                }else if(rmdir&&!refs[ev.parent]&&!removed_dir(ev.parent))return unsupported;
            }else if(type!=0100000&&type!=0120000&&type!=0010000&&type!=0140000&&
                     type!=0020000&&type!=0060000)return unsupported;
            if(!orphans.p)TRY(orphans.alloc(h,ceildiv(slots(),8)));
            if(bit(orphans.p,id))return corrupt;
            mark(orphans.p,id,true);return ok;
        };
        for(u32 id=field(1216);id;){
            TRY(admit(id,true));
            id=r32(table+128ull*id+4);
        }
        for(u32 id=3;id<slots();id++){
            if(!allocated(id)||refs[id]||(orphans.p&&bit(orphans.p,id)))continue;
            const auto&ev=events[id];
            if(ev.kind!=0040000&&(r32(table+128ull*id+4)||ev.before!=1||ev.adds||ev.drops!=1))
                return unsupported;
            TRY(admit(id,false));
        }
        // Every detached rmdir chain must terminate at a live parent.
        // Colour each vertex at most twice, even in deep directory trees.
        if(orphans.p){
            Buffer colour;TRY(colour.alloc(h,slots()));
            for(u32 id=3;id<slots();id++){
                if(!bit(orphans.p,id)||!removed_dir(id)||colour.p[id])continue;
                auto next=id;
                while(!refs[next]&&!colour.p[next]){
                    if(!bit(orphans.p,next)||!removed_dir(next))return corrupt;
                    colour.p[next]=1;next=events[next].parent;
                }
                if(colour.p[next]==1)return corrupt;
                for(next=id;colour.p[next]==1;next=events[next].parent)colour.p[next]=2;
            }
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
            // The union holds device numbers and inline symlinks too.
            // Their bytes must never be treated as fragment addresses.
            u32 type=r16(p)&0170000;
            if(type==0100000||type==0040000||(type==0120000&&!short_link(bytes)))
                TRY(allocated_tree(p,bytes,[&](u8*ptr,u64 block){
                    return release(r32(ptr),fragments(bytes,block));
                },[&](u8*ptr,u8*){return release(r32(ptr),R);}));
            const u32 gen=r32(p+108);memset(p,0,128);w32(p+108,gen);++count;
        }
        if((field(1112)&&field(1112)!=count)||
           (journalled()&&r64(sb.p+1104)&&r64(sb.p+1104)!=sectors))return unsupported;
        return ok;
    }
    // Non-journalled soft updates order pointers and allocations. Scan
    // the entire namespace before classifying zero-link pending inodes.
    // A positive-link disconnected inode could still contain user data.
    int pending_inodes(const u8*table,const u32*refs,Replay&proof){
        orphans.reset();
        u32 count=0;
        for(u32 i=3;i<slots();i++){
            if(!allocated(i)||refs[i])continue;
            const auto p=table+128ull*i;
            const u32 type=r16(p)&0170000;
            if(++count>field(1112)||r16(p+2)||(type!=0040000&&r32(p+4))||r32(p+100))return unsupported;
            if(!type){
                // A stopped rmdir repair may have cleared the inode before
                // releasing its allocation. Do not infer ownership here.
                // Reconcile the single remaining fragment after the walk.
                if(field(1112)!=1||r64(sb.p+1104)!=F/512||!typed_names()||!r32(p+108))return corrupt;
                for(u32 k=0;k<128;k++)if((k<108||k>=112)&&p[k])return corrupt;
                proof.cleared_dir=i;
            }else if(type!=0100000&&type!=0120000&&type!=0010000&&type!=0140000&&
                     type!=0020000&&type!=0060000&&type!=0040000)return unsupported;
            if(type==0040000){
                // Without SUJ no child can be classified as a stale
                // name. Require a complete, empty directory whose ".."
                // still names a reachable directory, or a completed
                // truncation with no residual allocation.
                const u64 size=r64(p+8);
                if(!size){
                    if(r32(p+104))return corrupt;
                    for(u32 j=40;j<100;j+=4)if(r32(p+j))return corrupt;
                }else{
                    if(size%512||size>max_directory)return corrupt;
                    Node folder;TRY(node(i,"/",folder));
                    u8 names[24];TRY(data(folder,0,names,sizeof names));
                    const u32 up=r32(names+12);
                    if(up<2||up>=slots()||!refs[up]||(r16(table+128ull*up)&0170000)!=0040000)
                        return corrupt;
                    TRY(entries(folder,[](u32,const char*){return unsupported;},table,up));
                }
            }
            if(!orphans.p)TRY(orphans.alloc(h,ceildiv(slots(),8)));
            mark(orphans.p,i,true);
        }
        if(!count&&field(1112)==1&&r64(sb.p+1104)==F/512&&typed_names())
            proof.counters_only=true;
        else if(count!=field(1112))return corrupt;
        if(count)TRY(proof.blocks.alloc(h,ceildiv(total,8)));
        return ok;
    }
    // Finish a single, one-fragment rmdir only if all live names
    // and storage have been proved. The old primary totals must
    // describe exactly one more directory and its outstanding space.
    int resume_rmdir(const Replay&proof,const u8*table,const u32*refs,
                     const u8*claims,u64 pending,u32 last)const{
        if(field(1216)||field(1116)||field(1112)!=1||r64(sb.p+1104)!=F/512)return corrupt;
        u64 folders=0,free_inodes=0;
        for(u32 g=0;g<groups;g++){
            folders+=((const u32*)folder_counts.p)[g];
            free_inodes+=ipg-set_bits(used(g),ipg);
        }
        const u64 prior_free=u64(field(196))*R+field(204);
        if(folders+1!=field(192)||set_bits(claims,total)!=prior_free+1)return corrupt;
        if(proof.counters_only)
            return !pending&&free_inodes==u64(field(200))+1?ok:corrupt;
        if(!proof.cleared_dir||free_inodes!=field(200)||pending!=F/512||
           !last||last>=total||protected_fragment(last))return corrupt;
        // The only unowned fragment must still identify the exact empty
        // directory, with an independently reachable live parent.
        u8 pair[512];TRY(read(u64(last)*F,pair,512));
        const u32 up=r32(pair+12);
        if(up<2||up>=slots()||!refs[up]||(r16(table+128ull*up)&0170000)!=0040000||
           r16(pair+16)!=500||!canonical_pair(pair,proof.cleared_dir,up))return corrupt;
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
            if(op==2&&type!=0040000&&d!=i&&off>=24&&off<r64(parent+8)&&r16(p+12)){
                ev.parent=d;ev.remove_offset=off;
            }
            if(op==2&&type==0040000){
                // FreeBSD records the name with nlink 2, the self
                // reference with nlink 1 and the parent's loss of "..".
                if(d!=i&&off>=24&&off<r64(parent+8)&&r16(p+12)==2){
                    ev.parent=d;ev.remove_offset=off;ev.names=ev.names?2:1;
                }else if(d==i&&!off&&r16(p+12)==1)ev.dots=ev.dots?2:1;
                else if(d!=i&&off==12&&r16(p+12)>=3){
                    ++ev.subdirs;
                    auto&child=proof.entry(d);
                    child.up=child.up?UINT32_MAX:i;
                }
            }
            if(op==1)++ev.adds;else ++ev.drops;
            return ok;
        }
        if(op==3||op==4){
            const u64 block=r64(p+8);
            // jb_blkno is already the first fragment. jb_frags is
            // the total extent length, including any previous prefix.
            // FreeBSD blk_build normalises the offset from jb_blkno.
            const u32 frags=r16(p+24),old=r16(p+26);
            if(!block||block>=total||!frags||old>frags||(op==4&&old)||
               block%R+frags>R||block+frags>total)return corrupt;
            const u32 group=block/fpg,offset=block%fpg;
            if(protected_fragment(group*fpg+offset))return corrupt;
            // Only a block operation for this inode can explain a stale
            // di_blocks. A fragment extension accounts for the delta.
            ev.changed_frags+=frags-old;
            if(!proof.latest.p)TRY(proof.latest.alloc(h,ceildiv(total,R)));
            // Record the final use of each physical block. A NEWBLK
            // record never proves the contents of an indirect page.
            u8&kind=proof.latest.p[block/R];kind=4;
            const u64 lbn=r64(p+16);
            if(op==4&&(lbn>>63)&&0-lbn>=12){
                // A metadata LBN is the negated first reachable data
                // LBN minus the level (zero for a single indirect).
                const u64 magnitude=0-lbn,level=magnitude&3,fan=B/4;
                if(level>2||block%R||frags!=R)return corrupt;
                u64 base=12,span=fan;
                for(u32 j=0;j<level;j++){base+=span;span*=fan;}
                const u64 first=magnitude-level,limit=12+fan+fan*fan+fan*fan*fan;
                if(first<base||first>=limit||(first-base)%span)return corrupt;
                kind=1+level;
            }
            for(u32 j=0;j<frags;j++)mark(proof.blocks.p,block+j,true);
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
    // JOP_FREEBLK can detach a tree with only one journal record.
    // Never interpret a live, subsequently reused or already free page
    // as an array of addresses. Claims are independently rebuilt from
    // every directory, live inode and orphan before reaching this pass.
    int detached_trees(Replay&proof,const u8*claims){
        if(!proof.latest.p)return ok;
        Buffer seen;const auto n=proof.latest.size;
        auto walk=[&](auto&&self,u32 f,u32 depth)->int{
            if(cancelled(h))return busy;
            if(!f||f%R||f>total-R)return corrupt;
            const u32 g=f/fpg,at=f%fpg;
            if(protected_fragment(g*fpg+at))return corrupt;
            if(!seen.p)TRY(seen.alloc(h,ceildiv(n,8)));
            if(bit(seen.p,f/R))return corrupt;
            mark(seen.p,f/R,true);
            u32 free=0,live=0;
            for(u32 j=0;j<R;j++){
                free+=isfree(f+j);
                live+=!bit(claims,f+j);
            }
            if(live==R||free==R)return ok;
            if(live||free)return unsupported;
            for(u32 j=0;j<R;j++)mark(proof.blocks.p,f+j,true);
            if(!depth)return ok;
            Buffer page;TRY(page.alloc(h,B,false));TRY(read(u64(f)*F,page.p,B));
            for(u32 j=0;j<B;j+=4){
                const u32 child=r32(page.p+j);if(!child)continue;
                if(child%R||child>total-R||bit(seen.p,child/R))return corrupt;
                // Explicitly logged children have their own evidence.
                // A later allocation supersedes the old pointer.
                if(proof.latest.p[child/R])continue;
                TRY(self(self,child,depth-1));
            }
            return ok;
        };
        for(u32 j=0;j<n;j++){
            const auto kind=proof.latest.p[j];
            if(kind&&kind<=3)TRY(walk(walk,j*R,kind));
        }
        return ok;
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
        // Only complete segments advance the oldest-live boundary.
        // A partial write can precede a later asynchronous completion.
        // Retain physical order so a misplaced sector cannot fill a gap.
        Buffer positions;TRY(positions.alloc(h,sizeof(u32)*(n.size/sector),false));
        auto pos=(u32*)positions.p;
        u64 oldest=0;
        u32 seen=0;
        const u32 per=sector/32-1;
        for(u32 at=0;at<n.size;){
            if(cancelled(h))return busy;
            auto header=file.p+at;
            if(r64(header+24)!=epoch){at+=sector;continue;}
            const u64 seq=r64(header),first=r64(header+8);
            const u32 count=r16(header+16),blocks=r16(header+18);
            if(!blocks||!count||blocks>B/sector||count>per*blocks||first>seq||
               blocks*sector>n.size-at||r32(header+20))return corrupt;
            u32 part=1;
            for(;part<blocks;part++){
                auto rest=header+part*sector;
                if(r64(rest)!=seq||r64(rest+24)!=epoch)break;
                // FreeBSD repeats the complete jsegrec at every sector.
                if(!same(header,rest,32))return corrupt;
            }
            if(part==blocks){
                oldest=max(oldest,first);
                pos[seen++]=at;
            }
            at+=part*sector;
        }
        u32 start=0;
        while(start<seen&&r64(file.p+pos[start])!=oldest)++start;
        if(start==seen)return corrupt;
        TRY(proof.refs.alloc(h,u64(slots())*sizeof(RefProof)));
        TRY(proof.blocks.alloc(h,ceildiv(total,8)));
        u64 last=oldest;
        bool gap=false;
        for(u32 k=0;k<seen;k++){
            if(cancelled(h))return busy;
            auto header=file.p+pos[(start+k)%seen];
            const auto seq=r64(header);
            if(seq<oldest)continue;
            if((k&&seq<=last)||seq-oldest>=n.size/sector)return corrupt;
            // As in fsck_ffs suj_prune, the kernel only completes
            // dependencies up to the first hole in sequence space.
            if(k&&seq-last!=1)gap=true;
            last=seq;
            if(gap)continue;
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
