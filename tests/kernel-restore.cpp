// SPDX-License-Identifier: GPL-3.0-or-later
// Real mksnap_ffs images, including shared indirect leaves, SUJ and two
// generations saved by the kernel. Each trial starts from the same disk.
#include "host.hpp"
int main(int argc,char**argv){
    REQUIRE(argc==5);
    Driver d(argv[1],"ufs1");auto c=d.c;
    auto snaps=(const IfsFsSnapshotOpsV2*)ifs_fs_group_v2(d.api,IFS_FS_GROUP_SNAPSHOTS);
    Disk disk(512);auto rw=disk.host(),ro=disk.host(true);
    auto f=std::fopen(argv[2],"rb");REQUIRE(f);
    REQUIRE(std::fread(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&
            std::fgetc(f)==EOF&&!std::ferror(f)&&!std::fclose(f));
    auto original=disk.image;
    const u32 index=std::atoi(argv[3]);REQUIRE(index<2);
    void*v=nullptr;Info info{};info.structure_bytes=sizeof info;
    OK(c->mount(&rw,&v,&info));IfsFsSnapshotV2 item{};OK(snaps->list(v,index,&item));
    auto check=[&](){
        char b[7]{};
        OK(c->read(v,"/plain",0,b,6));REQUIRE(!std::memcmp(b,index?"after!":"before",6));
        OK(c->read(v,"/stable",0,b,6));REQUIRE(!std::memcmp(b,"steady",6));
        OK(c->read(v,"/shared",524288,b,7));REQUIRE(!std::memcmp(b,"olddata",7));
        IfsFsSnapshotV2 other{};REQUIRE(snaps->list(v,0,&other)==IFS_FS_END);
        u64 issues=1;OK(d.v->check(v,0,&issues));REQUIRE(!issues);
        OK(c->unmount(v));REQUIRE(!disk.allocated);
    };
    auto count=disk.io.writes;
    OK(snaps->revert(v,item.id,0));check();
    const u64 transfers=disk.io.writes-count;REQUIRE(transfers>10);
    const auto expected=disk.image;
    // Cover each durability boundary, an incomplete dirty-header pass,
    // data copy, an incomplete clean-header pass and source retirement.
    for(u32 cut=1;cut<=11;cut++){
        disk.image=original;OK(c->mount(&rw,&v,&info));
        if(cut<=6)disk.fail_flush=disk.io.flushes+cut;
        else disk.fail_write=disk.io.writes+(cut==7?3:cut==8?transfers/2:
            cut==9?transfers-3:cut==10?transfers-1:transfers);
        REQUIRE(snaps->revert(v,item.id,0)!=0);
        disk.fail_write=disk.fail_flush=0;
        REQUIRE(c->unmount(v)!=0&&!disk.allocated);
        if(cut!=6)REQUIRE(c->mount(&ro,&v,&info)!=0&&!v);
        if(cut==3){
            // A missing copy is not a shared zero, even if di_blocks is
            // adjusted to match. The kernel's hint list names this block.
            auto number=[&](u64 pos){u32 x;std::memcpy(&x,disk.image.data()+pos,4);return x;};
            const u32 block=number(8192+48),frag=number(8192+52);
            const u64 inode=u64(number(8192+16))*frag+128*item.id;
            REQUIRE(inode+128<=disk.image.size());
            const u32 pointer=number(inode+48),units=number(inode+104);
            REQUIRE(pointer>2&&units>block/512);
            const u32 reduced=units-block/512;
            std::memset(disk.image.data()+inode+48,0,4);
            std::memcpy(disk.image.data()+inode+104,&reduced,4);
            auto prior=disk.io.writes;
            OK(c->mount(&rw,&v,&info));REQUIRE(snaps->revert(v,item.id,0)!=0);
            OK(c->unmount(v));REQUIRE(prior==disk.io.writes&&!disk.allocated);
            std::memcpy(disk.image.data()+inode+48,&pointer,4);
            std::memcpy(disk.image.data()+inode+104,&units,4);
        }
        OK(c->mount(&rw,&v,&info));
        const auto writes=disk.io.writes;
        u64 repairs=7;
        if(cut==5||cut==6||cut==11){
            OK(d.v->repair(v,0,&repairs));REQUIRE(repairs==(cut!=6));
        }else{
            REQUIRE(d.v->repair(v,0,&repairs)==IFS_FS_BUSY&&!repairs);
            REQUIRE(writes==disk.io.writes);
            OK(snaps->revert(v,item.id,0));
        }
        REQUIRE(disk.image==expected);check();
        OK(c->mount(&ro,&v,&info));check();
    }
    f=std::fopen(argv[4],"wbx");REQUIRE(f);
    REQUIRE(std::fwrite(disk.image.data(),1,disk.image.size(),f)==disk.image.size()&&!std::fclose(f));
    std::printf("Kernel snapshot %s generation %u, 11 interrupted restores, exact disk and cold remount PASS\n",argv[2],index);
}
