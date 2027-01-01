    // SPDX-License-Identifier: GPL-3.0-or-later
    // FreeBSD tunefs -j and -S. A journal is a real protected root
    // file. The generic flag setter must never activate a file by name.
    static constexpr char journal_key[]="system.ufs1.sujournal";
    int journal_size(u32&value)const{
        value=0;if(!journalled())return ok;
        Node n;TRY(find("/.sujournal",n));
        if(n.type!=file||n.size<journal_bytes||n.size>256*MiB||n.size%B||
           (n.attrs&0x120000)!=0x120000)return corrupt;
        value=n.size;return ok;
    }
    // Stage an ordinary complete, zero-filled file while the old
    // allocation map is authoritative. The caller enables SUJ only
    // after the root entry, data, index blocks and maps are durable.
    int prepare_journal(Stage&s,u32 bytes){
        Node n;const int status=find("/.sujournal",n);
        if(!status)return exists;
        if(status!=missing)return status;
        if(bytes/B>=s.free_blocks)return full;
        const u32 id=pick_inode(s,2,false);if(!id)return full;
        auto p=s.table.p+128ull*id;
        const u32 generation=r32(p+108)+1;
        clear_inode(p);w16(p,0100400);w16(p+2,1);w32(p+100,journal_flags);
        w32(p+108,generation?generation:1);inode_clock(p,16,now(h));
        mark(s.inodes.p,id,true);
        Buffer zeros;TRY(zeros.alloc(h,bytes));
        TRY(resize(s,id,bytes,{Edit::write,nullptr,nullptr,0,zeros.p,bytes}));
        TRY(names(s,2,nullptr,id,".sujournal"));
        return ok;
    }
    int change_journal(u32 requested){
        if(classic||vendor||alternate_view)return unsupported;
        if(opened||held_unlinked||accounting_enabled()||shared_snapshot||field(1116)||
           field(1216)||dirty||plan_id||cancelled(h))return busy;
        if(requested&&(requested<journal_bytes||requested>256*MiB))return invalid;
        const auto bytes=u32(align(requested,B));
        Volume edit(h);TRY(edit.open());TRY(edit.available());
        if(edit.cgs.size!=cgs.size||!same(edit.sb.p,sb.p,super)||
           !same(edit.cgs.p,cgs.p,cgs.size))return busy;
        u32 prior=0;TRY(edit.journal_size(prior));
        if(prior==bytes)return ok;
        if(prior&&bytes)return busy;
        Stage s;TRY(edit.prepare(s));
        if(bytes)TRY(edit.prepare_journal(s,bytes));
        else{
            // Disable only the verified journal of this clean volume.
            // Keep the file and its contents, as tunefs does.
            if(!edit.journal)return corrupt;
            auto p=s.table.p+128ull*edit.journal;
            if(r16(p+2)!=1||r32(p+100)!=journal_flags||r32(p+112))return unsupported;
            w32(p+100,0);w32(edit.sb.p+1312,field(1312)&~suj);
            w32(edit.sb.p+1216,0);edit.journal=0;
        }
        // No data below a live file pointer was replaced during staging.
        // Save all metadata that commit may overwrite, including the
        // special 512-byte root and each alternate's own superblock.
        Buffer inodes,summary,replicas,root;
        TRY(table(inodes));TRY(summary.alloc(h,field(156),false));
        TRY(read(u64(summary_at())*F,summary.p,summary.size));
        TRY(replicas.alloc(h,u64(groups)*super,false));
        for(u32 g=0;g<groups;g++){
            TRY(read((base(g)+sblk)*F,replicas.p+u64(g)*super,super));
            TRY(verify((base(g)+cblk)*F,cg(g),cgbytes));
        }
        if(s.small_root.p){
            TRY(root.alloc(h,512,false));TRY(read(u64(first_data())*F,root.p,512));
        }
        TRY(verify(super,sb.p,super));if(cancelled(h))return busy;
        auto apply=[&](){
            TRY(edit.commit(s,false));
            if(bytes){
                // Check the file independently before activating it.
                Node n;TRY(edit.find("/.sujournal",n));
                if(n.size!=bytes||n.attrs!=journal_flags||n.type!=file)return corrupt;
                Buffer page;TRY(page.alloc(h,B,false));
                for(u32 at=0;at<bytes;at+=B){
                    if(cancelled(h))return busy;
                    TRY(edit.data(n,at,page.p,B));
                    for(u32 i=0;i<B;i++)if(page.p[i])return io;
                }
                TRY(edit.publish(false,true));
                w32(edit.sb.p+1312,field(1312)|softdep|suj);
                w32(edit.sb.p+1216,0);
                TRY(edit.publish(true,false));TRY(edit.publish(true,true));
            }
            TRY(edit.check());TRY(edit.audit(false));
            return edit.verify(super,edit.sb.p,super);
        };
        auto undo=[&](){
            // Restore the old clean primary last. On a second failure
            // leave this session closed to additional operations.
            Buffer mark_dirty;TRY(mark_dirty.alloc(h,super,false));
            memcpy(mark_dirty.p,sb.p,super);mark_dirty.p[209]=0;
            TRY(write(super,mark_dirty.p,super));TRY(flush());
            if(root.p)TRY(write(u64(first_data())*F,root.p,512));
            for(u32 g=0;g<groups;g++){
                TRY(write(ipos(g*ipg),inodes.p+u64(g)*ipg*128,ipg*128));
                TRY(write((base(g)+cblk)*F,cg(g),cgbytes));
                TRY(write((base(g)+sblk)*F,replicas.p+u64(g)*super,super));
            }
            TRY(write(u64(summary_at())*F,summary.p,summary.size));TRY(flush());
            TRY(write(super,sb.p,super));TRY(flush());return check();
        };
        recent.ino=0;
        const int status=apply();
        if(status){if(undo())failed=true;return status;}
        memcpy(sb.p,edit.sb.p,super);memcpy(cgs.p,edit.cgs.p,cgs.size);
        journal=edit.journal;journal_epoch=edit.journal_epoch;info=edit.info;
        return ok;
    }
