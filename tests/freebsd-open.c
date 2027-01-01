// SPDX-License-Identifier: GPL-3.0-or-later
// Execute inside the mount of a disposable provider-created image.
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"%s:%d %s (%s)\n",__FILE__,__LINE__,#x,strerror(errno));exit(1);}}while(0)
static void wait_ok(pid_t id){
    int rc;
    CHECK(waitpid(id,&rc,0)==id&&WIFEXITED(rc)&&!WEXITSTATUS(rc));
}
static int make_file(const char*name){
    int fd=open(name,O_RDWR|O_CREAT|O_EXCL,0600);
    CHECK(fd>=0);return fd;
}
static void mapped_replace(void){
    int a=make_file("live"),b=make_file("replacement");
    CHECK(ftruncate(a,8192)==0);
    char*p=mmap(NULL,8192,PROT_READ|PROT_WRITE,MAP_SHARED,a,0);
    CHECK(p!=MAP_FAILED);
    memcpy(p+4094,"mapped",6);CHECK(msync(p,8192,MS_SYNC)==0);
    char out[8];
    CHECK(pread(a,out,6,4094)==6&&!memcmp(out,"mapped",6));
    CHECK(pwrite(a,"handle",6,4094)==6&&!memcmp(p+4094,"handle",6));
    struct flock lock={.l_type=F_WRLCK,.l_whence=SEEK_SET,.l_start=4094,.l_len=6};
    CHECK(fcntl(a,F_SETLK,&lock)==0);
    pid_t id=fork();CHECK(id>=0);
    if(!id){
        CHECK(fcntl(a,F_SETLK,&lock)==-1&&(errno==EACCES||errno==EAGAIN));
        lock.l_start=4100;CHECK(fcntl(a,F_SETLK,&lock)==0);
        _exit(0);
    }
    wait_ok(id);
    CHECK(write(b,"new",3)==3&&rename("replacement","live")==0);
    struct stat old,now;
    CHECK(fstat(a,&old)==0&&stat("live",&now)==0&&old.st_nlink==0&&old.st_ino!=now.st_ino);
    CHECK(close(a)==0&&!memcmp(p+4094,"handle",6));
    memcpy(p,"orphan",6);CHECK(msync(p,8192,MS_SYNC)==0&&munmap(p,8192)==0);
    CHECK(pread(b,out,3,0)==3&&!memcmp(out,"new",3));
    CHECK(close(b)==0);
}
static void pipe_lifetime(void){
    CHECK(mkfifo("channel",0600)==0);
    int reader=open("channel",O_RDONLY|O_NONBLOCK);CHECK(reader>=0);
    int writer=open("channel",O_WRONLY|O_NONBLOCK);CHECK(writer>=0);
    CHECK(unlink("channel")==0&&write(writer,"ping",4)==4&&close(writer)==0);
    char word[4];CHECK(read(reader,word,4)==4&&!memcmp(word,"ping",4));
    CHECK(read(reader,word,4)==0&&close(reader)==0);
}
static void active_text(const char*program){
    int src=open(program,O_RDONLY),dst=make_file("busy");
    CHECK(src>=0);
    char data[16384];ssize_t n;
    while((n=read(src,data,sizeof data))>0)CHECK(write(dst,data,n)==n);
    CHECK(!n&&close(src)==0&&fchmod(dst,0700)==0&&close(dst)==0);
    int ready[2],release[2];CHECK(pipe(ready)==0&&pipe(release)==0);
    pid_t id=fork();CHECK(id>=0);
    if(!id){
        CHECK(dup2(ready[1],STDOUT_FILENO)>=0&&dup2(release[0],STDIN_FILENO)>=0);
        close(ready[0]);close(ready[1]);close(release[0]);close(release[1]);
        execl("./busy","busy","child",(char*)NULL);_exit(2);
    }
    close(ready[1]);close(release[0]);
    CHECK(read(ready[0],data,1)==1&&data[0]=='R');
    CHECK(open("busy",O_WRONLY)<0&&errno==ETXTBSY);
    CHECK(write(release[1],"D",1)==1);close(ready[0]);close(release[1]);wait_ok(id);
    dst=open("busy",O_WRONLY);CHECK(dst>=0&&close(dst)==0&&unlink("busy")==0);
}
int main(int argc,char**argv){
    alarm(45);CHECK(argc==2);
    if(!strcmp(argv[1],"child")){
        char c;CHECK(write(1,"R",1)==1&&read(0,&c,1)==1&&c=='D');return 0;
    }
    CHECK(argv[0][0]=='/'&&chdir(argv[1])==0);
    mapped_replace();pipe_lifetime();active_text(argv[0]);
    puts("Live range locks, orphan mapping, replacement, FIFO and active executable PASS");
    return 0;
}
