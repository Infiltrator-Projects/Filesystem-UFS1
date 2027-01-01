    // SPDX-License-Identifier: GPL-3.0-or-later
    // Berkeley and FreeBSD cylinder groups. All allocation cursors and
    // free-block counts are private to the Stage until publication.
    struct Rotor {u32 block,fragment,inode,free;};
    static Rotor* rotors(Stage&s){return (Rotor*)s.rotors.p;}
    // FreeBSD counts consecutive directory allocations in memory.
    // Never store that mount-local hint in a reserved on-disk field.
    Buffer consecutive_dirs;
    u32 current_total(u32 column)const{
        return vendor==netbsd?u32(r64(sb.p+1008+8*column)):field(192+4*column);
    }
    int placement_start(Stage&s){
        if(classic&&!original_geometry())return ok;
        if(!classic&&!consecutive_dirs.p)TRY(consecutive_dirs.alloc(h,groups));
        TRY(s.rotors.alloc(h,groups*sizeof(Rotor),false));
        s.group=field(724)%groups;s.free_blocks=current_total(1);s.optim=field(128);
        for(u32 g=0;g<groups;g++){
            const auto p=cg(g);
            rotors(s)[g]={r32(p+40)%limit(g),r32(p+44)%limit(g),r32(p+48)%ipg,r32(p+28)};
        }
        return ok;
    }
    void placement_save(Stage&s){
        if(!s.rotors.p)return;
        if(!classic&&!vendor)w32(sb.p+128,s.optim);
        if(classic)w32(sb.p+724,s.group);
        else if(s.created_group<groups){
            auto&n=consecutive_dirs.p[s.created_group];
            if(s.created_dir){if(n<255)++n;}
            else if(n)--n;
        }
        for(u32 g=0;g<groups;g++){
            auto p=cg(g);auto&r=rotors(s)[g];
            w32(p+40,r.block);w32(p+44,r.fragment);w32(p+48,r.inode);
        }
    }
    // hashalloc tries the home group, cumulative powers of two, then
    // a sequential sweep starting two groups beyond the original.
    template<class Fn>u32 groups_in_order(u32 first,Fn try_group)const{
        if(u32 done=try_group(first,true))return done;
        u32 g=first;
        for(u64 delta=1;delta<groups;delta*=2){
            g=(g+delta)%groups;
            if(u32 done=try_group(g,false))return done;
        }
        for(u32 step=2;step<groups;step++)
            if(u32 done=try_group((u64(first)+step)%groups,false))return done;
        return 0;
    }
    // FreeBSD ffs_dirpref distributes siblings across successively
    // smaller sections of the filesystem. Bound untrusted depths before
    // shifting and widen all byte estimates before multiplication.
    u32 modern_directory(const Stage&s,u32 parent)const{
        const auto p=s.table.p+128ull*parent;
        const u32 depth=min(31,r32(p+4)),home=parent/ipg,span=groups>>depth;
        const u32 child=max(2,r16(p+2))-1;
        u32 tier=1;while(tier<=child/2)tier*=2;
        const u64 offset=u64(span)*(2*(child-tier)+1)/(2*tier);
        const u32 first=(!depth&&parent!=2)?home:(u64(home)+groups-span/2+offset)%groups;
        const u32 files=current_total(2)/groups,blocks=s.free_blocks/groups,dirs=current_total(0)/groups;
        const u32 min_files=max(1,files-files/4),min_blocks=max(1,blocks-blocks/4);
        const u32 ceiling=min(ipg,u64(dirs)+(1ull<<depth));
        const u64 space=u64(blocks)*B,size=u64(fpg)*F;
        const u64 observed=dirs&&space<size?(size-space)/dirs:0;
        const u64 estimate=max(observed,u64(field(1196))*field(1200));
        u32 burst=estimate?min(255,space/estimate):1;
        if(field(1200))burst=min(burst,ipg/field(1200));
        u32 fallback=groups;
        for(u32 k=0;k<groups;k++){
            const auto g=(u64(first)+k)%groups;
            const auto entry=cg(g);
            if(r32(entry+32)<min_files||r32(entry+28)<min_blocks||
               r32(entry+24)>=ceiling||consecutive_dirs.p[g]>=max(1,burst)){
                if(fallback==groups&&r32(entry+32)>=max(files,1))fallback=g;
                continue;
            }
            return g;
        }
        return fallback<groups?fallback:home;
    }
    u32 pick_inode(Stage&s,u32 parent,bool directory)const{
        if(!s.rotors.p){
            u32 i=3;while(i<slots()&&bit(s.inodes.p,i))++i;
            return i==slots()?0:i;
        }
        u32 first=parent/ipg;
        if(directory&&!classic)first=modern_directory(s,parent);
        else if(directory){
            const u32 average=current_total(2)/groups;
            u32 fewest=ipg;
            for(u32 g=0;g<groups;g++){
                const auto p=cg(g);
                if(r32(p+32)>=average&&r32(p+24)<fewest){
                    first=g;fewest=r32(p+24);
                }
            }
        }
        const u32 result=groups_in_order(first,[&](u32 g,bool preferred)->u32{
            const u32 start=g*ipg;
            auto&cursor=rotors(s)[g].inode;
            if(directory&&preferred&&start&&!bit(s.inodes.p,start))return start;
            const u32 base=cursor&~7u;
            for(u32 k=0;k<ipg;k++){
                const u32 n=(base+k)%ipg;
                if(start+n>=3&&!bit(s.inodes.p,start+n)){cursor=n;return start+n;}
            }
            return 0;
        });
        if(result&&!classic){s.created_group=result/ipg;s.created_dir=directory;}
        return result;
    }
    void drop_inode(Stage&s,u32 i)const{
        mark(s.inodes.p,i,false);
        if(s.rotors.p){
            auto&cursor=rotors(s)[i/ipg].inode;
            cursor=min(cursor,i%ipg);
        }
    }
    // Pointer-array index resets at each indirect block. Old Berkeley
    // disks share the same magic, so a 4.2BSD mount selects its own
    // rotating section search explicitly.
    u32 preferred_block(Stage&s,u32 ino,u64 logical,const u8*ptr,u32 index)const{
        const u32 section=field(92)?field(92):B/4;
        const u32 prior=index?r32(ptr-4):0;
        if(index%section&&prior){
            u64 next=u64(prior)+R;
            const u32 contig=field(88),delay=field(64);
            if(contig&&delay&&delay<=1000&&field(68)<=100000&&
               (index<=contig||u64(r32(ptr-contig*4))+u64(contig)*R==next))
                next+=align(u64(delay)*field(68)*field(168)/(1000*field(124)),R);
            if(next<total)return next;
        }
        const u32 home=ino/ipg;
        if(logical<12)return home*fpg+R;
        const u32 initial=identity.release==42?(s.group+1)%groups:
            (!prior?(home+logical/section)%groups:(prior/fpg+1)%groups);
        const u32 avg=s.free_blocks/groups;
        for(u32 k=0;k<groups;k++){
            const u32 g=(u64(initial)+k)%groups;
            if(rotors(s)[g].free>=avg){
                s.group=g;return g*fpg+R;
            }
        }
        return home*fpg+R;
    }
    // For FreeBSD, prefer neighbouring full blocks in the current
    // section. Start short files near their inode, reserve the metadata
    // zone as a preference, then spread large-file sections by free space.
    u32 data_start(u32 g)const{
        const u32 first=skew(g)+dblk;
        if(vendor||!valid_metaspace(sb.p))return first;
        const u32 count=u32(r64(sb.p+880));
        return count<limit(g)-first?first+count:first;
    }
    u32 modern_preference(Stage&s,u32 ino,u16 mode,u64 logical,const u8*ptr,
                          u32 index,bool indirect)const{
        const u32 home=ino/ipg;
        const u32 section=field(92)?field(92):B/4;
        const bool directory=(mode&0170000)==0040000;
        const u32 prior=index?r32(ptr-4):0;
        if(!indirect&&prior&&index%section&&prior%R==0&&u64(prior)+R<total)
            return prior+R;
        if(indirect||directory)return base(home)+dblk;
        u32 group=home;
        if(logical>=12+B/4){
            const u32 first=(prior?u64(prior/fpg)+1:home+logical/section)%groups;
            const u32 average=s.free_blocks/groups;
            for(u32 step=0;step<groups;step++){
                const u32 g=(u64(first)+step)%groups;
                if(rotors(s)[g].free>=max(1,average)){group=g;break;}
            }
        }
        return group*fpg+data_start(group);
    }
    // Like ffs_fragextend, stay inside the original physical block.
    // Only the newly occupied suffix is reserved. The original block
    // was partial so neither whole-block count changes.
    bool extend_fragment(Stage&s,u32 at,u32 was,u32 need)const{
        if(!at||!was||was>=need||at%R+need>R||u64(at)+need>total)return false;
        for(u32 i=was;i<need;i++)if(!bit(s.map.p,at+i))return false;
        for(u32 i=was;i<need;i++)mark(s.map.p,at+i,false);
        return true;
    }
    // FreeBSD ffs_realloccg changes policy only when the old fragment
    // cannot grow in place. Preserve the old bytes until publication.
    // A time-oriented move starts in a whole block but claims only the
    // needed prefix. Space-oriented moves reuse partial runs first.
    bool grow_fragment(Stage&s,u32 old,u32 was,u32 need)const{
        if(classic||vendor||!s.rotors.p||s.optim>1||field(60)>99)return false;
        bool blocked=old%R+need>R||u64(old)+need>total;
        for(u32 j=was;!blocked&&j<need;j++)blocked=!bit(s.map.p,old+j);
        if(!blocked)return false;
        const bool time=s.optim==0;
        const u64 usable=field(40),reserve=field(60),frags=current_total(3);
        if(time){
            if(reserve<=2||frags>=usable*(reserve-2)/100)s.optim=1;
        }else if(reserve>5&&frags<=usable*reserve/200)s.optim=0;
        return time&&need<R;
    }
    u32 placed_block(Stage&s,u32 ino,u16 mode,u64 logical,const u8*ptr,u32 index,u32 need,bool indirect=false,u32 adjacent=0,bool whole_only=false,u32 cluster=1)const{
        if(!s.rotors.p)return take(s.map.p,need);
        if(!need||need>R)return 0;
        if(ino>=slots())return 0;
        const auto preferred=adjacent?adjacent:classic?preferred_block(s,ino,logical,ptr,index):
            modern_preference(s,ino,mode,logical,ptr,index,indirect);
        const u32 home=preferred<total?preferred/fpg:ino/ipg;
        return groups_in_order(home,[&](u32 g,bool local)->u32{
            auto&r=rotors(s)[g];const u32 base=g*fpg,span=limit(g);
            // On a group miss keep the metadata/data preference in the
            // new group. The scan may still wrap into either zone.
            u32 pref=local?preferred%fpg:0;
            if(!local&&!classic&&!vendor&&preferred<total)
                pref=preferred%fpg<data_start(home)?skew(g)+dblk:data_start(g);
            auto claim=[&](u32 n,bool whole){
                for(u32 i=0;i<need;i++)mark(s.map.p,base+n+i,false);
                if(whole){if(r.free)--r.free;if(s.free_blocks)--s.free_blocks;}
                if(!classic){
                    if(whole&&n>=data_start(g))r.block=n;
                    if(need<R)r.fragment=n&~7u;
                }
                return base+n;
            };
            auto free_block=[&](u32 n){
                if(n+R>span)return false;
                for(u32 j=0;j<R;j++)if(!bit(s.map.p,base+n+j))return false;
                return true;
            };
            // alloccg uses the shortest available partial run before
            // splitting a whole block. Search from the indicated map byte.
            if(need<R&&!whole_only){
                const u32 start=(pref?pref:r.fragment)&~7u;
                u32 best=R,where=0;
                for(u32 off=0;off<align(span,R)&&best>need;off+=R){
                    const u32 pos=(start+off)%align(span,R);
                    for(u32 j=0;j<R&&pos+j<span;){
                        if(!bit(s.map.p,base+pos+j)){++j;continue;}
                        const u32 first=j;
                        while(j<R&&pos+j<span&&bit(s.map.p,base+pos+j))++j;
                        if(j-first>=need&&j-first<best){best=j-first;where=pos+first;}
                    }
                }
                if(best<R){r.fragment=where&~7u;return claim(where,false);}
            }
            const u32 exact=pref/R*R;
            // On a fresh sequential write choose the start of a complete
            // run before settling for an isolated block. Cylinder-group
            // summaries can be stale within a stage, so check its map.
            if(cluster>1&&need==R&&r.free>=cluster){
                u32 consecutive=0;
                for(u32 n=exact;n+R<=span;n+=R){
                    consecutive=free_block(n)?consecutive+1:0;
                    if(consecutive==cluster)return claim(n-(cluster-1)*R,true);
                }
            }
            if(pref&&free_block(exact))return claim(exact,true);
            if(!classic){
                const u32 end=align(span,R);
                const u32 start=pref?exact:((r.block/R+1)*R)%end;
                for(u32 off=0;off<end;off+=R){
                    const u32 n=(u64(start)+off)%end;
                    if(free_block(n))return claim(n,true);
                }
                return 0;
            }
            // Recompute cylinder and eighth-track position directly from
            // the staged free map. On-disk counts still refer to the old map.
            const u32 spf=field(124),sectors=field(168),spc=field(172);
            u32 start=r.block;
            if(pref){
                const u32 cyl=u64(exact)*spf/spc;
                const u32 first=align(ceildiv(u64(cyl)*spc,spf),R);
                const u32 end=min(span,ceildiv((u64(cyl)+1)*spc,spf));
                const u32 desired=u64(exact)*spf%sectors*8/sectors;
                u32 best=8,where=0;
                for(u32 pos=first;pos<end;pos+=R)if(free_block(pos)){
                    const u32 slot=u64(pos)*spf%sectors*8/sectors;
                    const u32 distance=(slot+8-desired)%8;
                    if(distance<best){best=distance;where=pos;}
                    if(!best)break;
                }
                if(best<8){
                    if(field(856))return claim(where,true);
                    start=first;
                }else start=pref;
            }
            const u32 begin=(start&~7u);
            for(u32 off=0;off<align(span,R);off+=R){
                const u32 pos=(begin+off)%align(span,R);
                if(free_block(pos)){
                    r.block=pos;r.fragment=pos&~7u;
                    return claim(pos,true);
                }
            }
            return 0;
        });
    }
