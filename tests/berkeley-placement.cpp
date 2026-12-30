// SPDX-License-Identifier: GPL-3.0-or-later
#include "berkeley-orphan.hpp"
#define SANITISE
#include "../src/volume.hpp"
extern "C" {
    void ref_init(const u32*,const int*);
    u32 ref_directory();
    u32 ref_block(u32,u32,u32,int*);
    u32 ref_trace(u32,u32*);
}
int main(int argc,char**argv){
    REQUIRE(argc==3);const u32 release=std::atoi(argv[2]);
    REQUIRE(release==42||release==43);
    Driver d(argv[1],"ufs1");
    u32 samples=0;
    for(u32 variant=release-39;variant<=14;variant+=2){
        Disk disk(512,15884u*512);auto h=disk.host();OK(d.v->format(&h,variant,"",0));
        auto c=d.c;auto who=h;who.options_format_id="ufs1";
        who.options_data=release==42?"bsd42=0:0:0":"bsd43=0:0:0";who.options_bytes=11;
        void*handle=nullptr;Info info{};info.structure_bytes=sizeof info;
        for(u32 round=0;round<6;round++){
            u32 expected=0,ipg=0;
            {
                fs::Volume v(who);OK(v.open());OK(v.configure_quotas());
                fs::Volume::Stage s;OK(v.prepare(s));REQUIRE(s.rotors.p&&v.groups<=128);
                ipg=v.ipg;
                const u32 args[]={v.groups,v.ipg,v.fpg,v.R,s.group,v.field(92),v.field(88),
                                  v.field(64),v.field(68),v.field(168),v.field(124)};
                int summary[384]{};
                for(u32 g=0;g<v.groups;g++)
                    for(u32 k=0;k<3;k++)summary[3*g+k]=v.r32(v.cg(g)+24+4*k);
                ref_init(args,summary);expected=ref_directory()/v.ipg;
                for(u32 home=0;home<v.groups;home++){
                    u32 sequence[256]{};const auto length=ref_trace(home,sequence);
                    u32 at=0;v.groups_in_order(home,[&](u32 g,bool first)->u32{
                        REQUIRE(at<length&&first==!at&&sequence[at++]==g);return 0;
                    });
                    REQUIRE(at==length);
                }
                int array[32]{};
                for(u32 k=0;k<32;k++)array[k]=(k+7)*v.R;
                for(u32 lbn:{0u,12u,1024u,4096u}){
                    for(u32 index=0;index<16;index++){
                        // Include holes and noncontiguous predecessors.
                        if(index==5)array[4]=0;
                        if(index==11)array[10]+=v.R;
                        const u32 i=expected*v.ipg+4;
                        const auto native=ref_block(i,lbn+index,index,array);
                        const auto candidate=v.preferred_block(s,i,lbn+index,(u8*)(array+index),index);
                        REQUIRE(candidate==native);++samples;
                    }
                }
            }
            REQUIRE(!disk.allocated);
            OK(c->mount(&who,&handle,&info));
            char name[16];std::snprintf(name,sizeof name,"/place%u",round);
            OK(c->create(handle,name,IFS_FS_ENTRY_DIRECTORY));OK(c->unmount(handle));
            char key[48];const u32 actual=orphan_name(disk,name+1,key,2,false);
            REQUIRE(actual/ipg==expected);
        }
    }
    std::printf("Berkeley %u placement matches original dirpref, hashalloc and %u blkpref results PASS\n",release,samples);
}
