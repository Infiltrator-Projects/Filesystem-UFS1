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
            field(1320)==60 && field(1324)==2 && field(1312)==0 && word(cg()+92)==174 && word(cg()+96)==174+ipg/8;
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
    u32 directories=1;
    struct Totals {u32 numbers[4]={1,0,0,0};u32 runs[9]{};};
    Totals count()const{
        Totals t;t.numbers[0]=directories;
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
        Buffer inodes,indirect,claims,links,queue,parents,names;
        TRY(table(inodes));TRY(links.alloc(h,ipg*4));TRY(queue.alloc(h,ipg*4));TRY(parents.alloc(h,ipg*4));
        auto refs=(u32*)links.p,order=(u32*)queue.p,up=(u32*)parents.p;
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
        // Traverse every directory exactly once. Count each name of a
        // hard-linked inode, but account for its storage just once.
        u32 tail=1;order[0]=2;refs[2]=2;up[2]=2;
        for(u32 head=0;head<tail;head++){
            u32 d=order[head];
            Node folder;TRY(node(d,"/",folder));
            if(folder.type!=dir||!folder.size||folder.size>B)return corrupt;
            // Store only one directory's names at a time, including aliases.
            u32 count=0;
            TRY(names.alloc(h,folder.size,false));
            TRY(entries(folder,[&](u32 i,const char*name){
                u32 pos=0;
                while(pos<count){
                    auto prev=(const char*)names.p+pos;
                    if(equal(prev,name))return corrupt;
                    pos+=len(prev)+1;
                }
                const u32 size=len(name)+1;
                if(count+size>names.size)return corrupt;
                memcpy(names.p+count,name,size);count+=size;
                if((r16(inodes.p+i*128)&0170000)==0040000){
                    if(refs[i]||tail==ipg)return corrupt;
                    up[i]=d;order[tail++]=i;refs[i]=2;++refs[d];
                }else if(++refs[i]>65500)return corrupt;
                return ok;
            },inodes.p,up[d]));
        }
        directories=tail;
        for(u32 i=2;i<ipg;i++){
            if(bit(used(),i)!=bool(refs[i]))return corrupt;
            const u8*p=inodes.p+i*128;
            if(!bit(used(),i)){if(r16(p))return unsupported;continue;}
            const u32 type=r16(p)&0170000;
            if((type!=0040000&&r32(p+4))||r32(p+100))return unsupported;
            if(r16(p+2)!=refs[i])return corrupt;
            if(type==0120000){
                if(!r64(p+8)||r64(p+8)>=1024)return unsupported;
                if(r64(p+8)<60){
                    if(r32(p+104))return corrupt;
                    continue;
                }
            }else if(type!=0100000&&type!=0040000)return unsupported;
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
                if(!f&&type==0100000)continue;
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
            if(inside(32,36)||inside(192,208)||(rebuild&&(k==209||inside(680,712)))||inside(212,680)||inside(888,896)||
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
        if(!relocation){
            memcpy(cg(),s.map.p,cgbytes);
            directories=0;
            for(u32 i=2;i<ipg;i++)
                if(bit(used(),i)&&(r16(s.table.p+128*i)&0170000)==0040000)++directories;
        }
        for(u32 j=0;j<ceildiv(total,8);j++)avail()[j]|=s.retire.p[j];
        TRY(counts());TRY(flush());
        TRY(publish(true,false));TRY(publish(true,true));
        failed=false;return ok;
    }
    // Repack a BSD directory in 512-byte records. Its first sector may
    // fill long before the cylinder group runs out of inodes or data.
    int names(Stage&s,u32 folder,const char*omit,u32 add,const char*new_name,
              u32 changed_parent=0,bool fresh=false){
        u8*root=s.table.p+128*folder;
        Buffer packed;TRY(packed.alloc(h,B));
        u32 at=0,last=0,links=2;
        auto append=[&](u32 i,const char*name){
            const u32 rec=align(9+len(name),4);
            if(at%512+rec>512){
                w16(packed.p+last+4,align(at,512)-last);at=align(at,512);
            }
            if(at+rec>B)return full;
            const u32 type=r16(s.table.p+128*i)>>12;
            if(at>=24&&type==4)++links;
            directory_record(packed.p+at,i,name,rec,type);
            last=at;at+=rec;return ok;
        };
        u32 parent=changed_parent;
        Node n;
        if(!fresh){
            TRY(node(folder,"/",n));
            if(!parent){
                u8 hdr[16];TRY(data(n,0,hdr,sizeof hdr));parent=r32(hdr+12);
            }
        }
        if(parent<2||parent>=ipg)return corrupt;
        TRY(append(folder,"."));TRY(append(parent,".."));
        if(!fresh)TRY(entries(n,[&](u32 i,const char*name){
            return omit&&equal(name,omit)?ok:append(i,name);
        }));
        if(add)TRY(append(add,new_name));
        const u32 bytes=align(at,512),cnt=ceildiv(bytes,F);
        w16(packed.p+last+4,bytes-last);
        u32 dst=r32(root+40);
        if(folder==2&&dst==dblk+1&&n.size==512&&bytes==512){
            TRY(s.small_root.alloc(h,512,false));memcpy(s.small_root.p,packed.p,512);
        }else{
            dst=take(bitmap(s),cnt);if(!dst)return full;
            TRY(write(u64(dst)*F,packed.p,cnt*F));
            if(!fresh)retire(s,r32(root+40),ceildiv(n.size,F));
        }
        w16(root+2,links);w64(root+8,bytes);w32(root+40,dst);w32(root+104,cnt*F/512);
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
            const u64 lo=max(ch.offset,start),hi=min(ch.offset+ch.count,start+B);
            // Unwritten full blocks stay holes. Expand an existing tail
            // fragment before it becomes an interior block.
            if(!f&&lo>=hi&&j+1<n)continue;
            units+=need;
            if(f&&need==was&&lo>=hi&&start+B<=min(old,bytes))continue;
            if(f&&was)retire(s,f,was);
            if(!need){w32(ptr,0);continue;}
            u32 dst=take(bitmap(s),need);if(!dst)return full;
            memset(block.p,0,need*F);
            if(f&&was)TRY(read(u64(f)*F,block.p,min(min(bytes,old)-start,B)));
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
        if(node.type!=file||!r16(p+2))return unsupported;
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
    // Update the depth hint throughout a moved subtree. A bounded queue
    // avoids recursive calls on the firmware stack.
    int reparent(Stage&s,u32 root,u32 parent){
        Buffer ordered;TRY(ordered.alloc(h,ipg*4));
        auto q=(u32*)ordered.p;u32 tail=1;q[0]=root;
        w32(s.table.p+128*root+4,r32(s.table.p+128*parent+4)+1);
        for(u32 pos=0;pos<tail;pos++){
            Node n;TRY(node(q[pos],"/",n));
            TRY(entries(n,[&](u32 ino,const char*){
                u8*p=s.table.p+128*ino;
                if((r16(p)&0170000)==0040000){
                    if(tail>=ipg)return corrupt;
                    q[tail++]=ino;
                    w32(p+4,r32(s.table.p+128*n.id+4)+1);
                }
                return ok;
            }));
        }
        return names(s,root,nullptr,0,nullptr,parent);
    }
    int change(const Change&ch){
        const bool symbolic=ch.op==Edit::symlink;
        const bool create=ch.op==Edit::create||symbolic;
        const bool folder=ch.op==Edit::create&&ch.offset==dir;
        if(ch.op==Edit::create&&!folder&&ch.offset!=file)return unsupported;
        if(symbolic&&(!ch.to||!*ch.to||len(ch.to)>=1024))return invalid;
        if(!ch.path||*ch.path!='/'||!ch.path[1])return invalid;
        u32 parent=0;
        Node n;int status=find(ch.path,n,&parent);
        const char*leaf=ch.path+1;
        for(const char*t=leaf;*t;t++)if(*t=='/')leaf=t+1;
        if(create){
            if(!status)return exists;
            if(status!=missing)return status;
        }else if(status)return status;
        if(ch.op==Edit::write||ch.op==Edit::shrink){
            if(n.type!=file)return invalid;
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
                    if(backed)return overwrite(n,ch);
                }
            }
        }
        Stage s;TRY(prepare(s));
        u8*imap=s.map.p+174;
        const u32 stamp=now(h)/1000000000;
        if(create){
            u32 i=3;while(i<ipg&&bit(imap,i))++i;
            if(i==ipg)return full;
            u8*p=s.table.p+i*128;const u32 gen=r32(p+108)+1;
            memset(p,0,128);w16(p,folder?0040755:symbolic?0120777:0100644);w16(p+2,1);
            w32(p+16,stamp);w32(p+24,stamp);w32(p+32,stamp);w32(p+108,gen?gen:1);
            mark(imap,i,true);
            if(folder){
                w32(p+4,r32(s.table.p+parent*128+4)+1);
                TRY(names(s,i,nullptr,0,nullptr,parent,true));
            }else if(symbolic){
                const u32 bytes=len(ch.to);
                if(bytes<60){w64(p+8,bytes);memcpy(p+40,ch.to,bytes);}
                else TRY(resize(s,p,bytes,{Edit::write,ch.path,nullptr,0,ch.to,bytes}));
            }
            TRY(names(s,parent,nullptr,i,leaf));
        }else{
            u8*p=s.table.p+n.id*128;
            if(ch.op==Edit::rename||ch.op==Edit::hardlink){
                const bool link=ch.op==Edit::hardlink;
                if(!ch.to||*ch.to!='/'||!ch.to[1])return invalid;
                if(link&&(n.type!=file||r16(p+2)>=65500))return denied;
                Node other;u32 dest=0;int rc=find(ch.to,other,&dest);
                if(!rc)return !link&&other.id==n.id?ok:exists;
                if(rc!=missing)return rc;
                if(n.type==dir){
                    const char*a=ch.path,*b=ch.to;
                    while(*a&&*a==*b){++a;++b;}
                    if(!*a&&*b=='/')return invalid;
                }
                const char*target=ch.to+1;
                for(const char*t=target;*t;t++)if(*t=='/')target=t+1;
                if(link)w16(p+2,r16(p+2)+1);
                else if(parent!=dest){
                    if(n.type==dir)TRY(reparent(s,n.id,dest));
                    TRY(names(s,parent,leaf,0,nullptr));
                }
                TRY(names(s,dest,!link&&parent==dest?leaf:nullptr,n.id,target));
                w32(p+32,stamp);
            }else if(ch.op==Edit::unlink){
                if(n.type==dir){
                    TRY(entries(n,[](u32,const char*){return denied;}));
                }
                if(n.type!=dir&&r16(p+2)>1){
                    w16(p+2,r16(p+2)-1);w32(p+32,stamp);
                }else{
                    if(n.type!=IFS_FS_ENTRY_LINK||n.size>=60)TRY(resize(s,p,0,ch));
                    mark(imap,n.id,false);
                    const auto gen=r32(p+108);memset(p,0,128);w32(p+108,gen);
                }
                TRY(names(s,parent,leaf,0,nullptr));
            }else{
                const u64 size=ch.op==Edit::write?max(n.size,ch.offset+ch.count):ch.offset;
                if(size==n.size&&ch.op==Edit::shrink)return ok;
                TRY(resize(s,p,size,ch));
            }
        }
        return commit(s,false);
    }
    int set_label(const char*name){
        const auto bytes=len(name);
        if(bytes>31)return invalid;
        for(u32 i=0;i<bytes;i++)if(name[i]<32||name[i]>126||name[i]=='/')return invalid;
        if(equal(name,label))return ok;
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
        m={sizeof(Meta),attributes|times};
        m.mode=n.mode;m.owner=n.uid;m.group=n.gid;
        int64_t*values[]={&m.accessed_ns,&m.modified_ns,&m.changed_ns};
        for(u32 i=0;i<3;i++){
            auto a=p+16+8*i;
            if(word(a+4)>=1000000000)return corrupt;
            *values[i]=int64_t(word(a))*1000000000+word(a+4);
        }
        return ok;
    }
    int set_meta(const Node&n,const Meta&m){
        if(!m.mask||(m.mask&~(attributes|times)))return unsupported;
        u8 p[128];TRY(inode(n.id,p));
        if(m.mask&IFS_FS_METADATA_MODE){
            if(m.mode>0177777||((m.mode&0170000)&&(m.mode&0170000)!=(n.mode&0170000)))return invalid;
            w16(p,(n.mode&0170000)|(m.mode&07777));
        }
        if(m.mask&IFS_FS_METADATA_OWNER)w32(p+112,m.owner);
        if(m.mask&IFS_FS_METADATA_GROUP)w32(p+116,m.group);
        const int64_t*values[]={&m.accessed_ns,&m.modified_ns,&m.changed_ns};
        for(u32 i=0;i<3;i++)if(m.mask&time_bits[i]){
            const auto ns=*values[i];
            if(ns<0||ns/1000000000>UINT32_MAX)return invalid;
            w32(p+16+8*i,ns/1000000000);w32(p+20+8*i,ns%1000000000);
        }
        recent.ino=0;failed=true;TRY(publish(false,true));
        TRY(write(ipos(n.id),p,sizeof p));TRY(flush());TRY(publish(true,true));failed=false;return ok;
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
            if((r16(tab.p+i*128)&0170000)!=0100000)continue;
            const u64 size=r64(tab.p+i*128+8);if(!size)continue;
            const u32 blocks=ceildiv(size,B);
            if(cancelled(h))return busy;
            u32 units=0,next=0;bool packed=true;
            for(u32 j=0;j<blocks;j++){
                u32 at;TRY(pointer(tab.p+i*128,j,at));if(!at)continue;
                if(next&&at!=next)packed=false;
                const u32 f=fragments(size,j);units+=f;next=at+f;
            }
            if(!units||(!policy&&packed))continue;
            const u32 gap=policy?ceildiv(units,10*R)*R:0;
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
            u32 dst=m.place;
            for(u32 j=0;j<ceildiv(m.size,B);j++){
                if(cancelled(h))return busy;
                u32 old;TRY(pointer(p,j,old));
                if(!old)continue;
                const u32 fr=fragments(m.size,j),dest=dst;
                dst+=fr;
                TRY(read(u64(old)*F,block.p,fr*F));
                TRY(write(u64(dest)*F,block.p,fr*F));
                TRY(verify(u64(dest)*F,block.p,fr*F));
                w32(j<12?p+40+4*j:ind.p+(j-12)*4,dest);
                retire(s,old,fr);
            }
            if(dst!=m.place+m.units)return corrupt;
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
            u32 dst=m.place;
            for(u32 j=0;j<ceildiv(m.size,B);j++){
                u32 f;TRY(pointer(p,j,f));if(!f)continue;
                if(f!=dst)return corrupt;
                dst+=fragments(m.size,j);
            }
            if(dst!=m.place+m.units)return corrupt;
            for(u32 j=0;j<m.gap;j++)if(!isfree(m.place+m.units+j))return corrupt;
        }
        return ok;
    }
