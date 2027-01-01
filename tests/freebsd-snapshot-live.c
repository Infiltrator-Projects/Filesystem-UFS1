// SPDX-License-Identifier: GPL-3.0-or-later
// Every round starts both live writers before extracting a slice of the
// earlier view. The second half of the read uses the later snapshot after
// the older name is retired. Mount each result independently in the guest.
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define EXPECT(test) do {if(!(test)){fprintf(stderr,"line %d failed %s\n",__LINE__,#test);exit(1);}}while(0)
enum { chunk=65536, rounds=16, mib=1048576 };
struct worker { int start[2],done[2];pid_t pid; };
static void signal_byte(int fd){EXPECT(write(fd,"!",1)==1);}
static void await_byte(int fd){char c=0;EXPECT(read(fd,&c,1)==1&&c=='!');}
static void copy_chunk(int in,int out,off_t at){
    unsigned char bytes[chunk];
    EXPECT(pread(in,bytes,chunk,at)==chunk);
    EXPECT(pwrite(out,bytes,chunk,at)==chunk);
}
int main(int argc,char **argv){
    EXPECT(argc==2&&chdir(argv[1])==0);alarm(120);
    int live=open("large",O_RDWR),view[2]={open("first",O_RDONLY),open("later",O_RDONLY)};
    EXPECT(live>=0&&view[0]>=0&&view[1]>=0);
    struct stat st;EXPECT(fstat(live,&st)==0&&st.st_size==5*mib);
    struct worker w[2];
    for(int j=0;j<2;j++){
        EXPECT(pipe(w[j].start)==0&&pipe(w[j].done)==0);
        w[j].pid=fork();EXPECT(w[j].pid>=0);
        if(!w[j].pid){
            close(w[j].start[1]);close(w[j].done[0]);close(view[0]);close(view[1]);
            unsigned char block[chunk];
            for(int k=0;k<rounds;k++){
                await_byte(w[j].start[0]);memset(block,1+32*j+k,chunk);
                const off_t at=(2+j)*mib+k*chunk;
                EXPECT(pwrite(live,block,chunk,at)==chunk);
                if(k%4==3)EXPECT(fsync(live)==0);
                signal_byte(w[j].done[1]);
            }
            EXPECT(close(live)==0);_exit(0);
        }
        close(w[j].start[0]);close(w[j].done[1]);
    }
    int out[2]={open("/tmp/transfer-first.img",O_WRONLY|O_CREAT|O_EXCL,0600),
                open("/tmp/transfer-later.img",O_WRONLY|O_CREAT|O_EXCL,0600)};
    EXPECT(out[0]>=0&&out[1]>=0);
    for(int k=0;k<rounds;k++){
        for(int j=0;j<2;j++)signal_byte(w[j].start[1]);
        // Extract both views from the beginning. Finish the older view
        // at the midpoint, while both writers still have work to do.
        for(int j=0;j<2;j++){
            int width=j?2*mib:4*mib;
            if(k*width>=32*mib)continue;
            for(int off=k*width;off<(k+1)*width;off+=chunk)copy_chunk(view[j],out[j],off);
        }
        for(int j=0;j<2;j++){
            await_byte(w[j].done[0]);
            unsigned char actual[chunk],expected[chunk];memset(expected,1+32*j+k,chunk);
            EXPECT(pread(live,actual,chunk,(2+j)*mib+k*chunk)==chunk);
            EXPECT(!memcmp(actual,expected,chunk));
        }
        if(k==7)EXPECT(close(view[0])==0&&close(out[0])==0&&unlink("first")==0);
    }
    for(int j=0;j<2;j++){
        int rc;EXPECT(waitpid(w[j].pid,&rc,0)==w[j].pid&&WIFEXITED(rc)&&WEXITSTATUS(rc)==0);
        close(w[j].start[1]);close(w[j].done[0]);
    }
    EXPECT(close(view[1])==0&&close(out[1])==0&&close(live)==0);
    puts("Two writers, 32 range checks, two snapshot reads and mid-run removal PASS");
    return 0;
}
