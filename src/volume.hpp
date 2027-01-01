// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "base.hpp"
#define NATIVE_MODE
namespace fs {
struct Volume : Session {
    using Session::Session;
    static constexpr char id[]="ufs1";
    static constexpr Profile defaults{sizeof(Profile),IFS_FS_FORMAT_ACCEPTS_LABEL,1,1,0,
        IFS_FS_LAYOUT_MULTI_EXTENT,16*MiB,2048*MiB,u64(INT32_MAX)*8192,0};
    static bool fits(u64 bytes,u32 s){
        return s>=512 && power(s) && bytes>=defaults.minimum_bytes && bytes<=defaults.maximum_bytes &&
            s<=(bytes>128*MiB?8192u:4096u)&&bytes%s==0;
    }
    static constexpr u32 magic=0x11954, cg_magic=0x90255, super=8192;
    // 4.3BSD shares the fixed-group on-disk family. Its initial
    // directory length does not identify the formatter after edits.
    static constexpr u32 berkeley=3,berkeley43=4;
    // Each pair selects 4.2 then 4.3. Geometry is a formatter
    // parameter only. No selector is written into the filesystem.
    struct BerkeleyLayout {
        u32 sectors,tracks,block,fragment,cylinders;
        u32 minfree,rps,density;
    };
    // Same positional inputs as VAX mkfs, with the capacity supplied
    // by the partition and the 4.3 optimisation selected by flags.
    static bool mkfs_parameters(const Host&host,BerkeleyLayout&geometry,bool&big){
        if(host.structure_bytes<IFS_FS_HOST_V2_OPTIONS_BYTES||!host.options_data||
           host.options_bytes<20||host.options_bytes>96||
           !ifs_fs_format_id_equal(host.options_format_id,id))return false;
        const auto data=(const u8*)host.options_data;
        big=same(data,"mkfsbe=",7);
        if(!big&&!same(data,"mkfs=",5))return false;
        u32 values[8]{},at=big?7u:5u;
        for(u32 i=0;i<8;i++){
            u32 first=at;
            while(at<host.options_bytes&&data[at]>='0'&&data[at]<='9'){
                const u64 next=10ull*values[i]+data[at++]-'0';
                if(next>INT32_MAX)return false;
                values[i]=next;
            }
            if(first==at||(i!=7&&(at==host.options_bytes||data[at++]!=',')))return false;
        }
        if(at!=host.options_bytes||!values[0]||!values[1]||!values[4]||values[4]>32||
           (values[2]!=4096&&values[2]!=8192)||!power(values[3])||values[3]<512||
           values[3]>values[2]||values[2]/values[3]>8||values[5]>99||!values[6]||
           !values[7]||u64(values[0])*values[1]>1000000)return false;
        geometry={values[0],values[1],values[2],values[3],values[4],values[5],values[6],values[7]};
        return true;
    }
    static constexpr BerkeleyLayout vax_layouts[]={
        {32,16,8192,1024,16,10,60,0},{32,16,4096,512,8,10,60,0},{32,8,8192,2048,16,10,60,0},
        {32,16,4096,4096,8,10,60,0},{22,19,4096,1024,16,10,60,0},{51,14,8192,1024,16,10,60,0}
    };
    static constexpr u32 berkeley_limit=berkeley+2*sizeof(vax_layouts)/sizeof(*vax_layouts);
    // The fixed-group layout uses the last entries of the old
    // rotational table where later descendants store format flags.
    static bool old_positions(const u8*p){
        const u32 value=fs::r32(p);
        return (!value||value==UINT32_MAX)&&fs::r32(p+4)==value&&fs::r32(p+36)==value;
    }
    static bool early_geometry(const u8*p,bool big=false){
        return get(p+48,4,big)<=8192&&get(p+24,4,big);
    }
    static int probe(const Host&h,u32&v){
        if(h.volume_bytes<super+1376)return missing;
        u8 tail[56];TRY(ifs_fs_host_read_bytes_v2(&h,super+1320,tail,sizeof tail));
        if(fs::r32(tail+52)==magic){
            if(old_positions(tail)){
                u8 head[52];TRY(ifs_fs_host_read_bytes_v2(&h,super,head,sizeof head));
                if(early_geometry(head)){v=berkeley;return ok;}
            }
            v=1;
        }else if(get(tail+52,4,true)==magic)v=2;
        else return missing;
        return ok;
    }
    bool be=false,classic=false;
    // No vendor marker is written. Require an explicit mount selection
    // and independently verify the geometry and every native alternate.
    static constexpr u32 netbsd=128,openbsd=256;
    u32 vendor=0;
    u32 B=0,F=0,R=0,total=0,ipg=0,fpg=0,groups=0,cgbytes=0,sblk=0,cblk=0,iblk=0,dblk=0;
    Buffer sb,cgs;
    // All numeric fields in UFS metadata use the volume's byte order.
    // The GPT, host ABI and in-memory counters are independent of it.
    u16 r16(const u8*p)const{const u16 n=fs::r16(p);return be?__builtin_bswap16(n):n;}
    u32 r32(const u8*p)const{const u32 n=fs::r32(p);return be?__builtin_bswap32(n):n;}
    u64 r64(const u8*p)const{const u64 n=fs::r64(p);return be?__builtin_bswap64(n):n;}
    void w16(u8*p,u16 n)const{fs::w16(p,be?__builtin_bswap16(n):n);}
    void w32(u8*p,u32 n)const{fs::w32(p,be?__builtin_bswap32(n):n);}
    void w64(u8*p,u64 n)const{fs::w64(p,be?__builtin_bswap64(n):n);}
    // FreeBSD MAXDIRSIZE rounded down to a whole DIRBLKSIZ.
    static constexpr u64 max_directory=INT32_MAX&~u64(511);
    u32 field(u32 off)const{return r32(sb.p+off);}
    // The bitmap origin stays at g*fpg. Only the metadata is staggered.
    u64 skew(u32 g)const{return u64(field(24))*(g&~field(28));}
    u64 base(u32 g)const{return u64(g)*fpg+skew(g);}
    bool protected_fragment(u32 f)const{
        if(f<fpg)return f<first_data();
        const u32 g=f/fpg;
        return f>=base(g)+sblk&&f<base(g)+group_data(g);
    }
    u8* cg(u32 g=0)const{return cgs.p+u64(g)*cgbytes;}
    // Mount-local open references. Berkeley's ic_spare words retain
    // their disk values. Only later formats use di_gen.
    struct Open {
        static void* operator new(size_t,void*storage) noexcept{return storage;}
        Open*next;uintptr_t token;
        u32 ino,generation,flags,index;
        bool directory,unlinked;
    };
    Open*opened=nullptr;
    u32 held_unlinked=0;
    bool held(u32 ino,const Open*skip=nullptr)const{
        for(auto f=opened;f;f=f->next)if(f!=skip&&f->ino==ino)return true;
        return false;
    }
    bool held_without_name(u32 ino)const{
        for(auto f=opened;f;f=f->next)if(f->ino==ino&&f->unlinked)return true;
        return false;
    }
    // 4.2BSD has fixed rotational tables followed by a 2048-bit
    // inode map, CG_MAGIC and the fragment map. Later CGs use offsets.
    bool fixed_group(const u8*p)const{return r32(p+4)!=cg_magic;}
    u8* used(u32 g=0)const{auto p=cg(g);return p+(fixed_group(p)?724:r32(p+92));}
    u8* avail(u32 g=0)const{auto p=cg(g);return p+(fixed_group(p)?984:r32(p+96));}
    bool isfree(u32 f)const{return bit(avail(f/fpg),f%fpg);}
    u64 ipos(u32 number)const{return (base(number/ipg)+iblk)*F+u64(number%ipg)*128ull;}
    int open(const u8*validated_copy=nullptr,bool prior_restore=false,bool layout_only=false){
        TRY(sb.alloc(h,super,false));
        if(validated_copy)memcpy(sb.p,validated_copy,super);
        else TRY(read(super,sb.p,super));
        if(fs::r32(sb.p+1372)!=magic){if(get(sb.p+1372,4,true)!=magic)return missing;be=true;}
        B=field(48);F=field(52);R=field(56);total=field(36);groups=field(44);
        ipg=field(184);fpg=field(188);cgbytes=field(160);
        sblk=field(8);cblk=field(12);iblk=field(16);dblk=field(20);
        if(!power(B)||B<4096||B>65536||!power(F)||F<512||F>B||R!=B/F||R>8||
           field(116)!=B/4||field(120)!=B/128||!total||!groups||!ipg||!fpg||
           u64(total)*F>h.volume_bytes||ceildiv(total,fpg)!=groups||u64(ipg)*groups>UINT32_MAX||
           cgbytes<104||cgbytes>B||u64(cgbytes)*groups>h.volume_bytes||dblk>=fpg||iblk>=dblk||
           cblk>=fpg||sblk>=fpg||ipg>u64(dblk-iblk)*F/128)return unsupported;
        // Both supported FFS1 variants distinguish FS_WASCLEAN (2)
        // from FS_ISCLEAN (1). Accept 2 only after proving the vendor.
        dirty=sb.p[209]!=1;
        // On an original fixed-group 4.2BSD volume the formatter
        // leaves fs_clean at zero. Decide only after identifying the
        // layout. Do not interpret rotational tables as new flags.
        if(sb.p[209]>2||(classic&&sb.p[209]>1))return unsupported;
        TRY(cgs.alloc(h,u64(groups)*cgbytes,false));
        u64 free=0;
        for(u32 g=0;g<groups;g++){
            if(skew(g)+dblk>=limit(g)||skew(g)+cblk>=limit(g))return corrupt;
            u8*p=cg(g);TRY(read((base(g)+cblk)*F,p,cgbytes));
            bool fixed=fixed_group(p);
            if(!g)classic=fixed;
            if(fixed!=classic)return corrupt;
            // An old fixed cylinder group may still have FS_42POSTBLFMT
            // (-1) with no rotation cycle. Only the original Berkeley
            // zero-cycle layout can use zero for the unused table tail.
            if(fixed){
                const bool unused=!field(856)&&!field(1356)&&
                    early_geometry(sb.p,be)&&old_positions(sb.p+1320);
                if((!unused&&field(1356)!=UINT32_MAX)||cgbytes<984||ipg>2048||
                   r32(p+980)!=cg_magic)return corrupt;
            }
            const u32 n=r32(p+20),i=fixed?724:r32(p+92),b=fixed?984:r32(p+96);
            if(r32(p+12)!=g||
               i<100||b>cgbytes||i+ceildiv(ipg,8)>b||b+ceildiv(n,8)>cgbytes)return corrupt;
            if(n!=limit(g))TRY(joining_group(g,n));
            free+=set_bits(p+b,limit(g));
        }
        const bool original=classic&&original_geometry();
        if(original)dirty=false;
        if(dirty&&readonly(h))return busy;
        const u32 option=readonly(h)?0:mount_options(h);
        const bool requested=option==netbsd||option==openbsd;
        if(!classic&&sb.p[211]==0x80&&!r64(sb.p+992)&&r64(sb.p+1000)==super&&
           field(1324)==2&&field(1320)==60&&field(1356)==1&&field(860)==B&&
           F<=8192&&
           field(1312)==0&&r64(sb.p+1080)==total&&
           (B==65536?!field(1316):(field(1316)==65536/B||(!be&&field(1316)==0)))){
            // At 64 KiB one block fills MAXPHYS. Neither vendor uses a
            // cluster summary then. Their untouched alternates preserve
            // different flags and block fields even after native mounts.
            if(B==65536){
                if(sblk!=R||field(88)!=1)return unsupported;
                u8 copy[864];TRY(read(u64(sblk)*F,copy,sizeof copy));
                if(copy[211]==0x80&&r32(copy+860)==B)vendor=netbsd;
                else if(!be&&!copy[211]&&!r32(copy+860))vendor=openbsd;
                else return corrupt;
            }else vendor=field(1316)?netbsd:openbsd;
            if(!readonly(h)&&option!=vendor)return denied;
            if(layout_only||r64(sb.p+1104)||field(1112))return unsupported;
            for(u32 off=1116;off<1196;off+=4)if(field(off))return unsupported;
            // NetBSD keeps fs_old_cstotal at its original newfs values
            // with FS_FLAGS_UPDATED. Verify the live totals below against
            // each group, its summary and all allocation and inode maps.
            const u64 blocks=r64(sb.p+1016),frags=r64(sb.p+1032);
            if(!dirty&&(blocks>total/R||frags>total||free!=blocks*R+frags))return corrupt;
        }else if(requested||sb.p[209]>1)return unsupported;
        if(vendor!=netbsd&&!layout_only&&option!=8&&!dirty&&free!=u64(field(196))*R+field(204)&&(!original||readonly(h)))return corrupt;
        const bool early=!be&&old_positions(sb.p+1320)&&early_geometry(sb.p,be);
        info={sizeof(Info),be?2u:early?berkeley:1u,255,B,u64(total)*F,free*F};
        if(!classic){memcpy(label,sb.p+680,32);label[32]=0;}
        else label[0]=0;
        if((original||vendor)&&readonly(h)&&!layout_only)TRY(audit(false));
        if(!readonly(h)){
            if(!classic&&(option==8||option==72)&&!salvage_layout())return unsupported;
            if(!classic&&dirty&&field(1116)&&!validated_copy){
                const int rc=restored_header(restore_primary);
                if(rc!=corrupt&&rc!=unsupported&&rc!=missing)return rc;
                restore_primary.reset();
                return open_restore_source();
            }
            if(!editable(false,(option==8||layout_only)&&salvage_layout()))return denied;
            if(layout_only)return original||(!validated_copy&&salvage_layout())?ok:unsupported;
            if(option==8||option==72)return start_salvage(option==72);
            TRY(audit(dirty,false,original,prior_restore));
        }
        return ok;
    }
    u32 region(u64 at,u64&stop)const{
        if(at>=info.total_bytes){stop=h.volume_bytes;return IFS_FS_SPACE_RESERVED;}
        u32 f=at/F;const bool free=isfree(f);
        while(++f<total&&isfree(f)==free){}
        stop=u64(f)*F;
        return free?IFS_FS_SPACE_FREE:IFS_FS_SPACE_ALLOCATED;
    }
    int inode(u32 i,u8*p)const{
        if(i<2||i/ipg>=groups||!bit(used(i/ipg),i%ipg))return missing;
        TRY(read(ipos(i),p,128));
        return get(p,2,be)?ok:corrupt;
    }
    int node(u32 i,const char*name,Node&n)const{
        u8 p[128];TRY(inode(i,p));n.id=i;n.mode=get(p,2,be);n.uid=r32(p+112);n.gid=r32(p+116);n.attrs=r32(p+100);
        n.size=get(p+8,8,be);
        // 4.2BSD stores the original 16-bit IDs at the front of
        // each on-disk inode. Later UFS1 uses the 32-bit fields.
        if(classic)n.attrs=0;
        if(classic||field(1324)==UINT32_MAX){n.uid=r16(p+4);n.gid=r16(p+6);}
        switch(n.mode&0170000){
        case 0100000:n.type=file;break;
        case 0040000:n.type=dir;break;
        case 0120000:n.type=IFS_FS_ENTRY_LINK;break;
        case 0020000:n.type=IFS_FS_ENTRY_CHAR_DEVICE;break;
        case 0060000:n.type=IFS_FS_ENTRY_BLOCK_DEVICE;break;
        case 0010000:n.type=IFS_FS_ENTRY_FIFO;break;
        case 0140000:n.type=IFS_FS_ENTRY_SOCKET;break;
        default:return unsupported;
        }
        memcpy(n.name,name,len(name)+1);return ok;
    }
    int valid(u32 f,u32 count)const{
        if(!f||f>=total||count>total-f||count>R-f%R)return corrupt;
        for(u32 k=0;k<count;k++)if(isfree(f+k))return corrupt;
        return ok;
    }
    // The first twelve addresses are direct. Each subsequent inode slot
    // adds one level of fanout. Zero at any level means a sparse range.
    int pointer(const u8*p,u64 block,u32&f,u64*remaining=nullptr)const{
        if(remaining)*remaining=1;
        if(block<12){f=r32(p+40+4*block);return ok;}
        block-=12;const u32 fan=B/4;
        u64 span=fan;
        for(unsigned level=1;level<=3;level++,span*=fan){
            if(block>=span){block-=span;continue;}
            f=r32(p+84+4*level);
            while(level--&&f){
                TRY(valid(f,R));span/=fan;
                u8 addr[4];TRY(read(u64(f)*F+(block/span)*4,addr,4));
                block%=span;f=r32(addr);
            }
            if(!f&&remaining)*remaining=span-block;
            return ok;
        }
        return corrupt;
    }
    static constexpr u32 snapshot_flag=0x00200000;
    bool has_snapshot(u32 id)const{
        if(classic||!id)return false;
        for(unsigned j=0;j<20;++j)if(field(1116+4*j)==id)return true;
        return false;
    }
    int snapshot_at(u32 index,IfsFsSnapshotV2&out)const{
        out={};
        if(classic)return unsupported;
        if(index>=20)return end;
        const u32 id=field(1116+4*index);if(!id)return end;
        for(u32 j=0;j<index;j++)if(!field(1116+4*j)||field(1116+4*j)==id)return corrupt;
        u8 p[128];TRY(inode(id,p));
        if(!(r32(p+100)&snapshot_flag)||(r16(p)&0170000)!=0100000||
           r64(p+8)<align(u64(total)*F,B)||r32(p+28)>=1000000000)return corrupt;
        out.id=id;
        out.created_ns=u64(r32(p+24))*1000000000+r32(p+28);
        return ok;
    }
    // FreeBSD OFSFMT follows the short-link threshold. A zero value
    // means 16-bit directory name lengths, even with 4.4-format inodes.
    bool typed_names()const{return !classic&&field(1324)==2&&field(1320)!=0;}
    bool short_link(u64 size)const{return typed_names()&&size<field(1320)&&size<60;}
    int transfer(const Node&n,u64 off,u8*out,u64 bytes,Page*page)const{
        u8 p[128];TRY(inode(n.id,p));
        if(n.type==IFS_FS_ENTRY_LINK){
            if(short_link(n.size)){
                if(page)page->add(off,ipos(n.id)+40+off,bytes,false);
                else memcpy(out,p+40+off,bytes);
                return ok;
            }
        }else if(n.type!=file&&n.type!=dir)return unsupported;
        const bool snapshot=n.type==file&&(n.attrs&snapshot_flag);
        if(snapshot&&!has_snapshot(n.id))return corrupt;
        while(bytes){
            const u32 skip=off%B;
            u32 f;u64 range;TRY(pointer(p,off/B,f,&range));
            // A zero snapshot pointer reads the corresponding live
            // block. BLK_NOCOPY and BLK_SNAP are holes. A real pointer
            // names the saved pre-change data, including indirect data.
            if(snapshot&&!f){
                if(off>=u64(total)*F)return corrupt;
                const u64 take=min(min(bytes,range*B-skip),u64(total)*F-off);
                if(page){
                    page->add(off,off,take,false);
                    if(page->more)return ok;
                }else{TRY(read(off,out,take));out+=take;}
                off+=take;bytes-=take;continue;
            }
            if(snapshot&&(f==1||f==2))f=0;
            const u64 take=min(bytes,range*B-skip);
            if(f)TRY(valid(f,ceildiv(skip+take,F)));
            else if(n.type==dir)return corrupt;
            if(page){
                page->add(off,f?u64(f)*F+skip:0,take,!f);
                if(page->more)return ok;
            }else{
                if(f)TRY(read(u64(f)*F+skip,out,take));else memset(out,0,take);
                out+=take;
            }
            off+=take;bytes-=take;
        }
        return ok;
    }
    int data(const Node&n,u64 at,void*p,u32 count)const{return transfer(n,at,(u8*)p,count,nullptr);}
    int map(const Node&n,Page&page)const{return transfer(n,0,nullptr,n.size,&page);}
    template<class Visitor>int entries(const Node&n,Visitor visit,const u8*table=nullptr,u32 parent=0)const{
        if(n.type!=dir)return invalid;
        if(!n.size||(!classic&&n.size%512)||n.size>max_directory)return corrupt;
        // Berkeley mkfs reports the used bytes of its last directory
        // sector. The last d_reclen still runs to the sector boundary.
        const u64 bytes_on_disk=classic?align(n.size,512):n.size;
        // Read complete directory blocks once, even on 4Kn hosts.
        bool typed=typed_names();
        Buffer chunk;TRY(chunk.alloc(h,min(B,bytes_on_disk),false));
        for(u64 off=0;off<bytes_on_disk;off+=B){
            const u32 size=min(B,bytes_on_disk-off);TRY(data(n,off,chunk.p,size));
            // Compact read-only media can omit both the format threshold
            // and superblock location. Require both typed dot entries
            // before inferring the directory layout on those images.
            if(!off&&!typed&&!classic&&readonly(h)&&!field(1320)&&field(1324)==2&&
               !r64(sb.p+1000)&&!field(1356)&&size>=24){
                const auto q=chunk.p;
                typed=r32(q)==n.id&&r16(q+4)==12&&q[6]==4&&q[7]==1&&same(q+8,".",2)&&
                      r32(q+12)>=2&&r16(q+16)>=12&&q[18]==4&&q[19]==2&&same(q+20,"..",3);
            }
            for(u32 k=0;k<size;){
                u8*p=chunk.p+k;u32 ino=r32(p),rec=get(p+4,2,be);
                u32 bytes=typed?p[7]:get(p+6,2,be);
                if(rec<8||rec%4||rec>512-k%512)return corrupt;
                if(!ino&&table&&off+k<24)return corrupt;
                if(ino){
                    if(!bytes||bytes>255||8+bytes>rec||off+k+8+bytes>n.size||ino/ipg>=groups||!bit(used(ino/ipg),ino%ipg))return corrupt;
                    char name[256];
                    for(u32 j=0;j<bytes;j++){
                        if(!p[j+8]||p[j+8]=='/')return corrupt;
                        name[j]=char(p[j+8]);
                    }
                    name[bytes]=0;
                    if(table){
                        if(bytes+8>=rec||p[8+bytes]||ino>=slots())return corrupt;
                        if(!off&&!k){
                            if(ino!=n.id||(typed_names()&&p[6]!=4)||!equal(name,".")||rec!=12)return corrupt;
                        }else if(!off&&k==12){
                            if(ino!=parent||(typed_names()&&p[6]!=4)||!equal(name,".."))return corrupt;
                        }else if(ino<3||(typed_names()&&p[6]!=r16(table+128ull*ino)>>12)||
                                 equal(name,".")||equal(name,".."))return corrupt;
                    }
                    if(!equal(name,".")&&!equal(name,"..")){
                        if constexpr(requires{visit(ino,name,off+k);}){TRY(visit(ino,name,off+k));}
                        else {TRY(visit(ino,name));}
                    }
                }
                k+=rec;
            }
        }
        return ok;
    }
    // Only an exclusive writable lease guarantees that all metadata
    // changes pass through this instance. Never trust a shared-host cache.
    struct Lookup {
        u32 ino=0,mode=0,uid=0,gid=0,attrs=0;
        u64 size=0;
        char name[256];
    };
    mutable Lookup recent{};
#include "credentials.hpp"
#include "namei.hpp"
    int find(const char*path,Node&n,u32*parent=nullptr,bool follow_last=false,bool store=false,bool secure_tree=false)const{
        if(parent)*parent=2;
        if(!path||*path!='/')return invalid;
        if(classic)return bsd_find(path,n,parent,follow_last);
        const char*root_path=path;
        if(restricted()&&!store&&internal_path(path))return denied;
        if(!store&&!restricted()&&recent.ino&&equal(path+1,recent.name)){
            if(external_inode(recent.ino))return denied;
            n.id=recent.ino;n.type=file;n.mode=recent.mode;n.uid=recent.uid;
            n.gid=recent.gid;n.size=recent.size;n.attrs=recent.attrs;
            memcpy(n.name,recent.name,len(recent.name)+1);return ok;
        }
        TRY(node(2,"/",n));if(!path[1])return ok;
        while(*path){
            if(n.type!=dir)return invalid;
            if(secure_tree&&(n.uid||(n.mode&0022)))return denied;
            if(!store)TRY(permission(n,1));
            char name[256];TRY(component(path,name));u32 target=0;
            TRY(entries(n,[&](u32 i,const char*s){
                if(equal(s,name)){if(target)return corrupt;target=i;}return ok;
            }));
            if(parent)*parent=n.id;
            if(!target)return *path&&parent?invalid:missing;
            TRY(node(target,name,n));
            // Read and enumeration requests can follow links, including
            // relative targets. Entry edits and readlink keep the link.
            if(n.type==IFS_FS_ENTRY_LINK&&follow_last&&!store&&!parent){
                TRY(bsd_find(root_path,n,nullptr,true));
                return external_inode(n.id)?denied:ok;
            }
            if(!store&&external_inode(n.id))return denied;
            if(!restricted()&&!readonly(h)&&!*path&&n.type==file&&equal(root_path+1,name)){
                recent.ino=target;recent.mode=n.mode;recent.size=n.size;
                recent.uid=n.uid;recent.gid=n.gid;recent.attrs=n.attrs;
                memcpy(recent.name,name,len(name)+1);
            }
        }
        return ok;
    }
    int list(const Node&parent,u32 index,Node&n)const{
        u32 pos=0;int status=entries(parent,[&](u32 i,const char*s){
            if(pos++!=index)return ok;
            TRY(node(i,s,n));return end;
        });
        return status==end?ok:status?status:end;
    }
#include "writer.hpp"
#include "snapshots.hpp"
};
}
