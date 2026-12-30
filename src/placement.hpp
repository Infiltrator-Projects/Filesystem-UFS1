    // SPDX-License-Identifier: GPL-3.0-or-later
    // Fixed-layout Berkeley allocation. All rotors and free-block counts
    // are private to a Stage until the new inode map is published.
    struct Rotor {u32 block,fragment,inode,free;};
    static Rotor* rotors(Stage&s){return (Rotor*)s.rotors.p;}
    int placement_start(Stage&s)const{
        if(!classic||!original_geometry())return ok;
        TRY(s.rotors.alloc(h,groups*sizeof(Rotor),false));
        s.group=field(724)%groups;s.free_blocks=field(196);
        for(u32 g=0;g<groups;g++){
            const auto p=cg(g);
            rotors(s)[g]={r32(p+40)%limit(g),r32(p+44)%limit(g),r32(p+48)%ipg,r32(p+28)};
        }
        return ok;
    }
    void placement_save(Stage&s){
        if(!s.rotors.p)return;
        w32(sb.p+724,s.group);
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
    u32 pick_inode(Stage&s,u32 parent,bool directory)const{
        if(!s.rotors.p){
            u32 i=3;while(i<slots()&&bit(s.inodes.p,i))++i;
            return i==slots()?0:i;
        }
        u32 first=parent/ipg;
        if(directory){
            const u32 average=field(200)/groups;
            u32 fewest=ipg;
            for(u32 g=0;g<groups;g++){
                const auto p=cg(g);
                if(r32(p+32)>=average&&r32(p+24)<fewest){
                    first=g;fewest=r32(p+24);
                }
            }
        }
        return groups_in_order(first,[&](u32 g,bool preferred)->u32{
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
    u32 placed_block(Stage&s,const u8*inode,u64 logical,const u8*ptr,u32 index,u32 need)const{
        if(!s.rotors.p)return take(s.map.p,need);
        if(!need||need>R)return 0;
        const u32 ino=(inode-s.table.p)/128;
        const auto preferred=preferred_block(s,ino,logical,ptr,index);
        const u32 home=preferred<total?preferred/fpg:ino/ipg;
        return groups_in_order(home,[&](u32 g,bool local)->u32{
            auto&r=rotors(s)[g];const u32 base=g*fpg,span=limit(g);
            const u32 pref=local?preferred%fpg:0;
            auto claim=[&](u32 n,bool whole){
                for(u32 i=0;i<need;i++)mark(s.map.p,base+n+i,false);
                if(whole){if(r.free)--r.free;if(s.free_blocks)--s.free_blocks;}
                return base+n;
            };
            auto free_block=[&](u32 n){
                if(n+R>span)return false;
                for(u32 j=0;j<R;j++)if(!bit(s.map.p,base+n+j))return false;
                return true;
            };
            // alloccg uses the shortest available partial run before
            // splitting a whole block. Search from the indicated map byte.
            if(need<R){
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
            if(pref&&free_block(exact))return claim(exact,true);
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
