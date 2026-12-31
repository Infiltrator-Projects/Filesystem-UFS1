    // SPDX-License-Identifier: GPL-3.0-or-later
    // FreeBSD quota rows are addressed by UID or GID. A high ID is a
    // sparse offset, not a request for an allocation proportional to it.
    struct SparseCharges {
        struct Account {Usage before,after;u8 row[64];};
        Buffer ids,accounts;
        u32 count=0;
        u64 bytes=0,sectors=0;
        u32*keys()const{return (u32*)ids.p;}
        Account&at(u32 pos)const{return ((Account*)accounts.p)[pos];}
        u32 lower(u64 value)const{
            u32 a=0,b=count;
            while(a<b){
                const u32 mid=a+(b-a)/2;
                if(keys()[mid]<value)a=mid+1;else b=mid;
            }
            return a;
        }
        void sort_unique(){
            auto p=keys();
            auto sift=[&](u32 j,u32 n){
                const u32 item=p[j];
                while(j<n/2){
                    u32 child=j*2+1;
                    if(child+1<n&&p[child+1]>p[child])++child;
                    if(p[child]<=item)break;
                    p[j]=p[child];j=child;
                }
                p[j]=item;
            };
            for(u32 i=count/2;i;i--)sift(i-1,count);
            for(u32 i=count-1;i;i--){
                auto tmp=p[i];p[i]=p[0];p[0]=tmp;sift(0,i);
            }
            u32 n=1;
            for(u32 i=1;i<count;i++)if(p[n-1]!=p[i])p[n++]=p[i];
            count=n;
        }
    };
    // Walk exactly the paths covering live owners and the old partial
    // direct tail. Plan first, then copy each changed block once. The
    // projected sector counts include all newly needed indirect pages.
    int sparse_quota_tree(Stage&s,const Quota&q,SparseCharges&a,bool stage){
        auto inode=s.table.p+128ull*q.ino;
        const u64 fan=B/4,n=ceildiv(a.bytes,B),old=q.bytes;
        if(a.bytes>r64(sb.p+1328)||n>12+fan+fan*fan+fan*fan*fan)return full;
        u64 sectors=r32(inode+104);
        auto change=[&](auto&self,u8*ptr,u64 start,u64 span,u32 level,u32 index)->int{
            const u64 lo=start*B,hi=(start+span)*B;
            const u32 first=a.lower(lo?((lo-q.header)/q.width):0);
            auto offset=[&](u32 i){return q.header+u64(a.keys()[i])*q.width;};
            const u32 f=r32(ptr);
            const bool expand=!level&&f&&start<12&&fragments(old,start)<fragments(a.bytes,start);
            if(!expand&&(first==a.count||offset(first)>=hi))return ok;
            if(cancelled(h))return busy;
            const auto was=f?(level?R:fragments(old,start)):0;
            const auto need=level?R:fragments(a.bytes,start);
            if(!need||need<was||(f&&!was))return corrupt;
            sectors+=u64(need-was)*(F/512);
            if(sectors>UINT32_MAX)return full;
            if(!stage&&!level)return ok;
            Buffer block;TRY(block.alloc(h,B));
            if(f){TRY(valid(f,was));TRY(read(u64(f)*F,block.p,was*F));}
            if(level){
                const u64 step=span/fan;
                for(u32 i=0;i<fan&&start+i*step<n;i++)
                    TRY(self(self,block.p+4*i,start+i*step,step,level-1,i));
            }else{
                if(lo<old&&old-lo<B)memset(block.p+(old-lo),0,B-(old-lo));
                for(u32 i=first;i<a.count&&offset(i)<hi;i++){
                    const u64 at=offset(i)-lo;
                    if(at+q.width>need*F)return corrupt;
                    memcpy(block.p+at,a.at(i).row,q.width);
                }
            }
            if(stage){
                const auto dst=placed_block(s,q.ino,r16(inode),start,ptr,index,need,level!=0);if(!dst)return full;
                TRY(write(u64(dst)*F,block.p,need*F));TRY(verify(u64(dst)*F,block.p,need*F));
                if(f)retire(s,f,was);
                w32(ptr,dst);
            }
            return ok;
        };
        for(u32 i=0;i<12;i++)TRY(change(change,inode+40+i*4,i,1,0,i));
        u64 start=12,span=fan;
        for(u32 level=1;level<=3;level++,start+=span,span*=fan)
            TRY(change(change,inode+84+4*level,start,span,level,0));
        if(!stage){a.sectors=sectors;return ok;}
        if(sectors!=a.sectors)return corrupt;
        w64(inode+8,a.bytes);w32(inode+104,sectors);inode_clock(inode,24,now(h));
        return ok;
    }
    int sparse_quota_edit(Stage&s,const Buffer&prior){
        SparseCharges plans[2];
        for(u32 kind=0;kind<2;kind++){
            const auto&q=quotas[kind];if(!q.ino)continue;
            auto&a=plans[kind];
            auto p=s.table.p+128ull*q.ino;
            if(!bit(s.inodes.p,q.ino)||!same(p,prior.p+128ull*q.ino,128))return denied;
            Node n;TRY(node(q.ino,"",n));if(n.size!=q.bytes)return corrupt;
            u64 live=s.limit_file==q.ino?2:1;
            for(u32 i=2;i<slots();i++)live+=unsigned(allocated(i))+unsigned(bit(s.inodes.p,i));
            if(live>UINT32_MAX)return full;
            TRY(a.ids.alloc(h,live*4));a.keys()[a.count++]=0;
            if(s.limit_file==q.ino)a.keys()[a.count++]=s.limit_owner;
            for(u32 phase=0;phase<2;phase++){
                for(u32 i=2;i<slots();i++)for(u32 pass=0;pass<2;pass++){
                    if(!(pass?bit(s.inodes.p,i):allocated(i)))continue;
                    const auto entry=(pass?s.table.p:prior.p)+128ull*i;
                    const auto owner=r32(entry+112+4*kind);
                    if(owner==UINT32_MAX)return full;
                    if(!phase){a.keys()[a.count++]=owner;continue;}
                    const u32 k=a.lower(owner);if(k==a.count||a.keys()[k]!=owner)return corrupt;
                    auto&charge=pass?a.at(k).after:a.at(k).before;
                    ++charge.inodes;charge.blocks+=r32(entry+104);
                }
                if(!phase){
                    a.sort_unique();
                    TRY(a.accounts.alloc(h,u64(a.count)*sizeof(SparseCharges::Account)));
                }
            }
            a.bytes=max(q.bytes,q.header+(u64(a.keys()[a.count-1])+1)*q.width);
            for(u32 i=0;i<a.count;i++){
                if(cancelled(h))return busy;
                const u64 at=q.header+u64(a.keys()[i])*q.width;
                if(at<q.bytes)TRY(data(n,at,a.at(i).row,q.width));
            }
            TRY(sparse_quota_tree(s,q,a,false));
        }
        // Both tables' final sizes are known before either limit check.
        for(u32 kind=0;kind<2;kind++)if(quotas[kind].ino){
            auto&a=plans[kind];
            for(u32 j=0;j<2;j++)if(quotas[j].ino){
                const auto p=s.table.p+128ull*quotas[j].ino;
                const auto id=r32(p+112+kind*4),i=a.lower(id);
                if(i>=a.count||a.keys()[i]!=id||a.at(i).after.blocks<r32(p+104))return corrupt;
                a.at(i).after.blocks+=plans[j].sectors-r32(p+104);
            }
            for(u32 i=0;i<a.count;i++){
                auto&account=a.at(i);
                if(s.limit_file==quotas[kind].ino&&a.keys()[i]==s.limit_owner)
                    TRY(apply_limits(quotas[kind],s,a.at(0).row,account.row,account.after));
                TRY(quota_row(quotas[kind],a.at(0).row,a.keys()[i],account.before,account.after,account.row,s.limit_hit));
            }
        }
        for(u32 k=0;k<2;k++)if(quotas[k].ino)
            TRY(sparse_quota_tree(s,quotas[k],plans[k],true));
        return ok;
    }
