    // SPDX-License-Identifier: GPL-3.0-or-later
    // An opt-in, offline, preserving fsck for Berkeley and FreeBSD FFS. Ordinary
    // mounts and automatic preen never select an owner for shared data.
    // The sandbox contains the exact sectors read during reconstruction,
    // including indirect blocks, plus just the sectors that would change.
    struct Trial {
        struct Input {u64 pos;u32 chain,output;u8 bytes[512];};
        struct Output {u32 input;u8 bytes[512];};
        Buffer inputs,outputs,heads;
        u32 reads=0,writes=0;
        const Host*source=nullptr;
        int error=0;
        template<class T> int reserve(Buffer&buf,u32 count){
            if(count<buf.size/sizeof(T))return ok;
            if(count>=1u<<30)return nomem;
            Buffer next;TRY(next.alloc(*source,sizeof(T)*max(64,u64(count)*2),false));
            if(count)memcpy(next.p,buf.p,buf.size);
            buf.reset();buf.p=next.p;next.p=nullptr;buf.size=next.size;buf.owner=source;
            return ok;
        }
        Input&input(u32 i){return ((Input*)inputs.p)[i];}
        Output&output(u32 i){return ((Output*)outputs.p)[i];}
        u32&bucket(u64 pos){return ((u32*)heads.p)[(pos>>9)%(heads.size/4)];}
        int transfer(u64 pos,u8*dst,const u8*src,u32 n){
            if(pos%512||n%512||pos>source->volume_bytes||n>source->volume_bytes-pos)return invalid;
            for(u32 k=0;k<n;k+=512,pos+=512){
                if(cancelled(*source))return busy;
                if(!heads.p||reads>=heads.size/2){
                    TRY(heads.alloc(*source,max(4096,u64(reads)*4)));
                    for(u32 j=0;j<reads;j++){
                        auto&entry=input(j);auto&root=bucket(entry.pos);
                        entry.chain=root;root=j+1;
                    }
                }
                auto&root=bucket(pos);
                u32 i=root;
                while(i&&input(i-1).pos!=pos)i=input(i-1).chain;
                if(!i){
                    TRY(reserve<Input>(inputs,reads));
                    auto&entry=input(reads);
                    if(ifs_fs_host_read_bytes_v2(source,pos,entry.bytes,512))return io;
                    entry.pos=pos;entry.chain=root;entry.output=0;root=i=++reads;
                }
                auto&entry=input(i-1);
                auto current=entry.output?output(entry.output-1).bytes:entry.bytes;
                if(dst)memcpy(dst+k,current,512);
                else if(!same(current,src+k,512)){
                    // Preserve dependency order even for a second update
                    // of the same sector (four inodes can share it).
                    TRY(reserve<Output>(outputs,writes));
                    auto&row=output(writes);row.input=i-1;
                    memcpy(row.bytes,src+k,512);entry.output=++writes;
                }
            }
            return ok;
        }
        Host shadow(const Host&original){
            source=&original;
            Host view=original;
            view.context=this;view.capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE|IFS_FS_HOST_CANCEL;
            view.options_data=nullptr;view.options_bytes=0;view.options_format_id=nullptr;
            view.cancelled=[](void*c){return int(cancelled(*((Trial*)c)->source));};
            view.read_at=[](void*c,u64 pos,void*p,u32 n){
                auto&t=*(Trial*)c;return t.error=t.transfer(pos,(u8*)p,nullptr,n);
            };
            view.write_at=[](void*c,u64 pos,const void*p,u32 n){
                auto&t=*(Trial*)c;return t.error=t.transfer(pos,nullptr,(const u8*)p,n);
            };
            view.flush=[](void*){return 0;};
            view.allocate=[](void*c,size_t n){auto h=((Trial*)c)->source;return h->allocate(h->context,n);};
            view.release=[](void*c,void*p){auto h=((Trial*)c)->source;h->release(h->context,p);};
            view.realtime_ns=nullptr;view.monotonic_ns=nullptr;view.random_bytes=nullptr;view.discard=nullptr;
            return view;
        }
        int confirm(){
            u8 page[512];
            for(u32 i=0;i<reads;i++){
                if(cancelled(*source))return busy;
                auto&r=input(i);
                if(ifs_fs_host_read_bytes_v2(source,r.pos,page,512))return io;
                if(!same(r.bytes,page,512))return corrupt;
            }
            return ok;
        }
        void clear(){inputs.reset();outputs.reset();heads.reset();reads=writes=0;}
    } trial;
    // Rebuild allocation independently of the old free maps. System
    // fragments, data, directories and indirect pages have distinct roles.
    // Never resolve a cross-role collision by interpreting data as metadata.
    int role_map(Buffer&roles){
        TRY(roles.alloc(h,total));
        for(u32 g=0;g<groups;g++){
            const auto start=base(g)+(g?sblk:0),stop=base(g)+group_data(g);
            if(stop>total||start>=stop)return corrupt;
            memset(roles.p+start,1,stop-start);
        }
        return ok;
    }
    // Berkeley fsck pass 1 can clear a structurally impossible inode
    // after an explicit decision. Only the additional clear option grants
    // that decision. I/O, memory and cancellation failures always propagate.
    int clear_invalid(Stage&s,const Buffer&roles){
        for(u32 i=2;i<slots();i++){
            if(cancelled(h))return busy;
            u8*p=s.table.p+128ull*i;
            u32 type=r16(p)&0170000;
            const u64 bytes=r64(p+8);
            if(i==2&&type!=0040000){
                // A type-bit repair requires both canonical root names.
                const auto first=r32(p+40);
                if(bytes<512||bytes>max_directory||first>=total||roles.p[first])return corrupt;
                u8 page[512];TRY(read(u64(first)*F,page,512));
                if(r32(page)!=2||r16(page+4)!=12||r16(page+6)!=1||page[8]!='.'||page[9]||
                   r32(page+12)!=2||r16(page+16)<12||r16(page+18)!=2||
                   page[20]!='.'||page[21]!='.'||page[22])return corrupt;
                type=0040000;w16(p,type|(r16(p)&07777));
            }
            if(!type){
                bool partial=r16(p)||bytes||r32(p+104);
                for(u32 k=40;k<100;k+=4)if(r32(p+k))partial=true;
                if(partial)memset(p,0,108);
                continue;
            }
            // File flags are a separately interpreted field on later
            // variants. Never discard an inode for an unfamiliar flag.
            if(r32(p+100))return unsupported;
            bool bad=bytes>INT32_MAX;
            if(type==0020000||type==0060000||type==0140000){
                if(bytes)bad=true;
                for(u32 k=type==0140000?40:44;k<100;k+=4)if(r32(p+k))bad=true;
            }else if(type==0100000||type==0040000||type==0120000){
                if(type==0120000&&(!bytes||bytes>=1024))bad=true;
                if(type==0040000&&(!bytes||bytes>max_directory))bad=true;
                u64 leaves=0;
                auto inspect=[&](u32 f,u32 n){
                    TRY(valid(f,n));
                    for(u32 k=0;k<n;k++)if(roles.p[f+k])return corrupt;
                    return ok;
                };
                if(!bad){
                    int rc=allocated_tree(p,bytes,[&](u8*ptr,u64 j){
                        ++leaves;return inspect(r32(ptr),fragments(bytes,j));
                    },[&](u8*ptr,u8*){return inspect(r32(ptr),R);});
                    if(rc&&rc!=corrupt)return rc;
                    bad=rc||(type!=0100000&&leaves!=ceildiv(bytes,B));
                }
            }else bad=true;
            if(bad){
                if(i==2)return corrupt;
                // Preserve generation and spare words. Storage is released
                // only after rescanning every surviving owner's address tree.
                memset(p,0,108);
            }
        }
        return ok;
    }
    // Read the two mandatory self links without interpreting an old
    // 16-bit name length as a FreeBSD type byte.
    bool canonical_pair(const u8*page,u32 self,u32 parent)const{
        const u32 span=r16(page+16);
        const bool names=typed_names()
            ?page[6]==4&&page[7]==1&&page[18]==4&&page[19]==2
            :r16(page+6)==1&&r16(page+18)==2;
        return names&&r32(page)==self&&r16(page+4)==12&&page[8]=='.'&&!page[9]&&
               r32(page+12)==parent&&span>=12&&span<=500&&!(span%4)&&
               page[20]=='.'&&page[21]=='.'&&!page[22];
    }
    int survey(Stage&s,Buffer&roles,bool final,bool clear=false,Buffer*parents=nullptr){
        TRY(role_map(roles));
        for(u32 g=0;g<groups;g++)memset(avail(g),0,ceildiv(limit(g),8));
        if(clear)TRY(clear_invalid(s,roles));
        // FreeBSD reserves inode two for the root. A missing type
        // alone can be recovered if allocation, both native self links,
        // the native name layout and the original extent still identify it.
        // Never substitute a different root or accept a conflicting type.
        auto root=s.table.p+256;
        if(!classic&&!final&&!(r16(root)&0170000)){
            const auto f=r32(root+40);
            const auto size=r64(root+8);
            if(!bit(s.inodes.p,2)||size<512||size%512||size>max_directory||
               !f||f>=total||roles.p[f]||bit(s.map.p,f)||r32(root+100))return corrupt;
            u8 page[512];TRY(read(u64(f)*F,page,512));
            if(!canonical_pair(page,2,2))return corrupt;
            w16(root,0040000|r16(root));
        }
        for(u32 i=2;i<slots();i++){
            if(cancelled(h))return busy;
            auto p=s.table.p+128ull*i;
            // FreeBSD may retain data in a free inode. Never resurrect it.
            if(!classic&&!bit(s.inodes.p,i))continue;
            auto type=r16(p)&0170000;
            if(!classic&&!type&&i>2&&!final&&parents&&r64(p+8)){
                // For a non-root directory require independent witnesses
                // in both directions. Check the forward entry in the graph
                // walk below, with an extra child check for old names.
                const auto f=r32(p+40);const auto size=r64(p+8);
                if(!f||f>=total||roles.p[f]||bit(s.map.p,f)||r32(p+100)||
                   size%512||size>max_directory||r16(p+2)<2)return corrupt;
                u8 names[24];TRY(read(u64(f)*F,names,sizeof names));
                const u32 up=r32(names+12);
                if(!canonical_pair(names,i,up)||up<2||up>=slots()||up==i||!bit(s.inodes.p,up))return corrupt;
                if(!parents->p)TRY(parents->alloc(h,u64(slots())*sizeof(u32)));
                ((u32*)parents->p)[i]=up;
                type=0040000;w16(p,type|r16(p));
            }
            if(!type){
                // Only clear incomplete, untyped inodes with no payload,
                // address or owner claim. Preserve generation words.
                if(r16(p)||r64(p+8)||r32(p+104)){
                    if(r64(p+8)||r32(p+104))return corrupt;
                    for(u32 j=40;j<100;j+=4)if(r32(p+j))return corrupt;
                    memset(p,0,108);
                }
                mark(s.inodes.p,i,false);continue;
            }
            mark(s.inodes.p,i,true);
            const u32 flags=r32(p+100);
            if(classic?(flags||r64(p+8)>INT32_MAX):r64(p+8)>r64(sb.p+1328))return corrupt;
            if(!classic&&(flags&~known_flags||flags&snapshot_flag))return unsupported;
            if(type==0020000||type==0060000||type==0140000||(!classic&&type==0010000)){
                if(r64(p+8))return corrupt;
                for(u32 j=(type==0140000||type==0010000)?40:44;j<100;j+=4)if(r32(p+j))return corrupt;
                w32(p+104,0);continue;
            }
            if(type!=0100000&&type!=0040000&&type!=0120000)return unsupported;
            const u64 bytes=r64(p+8);
            if(type==0120000&&(!bytes||bytes>=1024))return corrupt;
            if(type==0120000&&short_link(bytes)){
                if(r32(p+104))return corrupt;
                continue;
            }
            if(type==0040000&&(!bytes||bytes>max_directory))return corrupt;
            u64 blocks=0,leaves=0;
            auto own=[&](u32 f,u32 count,u8 role){
                TRY(valid(f,count));
                for(u32 k=0;k<count;k++){
                    auto&before=roles.p[f+k];
                    if(before&&(final||before!=role||role==3))return corrupt;
                    before=role;
                }
                blocks+=u64(count)*(F/512);
                return ok;
            };
            TRY(allocated_tree(p,bytes,[&](u8*ptr,u64 j){
                leaves++;return own(r32(ptr),fragments(bytes,j),type==0040000?3:2);
            },[&](u8*ptr,u8*){return own(r32(ptr),R,4);}));
            if(blocks>(classic?u64(INT32_MAX):u64(UINT32_MAX))||(type!=0100000&&leaves!=ceildiv(bytes,B)))return corrupt;
            w32(p+104,blocks);
        }
        mark(s.inodes.p,0,true);mark(s.inodes.p,1,true);
        for(u32 f=0;f<total;f++)mark(s.map.p,f,!roles.p[f]&&(final||bit(s.map.p,f)));
        return ok;
    }
    // The first claimant retains the observed fragments. Later claimants
    // get independent, byte-identical copies. Copy changed index ancestors
    // to free storage too, never patch a shared indirect block in place.
    int split_claims(Stage&s){
        Buffer seen;TRY(seen.alloc(h,ceildiv(total,8)));
        for(u32 i=2;i<slots();i++){
            if(!bit(s.inodes.p,i))continue;
            const auto p=s.table.p+128ull*i;
            const auto type=r16(p)&0170000;
            if(type==0120000&&short_link(r64(p+8)))continue;
            if(type!=0100000&&type!=0120000&&type!=0040000)continue;
            const u64 bytes=r64(p+8),fan=B/4;
            auto visit=[&](auto&self,u8*ptr,u64 start,u64 span,u32 level)->int{
                const u32 f=r32(ptr);if(!f)return ok;
                if(cancelled(h))return busy;
                const auto count=level?R:fragments(bytes,start);
                bool changed=false;
                for(u32 j=0;j<count;j++){changed|=bit(seen.p,f+j);mark(seen.p,f+j,true);}
                if(!changed&&!level)return ok;
                Buffer page;TRY(page.alloc(h,count*F,false));TRY(read(u64(f)*F,page.p,count*F));
                if(level){
                    for(u32 j=0;j<fan;j++){
                        auto child=page.p+4*j;const auto before=r32(child);
                        if(!before)continue;
                        TRY(self(self,child,start+j*(span/fan),span/fan,level-1));
                        changed|=before!=r32(child);
                    }
                }
                if(changed){
                    const u32 dest=take(s.map.p,count);if(!dest)return full;
                    TRY(write(u64(dest)*F,page.p,count*F));w32(ptr,dest);
                }
                return ok;
            };
            for(u32 j=0;j<12;j++)TRY(visit(visit,p+40+4*j,j,1,0));
            u64 start=12,span=fan;
            for(u32 k=1;k<=3;k++,start+=span,span*=fan)TRY(visit(visit,p+84+4*k,start,span,k));
        }
        return ok;
    }
    struct Vertex {
        u32 parent,incoming,first,last,links,old_parent,colour;
        bool folder,changed,attach,stale;
    };
    struct Edge {u32 child,next;char name[256];};
    // Build the graph from forward names only. A corrupt ".." cannot
    // move a well-named subtree. The preserving pass refuses competing
    // names. With explicit clearing, retain the first valid forward edge
    // in inode and byte order and reconnect detached survivors by number.
    int repair_names(Stage&s,bool clear,const u32*parents){
        Buffer vertices,edges,page;
        TRY(vertices.alloc(h,u64(slots())*sizeof(Vertex)));
        auto v=(Vertex*)vertices.p;
        u32 count=0,lost=0,width=0;
        for(u32 i=slots();i;i/=10)++width;
        for(u32 i=2;i<slots();i++){
            v[i].folder=bit(s.inodes.p,i)&&(r16(s.table.p+128ull*i)&0170000)==0040000;
            v[i].links=v[i].folder?2:0;
        }
        if(!v[2].folder)return corrupt;
        v[2].parent=2;
        auto entry=[&](u32 idx)->Edge&{return ((Edge*)edges.p)[idx-1];};
        auto known=[&](u32 d,const char*name){
            for(u32 k=v[d].first;k;k=entry(k).next)
                if(entry(k).child&&equal(entry(k).name,name))return entry(k).child;
            return u32(0);
        };
        auto insert=[&](u32 d,u32 i,const char*name){
            if(i<3||i>=slots()||!bit(s.inodes.p,i)||known(d,name))return corrupt;
            if(u64(count)*sizeof(Edge)==edges.size){
                if(count>=1u<<30)return nomem;
                Buffer more;TRY(more.alloc(h,max(32,u64(count)*2)*sizeof(Edge),false));
                if(count)memcpy(more.p,edges.p,edges.size);
                edges.reset();edges.p=more.p;more.p=nullptr;edges.owner=&h;edges.size=more.size;
            }
            auto&row=entry(++count);
            row.next=0;row.child=i;memcpy(row.name,name,len(name)+1);
            if(v[d].last)entry(v[d].last).next=count;
            else v[d].first=count;
            v[d].last=count;
            const u32 ceiling=classic?32767:65500;
            if(v[i].folder){
                if(v[i].parent)return corrupt;
                v[i].parent=d;v[i].incoming=count;
                if(++v[d].links>ceiling)return full;
            }else if(++v[i].links>ceiling)return full;
            return ok;
        };
        TRY(page.alloc(h,512,false));
        for(u32 d=2;d<slots();d++){
            if(!v[d].folder)continue;
            auto p=s.table.p+128ull*d;
            const u64 size=r64(p+8);
            bool dot=false,dotdot=false;
            for(u64 off=0;off<size;off+=512){
                if(cancelled(h))return busy;
                u32 f=0;TRY(pointer(p,off/B,f));
                if(!f)return corrupt;
                TRY(read(u64(f)*F+off%B,page.p,512));
                for(u32 k=0;k<512;){
                    if(512-k<8){
                        if(!clear)return corrupt;
                        v[d].changed=true;break;
                    }
                    auto row=page.p+k;
                    const u32 i=r32(row),n=typed_names()?row[7]:r16(row+6);
                    u32 span=r16(row+4);
                    if(span<8||span%4||span>512-k){
                        // The first two slots have fixed positions. For
                        // other broken spans only consume a zero-filled
                        // tail, never scan payload for guessed live names.
                        bool zero=true;
                        const u32 start=i?8+n+1:8;
                        if(start>512-k)zero=false;
                        for(u32 j=start;j<512-k;j++)if(row[j])zero=false;
                        if(zero)span=512-k;
                        else if(!off&&(k==0||k==12)&&(!i||(n<=2&&row[8]=='.')))span=12;
                        // A failed boundary loses the rest of this sector
                        // only. Never reinterpret bytes inside the record.
                        else if(clear){v[d].changed=true;break;}
                        else return corrupt;
                        v[d].changed=true;
                    }
                    if(!i){
                        if(off+k<24)v[d].changed=true;
                        k+=span;continue;
                    }
                    bool valid=n&&n<=255&&9+n<=span&&off+k+8+n<=size;
                    if(valid)for(u32 j=0;j<n;j++)if(!row[8+j]||row[8+j]=='/')valid=false;
                    if(!valid){
                        if(!clear)return corrupt;
                        v[d].changed=true;k+=span;continue;
                    }
                    char name[256];memcpy(name,row+8,n);name[n]=0;
                    if(row[8+n])v[d].changed=true;
                    if(!classic){
                        const bool pair=equal(name,".")||equal(name,"..");
                        if(typed_names()&&(pair?row[6]!=4:(i<slots()&&row[6]!=(r16(s.table.p+128ull*i)>>12))))v[d].changed=true;
                        if(d==2&&(equal(name,"quota.user")||equal(name,"quota.group")||
                           equal(name,".sujournal")||equal(name,".attribute")))return unsupported;
                    }
                    if(equal(name,".")){
                        if(dot||off+k||i!=d||span!=12)v[d].changed=true;
                        dot=true;
                    }else if(equal(name,"..")){
                        if(dotdot||off+k!=12)v[d].changed=true;
                        v[d].old_parent=i;dotdot=true;
                    }else{
                        if(parents&&i<slots()&&parents[i]&&(parents[i]!=d||(typed_names()&&row[6]!=4)))return corrupt;
                        const auto prior=known(d,name);
                        // Identical forward names for the same inode
                        // describe just one link. Never choose between
                        // different targets for a single live name.
                        if(!classic&&prior==i){
                            v[d].changed=true;k+=span;continue;
                        }
                        if(i>=slots()||i<3||!bit(s.inodes.p,i)||prior||(v[i].folder&&v[i].parent)){
                            if(!clear)return corrupt;
                            // A stale name may survive until its own parent
                            // is installed. Do not recycle its inode below.
                            if(i<slots())v[i].stale=true;
                            v[d].changed=true;k+=span;continue;
                        }
                        TRY(insert(d,i,name));
                        if(d==2&&equal(name,"lost+found"))lost=i;
                    }
                    k+=span;
                }
            }
            if(!dot||!dotdot)v[d].changed=true;
        }
        if(parents)for(u32 i=3;i<slots();i++)if(parents[i]){
            if(v[i].parent!=parents[i]||!v[parents[i]].folder||v[i].old_parent!=parents[i])return corrupt;
            if(!typed_names()){
                // Old entries lack the parent's directory type tag. Require
                // an independently typed child with an intact back link,
                // the exact link count and an unbroken path to inode two.
                if(v[i].changed||v[i].links<3||v[i].links!=r16(s.table.p+128ull*i+2))return corrupt;
                bool witness=false;
                for(u32 k=v[i].first;k;k=entry(k).next){
                    const auto c=entry(k).child;
                    if(!v[c].folder)continue;
                    if(parents[c]||v[c].changed||v[c].old_parent!=i)return corrupt;
                    u8 pair[24];const u32 f=r32(s.table.p+128ull*c+40);
                    TRY(read(u64(f)*F,pair,sizeof pair));
                    if(!canonical_pair(pair,c,i))return corrupt;
                    witness=true;
                }
                if(!witness)return corrupt;
                u32 d=v[i].parent;
                for(u32 depth=0;d!=2;++depth){
                    if(d<3||depth>=slots()||parents[d]||v[d].old_parent!=v[d].parent)return corrupt;
                    d=v[d].parent;
                }
            }
        }
        // With at most one incoming edge per directory, each disconnected
        // component has either a unique root or one cycle. Break only the
        // inbound arc of the lowest numbered cycle member.
        v[2].colour=2;
        bool need=false;
        for(u32 i=3;i<slots();i++){
            if(!v[i].folder||v[i].colour)continue;
            u32 j=i;
            while(j&&!v[j].colour){v[j].colour=i;j=v[j].parent;}
            if(j&&v[j].colour==i){
                u32 anchor=j;
                for(u32 k=v[j].parent;k!=j;k=v[k].parent)anchor=min(anchor,k);
                auto&root=v[anchor];auto&previous=v[root.parent];
                entry(root.incoming).child=0;--previous.links;previous.changed=true;
                root.parent=root.incoming=0;
            }
        }
        for(u32 i=3;i<slots();i++)if(bit(s.inodes.p,i)&&(v[i].folder?!v[i].parent:!v[i].links)){
            v[i].attach=true;need=true;
        }
        u32 added=0;
        // Recover a published destination whose root link was interrupted.
        // Only a unique private, root-owned directory containing exactly
        // the decimal recovery name for each child can serve that role.
        if(need&&!lost&&!classic)for(u32 i=3;i<slots();i++){
            auto p=s.table.p+128ull*i;
            if(!v[i].folder||!v[i].attach||v[i].old_parent!=2||!v[i].first||
               r16(p)!=0040700||r32(p+112)||r32(p+116))continue;
            bool match=true;
            for(u32 k=v[i].first;k&&match;k=entry(k).next){
                const auto&e=entry(k);u32 number=e.child;
                if(!number||e.name[0]!='#'||len(e.name)!=width+1){match=false;break;}
                for(u32 j=width;j;j--,number/=10)if(e.name[j]!=char('0'+number%10))match=false;
            }
            if(match){if(added)return corrupt;added=i;}
        }
        if(added){
            lost=added;v[lost].attach=false;v[2].changed=true;added=0;
            TRY(insert(2,lost,"lost+found"));
        }
        if(need&&!lost){
            for(u32 i=3;i<slots();i++)if(!bit(s.inodes.p,i)&&!v[i].stale){lost=i;break;}
            if(!lost)return full;
            auto p=s.table.p+128ull*lost;
            if(classic){memset(p,0,108);w16(p,0040755);}
            else{
                const u32 gen=r32(p+108)+1;
                memset(p,0,128);w16(p,0040700);w32(p+108,gen?gen:1);
                for(u32 j=16;j<=32;j+=8)w32(p+j,field(32));
            }
            mark(s.inodes.p,lost,true);
            v[lost].folder=v[lost].changed=v[2].changed=true;v[lost].links=2;
            TRY(insert(2,lost,"lost+found"));added=lost;
        }
        if(need&&!v[lost].folder)return corrupt;
        for(u32 i=3;i<slots();i++)if(v[i].attach){
            char name[24]={'#'};u32 idnum=i;
            for(u32 k=width;k;k--){name[k]=char('0'+idnum%10);idnum/=10;}
            for(u32 suffix=1;known(lost,name);suffix++){
                if(!suffix)return full;
                name[width+1]='.';
                u32 digits=0;
                for(u32 k=suffix;k;k/=10)digits++;
                name[width+2+digits]=0;
                for(u32 k=suffix;k;k/=10)name[width+1+digits--]=char('0'+k%10);
            }
            TRY(insert(lost,i,name));v[lost].changed=true;
        }
        for(u32 d=2;d<slots();d++){
            if(!bit(s.inodes.p,d))continue;
            auto p=s.table.p+128ull*d;w16(p+2,v[d].links);
            if(!v[d].folder||(!v[d].changed&&v[d].old_parent==v[d].parent))continue;
            // Measure and pack in two passes. A recovered directory can
            // grow across fragment, block and indirect pointer boundaries.
            Buffer packed;
            for(int pass=0;pass<=1;pass++){
                u64 at=0,last=0;
                auto append=[&](u32 child,const char*name){
                    const u32 bytes=align(9+len(name),4);
                    if(at%512+bytes>512){
                        if(pass)w16(packed.p+last+4,align(at,512)-last);
                        at=align(at,512);
                    }
                    if(at+bytes>max_directory)return full;
                    if(pass)directory_record(packed.p+at,child,name,bytes,r16(s.table.p+128ull*child)>>12);
                    last=at;at+=bytes;return ok;
                };
                TRY(append(d,"."));TRY(append(v[d].parent,".."));
                for(u32 k=v[d].first;k;k=entry(k).next)if(entry(k).child)
                    TRY(append(entry(k).child,entry(k).name));
                if(!pass)TRY(packed.alloc(h,align(at,512)));
                else w16(packed.p+last+4,packed.size-last);
            }
            TRY(resize(s,d,packed.size,{Edit::write,nullptr,nullptr,0,packed.p,u32(packed.size)}));
        }
        // Publish an interrupted cycle cut before linking its new root.
        // Install a new destination before advertising it in root.
        TRY(flush());
        auto install=[&](u32 i){
            auto p=s.table.p+128ull*i;
            if(!classic&&(r32(p+100)&(immutable|append_only|no_unlink))){
                u8 original[128];TRY(read(ipos(i),original,128));
                if(!same(original,p,128)||v[i].attach)return denied;
                return ok;
            }
            return write(ipos(i),p,128);
        };
        for(u32 i=3;i<slots();i++)if(i!=lost)TRY(install(i));
        // The native first choice, inode 3, shares its sector with
        // root. Publish both pointers in the same transfer in that case.
        if(classic&&added==3)return write(ipos(2),s.table.p+256,256);
        if(lost)TRY(install(lost));
        if(!classic&&added){
            const u32 group=added/ipg,local=added%ipg;
            auto bitset=used(group);mark(bitset,local,true);
            TRY(write((base(group)+cblk)*F+u64(bitset-cg(group))+local/8,bitset+local/8,1));
        }
        if(added)TRY(flush());
        TRY(install(2));return flush();
    }
    bool salvage_layout()const{
        return !classic&&!vendor&&!journalled()&&!field(1116)&&!growth_pending()&&
            !r64(sb.p+1104)&&!field(1112)&&!field(1216)&&!(field(1312)&(acl_flag|nfs4_flag));
    }
    int plan_salvage(bool clear){
        if(!classic){
            if(!salvage_layout()||clear)return unsupported;
            if(!dirty){
                const int rc=check();if(!rc)return ok;
                if(rc!=corrupt)return rc;
            }
            // Mark the primary before any published change. A restart
            // must not let a normal reader observe an incomplete plan.
            TRY(publish(false,true));
        }
        Stage s;Buffer roles,parents;
        TRY(prepare(s));TRY(survey(s,roles,false,clear,&parents));
        TRY(split_claims(s));TRY(repair_names(s,clear,(const u32*)parents.p));
        TRY(survey(s,roles,true));
        for(u32 g=0;g<groups;g++)memcpy(used(g),s.inodes.p+g*(ipg/8),ipg/8);
        scatter(s.map.p);TRY(count_directories(s.table.p));TRY(counts());
        if(!classic){
            // Preserve each alternate's address, tunables and geometry.
            // The final independent audit will reject mismatched copies.
            for(u32 g=0;g<groups;g++){
                const u64 pos=(base(g)+sblk)*F+209;
                u8 clean=0;TRY(read(pos,&clean,1));if(clean>1)return corrupt;
                if(!clean){clean=1;TRY(write(pos,&clean,1));}
            }
        }
        TRY(publish(true,true));
        // Require a fresh, strict, read-only mount of all proposed bytes.
        return check();
    }
    int start_salvage(bool clear){
        if(classic?(be||h.logical_sector_bytes!=512):(!salvage_layout()||clear||h.logical_sector_bytes>4096))return unsupported;
        auto sandbox=trial.shadow(h);Volume candidate(sandbox);
        TRY(candidate.open(nullptr,false,true));
        if(candidate.classic!=classic||!same(sb.p,candidate.sb.p,super)||
           cgs.size!=candidate.cgs.size||!same(cgs.p,candidate.cgs.p,cgs.size))return corrupt;
        const int rc=candidate.plan_salvage(clear);
        if(rc)return trial.error?trial.error:rc;
        dirty=trial.writes!=0;
        if(!dirty)trial.clear();
        return ok;
    }
    int apply_salvage(u64&number){
        TRY(trial.confirm());
        failed=true;
        for(u32 i=0;i<trial.writes;i++){
            if(cancelled(h))return busy;
            const auto&row=trial.output(i);
            auto pos=trial.input(row.input).pos;
            TRY(write(pos,row.bytes,512));TRY(flush());TRY(verify(pos,row.bytes,512));
        }
        Volume fresh(h);
        TRY(fresh.open(nullptr,false,true));TRY(fresh.check());
        if(cgs.size!=fresh.cgs.size)return corrupt;
        memcpy(sb.p,fresh.sb.p,super);memcpy(cgs.p,fresh.cgs.p,cgs.size);
        info=fresh.info;folder_counts.reset();recent.ino=0;dirty=failed=false;
        number=trial.writes;trial.clear();return ok;
    }
