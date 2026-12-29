    // Writable profile. Only layouts with the exact geometry and counters
    // established below are eligible for offline edits and relocation.
    bool editable()const{
        for(u32 i=1104;i<1196;i+=4)if(field(i))return false; // pending frees or snapshots
        return !be && !field(1308) && !field(1316) && groups==1 && fits(h.volume_bytes,h.logical_sector_bytes) &&
            u64(total)*F==h.volume_bytes && fpg==total && field(24)==0 &&
            B==(info.total_bytes>128*MiB?65536u:16384u)&&F==(B==65536?8192u:4096u)&&
            ipg==(B==65536?512u:256u)&&sblk==align(16384,B)/F&&cblk==sblk+R&&
            iblk==cblk+R&&dblk==iblk+ipg*128/F&&field(152)==dblk&&
            cgbytes==align(174+ipg/8+ceildiv(total,8),F) &&
            field(40)==total-dblk-1 && r64(sb.p+1000)==super && r64(sb.p+1096)==dblk &&
            word(cg()+100)==174+ipg/8+ceildiv(total,8) && word(cg()+84)==168 && word(cg()+88)==172 &&
            field(1324)==2 && field(1312)==0 && word(cg()+92)==174 && word(cg()+96)==174+ipg/8;
    }
    static int format(const Host&host,const char*name){
        const auto n=len(name);if(n>31)return invalid;
        for(unsigned i=0;i<n;i++)if(name[i]<32||name[i]>126||name[i]=='/')return invalid;
        Volume v(host);
        const bool large=host.volume_bytes>128*MiB;
        v.B=large?65536:16384;v.F=large?8192:4096;v.R=v.B/v.F;
        v.ipg=large?512:256;v.groups=1;v.total=v.fpg=host.volume_bytes/v.F;
        v.sblk=align(16384,v.B)/v.F;v.cblk=v.sblk+v.R;v.iblk=v.cblk+v.R;
        v.dblk=v.iblk+v.ipg*128/v.F;
        v.cgbytes=align(174+v.ipg/8+ceildiv(v.total,8),v.F);
        return v.initialise(name);
    }
    int initialise(const char*name){
        u32 salt=0;
        if(h.random_bytes)TRY(ifs_fs_host_random_bytes_v2(&h,&salt,4));
        const u32 stamp=now(h)/1000000000,root=dblk+1,fan=B/4;
        TRY(sb.alloc(h,super));TRY(cgs.alloc(h,cgbytes));
        Buffer zero,table,dirent;
        TRY(zero.alloc(h,super));TRY(table.alloc(h,ipg*128));TRY(dirent.alloc(h,F));
        auto set=[&](u32 off,u64 v){w32(sb.p+off,v);};
        auto wide=[&](u32 off,u64 v){w64(sb.p+off,v);};
        set(8,sblk);set(12,cblk);set(16,iblk);set(20,dblk);
        set(28,UINT32_MAX);set(32,stamp);set(36,total);set(40,total-root);set(44,1);
        set(48,B);set(52,F);set(56,R);set(60,8);set(68,60);set(72,1u+~B);set(76,1u+~F);
        set(80,__builtin_ctz(B));set(84,__builtin_ctz(F));set(88,1);set(92,fan);
        set(96,__builtin_ctz(R));set(100,__builtin_ctz(F/512));set(104,F);
        set(116,fan);set(120,B/128);set(124,F/512);set(136,1);
        set(144,stamp);set(148,salt);set(152,dblk);set(156,F);set(160,cgbytes);
        set(132,h.volume_bytes/512);set(168,h.volume_bytes/512);set(172,h.volume_bytes/512);
        set(176,1);set(180,1);set(184,ipg);set(188,total);
        sb.p[211]=0x80;memcpy(sb.p+680,name,len(name));
        set(860,B);wide(872,total);wide(1000,super);
        wide(1072,stamp);wide(1080,total);wide(1088,total-root);wide(1096,dblk);
        set(1196,16384);set(1200,64);set(1320,60);set(1324,2);
        wide(1328,u64(B)*(12+u64(fan)*(1+u64(fan)*(1+fan)))-1);
        wide(1336,B-1);wide(1344,F-1);set(1352,0x7c269d38u-stamp);
        set(1356,1);set(1360,1);set(1372,magic);
        u8*g=cg();w32(g+4,cg_magic);w32(g+8,stamp);w16(g+16,1);w16(g+18,ipg);
        w32(g+20,total);w32(g+84,168);w32(g+88,172);w32(g+92,174);
        w32(g+96,174+ipg/8);w32(g+100,174+ipg/8+ceildiv(total,8));
        *used()=7;
        // The initial free interval is contiguous. Fill interior bytes,
        // keeping the metadata prefix and any final padding unavailable.
        const u32 first=root+1,bulk=align(first,8);
        for(u32 i=first;i<bulk;i++)mark(avail(),i,true);
        memset(avail()+bulk/8,255,total/8-bulk/8);
        for(u32 i=total-total%8;i<total;i++)mark(avail(),i,true);
        u8*i=table.p+256;
        w16(i,0040755);w16(i+2,2);w64(i+8,512);
        w32(i+16,stamp);w32(i+24,stamp);w32(i+32,stamp);w32(i+40,root);
        w32(i+104,F/512);w32(i+108,salt);
        directory_record(dirent.p,2,".",12,4);
        directory_record(dirent.p+12,2,"..",500,4);
        if(cancelled(h))return busy;
        // Invalidate superblocks first. Never repurpose the boot area.
        TRY(write(super,zero.p,super));TRY(write(u64(sblk)*F,zero.p,super));TRY(flush());
        if(cancelled(h))return busy;
        TRY(write(ipos(0),table.p,table.size));TRY(write(u64(root)*F,dirent.p,F));
        TRY(counts());TRY(flush());TRY(publish(true,false));TRY(publish(true,true));
        Volume fresh(h);return fresh.open();
    }
    static void directory_record(u8*p,u32 ino,const char*name,u32 bytes,u8 type){
        auto n=len(name);memset(p,0,bytes);w32(p,ino);w16(p+4,bytes);
        p[6]=type;p[7]=n;memcpy(p+8,name,n);
    }
    // A whole block contributes to nbfree only. Partial fragments also
    // carry a histogram of maximal free runs inside each block.
    struct Totals {u32 numbers[4]={1,0,0,0};u32 runs[9]{};};
    Totals count()const{
        Totals t;
        t.numbers[2]=ipg-set_bits(used(),ipg);
        const auto map=avail();
        for(u32 first=0;first<total;first+=R){
            if(first%64==0&&total-first>=64&&r64(map+first/8)==UINT64_MAX){
                t.numbers[1]+=64/R;first+=64-R;continue;
            }
            const u32 mask=(1u<<R)-1;
            if(((map[first/8]>>(first%8))&mask)==mask){++t.numbers[1];continue;}
            u32 n=0;
            for(u32 i=0;i<R;i++){
                if(bit(map,first+i)){++n;++t.numbers[3];}
                else if(n){++t.runs[n];n=0;}
            }
            if(n)++t.runs[n];
        }
        return t;
    }
    int counts(){
        const auto t=count();
        for(u32 j=0;j<4;j++){
            w32(cg()+24+j*4,t.numbers[j]);w32(sb.p+192+j*4,t.numbers[j]);
            w64(sb.p+1008+j*8,t.numbers[j]);
        }
        for(u32 i=1;i<R;i++)w32(cg()+52+4*i,t.runs[i]);
        w32(cg()+168,t.numbers[1]);w16(cg()+172,t.numbers[1]);
        info.free_bytes=(u64(t.numbers[1])*R+t.numbers[3])*F;
        TRY(write(u64(cblk)*F,cg(),cgbytes));
        Buffer summary;TRY(summary.alloc(h,F));
        memcpy(summary.p,cg()+24,16);return write(u64(dblk)*F,summary.p,F);
    }
    int publish(bool clean,bool primary){
        const u64 pos=primary?super:u64(sblk)*F;
        sb.p[209]=clean;w64(sb.p+992,pos);
        TRY(write(pos,sb.p,super));return flush();
    }
    u32 fragments(u64 size,u32 b)const{
        if(u64(b)*B>=size)return 0;
        return b>=12?R:ceildiv(min(B,size-u64(b)*B),F);
    }
    int table(Buffer&buf)const{
        TRY(buf.alloc(h,ipg*128,false));return read(ipos(0),buf.p,buf.size);
    }
    Buffer rebuilt;
    // Reconstruct ownership from the directory, inode allocation and
    // all data and indirect addresses. Never silently resolve duplicates.
    int audit(bool rebuild){
        if(!editable())return unsupported;
        if((*used()&7)!=7)return corrupt;
        Buffer inodes,indirect,seen,claims;
        TRY(table(inodes));TRY(seen.alloc(h,ipg));
        TRY(claims.alloc(h,ceildiv(total,8),false));
        memset(claims.p,255,claims.size);
        for(u32 i=0;i<=dblk;i++)mark(claims.p,i,false);
        for(u32 i=total;i<claims.size*8;++i)mark(claims.p,i,false);
        auto claim=[&](u32 f,u32 count){
            TRY(valid(f,count));
            for(u32 i=0;i<count;i++){
                if(!bit(claims.p,f+i))return corrupt;
                mark(claims.p,f+i,false);
            }
            return ok;
        };
        Node root;TRY(node(2,"/",root));
        if(root.type!=dir||root.size<512||root.size>B||r16(inodes.p+258)!=2)return corrupt;
        Buffer names;
        TRY(entries(root,[&](u32 i,const char*name){
            if(i<3||i>=ipg||seen.p[i])return corrupt;
            if(!names.p)TRY(names.alloc(h,ipg*256,false));
            for(u32 j=3;j<ipg;j++)if(seen.p[j]&&equal((const char*)names.p+j*256,name))return corrupt;
            memcpy(names.p+i*256,name,len(name)+1);
            seen.p[i]=1;return ok;
        }));
        for(u32 i=2;i<ipg;i++){
            if(i>2&&bit(used(),i)!=bool(seen.p[i]))return corrupt;
            const u8*p=inodes.p+i*128;
            if(!bit(used(),i)){if(r16(p))return unsupported;continue;}
            if(r32(p+4)||r32(p+100))return unsupported;
            if(i>2&&((r16(p)&0170000)!=0100000||r16(p+2)!=1))return unsupported;
            const u64 bytes=r64(p+8),n=ceildiv(bytes,B);
            if(n>12+B/4||r32(p+92)||r32(p+96))return unsupported;
            const u32 indirect_at=r32(p+88);
            u32 units=0;
            if(n>12){
                TRY(indirect.alloc(h,B,false));TRY(claim(indirect_at,R));units+=R;TRY(read(u64(indirect_at)*F,indirect.p,B));
            }else if(indirect_at)return corrupt;
            for(unsigned j=0;j<(n>12?12+B/4:12);j++){
                const u32 f=r32(j<12?p+40+4*j:indirect.p+4*(j-12));
                if(j>=n){if(f)return corrupt;continue;}
                const u32 cnt=fragments(bytes,j);TRY(claim(f,cnt));units+=cnt;
            }
            if(u64(units)*F/512!=r32(p+104))return corrupt;
        }
        Buffer backup;TRY(backup.alloc(h,super,false));
        TRY(read(u64(sblk)*F,backup.p,super));
        if(backup.p[209]>1||r64(backup.p+992)!=u64(sblk)*F||r64(sb.p+992)!=super)return corrupt;
        // Only age-dependent fields and the copy's own address may differ.
        for(u32 k=0;k<1376;k++){
            auto inside=[&](u32 lo,u32 end){return k>=lo&&k<end;};
            if(inside(32,36)||inside(192,208)||(rebuild&&k==209)||inside(212,680)||inside(888,896)||
               inside(992,1000)||inside(1008,1040)||inside(1072,1080)||inside(1208,1216)||inside(1352,1356))continue;
            if(backup.p[k]!=sb.p[k])return corrupt;
        }
        if(rebuild){
            TRY(rebuilt.alloc(h,claims.size,false));memcpy(rebuilt.p,claims.p,claims.size);
            return ok;
        }
        if(!same(avail(),claims.p,claims.size))return corrupt;
        const auto t=count();u8 summary[16];TRY(read(u64(dblk)*F,summary,16));
        for(u32 i=0;i<4;i++){
            const auto v=t.numbers[i];
            if(v!=r32(summary+4*i)||v!=field(192+4*i)||v!=r64(sb.p+1008+8*i)||v!=word(cg()+24+4*i))return corrupt;
        }
        for(u32 i=1;i<R;i++)if(t.runs[i]!=word(cg()+52+4*i))return corrupt;
        return ok;
    }
    int check(){
        Host ro=h;ro.capabilities=(h.capabilities&~(IFS_FS_HOST_DURABLE|IFS_FS_HOST_DISCARD))|IFS_FS_HOST_READ_ONLY;
        ro.write_at=nullptr;ro.flush=nullptr;ro.discard=nullptr;
        Volume image(ro);TRY(image.open());return image.audit(false);
    }
    int recover(u64&number){
        recent.ino=0;TRY(audit(true));if(cancelled(h))return busy;
        failed=true;memcpy(avail(),rebuilt.p,rebuilt.size);
        TRY(counts());TRY(flush());TRY(publish(true,false));TRY(publish(true,true));
        TRY(audit(false));rebuilt.reset();dirty=failed=false;number=1;return ok;
    }
    // All edits stage a new inode table and reserve the destination
    // fragments in memory before modifying the live allocation map.
    struct Stage {Buffer table,map,retire,small_root;};
    int prepare(Stage&s){
        TRY(table(s.table));TRY(s.map.alloc(h,cgbytes,false));
        memcpy(s.map.p,cg(),cgbytes);return s.retire.alloc(h,ceildiv(total,8));
    }
    u8* bitmap(Stage&s)const{return s.map.p+174+ipg/8;}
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
    int commit(Stage&s,bool relocation){
        if(cancelled(h))return busy;
        recent.ino=0; // No positive lookup survives an inode-table replacement.
        TRY(flush()); // Staged data and indirect pointers are durable.
        failed=true;
        TRY(publish(false,true));TRY(publish(false,false));
        if(relocation){
            memcpy(cg(),s.map.p,cgbytes);
            TRY(counts());TRY(flush()); // Both sets reserved.
        }
        if(s.small_root.p)TRY(write(u64(dblk+1)*F,s.small_root.p,s.small_root.size));
        TRY(write(ipos(0),s.table.p,s.table.size));TRY(flush());
        if(!relocation)memcpy(cg(),s.map.p,cgbytes);
        for(u32 j=0;j<ceildiv(total,8);j++)avail()[j]|=s.retire.p[j];
        TRY(counts());TRY(flush());
        TRY(publish(true,false));TRY(publish(true,true));
        failed=false;return ok;
    }
    // Repack a BSD directory in 512-byte records. Its first sector may
    // fill long before the cylinder group runs out of inodes or data.
    int names(Stage&s,u32 omit,u32 add,const char*new_name){
        u8*root=s.table.p+256;
        Buffer packed;TRY(packed.alloc(h,B));
        u32 at=0,last=0;
        auto append=[&](u32 i,const char*name){
            const u32 rec=align(9+len(name),4);
            if(at%512+rec>512){
                w16(packed.p+last+4,align(at,512)-last);at=align(at,512);
            }
            if(at+rec>B)return full;
            directory_record(packed.p+at,i,name,rec,i==2?4:8);
            last=at;at+=rec;return ok;
        };
        TRY(append(2,"."));TRY(append(2,".."));
        Node n;TRY(node(2,"/",n));
        TRY(entries(n,[&](u32 i,const char*name){return i==omit?ok:append(i,name);}));
        if(add)TRY(append(add,new_name));
        const u32 bytes=align(at,512),cnt=ceildiv(bytes,F);
        w16(packed.p+last+4,bytes-last);
        // The earlier writer accepts only a single 512-byte directory at
        // dblk+1. Keep that address until a directory really has to grow.
        u32 dst=r32(root+40);
        if(dst==dblk+1 && n.size==512 && bytes==512){
            TRY(s.small_root.alloc(h,512,false));memcpy(s.small_root.p,packed.p,512);
        }else{
            dst=take(bitmap(s),cnt);if(!dst)return full;
            TRY(write(u64(dst)*F,packed.p,cnt*F));
            retire(s,r32(root+40),ceildiv(n.size,F));
        }
        w64(root+8,bytes);w32(root+40,dst);w32(root+104,cnt*F/512);
        w32(root+24,now(h)/1000000000);w32(root+32,r32(root+24));return ok;
    }
    int resize(Stage&s,u8*p,u64 bytes,const Change&ch){
        const u64 old=r64(p+8);
        if(bytes>h.volume_bytes||ceildiv(bytes,B)>12+B/4)return full;
        const u32 old_n=ceildiv(old,B),n=ceildiv(bytes,B);u32 units=0;
        Buffer block,ind;TRY(block.alloc(h,B));
        if(old_n>12||n>12){
            TRY(ind.alloc(h,B));
            if(old_n>12){TRY(read(u64(r32(p+88))*F,ind.p,B));retire(s,r32(p+88),R);}
        }
        for(u32 j=0;j<max(n,old_n);j++){
            u8*ptr=j<12?p+40+4*j:ind.p+4*(j-12);
            const u32 f=r32(ptr),was=fragments(old,j),need=fragments(bytes,j);
            const u64 start=u64(j)*B;
            units+=need;
            const u64 lo=max(ch.offset,start),hi=min(ch.offset+ch.count,start+B);
            if(need==was&&lo>=hi&&start+B<=min(old,bytes))continue;
            if(was)retire(s,f,was);
            if(!need){w32(ptr,0);continue;}
            u32 dst=take(bitmap(s),need);if(!dst)return full;
            memset(block.p,0,need*F);
            if(was)TRY(read(u64(f)*F,block.p,min(min(bytes,old)-start,B)));
            if(hi>lo)memcpy(block.p+(lo-start),(const u8*)ch.data+(lo-ch.offset),hi-lo);
            TRY(write(u64(dst)*F,block.p,need*F));w32(ptr,dst);
        }
        if(n>12){
            const u32 dst=take(bitmap(s),R);if(!dst)return full;
            TRY(write(u64(dst)*F,ind.p,B));w32(p+88,dst);units+=R;
        }else w32(p+88,0);
        w64(p+8,bytes);w32(p+104,u64(units)*F/512);
        w32(p+24,now(h)/1000000000);w32(p+32,r32(p+24));
        return ok;
    }
    // No pointer or free-space changes when the write is inside a file.
    // The exclusive mount has already verified all inode block ownership.
    int overwrite(const Node&node,const Change&ch){
        u8 p[128];TRY(inode(node.id,p));
        if(node.type!=file||r16(p+2)!=1)return unsupported;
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
        if(h.realtime_ns){
            const u64 stamp=now(h);
            for(unsigned k=24;k<=32;k+=8){w32(p+k,stamp/1000000000);w32(p+k+4,stamp%1000000000);}
            TRY(write(ipos(node.id),p,128));
        }
        TRY(flush());TRY(publish(true,true));failed=false;return ok;
    }
    int change(const Change&ch){
        if(ch.op==Edit::create&&ch.offset!=file)return unsupported;
        char name[256];const char*path=ch.path;
        TRY(component(path,name));if(*path)return unsupported;
        Node node;int status=find(ch.path,node);
        if(ch.op==Edit::create){
            if(!status)return exists;
            if(status!=missing)return status;
        }else if(status)return status;
        if(ch.op==Edit::write){
            if(ch.offset>node.size)return unsupported;
            if(!ch.count)return ok;
            if(ch.offset+ch.count<=node.size)return overwrite(node,ch);
        }
        Stage s;TRY(prepare(s));
        u8*imap=s.map.p+174;
        if(ch.op==Edit::create){
            u32 i=3;while(i<ipg&&bit(imap,i))++i;
            if(i==ipg)return full;
            u8*p=s.table.p+i*128;const u32 gen=r32(p+108)+1;
            memset(p,0,128);w16(p,0100644);w16(p+2,1);
            const u32 stamp=now(h)/1000000000;
            w32(p+16,stamp);w32(p+24,stamp);w32(p+32,stamp);w32(p+108,gen?gen:1);
            mark(imap,i,true);TRY(names(s,0,i,name));
        }else{
            u8*p=s.table.p+node.id*128;
            if(node.type!=file||r16(p+2)!=1)return unsupported;
            if(ch.op==Edit::rename){
                const char*t=ch.to;TRY(component(t,name));if(*t)return unsupported;
                Node other;int rc=find(ch.to,other);
                if(!rc)return other.id==node.id?ok:exists;
                if(rc!=missing)return rc;
                TRY(names(s,node.id,node.id,name));w32(p+32,now(h)/1000000000);
            }else if(ch.op==Edit::unlink){
                TRY(resize(s,p,0,ch));mark(imap,node.id,false);
                const auto gen=r32(p+108);memset(p,0,128);w32(p+108,gen);
                TRY(names(s,node.id,0,nullptr));
            }else{
                const u64 size=ch.op==Edit::write?max(node.size,ch.offset+ch.count):ch.offset;
                if(size==node.size&&ch.op==Edit::shrink)return ok;
                TRY(resize(s,p,size,ch));
            }
        }
        return commit(s,false);
    }
    struct Move {u32 ino,place,units,indirect,gap;u64 size;};
    Buffer moves;
    u32 count_moves=0;
    void clear_plan(){moves.reset();count_moves=0;}
    int plan(const Node&n,u32 policy){
        if(readonly(h))return denied;
        if(n.type!=file&&n.id!=2)return unsupported;
        TRY(audit(false));
        Buffer work,tab;TRY(work.alloc(h,ceildiv(total,8),false));memcpy(work.p,avail(),work.size);
        TRY(table(tab));TRY(moves.alloc(h,ipg*sizeof(Move)));
        for(u32 i=3;i<ipg;i++){
            if(!bit(used(),i)||(n.id!=2&&i!=n.id))continue;
            const u64 size=r64(tab.p+i*128+8);if(!size)continue;
            const u32 blocks=ceildiv(size,B),units=(blocks-1)*R+fragments(size,blocks-1);
            const u32 gap=policy?ceildiv(blocks,10)*R:0;
            if(cancelled(h))return busy;
            if(!policy){
                const auto inode=tab.p+i*128;
                bool packed=true;
                for(u32 j=1;j<blocks&&packed;j++){
                    u32 at;TRY(pointer(inode,j,at));packed=at==r32(inode+40)+j*R;
                }
                if(packed)continue;
            }
            u32 target=take(work.p,units,gap);
            if(!target)return full;
            const u32 indirect=blocks>12?take(work.p,R):0;
            if(blocks>12&&!indirect)return full;
            ((Move*)moves.p)[count_moves++]={i,target,units,indirect,gap,size};
        }
        return ok;
    }
    int execute(u64&moved){
        if(!count_moves)return ok;
        TRY(audit(false));
        Stage s;TRY(prepare(s));Buffer block,ind;
        TRY(block.alloc(h,B));TRY(ind.alloc(h,B));
        auto reserve=[&](u32 dest,u32 n){
            for(u32 k=0;k<n;k++){
                if(!bit(bitmap(s),dest+k))return corrupt;
                mark(bitmap(s),dest+k,false);
            }
            return ok;
        };
        for(u32 i=0;i<count_moves;i++){
            const auto&m=((Move*)moves.p)[i];u8*p=s.table.p+m.ino*128;
            if(r64(p+8)!=m.size)return corrupt;
            TRY(reserve(m.place,m.units));memset(ind.p,0,B);
            for(u32 j=0;j<ceildiv(m.size,B);j++){
                if(cancelled(h))return busy;
                u32 old;TRY(pointer(p,j,old));
                const u32 fr=fragments(m.size,j),dest=m.place+R*j;
                TRY(read(u64(old)*F,block.p,fr*F));
                TRY(write(u64(dest)*F,block.p,fr*F));
                TRY(verify(u64(dest)*F,block.p,fr*F));
                w32(j<12?p+40+4*j:ind.p+(j-12)*4,dest);
                retire(s,old,fr);
            }
            if(m.indirect){
                TRY(reserve(m.indirect,R));retire(s,r32(p+88),R);
                TRY(write(u64(m.indirect)*F,ind.p,B));TRY(verify(u64(m.indirect)*F,ind.p,B));
                w32(p+88,m.indirect);
            }
            moved+=m.size;
        }
        return commit(s,true);
    }
    int verify_plan(){
        TRY(check());
        for(u32 i=0;i<count_moves;i++){
            const auto&m=((Move*)moves.p)[i];u8 p[128];TRY(inode(m.ino,p));
            if(r64(p+8)!=m.size)return corrupt;
            for(u32 j=0;j<ceildiv(m.size,B);j++){
                u32 f;TRY(pointer(p,j,f));if(f!=m.place+j*R)return corrupt;
            }
            for(u32 j=0;j<m.gap;j++)if(!isfree(m.place+m.units+j))return corrupt;
        }
        return ok;
    }
