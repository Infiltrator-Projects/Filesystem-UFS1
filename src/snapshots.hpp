    bool shared_snapshot=false;
    // Mark only complete blocks of regular files in the audited original
    // image. Never share metadata, fragments, indirect pages or snapshots.
    // The normal writer stages replacement data in free space and retires
    // the old blocks. In-place overwrites stay disabled while a view shares.
    int shareable_data(Buffer&eligible,u8*original,bool transfer=false)const{
        TRY(eligible.alloc(h,ceildiv(ceildiv(total,R),8)));
        for(u32 i=3;i<slots();i++)if(allocated(i)&&i!=journal&&!quota_inode(i)){
            if(cancelled(h))return busy;
            auto p=original+128ull*i;
            const bool saved=r32(p+100)&snapshot_flag;
            if((r16(p)&0170000)!=0100000||(saved&&!transfer))continue;
            const u64 bytes=r64(p+8);
            TRY(allocated_tree(p,bytes,[&](u8*ptr,u64 j){
                const u32 f=r32(ptr);
                // An earlier view can own a former file block at its own
                // logical address. Only existing views can inherit it when
                // that owner goes away. Never share private copies or hints.
                if(saved&&(j>=total/R||j*R!=f))return ok;
                if(j<bytes/B&&f>=first_data()&&f%R==0&&f<=total-R)
                    mark(eligible.p,f/R,true);
                return ok;
            },[](u8*,u8*){return ok;}));
        }
        return ok;
    }
    // Transfer a retired block to the first view that still reads it.
    // Further views reference the same bytes without another charge.
    // Materialise all other live pointers before publishing changes.
    int freeze_snapshot(Stage&s){
        if(!shared_snapshot)return ok;
        // The oldest snapshots own the blocks that later views mark
        // BLK_SNAP. Visit in time order so a displaced indirect block
        // becomes BLK_NOCOPY in every younger snapshot, including a
        // new view staged in this transaction.
        Buffer eligible;
        {
            Buffer original;TRY(table(original));TRY(shareable_data(eligible,original.p,true));
        }
        u64 cursor=align(first_data(),R);
        for(u32 pos=1116;pos<1196&&field(pos);pos+=4)
            TRY(freeze_one(s,field(pos),cursor,eligible.p));
        return ok;
    }
    int freeze_one(Stage&s,u32 ino,u64&cursor,const u8*eligible){
        if(ino<3||ino>=slots()||!bit(s.inodes.p,ino))return corrupt;
        const bool fresh=!allocated(ino);
        u8*p=s.table.p+128ull*ino;
        if(!(r32(p+100)&snapshot_flag))return corrupt;
        const u32 fan=B/4;
        const u64 blocks=ceildiv(total,R),end=r64(p+8)/B;
        u64 stored=r32(p+104);
        Buffer data;TRY(data.alloc(h,B,false));
        auto store=[&](u8*ptr,const u8*payload){
            for(;cursor+R<=total;cursor+=R){
                u32 k=0;while(k<R&&bit(s.map.p,cursor+k))++k;
                if(k!=R)continue;
                for(k=0;k<R;k++)mark(s.map.p,cursor+k,false);
                TRY(write(cursor*F,payload,B));TRY(verify(cursor*F,payload,B));
                w32(ptr,cursor);cursor+=R;return ok;
            }
            return full;
        };
        auto copy=[&](auto&self,u8*ptr,u64 j,u64 span,u32 level,bool&changed)->int{
            if(j>=end)return ok;
            const u32 f=r32(ptr);
            if(!level){
                if(f==2&&j<total/R&&bit(s.retire.p,j*R)){
                    for(u32 k=1;k<R;k++)if(!bit(s.retire.p,j*R+k))return corrupt;
                    w32(ptr,1);changed=true;
                }
                if(f)return ok;
                if(j>=blocks)return corrupt;
                if(cancelled(h))return busy;
                if(eligible&&bit(eligible,j)){
                    const u32 at=j*R;
                    const bool released=bit(s.retire.p,at);
                    for(u32 k=0;k<R;k++)
                        if(bit(s.map.p,at+k)||bit(s.retire.p,at+k)!=released)return corrupt;
                    if(fresh&&released)return corrupt;
                    if(!released){s.retained_shares=true;return ok;}
                    // FreeBSD accepts a self-addressed snapshot leaf. The
                    // bytes stay put. Only the owning inode changes.
                    stored+=B/512;if(stored>UINT32_MAX)return full;
                    for(u32 k=0;k<R;k++)mark(s.retire.p,at+k,false);
                    w32(ptr,at);changed=true;return ok;
                }
                if(fresh)return corrupt;
                const u32 amount=min(B,u64(total)*F-j*B);
                if(amount<B)memset(data.p+amount,0,B-amount);
                TRY(read(j*B,data.p,amount));
                stored+=B/512;if(stored>UINT32_MAX)return full;
                TRY(store(ptr,data.p));changed=true;return ok;
            }
            if(!f)return unsupported;
            if(fresh){
                if(f%R||f>total-R)return corrupt;
                for(u32 k=0;k<R;k++)if(!isfree(f+k)||bit(s.map.p,f+k))return corrupt;
            }else TRY(valid(f,R));
            Buffer page;TRY(page.alloc(h,B,false));TRY(read(u64(f)*F,page.p,B));
            bool replace=false;const u64 step=span/fan;
            for(u32 k=0;k<fan&&j+k*step<end;k++)
                TRY(self(self,page.p+4*k,j+k*step,step,level-1,replace));
            if(replace){TRY(store(ptr,page.p));retire(s,f,R);changed=true;}
            return ok;
        };
        bool changed=false;
        for(u32 j=0;j<12;j++)TRY(copy(copy,p+40+4*j,j,1,0,changed));
        u64 at=12,span=fan;
        for(u32 level=1;level<=3;level++,at+=span,span*=fan)
            TRY(copy(copy,p+84+4*level,at,span,level,changed));
        w32(p+104,stored);return ok;
    }
    int snapshot_create(const char*label,u64*id){
        if(classic)return unsupported;
        if(!label||!*label||!id)return invalid;
        u32 slot=1116;
        while(slot<1196&&field(slot))slot+=4;
        if(slot==1196)return full;
        // A bare label denotes a root entry. An absolute path can
        // select any existing user directory. Use ordinary lookup for
        // every component, including the final missing name.
        char root_path[258]="/";
        const char*path=label;
        if(*path!='/'){
            u32 n=0;
            while(label[n]){
                if(n>=255||label[n]=='/')return invalid;
                root_path[n+1]=label[n];++n;
            }
            path=root_path;
        }
        if(!path[1])return invalid;
        if(internal_path(path))return denied;
        const char*leaf=path+1;
        for(const char*t=leaf;*t;t++)if(*t=='/')leaf=t+1;
        Node other;u32 parent=0;int rc=find(path,other,&parent);
        if(rc!=missing)return rc?rc:exists;
        Node folder;TRY(node(parent,"",folder));
        if(folder.type!=dir||folder.attrs&(immutable|append_only))return denied;
        TRY(audit(false));Stage s;TRY(prepare(s));
        u32 ino=3;while(ino<slots()&&bit(s.inodes.p,ino))++ino;
        if(ino==slots())return full;
        auto p=s.table.p+128ull*ino;
        const u32 gen=r32(p+108)+1;const u64 time=now(h);
        memset(p,0,128);w16(p,0100400);w16(p+2,1);
        for(u32 k=16;k<=32;k+=8){w32(p+k,time/1000000000);w32(p+k+4,time%1000000000);}
        w32(p+100,snapshot_flag);w32(p+108,gen?gen:1);mark(s.inodes.p,ino,true);
        const u32 blocks=ceildiv(total,R),fan=B/4;
        // Other snapshots appear as empty files in a saved filesystem.
        // Project their claims out of private cylinder-group copies.
        // Avoid recursively copying snapshots and their indirect trees.
        Volume image(h);Buffer table_copy,summary;
        const bool older=slot!=1116,projected=older||journalled();
        Buffer excluded;
        if(projected){
            TRY(image.open());TRY(image.table(table_copy));
            if(journalled())TRY(excluded.alloc(h,ceildiv(blocks,8)));
            auto exclude=[&](u32 id,bool log){
                auto prior=table_copy.p+128ull*id;
                auto forget=[&](u32 f){
                    if(f<=2)return log?corrupt:ok;
                    if(f%R||f>total-R)return corrupt;
                    if(log)mark(excluded.p,f/R,true);
                    for(u32 j=0;j<R;j++)mark(image.avail((f+j)/fpg),(f+j)%fpg,true);
                    return ok;
                };
                TRY(allocated_tree(prior,r64(prior+8),[&](u8*ptr,u64){
                    return forget(r32(ptr));
                },[&](u8*ptr,u8*){return forget(r32(ptr));}));
                memset(prior+40,0,60);w64(prior+8,0);w32(prior+104,0);
                w32(prior+100,r32(prior+100)&~snapshot_flag);
                return ok;
            };
            // FreeBSD expunges the SUJ contents, including indirect blocks.
            // Keep the empty protected inode and use BLK_NOCOPY for the log.
            if(journalled())TRY(exclude(journal,true));
            for(u32 pos=1116;pos<slot;pos+=4){
                TRY(exclude(field(pos),false));
                w32(image.sb.p+pos,0);
            }
            TRY(image.count_directories(table_copy.p));TRY(image.counts(&summary));
        }
        auto project=[&](u64 start,u8*out,u32 length){
            if(!projected)return;
            auto overlay=[&](u64 offset,const u8*src,u64 n){
                u64 lo=max(start,offset),hi=min(start+length,offset+n);
                if(lo<hi)memcpy(out+(lo-start),src+(lo-offset),hi-lo);
            };
            overlay(super,image.sb.p,super);
            overlay(u64(summary_at())*F,summary.p,summary.size);
            const u32 g=start/F/fpg;
            const u64 backup=(base(g)+sblk)*F;
            w64(image.sb.p+992,backup);overlay(backup,image.sb.p,super);
            w64(image.sb.p+992,super);
            overlay((base(g)+cblk)*F,image.cg(g),cgbytes);
            overlay(ipos(g*ipg),table_copy.p+u64(g)*ipg*128,u64(ipg)*128);
        };
        auto needed=[&](u32 j){
            const u64 start=u64(j)*R;
            for(u32 k=0;k<R&&start+k<total;k++)if(!(projected?image.isfree(start+k):isfree(start+k)))return true;
            return false;
        };
        u64 stored=0;
        for(u32 j=0;j<blocks;j++){
            if(!(j%4096)&&cancelled(h))return busy;
            if(needed(j))++stored;
        }
        // Compare the complete eager tree with space available in
        // aligned blocks. Indirect pages and the tail must be private.
        auto hint_blocks=[&](u64 copies){
            u64 n=1;
            while(ceildiv(8*(1+copies+n),B)>n)n=ceildiv(8*(1+copies+n),B);
            return n;
        };
        Buffer eligible;
        {
            const u64 hints=hint_blocks(stored);
            u64 required=stored+hints+1; // allow a replacement root block
            u64 left=blocks+hints>12?blocks+hints-12:0,span=fan;
            for(u32 depth=1;depth<=3&&left;depth++,span*=fan){
                const u64 count=min(left,span);left-=count;
                for(u64 step=fan;step<=span;step*=fan)required+=ceildiv(count,step);
            }
            if(required>s.free_blocks){
                TRY(shareable_data(eligible,s.table.p));
                for(u32 j=0;j<blocks;j++)if(bit(eligible.p,j)){
                    if(!needed(j)||!stored)return corrupt;
                    --stored;s.retained_shares=true;
                }
            }
        }
        auto shared=[&](u32 j){return eligible.p&&bit(eligible.p,j);};
        // The final list is a sorted array of 64-bit logical block
        // numbers, prefixed with its own length (including the count).
        const u64 tail=hint_blocks(stored);
        const u64 end=blocks+tail;
        if(end*B>r64(sb.p+1328)||(stored+tail)*(B/512)>UINT32_MAX||
           end>12+u64(fan)*(1+u64(fan)*(1+fan)))return full;
        Buffer hints,scratch;
        TRY(hints.alloc(h,tail*B));TRY(scratch.alloc(h,B));
        w64(hints.p,stored+tail+1);u64 next=1;
        for(u32 j=0;j<blocks;j++)if(needed(j)&&!shared(j))w64(hints.p+8*next++,j);
        for(u64 j=blocks;j<end;j++)w64(hints.p+8*next++,j);
        u64 cursor=align(first_data(),R),used_blocks=0;
        auto save_block=[&](u8*ptr,const u8*data){
            for(;cursor+R<=total;cursor+=R){
                u32 j=0;while(j<R&&bit(s.map.p,cursor+j))++j;
                if(j!=R)continue;
                for(j=0;j<R;j++)mark(s.map.p,cursor+j,false);
                TRY(write(cursor*F,data,B));TRY(verify(cursor*F,data,B));
                w32(ptr,cursor);cursor+=R;++used_blocks;return ok;
            }
            return full;
        };
        auto save=[&](auto&self,u8*ptr,u64 index,u64 span,u32 level)->int{
            if(index>=end)return ok;
            if(cancelled(h))return busy;
            if(level){
                Buffer page;TRY(page.alloc(h,B));
                const u64 step=span/fan;
                for(u32 i=0;i<fan&&index+i*step<end;i++)
                    TRY(self(self,page.p+4*i,index+i*step,step,level-1));
                return save_block(ptr,page.p);
            }
            if(index>=blocks)return save_block(ptr,hints.p+(index-blocks)*B);
            if(shared(index)){w32(ptr,0);return ok;}
            if(!needed(index)){
                // A previous snapshot owns BLK_SNAP blocks in the live
                // volume. BLK_NOCOPY denotes an ordinary free block.
                const bool log=excluded.p&&bit(excluded.p,index);
                w32(ptr,older&&!log&&!isfree(index*R)?2:1);return ok;
            }
            const u32 size=min(B,u64(total)*F-index*B);
            if(size<B)memset(scratch.p+size,0,B-size);
            TRY(read(index*B,scratch.p,size));project(index*B,scratch.p,size);
            return save_block(ptr,scratch.p);
        };
        for(u32 i=0;i<12;i++)TRY(save(save,p+40+4*i,i,1,0));
        u64 at=12,span=fan;
        for(u32 level=1;level<=3;level++,at+=span,span*=fan)
            TRY(save(save,p+84+4*level,at,span,level));
        if(used_blocks*(B/512)>UINT32_MAX)return full;
        w64(p+8,end*B);w32(p+104,used_blocks*(B/512));
        TRY(names(s,parent,nullptr,ino,leaf));w32(sb.p+slot,ino);
        rc=commit(s,false);
        if(rc){if(!failed)w32(sb.p+slot,0);return rc;}
        *id=ino;return ok;
    }
    // When an older snapshot is removed, FreeBSD changes the newer
    // snapshots' BLK_SNAP references to BLK_NOCOPY. Count the changed
    // pointer pages first. Stage only those pages, never a data payload.
    int detach_snapshot(Stage&s,u32 slot,u32 last){
        if(slot==last)return ok;
        u64 bytes=0;
        for(unsigned pass=0;pass<2;pass++){
            u64 offset=0;
            for(u32 pos=slot+4;pos<=last;pos+=4){
                auto p=s.table.p+128ull*field(pos);
                bool changed=false;
                TRY(allocated_tree(p,r64(p+8),[&](u8*ptr,u64 j){
                    if(r32(ptr)!=2||j>=total/R||!bit(s.retire.p,j*R))return ok;
                    for(u32 k=1;k<R;k++)if(!bit(s.retire.p,j*R+k))return corrupt;
                    if(pass)w32(ptr,1);
                    if(j>=12)changed=true;
                    return ok;
                },[&](u8*ptr,u8*page){
                    if(!changed)return ok;
                    changed=false;
                    if(pass){
                        if(offset+B+4>bytes)return corrupt;
                        memcpy(s.snapshot_pages.p+offset,ptr,4);
                        memcpy(s.snapshot_pages.p+offset+4,page,B);
                    }
                    offset+=B+4;
                    return ok;
                }));
            }
            if(pass){if(bytes!=offset)return corrupt;}
            else{bytes=offset;if(bytes)TRY(s.snapshot_pages.alloc(h,bytes,false));}
        }
        return ok;
    }
    int snapshot_remove(u64 id){
        if(classic)return unsupported;
        if(!id||id>UINT32_MAX||!has_snapshot(id))return missing;
        TRY(audit(false));
        u32 last=1116;
        while(last<1192&&field(last+4))last+=4;
        u32 slot=1116;while(slot<last&&field(slot)!=id)slot+=4;
        Stage s;TRY(prepare(s));u8*p=s.table.p+id*128;
        if(!(r32(p+100)&snapshot_flag)||r16(p+2)!=1)return corrupt;
        // Find the single native directory reference, including a snapshot
        // created by FreeBSD in a subdirectory.
        char name[256]{};u32 parent=0;
        for(u32 i=2;i<slots();i++)if(allocated(i)&&(r16(s.table.p+128ull*i)&0170000)==0040000){
            Node d;TRY(node(i,"/",d));
            TRY(entries(d,[&](u32 k,const char*key){
                if(k!=id)return ok;
                if(parent)return corrupt;
                parent=i;memcpy(name,key,len(key)+1);return ok;
            }));
        }
        if(!parent)return corrupt;
        TRY(allocated_tree(p,r64(p+8),[&](u8*ptr,u64){
            if(r32(ptr)>2)retire(s,r32(ptr),R);
            return ok;
        },[&](u8*ptr,u8*){retire(s,r32(ptr),R);return ok;}));
        // The group freeze pass handles these markers itself when a
        // shared view survives. Otherwise update the saved pages here.
        if(!shared_snapshot)TRY(detach_snapshot(s,slot,last));
        TRY(names(s,parent,name,0,nullptr));
        auto generation=r32(p+108);memset(p,0,128);w32(p+108,generation);
        mark(s.inodes.p,id,false);
        for(u32 k=slot;k<last;k+=4)w32(sb.p+k,field(k+4));
        w32(sb.p+last,0);
        int rc=commit(s,false);
        if(rc&&!failed){
            for(u32 k=last;k>slot;k-=4)w32(sb.p+k,field(k-4));
            w32(sb.p+slot,id);
        }
        return rc;
    }
    // The primary can still name the old snapshots when a cold restart
    // follows publication of every restored alternate. Never infer the
    // saved view from a dirty copy or from a partially populated tree.
    // A dirty primary is never by itself a request to roll back.
    // Keep the session locked and require an explicit revert by inode.
    Buffer retry_rows,retry_headers,restore_primary;
    u32 restore_quotas=0;
    bool restore_layout(const u8*p,bool earlier=false)const{
        // Counts, times, names, snapshot list and epoch may go backwards.
        for(u32 k=0;k<1376;k++){
            auto in=[&](u32 lo,u32 end){return k>=lo&&k<end;};
            if(in(32,36)||in(192,208)||k==209||in(212,712)||in(848,856)||
               in(888,896)||in(992,1000)||in(1008,1040)||in(1072,1080)||
               in(1116,1196)||in(1208,1216)||in(1352,1356))continue;
            if(earlier&&in(1312,1316)&&alternate_features(p))continue;
            if(earlier&&tune_difference(k,p))continue;
            if(sb.p[k]!=p[k])return false;
        }
        return true;
    }
    bool saved_inode(const u8*p)const{
        return (r16(p)&0170000)==0100000&&r16(p+2)==1&&
            (r32(p+100)&snapshot_flag)&&!(r32(p+100)&~known_flags)&&
            !r32(p+4)&&r64(p+8)%B==0&&r64(p+8)>=(ceildiv(total,R)+1)*B;
    }
    int open_restore_source(){
        if(!editable(true)||r64(sb.p+1104)||field(1112)||field(1216))return corrupt;
        TRY(retry_headers.alloc(h,u64(super)*groups,false));
        for(u32 g=0;g<groups;g++){
            if(cancelled(h))return busy;
            const u64 pos=(base(g)+sblk)*F;
            auto a=retry_headers.p+u64(g)*super;
            TRY(read(pos,a,super));
            if(!restore_layout(a,a[209]==1&&!r32(a+1116))||a[209]>1||
               (r64(a+992)!=pos&&(g||B!=65536||r64(a+992)!=super||!a[209])))return corrupt;
            // Every copy is either an earlier header with the same
            // snapshot roster or a completed copy of the restored view.
            if(r32(a+1116)){
                if(!same(a+1116,sb.p+1116,80))return corrupt;
            }else if(!a[209])return corrupt;
        }
        TRY(retry_rows.alloc(h,20*128));
        bool source=false;
        for(u32 j=0;j<20&&field(1116+4*j);j++){
            auto p=retry_rows.p+j*128;
            TRY(read(ipos(field(1116+4*j)),p,128));
            source|=saved_inode(p);
        }
        if(!source)return corrupt;
        if(journalled()){
            // The root directory can be between versions. Locate the
            // protected inode, then require the saved namespace to bind
            // exactly that inode and generation to .sujournal.
            Buffer rows;TRY(table(rows));
            journal=0;
            for(u32 i=3;i<slots();i++){
                const auto p=rows.p+u64(i)*128;
                if((r16(p)&0170000)!=0100000||(r32(p+100)&0x120000)!=0x120000||
                   r64(p+8)<journal_bytes||r64(p+8)%B)continue;
                if(journal||r16(p+2)!=1||r32(p+100)&snapshot_flag)return corrupt;
                journal=i;journal_epoch=r64(p+120);
            }
            const u64 epoch=r64(sb.p+1208);
            if(!journal||!epoch||epoch>INT64_MAX||
               (epoch!=journal_epoch&&epoch-1!=journal_epoch))return corrupt;
        }
        return ok;
    }
    int restored_header(Buffer&candidate){
        if(classic||!dirty||!field(1116)||readonly(h)||field(24)||
           u64(sblk)*F<2*super||u64(cblk)*F<u64(sblk)*F+super)return corrupt;
        for(u32 off=1116;off<1196;off+=4){
            const u32 id=field(off);if(!id)continue;
            if(id<3||id>=slots())return corrupt;
            for(u32 j=1116;j<off;j+=4)if(!field(j)||field(j)==id)return corrupt;
        }
        TRY(candidate.alloc(h,super,false));
        Buffer other;TRY(other.alloc(h,super,false));
        for(u32 g=0;g<groups;g++){
            if(cancelled(h))return busy;
            const u64 pos=(base(g)+sblk)*F;
            auto p=g?other.p:candidate.p;
            TRY(read(pos,p,super));
            if(p[209]!=1||r64(p+992)!=pos)return corrupt;
            w64(p+992,super);
            if(g&&!same(p,candidate.p,super))return corrupt;
        }
        auto p=candidate.p;
        for(u32 off=1116;off<1196;off+=4)if(r32(p+off))return corrupt;
        if(!restore_layout(p)||r64(p+848))return corrupt;
        // Check the primary we would publish against the physical maps,
        // namespace, link counts, journal, block claims and all summaries.
        Volume checked(h);TRY(checked.open(p));
        if(checked.dirty||checked.classic||checked.be!=be||
           checked.cgs.size!=cgs.size||!same(checked.cgs.p,cgs.p,cgs.size))return corrupt;
        return ok;
    }
    int complete_restore(u64&number){
        Buffer fresh;TRY(restored_header(fresh));
        if(!same(fresh.p,restore_primary.p,super))return corrupt;
        if(restore_quotas){
            Volume checked(h);TRY(checked.open(fresh.p));
            TRY(checked.bind_quotas(restore_quotas));
        }
        if(cancelled(h))return busy;
        failed=true;TRY(flush());
        TRY(write(super,fresh.p,super));TRY(flush());TRY(verify(super,fresh.p,super));
        restore_primary.reset();recent.ino=0;TRY(open());
        if(restore_quotas){TRY(bind_quotas(restore_quotas));restore_quotas=0;}
        failed=false;number=1;return ok;
    }
    // Expunged older snapshots remain as zero-length placeholders.
    // Recount only the owners in the destination inode table. Never
    // allocate memory proportional to a sparse quota file or high UID.
    int restore_usage(u8*data,const u32*map,u64 pages,const u8*shared){
        Buffer rows;TRY(table(rows));
        for(u32 kind=0;kind<2;kind++){
            const auto&q=quotas[kind];if(!q.ino)continue;
            SparseCharges a;TRY(a.ids.alloc(h,u64(slots())*4,false));
            auto owner=[&](u32 i){return r32(rows.p+128ull*i+112+4*kind);};
            for(u32 i=2;i<slots();i++)if(allocated(i))a.keys()[a.count++]=owner(i);
            if(!a.count)return corrupt;
            a.sort_unique();
            TRY(a.accounts.alloc(h,u64(a.count)*sizeof(SparseCharges::Account)));
            for(u32 i=2;i<slots();i++)if(allocated(i)){
                const auto k=a.lower(owner(i));if(k==a.count)return corrupt;
                auto&use=a.at(k).after;
                use.inodes++;use.blocks+=r32(rows.p+128ull*i+104);
            }
            const auto inode=rows.p+128ull*q.ino;
            for(u32 k=0;k<a.count;k++){
                const auto uid=a.keys()[k];if(uid>=q.rows())return corrupt;
                const u64 offset=q.header+u64(uid)*q.width;
                u32 f=0;TRY(pointer(inode,offset/B,f));
                if(!f||offset%B+q.width>B)return corrupt;
                const u64 physical=u64(f)*F+offset%B;
                if(physical+q.width>u64(total)*F||physical%B+q.width>B)return corrupt;
                const u32 index=map[physical/B];if(!index||index>pages)return corrupt;
                auto row=data+u64(index-1)*B+physical%B;
                auto&account=a.at(k);const auto use=account.after;
                const u32 width=q.width/8;
                // Only reductions in charged sectors are explained by
                // expunging snapshots. Limits, timers and the number of
                // allocated inodes must survive unchanged.
                const auto old=get(row+2*width,width,q.header||be);
                if(get(row+5*width,width,q.header||be)!=use.inodes||old<use.blocks)return corrupt;
                if(old==use.blocks)continue;
                if(bit(shared,physical/B))return unsupported;
                memcpy(account.row,row,q.width);
                TRY(quota_row(q,account.row,uid,use,use,account.row));
                memcpy(row,account.row,q.width);
            }
        }
        return ok;
    }
    // Resolve the saved and shared parts of a snapshot. Stage
    // and validate its full set of live blocks before the first write.
    int snapshot_revert(u64 id){
        if(external_inode())return busy;
        if(classic)return unsupported;
        if(!id||id>UINT32_MAX||!has_snapshot(id))return missing;
        const bool retry=retry_rows.p!=nullptr;
        const auto blocks=ceildiv(total,R);
        u8 p[128];
        if(retry){
            TRY(verify(super,sb.p,super));
            for(u32 g=0;g<groups;g++){
                TRY(verify((base(g)+cblk)*F,cg(g),cgbytes));
                TRY(verify((base(g)+sblk)*F,retry_headers.p+u64(g)*super,super));
            }
            u32 j=0;while(j<20&&field(1116+4*j)!=id)++j;
            if(j==20)return missing;
            memcpy(p,retry_rows.p+j*128,128);
            if(!saved_inode(p))return corrupt;
            TRY(verify(ipos(id),p,128));
        }else{
            TRY(audit(false));TRY(inode(id,p));
        }
        Buffer indices,contents;TRY(indices.alloc(h,blocks*4));
        auto map=(u32*)indices.p;
        // Zero in the map means a hole. Store a one-based fragment
        // number so that a shared logical block zero is representable.
        const u64 end=r64(p+8)/B,fan=B/4;
        u64 amount=blocks,owned=0,branches=0,tails=0,hints=0,seen=0,last_hint=0;
        Buffer sources,shared;
        TRY(sources.alloc(h,ceildiv(blocks,8)));
        TRY(shared.alloc(h,ceildiv(blocks,8)));
        memset(shared.p,255,shared.size);
        auto claim_source=[&](u32 f){
            if(!f||f%R||f>total-R||bit(sources.p,f/R)||
               protected_fragment(f))return corrupt;
            mark(sources.p,f/R,true);++owned;return ok;
        };
        for(u64 j=0;j<blocks;j++)map[j]=j*R+1;
        TRY(allocated_tree(p,r64(p+8),[&](u8*ptr,u64 index){
            const u32 f=r32(ptr);
            if(f>2)TRY(claim_source(f));
            if(index<blocks){
                mark(shared.p,index,false);
                if(f>2)map[index]=f+1;
                else {map[index]=0;--amount;}
            }else{
                // A zero leaf in the data range means a shared block.
                // Neither index pages nor the native hint list may be
                // missing. Each hint names a private copy, never a zero.
                if(f<=2||index!=blocks+tails++)return corrupt;
                Buffer page;TRY(page.alloc(h,B,false));TRY(read(u64(f)*F,page.p,B));
                if(index==blocks){
                    hints=r64(page.p);
                    if(!hints||hints>(end-blocks)*(B/8)||hints>end+1)return corrupt;
                    seen=1;
                }
                for(u32 off=index==blocks?8:0;off<B&&seen<hints;off+=8,++seen){
                    const u64 k=r64(page.p+off);
                    if(k>=end||(seen>1&&k<=last_hint)||
                       (k<blocks&&(!map[k]||bit(shared.p,k))))return corrupt;
                    last_hint=k;
                }
            }
            return ok;
        },[&](u8*ptr,u8*){++branches;return claim_source(r32(ptr));},retry));
        u64 required=0,left=end>12?end-12:0,span=fan;
        for(u32 level=1;level<=3&&left;level++,span*=fan){
            const u64 n=min(left,span);left-=n;
            for(u64 step=fan;step<=span;step*=fan)required+=ceildiv(n,step);
        }
        if(!amount||left||branches!=required||tails!=end-blocks||seen!=hints||
           owned*(B/512)!=r32(p+104))return corrupt;
        for(u64 k=super/B;k<ceildiv(2*super,B);k++)
            if(!map[k]||bit(shared.p,k))return corrupt;
        // The snapshot deliberately has no old transactions. Reuse the
        // live journal's verified allocation only where the saved view
        // has holes. Keep its pointer pages and zero all payload blocks.
        Buffer journal_data;u8 current[128]{};
        if(journalled()){
            if(retry){
                TRY(read(ipos(journal),current,128));
                if(r64(current+120)!=journal_epoch)return corrupt;
            }else TRY(inode(journal,current));
            TRY(journal_data.alloc(h,ceildiv(blocks,8)));
            auto include=[&](u32 f,bool data){
                if(f%R||f>total-R||map[f/R]||bit(sources.p,f/R))return corrupt;
                map[f/R]=f+1;mark(journal_data.p,f/R,data);++amount;
                return ok;
            };
            TRY(allocated_tree(current,r64(current+8),[&](u8*ptr,u64){
                return include(r32(ptr),true);
            },[&](u8*ptr,u8*){return include(r32(ptr),false);},retry));
        }
        // FreeBSD may transfer ownership of a freed live block to
        // its snapshot at the same logical address. Preserve it in
        // place. An indirect page or a copy of another block may only
        // occupy space proved free in the reconstructed filesystem.
        for(u64 j=0;j<blocks;j++)if(map[j]==j*R+1&&bit(sources.p,j)&&!bit(shared.p,j)){
            mark(shared.p,j,true);mark(sources.p,j,false);
        }
        TRY(contents.alloc(h,amount*B,false));
        u32 position=0;
        for(u64 k=0;k<blocks;k++)if(map[k]){
            if(cancelled(h))return busy;
            auto dst=contents.p+u64(position)*B;
            const u64 source=u64(map[k]-1)*F;
            if(source>=u64(total)*F)return corrupt;
            u32 length=min(B,u64(total)*F-source);
            if(length<B)memset(dst+length,0,B-length);
            if(journal_data.p&&bit(journal_data.p,k))memset(dst,0,length);
            else TRY(read(source,dst,length));
            map[k]=++position;
        }
        struct View {const Host*host;u8*data;u32*map;u32 block;u64 size;};
        View view{&h,contents.p,map,B,u64(total)*F};
        Host ro{};ro.abi_version=2;ro.structure_bytes=sizeof ro;
        ro.logical_sector_bytes=h.logical_sector_bytes;ro.physical_sector_bytes=h.physical_sector_bytes;
        ro.volume_bytes=h.volume_bytes;ro.maximum_transfer_bytes=h.maximum_transfer_bytes;
        ro.capabilities=IFS_FS_HOST_READ_ONLY;ro.context=&view;
        ro.allocate=[](void*c,size_t n){auto host=((View*)c)->host;return host->allocate(host->context,n);};
        ro.release=[](void*c,void*x){auto host=((View*)c)->host;host->release(host->context,x);};
        ro.read_at=[](void*c,u64 off,void*buf,u32 n){
            auto&s=*(View*)c;auto dst=(u8*)buf;
            if(off>s.size||n>s.size-off)return io;
            while(n){
                auto i=s.map[off/s.block];u32 within=off%s.block,len=min(n,s.block-within);
                if(i)memcpy(dst,s.data+u64(i-1)*s.block+within,len);
                else memset(dst,0,len);
                off+=len;dst+=len;n-=len;
            }
            return ok;
        };
        Volume restored(ro);TRY(restored.open());
        // A kernel snapshot can contain the transient fs_si pointer.
        // It has no on-disk meaning and must not be restored to media.
        memset(restored.sb.p+848,0,8);
        if(restored.be!=be||restored.F!=F||restored.B!=B||restored.total!=total||
           restored.groups!=groups||restored.ipg!=ipg||restored.fpg!=fpg||
           restored.journalled()!=journalled()||!restore_layout(restored.sb.p))return corrupt;
        // FreeBSD expunges older snapshots from the saved inode table
        // but can leave their numbers on the saved primary. Only accept
        // the earlier roster with ordinary empty placeholder files.
        for(u32 off=1116;off<1196;off+=4){
            const u32 previous=restored.field(off);
            if(!previous)continue;
            if(previous!=field(off)||previous==id||!restored.allocated(previous))return corrupt;
            for(u32 j=1116;j<off;j+=4)
                if(!restored.field(j)||field(j)==id)return corrupt;
            u8 row[128];TRY(restored.inode(previous,row));
            if((r16(row)&0170000)!=0100000||r16(row+2)!=1||r64(row+8)||
               r32(row+100)&snapshot_flag||r32(row+104))return corrupt;
        }
        memset(restored.sb.p+1116,0,80);
        // Alternate superblocks that were shared are now the live dirty
        // copies. Their geometry and addresses were verified at open.
        // Restore the clean byte only in the in-memory saved view.
        if(retry)for(u32 g=0;g<groups;g++){
            const u64 pos=(base(g)+sblk)*F+209;
            if(map[pos/B]&&bit(shared.p,pos/B))
                contents.p[u64(map[pos/B]-1)*B+pos%B]=1;
        }
        TRY(restored.audit(false,journalled()));
        // Validate the database names and layouts in the saved view
        // before writing any live sector. A database may have changed
        // inode number, length or width since this view was taken.
        const u32 policy=restore_quotas|(quotas[0].ino?1u:0u)|(quotas[1].ino?2u:0u);
        if(policy)TRY(restored.bind_quotas(policy));
        const u64 target_epoch=retry?r64(sb.p+1208):journal_epoch+1;
        if(journalled()){
            if(restored.journal!=journal||target_epoch>INT64_MAX||!target_epoch)return corrupt;
            u8 prior[128];TRY(restored.inode(journal,prior));
            if(r32(prior+108)!=r32(current+108))return corrupt;
            auto replace=[&](u64 off,const u8*src,u64 n){
                if(off>view.size||n>view.size-off)return corrupt;
                while(n){
                    const u32 page=map[off/B],pos=off%B;
                    if(!page||page>amount)return corrupt;
                    const u32 chunk=min(n,B-pos);
                    memcpy(contents.p+u64(page-1)*B+pos,src,chunk);
                    off+=chunk;src+=chunk;n-=chunk;
                }
                return ok;
            };
            auto reserve=[&](u32 f){
                for(u32 k=0;k<R;k++){
                    if(!restored.isfree(f+k))return corrupt;
                    mark(restored.avail((f+k)/fpg),(f+k)%fpg,false);
                }
                return ok;
            };
            TRY(allocated_tree(current,r64(current+8),[&](u8*ptr,u64){
                return reserve(r32(ptr));
            },[&](u8*ptr,u8*){return reserve(r32(ptr));}));
            w64(current+120,target_epoch);
            TRY(replace(restored.ipos(journal),current,128));
            w64(restored.sb.p+1208,target_epoch);
            Buffer summary;TRY(restored.counts(&summary));
            TRY(replace(u64(summary_at())*F,summary.p,summary.size));
            for(u32 g=0;g<groups;g++){
                TRY(replace((base(g)+cblk)*F,restored.cg(g),cgbytes));
                const u64 backup=(base(g)+sblk)*F;
                w64(restored.sb.p+992,backup);
                TRY(replace(backup,restored.sb.p,super));
            }
            w64(restored.sb.p+992,super);TRY(replace(super,restored.sb.p,super));
            Volume checked(ro);TRY(checked.open());TRY(checked.audit(false));
        }
        if(policy&&field(1116)!=id)
            TRY(restored.restore_usage(contents.p,map,amount,shared.p));
        for(u64 k=0;k<blocks;k++)if(!map[k]||bit(sources.p,k)){
            for(u64 j=k*R;j<min(total,(k+1)*R);j++)
                if(!restored.isfree(j))return corrupt;
            // Freezing a kernel snapshot can materialise a zero leaf
            // for storage owned by that same snapshot. A copy of those
            // free bytes is immaterial. Preserve the source in place
            // through the last barrier, even after a cold restart.
            map[k]=0;
        }
        if(retry){
            // Any new alternate is an independent copy of the exact
            // destination header. Do not overwrite conflicting evidence.
            bool earlier=false;
            for(u32 g=0;g<groups;g++){
                const auto a=retry_headers.p+u64(g)*super;
                if(r32(a+1116))continue;
                w64(restored.sb.p+992,(base(g)+sblk)*F);
                if(!same(a,restored.sb.p,super))earlier=true;
            }
            w64(restored.sb.p+992,super);
            // Before the second barrier a newfs alternate can predate
            // the entire snapshot set. Prove the complete original live
            // image is still present before accepting that case.
            if(earlier){
                Buffer original;TRY(original.alloc(h,super,false));
                memcpy(original.p,sb.p,super);original.p[209]=1;
                Volume live(h);TRY(live.open(original.p,true));
            }
        }
        const u64 sector=h.logical_sector_bytes;
        const u64 hold=ipos(id)/sector*sector;
        if(hold+sector>view.size||!map[hold/B]||bit(shared.p,hold/B))return corrupt;
        // Before dirtying the primary, prove that all shared body
        // ranges are unchanged, including any SUJ reconstruction.
        auto copy_body=[&](bool preflight){
          for(u64 k=0;k<blocks;k++)if(map[k]){
            if(preflight){
                if(cancelled(h))return busy;
                if(!bit(shared.p,k))continue;
            }
            // Keep every alternate dirty while any data or metadata is
            // still in flight. A 4 KiB layout spans two blocks per copy.
            const u64 start=k*B,lo=max(start,2*super),hi=min(start+B,view.size);
            if(lo>=hi)continue;
            const u64 backup=(base(start/F/fpg)+sblk)*F;
            auto save=[&](u64 from,u64 until){
                if(from>=until)return ok;
                auto data=contents.p+u64(map[k]-1)*B+(from-start);
                if(!bit(shared.p,k))TRY(write(from,data,until-from));
                return verify(from,data,until-from);
            };
            auto body=[&](u64 from,u64 until){
                if(hold>=until||hold<from)return save(from,until);
                TRY(save(from,hold));return save(hold+sector,until);
            };
            TRY(body(lo,min(hi,backup)));
            TRY(body(max(lo,backup+super),hi));
          }
          return ok;
        };
        TRY(copy_body(true));
        if(cancelled(h))return busy;
        recent.ino=0;failed=true;
        TRY(publish(false,true,target_epoch));TRY(publish(false,false));
        TRY(copy_body(false));TRY(flush());
        // The fully verified saved view, with its native address adjusted
        // for each copy, becomes the only candidate for explicit recovery.
        for(u32 g=0;g<groups;g++){
            const u64 pos=(base(g)+sblk)*F;
            w64(restored.sb.p+992,pos);
            TRY(write(pos,restored.sb.p,super));TRY(verify(pos,restored.sb.p,super));
        }
        w64(restored.sb.p+992,super);
        TRY(flush());
        // Retire the only remaining source reference after the verified
        // alternate copies are durable. Until then the original inode
        // and its verified shared and private blocks survive a restart.
        const auto q=contents.p+u64(map[hold/B]-1)*B+hold%B;
        TRY(write(hold,q,sector));TRY(flush());TRY(verify(hold,q,sector));
        TRY(write(super,restored.sb.p,super));TRY(flush());
        TRY(verify(super,restored.sb.p,super));
        retry_rows.reset();retry_headers.reset();TRY(open());
        if(policy){quotas[0]=restored.quotas[0];quotas[1]=restored.quotas[1];restore_quotas=0;}
        failed=false;return ok;
    }
