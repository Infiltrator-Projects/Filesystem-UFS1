// SPDX-License-Identifier: GPL-3.0-or-later
// Use partition a for the system disk. Only a separate scratch disk can expose partition c.
#include "berkeley-reconnect.hpp"
#include "berkeley-alternates.hpp"
#include "selected-super.hpp"
#include "berkeley-salvage.hpp"
#include "berkeley-clear.hpp"
#include "vax-install.hpp"

static void exchange(Driver&d,const char*path,u32 variant,bool prepare,bool final_check){
    Disk disk(512,15884u*512);
    auto rw=disk.host(),ro=disk.host(true);
    // Keep test metadata older than the clock on either archived system.
    rw.realtime_ns=[](void*)->u64{return 378691200ull*1000000000;};
    auto c=d.c;
    auto m=(const IfsFsMetadataOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_METADATA);
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    const u32 fragments[]={1024,512,2048,4096,1024,1024};
    const u32 fragment=fragments[(variant-3)/2];
    const auto usable=disk.image.size()/fragment*fragment;
    if(prepare){
        std::memset(disk.image.data()+usable,0x5a,disk.image.size()-usable);
        OK(d.v->format(&rw,variant,"",0));
    }else{
        auto in=std::fopen(path,"rb");REQUIRE(in);
        REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),in)==disk.image.size());
        REQUIRE(!std::fclose(in));
    }
    const auto field=[&](u32 offset){
        u32 value;std::memcpy(&value,disk.image.data()+8192+offset,4);return value;
    };
    REQUIRE(field(52)==fragment&&u64(field(36))*fragment==usable);
    std::vector<u8> tail(disk.image.begin()+usable,disk.image.end());
    if(!std::strcmp(path,"provider.dsk"))for(auto byte:tail)REQUIRE(byte==0x5a);
    auto verify=[&](const char*file,const char*expected){
        char buf[32]{};Entry e{};e.structure_bytes=sizeof e;
        OK(c->stat(v,file,&e));REQUIRE(e.size_bytes==std::strlen(expected));
        OK(c->read(v,file,0,buf,e.size_bytes));REQUIRE(!std::strcmp(buf,expected));
    };
    u32 rev=0;OK(c->probe(&ro,&rev));REQUIRE(rev==3);
    const u64 B=field(48),first_double=(12+B/4)*B;
    const auto device=[&](const char*name,bool block,bool create){
        const u32 kind=block?IFS_FS_ENTRY_BLOCK_DEVICE:IFS_FS_ENTRY_CHAR_DEVICE;
        IfsFsDeviceNumberV2 number{7,block?12u:13u};
        if(create){
            OK(c->create(v,name,kind));
            OK(m->set_xattr(v,name,IFS_FS_DEVICE_PROPERTY,&number,sizeof number,0));
        }
        Entry e{};e.structure_bytes=sizeof e;OK(c->stat(v,name,&e));REQUIRE(e.type==kind&&!e.size_bytes);
        IfsFsDeviceNumberV2 actual{};u32 got=0;
        OK(m->get_xattr(v,name,IFS_FS_DEVICE_PROPERTY,&actual,sizeof actual,&got));
        REQUIRE(got==sizeof actual&&number.major_number==actual.major_number&&number.minor_number==actual.minor_number);
    };
    if(final_check){
        // The returning guest renamed one of two links. Reacquire the
        // partition read-only to verify the name, the surviving link,
        // contents and all filesystem accounting after the last boot.
        OK(c->mount(&ro,&v,&info));
        verify("/checked","from-vax\nround-trip\n");verify("/fromguest","from-vax\nround-trip\n");
        Entry entry{};entry.structure_bytes=sizeof entry;
        REQUIRE(c->stat(v,"/back",&entry)==IFS_FS_NOT_FOUND);
        verify("/sparse","truncated-bsd\n");
        verify("/second","guest-copy\n");
        verify("/damage/guard","from-berkeley\n");
        // Entry inspection reports the final link. Reads follow it.
        verify("/resolved","resolved\nnative\n");
        OK(c->stat(v,"/jump/through",&entry));
        REQUIRE(entry.type==IFS_FS_ENTRY_LINK&&entry.size_bytes==std::strlen("../resolved"));
        char resolved[32]{};u32 length=0;
        OK(m->readlink(v,"/jump/through",resolved,sizeof resolved,&length));
        REQUIRE(length==entry.size_bytes&&!std::strcmp(resolved,"../resolved"));
        OK(c->read(v,"/jump/through",0,resolved,16));
        REQUIRE(!std::memcmp(resolved,"resolved\nnative\n",16));
        verify("/charged","quota-data\n");
        IfsFsMetadataV2 owner{};owner.structure_bytes=sizeof owner;
        OK(m->get(v,"/charged",&owner));REQUIRE(owner.owner==7);
        u8 row[20]{};OK(c->read(v,"/quotas",7*20,row,20));
        REQUIRE(row[16]==1&&!row[17]&&row[8]==fragment/512&&row[18]==3&&row[19]==2);
        OK(c->read(v,"/quotas",4096*20,row,20));
        REQUIRE(row[0]==64&&row[4]==32&&row[18]==3&&row[19]==3);
        verify("/handle","replacement");
        verify("/modes/host","HG");verify("/modes/guest","N");
        OK(m->get(v,"/modes/host",&owner));
        REQUIRE(owner.owner==71&&owner.group==27&&(owner.mode&07777)==0755);
        OK(m->get(v,"/modes/guest",&owner));
        REQUIRE(owner.owner==71&&owner.group==(variant%2?27u:21u)&&(owner.mode&07777)==0755);
        OK(m->get(v,"/modes/sub",&owner));
        REQUIRE(owner.owner==71&&owner.group==27&&(owner.mode&07777)==(variant%2?0755:01755));
        REQUIRE(c->stat(v,"/modes/owned",&entry)==(variant%2?IFS_FS_NOT_FOUND:IFS_FS_OK));
        REQUIRE(c->stat(v,"/empty-dir",&entry)==IFS_FS_NOT_FOUND);
        verify("/renamed","surviving-data\n");verify("/kept","old-name\n");
        device("/devb",true,false);device("/devc",false,false);
        OK(c->stat(v,"/socketlink",&entry));REQUIRE(entry.type==IFS_FS_ENTRY_SOCKET);
        REQUIRE(c->stat(v,"/socketnode",&entry)==IFS_FS_NOT_FOUND);
        OK(c->stat(v,"/guestnode",&entry));REQUIRE(entry.type==IFS_FS_ENTRY_SOCKET&&!entry.size_bytes);
        REQUIRE(c->stat(v,"/guestlink",&entry)==IFS_FS_NOT_FOUND);
        u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
        OK(c->unmount(v));REQUIRE(!disk.allocated&&!disk.io.writes);
        std::printf("RA81 variant %u %s final BSD rename, hard link and ownership PASS\n",variant,path);
        return;
    }
    OK(c->mount(&rw,&v,&info));REQUIRE(info.variant==3);
    if(prepare){
        OK(c->create(v,"/host",IFS_FS_ENTRY_DIRECTORY));
        OK(c->create(v,"/host/file",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/host/file",0,"from-provider\n",14));
        OK(m->hardlink(v,"/host/file","/alias"));
        OK(m->symlink(v,"/relative","host/file"));
    }else{
        verify("/guest/file","from-vax\n");verify("/fromguest","from-vax\n");
        if(!std::strcmp(path,"provider.dsk")){
            verify("/host/file","from-provider\nupdated\n");
            verify("/alias","from-provider\nupdated\n");
        }
        OK(c->rename(v,"/guest/file","/back"));
        OK(c->write(v,"/back",9,"round-trip\n",11));
        OK(m->symlink(v,"/return","back"));
        // Stop on opposite sides of the inode switch, then return
        // the repaired partition to the real kernel and its fsck.
        void*token=nullptr;u64 count=0;
        OK(d.df->plan(v,"/back",10,&token));
        disk.fail_flush=disk.io.flushes+(!std::strcmp(path,"provider.dsk")?4:5);
        REQUIRE(d.df->execute(v,token,&count)==IFS_FS_IO_ERROR&&!count);
        d.df->release_plan(v,token);
        REQUIRE(c->unmount(v)!=0&&!disk.allocated);disk.fail_flush=0;
        REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
        OK(c->mount(&rw,&v,&info));OK(d.v->repair(v,0,&count));REQUIRE(count==1);
        OK(d.v->repair(v,0,&count));REQUIRE(!count);
        // Return an actual phase 5 repair to the kernel on both media
        // origins. Check the entire partition before booting it again.
        OK(c->unmount(v));const auto expected=disk.image;
        auto cg=disk.image.data()+fragment*field(12);
        if(!std::strcmp(path,"provider.dsk")){
            cg[84]^=1;cg[212]^=1;disk.image[fragment*field(152)]^=1;
        }else{
            cg[724]^=4;
            const u32 inode=fragment*field(16)+2*128;
            u32 root=0;std::memcpy(&root,disk.image.data()+inode+40,4);
            REQUIRE(root<field(188));cg[984+root/8]^=1u<<(root%8);
        }
        REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
        OK(c->mount(&rw,&v,&info));OK(d.v->repair(v,0,&count));
        REQUIRE(count==1&&disk.image==expected);
        OK(c->unmount(v));
        auto root_inode=disk.image.data()+fragment*field(16)+2*128;
        root_inode[2]^=1;root_inode[104]^=1;
        REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
        OK(c->mount(&rw,&v,&info));OK(d.v->repair(v,0,&count));
        REQUIRE(count==1&&disk.image==expected);
        std::printf("RA81 %s link, sector and phase 5 repair byte exact PASS\n",path);
        std::printf("RA81 %s interrupted relocation recovered PASS\n",path);
        OK(c->unmount(v));
        char recovered[48],tree[48],manifest[64],cycle[48];
        salvage_combined(d,disk,rw,false,cycle);
        recover_geometry(d,disk,rw,false);
        recover_names(d,disk,rw,false,recovered);
        recover_tree(d,disk,rw,false,tree);
        char dirs[4][48]{};recover_forest(d,disk,rw,false,dirs);
        char relinked[48];berkeley_clear(d,disk,rw,false,relinked);
        std::snprintf(manifest,sizeof manifest,"%s.names",path);
        auto names=std::fopen(manifest,"wx");REQUIRE(names);
        REQUIRE(std::fprintf(names,"%s\n%s\n",recovered+1,tree+1)>0);
        REQUIRE(std::fprintf(names,"%s\n",cycle+1)>0);
        REQUIRE(std::fprintf(names,"%s\n",relinked+1)>0);
        for(auto&folder:dirs)REQUIRE(std::fprintf(names,"%s\n",folder+1)>0);
        REQUIRE(!std::fclose(names));
        OK(c->mount(&rw,&v,&info));
        OK(m->symlink(v,"/jump","guest"));
        OK(m->symlink(v,"/guest/through","../resolved"));
        OK(c->create(v,"/resolved",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/jump/through",0,"resolved\n",9));
        OK(c->create(v,"/sparse",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/sparse",12*B-1,"ll",2));
        OK(c->write(v,"/sparse",first_double,"discard",7));
        OK(c->truncate(v,"/sparse",12*B));
        OK(c->write(v,"/sparse",first_double,"double-data\n",12));
        char hole[12];OK(c->read(v,"/sparse",12*B,hole,sizeof hole));
        for(char byte:hole)REQUIRE(!byte);
        OK(c->create(v,"/original",IFS_FS_ENTRY_FILE));
        OK(c->create(v,"/renamed",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/original",0,"surviving-data\n",15));
        OK(c->write(v,"/renamed",0,"old-name\n",9));
        OK(m->hardlink(v,"/renamed","/kept"));
        OK(c->rename(v,"/original","/renamed"));
        device("/devc",false,true);device("/devb",true,true);
        OK(c->create(v,"/socketnode",IFS_FS_ENTRY_SOCKET));
        auto f=(const IfsFsHandlesV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_HANDLES);
        REQUIRE(f);void*old=nullptr;u32 wrote=0;
        OK(f->open(v,"/handle",IFS_FS_OPEN_READ|IFS_FS_OPEN_WRITE|IFS_FS_OPEN_CREATE,&old));
        OK(f->pwrite(v,old,0,"unlinked",8,&wrote));REQUIRE(wrote==8);
        OK(c->remove(v,"/handle"));OK(c->create(v,"/handle",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/handle",0,"replacement",11));
        char held[8];OK(f->pread(v,old,0,held,8,&wrote));
        REQUIRE(wrote==8&&!std::memcmp(held,"unlinked",8));OK(f->close(v,old));
        OK(c->create(v,"/empty-dir",IFS_FS_ENTRY_DIRECTORY));
        OK(c->create(v,"/modes",IFS_FS_ENTRY_DIRECTORY));
        IfsFsMetadataV2 mode{};mode.structure_bytes=sizeof mode;
        mode.mask=IFS_FS_METADATA_GROUP|IFS_FS_METADATA_MODE;mode.group=27;mode.mode=01777;
        OK(m->set(v,"/modes",&mode));OK(c->create(v,"/modes/owned",IFS_FS_ENTRY_FILE));
        OK(c->unmount(v));auto who=rw;who.options_format_id="ufs1";
        who.options_data=variant%2?"bsd42=71:71:21":"bsd43=71:71:21";
        who.options_bytes=std::strlen((const char*)who.options_data);
        OK(c->mount(&who,&v,&info));
        OK(c->create(v,"/modes/host",IFS_FS_ENTRY_FILE));OK(c->write(v,"/modes/host",0,"H",1));
        mode.mask=IFS_FS_METADATA_MODE;mode.mode=07755;OK(m->set(v,"/modes/host",&mode));
        OK(c->unmount(v));OK(c->mount(&rw,&v,&info));
        // Compile with the guest's own compiler, headers and libc on a
        // disposable RA81. Binding a local pathname leaves a socket inode.
        constexpr char source[]=R"bsd(#include <sys/param.h>
#include <sys/quota.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
struct sockaddr_un name;
main(argc, argv)
int argc;
char **argv;
{
        int fd, second, pid, status, later;
        struct stat st;
        struct dqblk q;
        char b[12];
        fd = open("quotas",0);
        if (fd < 0 || sizeof(q) != 20) exit(2);
        if (lseek(fd,7L * sizeof(q),0) != 140 ||
            read(fd,&q,sizeof(q)) != sizeof(q) ||
            q.dqb_curinodes != 1 || !q.dqb_curblocks ||
            q.dqb_bwarn != 3 || q.dqb_iwarn != 2) exit(3);
        if (lseek(fd,4096L * sizeof(q),0) != 81920 ||
            read(fd,&q,sizeof(q)) != sizeof(q) ||
            q.dqb_bhardlimit != 64 || q.dqb_bsoftlimit != 32 ||
            q.dqb_bwarn != 3 || q.dqb_iwarn != 3) exit(4);
        close(fd);
        fd = open("handle",0);
        if (fd < 0 || unlink("handle")) exit(5);
        second = creat("handle",0644);
        if (second < 0 || read(fd,b,11) != 11 ||
            bcmp(b,"replacement",11) || write(second,b,11) != 11) exit(6);
        close(second);
        close(fd);
        puts("quota and last close");
        fd = open("empty-dir",0);
        if (fd < 0 || rmdir("empty-dir") || fstat(fd,&st) ||
            st.st_nlink || st.st_size) exit(7);
        close(fd);
        if (argc != 2) exit(8);
        later = argv[1][1] == '3';
        pid = fork();
        if (pid < 0) exit(9);
        if (!pid) {
                if (chdir("modes") || setregid(21,21) ||
                    setreuid(71,71)) _exit(10);
                if (stat("host",&st) || st.st_uid != 71 ||
                    st.st_gid != 27 || (st.st_mode & 07777) != 04755) _exit(11);
                fd = open("host",1);
                if (fd < 0 || lseek(fd,1L,0) != 1 ||
                    write(fd,"G",1) != 1) _exit(12);
                close(fd);
                if (stat("host",&st) || (st.st_mode & 07777) != 0755) _exit(13);
                if ((unlink("owned") == 0) == later) _exit(14);
                if (mkdir("sub",0755) || chmod("sub",03755)) _exit(15);
                fd = creat("guest",0644);
                if (fd < 0 || chmod("guest",07755) ||
                    write(fd,"N",1) != 1) _exit(16);
                close(fd);
                if ((chown("guest",-1,21) == 0) != later) _exit(17);
                _exit(0);
        }
        if (wait(&status) != pid || status) {
                printf("identity test status %d\n",status);
                exit(18);
        }
        puts("permissions and rmdir");
        fd = socket(AF_UNIX, SOCK_DGRAM, 0);
        if (fd < 0) { perror("socket"); exit(1); }
        name.sun_family = AF_UNIX;
        strcpy(name.sun_path, "guestnode");
        if (bind(fd, &name, 2+strlen(name.sun_path)) < 0) {
                perror("bind"); exit(1);
        }
        close(fd);
        puts("bound");
        exit(0);
}
)bsd";
        OK(c->create(v,"/local.c",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/local.c",0,source,sizeof(source)-1));
        u8 rows[16*20]{};rows[7*20]=64;rows[7*20+4]=32;rows[7*20+12]=2;
        rows[7*20+14]=1;rows[7*20+18]=rows[7*20+19]=3;
        OK(c->create(v,"/quotas",IFS_FS_ENTRY_FILE));OK(c->write(v,"/quotas",0,rows,sizeof rows));
        OK(c->unmount(v));
        auto q=rw;q.options_format_id="ufs1";q.options_data="userquota";q.options_bytes=9;
        OK(c->mount(&q,&v,&info));OK(c->create(v,"/charged",IFS_FS_ENTRY_FILE));
        IfsFsMetadataV2 owner{};owner.structure_bytes=sizeof owner;
        owner.mask=IFS_FS_METADATA_OWNER;owner.owner=7;OK(m->set(v,"/charged",&owner));
        OK(c->write(v,"/charged",0,"quota-data\n",11));
        REQUIRE(m->set(v,"/renamed",&owner)==IFS_FS_ACCESS);
        OK(m->set_xattr(v,"/quotas","system.ufs1.dowarn.7",nullptr,0,0));
        OK(m->set_xattr(v,"/quotas","system.ufs1.quota.4096",rows+7*20,20,0));
    }
    OK(c->unmount(v));
    rebuild_for_exchange(d,disk,rw);
    OK(c->mount(&ro,&v,&info));
    if(prepare)verify("/alias","from-provider\n");
    else{verify("/back","from-vax\nround-trip\n");verify("/fromguest","from-vax\nround-trip\n");}
    u64 problems=1;OK(d.v->check(v,0,&problems));REQUIRE(!problems);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    for(size_t j=0;j<tail.size();++j)REQUIRE(disk.image[usable+j]==tail[j]);
    auto out=std::fopen(path,prepare?"wbx":"r+b");REQUIRE(out);
    REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),out)==disk.image.size());
    REQUIRE(!std::fclose(out));
    std::printf("RA81 partition %s %s PASS\n",path,prepare?"prepared":"modified and reopened");
}
// Exercise an actual system partition too. Only root.dsk is mutable.
// Save the full kernel and boot prefix from the verified source for
// comparison after the emulator has returned the disposable clone.
static void boot_volume(Driver&driver,int version,bool returned,bool install){
    auto c=driver.c;
    Disk disk(512,15884u*512);auto rw=disk.host(),ro=disk.host(true);
    // The VAX derives its year from the root superblock. Preserve the
    // archived epoch so a cold boot cannot move fsck behind the data disk.
    rw.realtime_ns=[](void*ctx)->u64{
        auto p=((Disk*)ctx)->image.data()+8192+32;
        u64 epoch=0;for(int i=3;i>=0;--i)epoch=epoch*256+p[i];
        return epoch*1000000000;
    };
    Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    auto read_partition=[&](const char*path){
        auto f=std::fopen(path,"rb");REQUIRE(f);
        REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),f)==disk.image.size());
        REQUIRE(!std::fclose(f));
    };
    auto kernel=[&](){
        Entry e{};e.structure_bytes=sizeof e;
        OK(c->stat(v,"/vmunix",&e));REQUIRE(e.size_bytes==(version==42?291840u:407552u));
        std::vector<u8> all(e.size_bytes);OK(c->read(v,"/vmunix",0,all.data(),all.size()));
        return all;
    };
    read_partition("system.dsk");
    OK(c->mount(&ro,&v,&info));const auto original=kernel();OK(c->unmount(v));
    u8 prefix[8192];std::memcpy(prefix,disk.image.data(),sizeof prefix);
    read_partition("root.dsk");
    if(install)install_root(driver,disk,version);
    if(!returned){
        OK(c->mount(&rw,&v,&info));
        OK(c->create(v,"/ufsproof",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/ufsproof",0,"root-provider\n",14));
        OK(c->unmount(v));
    }
    OK(c->mount(&ro,&v,&info));
    REQUIRE(kernel()==original&&!std::memcmp(prefix,disk.image.data(),sizeof prefix));
    char data[32]{};const char*word=returned?"root-provider\nroot-bsd\n":"root-provider\n";
    OK(c->read(v,"/ufsproof",0,data,std::strlen(word)));REQUIRE(!std::strcmp(data,word));
    u64 errors=1;OK(driver.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(!returned){
        auto out=std::fopen("root.dsk","r+b");REQUIRE(out);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),out)==disk.image.size());
        REQUIRE(!std::fclose(out));
    }
    std::printf("RA81 system partition %s, boot area and entire kernel unchanged PASS\n",
                returned?"reopened":"edited");
}
// Exercise a whole RA81, separate from the boot disk. The guest appends
// to a sparse file high in the double-indirect tree. Leave space for
// the original kernel to round up to a full block with signed offsets.
static void whole_drive(Driver&d,const char*path,u32 version,bool prepare,bool final_check){
    Disk disk(512,891072u*512);
    auto h=disk.host(final_check);h.realtime_ns=[](void*)->u64{return 378691200ull*1000000000;};
    if(prepare){
        OK(d.v->format(&h,version-39,"",0));
    }else{
        auto in=std::fopen(path,"rb");REQUIRE(in);
        REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),in)==disk.image.size());
        REQUIRE(std::fgetc(in)==EOF&&!std::ferror(in)&&!std::fclose(in));
    }
    auto field=[&](u32 off){u32 a;std::memcpy(&a,disk.image.data()+8192+off,sizeof a);return a;};
    REQUIRE(field(44)==109&&field(52)==1024&&field(36)==445536);
    auto c=d.c;Info info{};info.structure_bytes=sizeof info;void*v=nullptr;
    OK(c->mount(&h,&v,&info));
    const u64 off=(1ull<<31)-32768;
    auto verify=[&](const char*name,u64 position,const char*expected){
        char buf[40]{};Entry e{};e.structure_bytes=sizeof e;
        auto len=std::strlen(expected);REQUIRE(len<sizeof buf);
        OK(c->stat(v,name,&e));REQUIRE(e.size_bytes==position+len);
        OK(c->read(v,name,position,buf,len));REQUIRE(!std::memcmp(buf,expected,len));
    };
    if(!prepare)verify("/guest",0,final_check?"vax\nprovider\nconfirmed\n":"vax\n");
    if(prepare||(!final_check&&!std::strcmp(path,"native.dsk"))){
        OK(c->create(v,"/edge",IFS_FS_ENTRY_FILE));
        OK(c->write(v,"/edge",off,"large\n",6));
    }
    if(!prepare&&!final_check)OK(c->write(v,"/guest",4,"provider\n",9));
    if(final_check){
        verify("/edge",off,"large\nvax\n");
        char byte=1;OK(c->read(v,"/edge",off-1,&byte,1));REQUIRE(!byte);
    }else verify("/edge",off,"large\n");
    u64 errors=1;OK(d.v->check(v,0,&errors));REQUIRE(!errors);
    OK(c->unmount(v));REQUIRE(!disk.allocated);
    if(!final_check){
        auto out=std::fopen(path,prepare?"wb":"r+b");REQUIRE(out);
        REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),out)==disk.image.size());
        REQUIRE(!std::fclose(out));
    }else REQUIRE(!disk.io.writes);
    std::printf("Whole RA81 %s %s 109 groups and sparse tail PASS\n",path,prepare?"prepared":final_check?"verified":"edited");
}
int main(int argc,char**argv){
    REQUIRE(argc==4||argc==5);
    Driver d(argv[1],"ufs1");
    const auto version=std::atoi(argv[2]);REQUIRE(version==42||version==43);
    const bool install=!std::strcmp(argv[3],"install");
    if(install||!std::strcmp(argv[3],"system")||!std::strcmp(argv[3],"reopen")){
        boot_volume(d,version,!std::strcmp(argv[3],"reopen"),install);return 0;
    }
    const bool prepare=!std::strcmp(argv[3],"prepare");
    const bool final_check=!std::strcmp(argv[3],"verify");
    REQUIRE(prepare||final_check||!std::strcmp(argv[3],"return"));
    if(argc==5&&!std::strcmp(argv[4],"whole")){
        whole_drive(d,"provider.dsk",version,prepare,final_check);
        if(!prepare)whole_drive(d,"native.dsk",version,false,final_check);
        return 0;
    }
    const int variant=argc==5?std::atoi(argv[4]):(version==42?13:14);
    REQUIRE(variant>=3&&variant<=14&&variant%2==(version==42));
    exchange(d,"provider.dsk",variant,prepare,final_check);
    if(!prepare)exchange(d,"native.dsk",variant,false,final_check);
}
