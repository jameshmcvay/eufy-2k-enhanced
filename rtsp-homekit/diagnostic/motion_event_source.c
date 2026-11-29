/* Read-only adapter for the reviewed vendor HomeKit motion property.
 * No ptrace, settings changes, injection, image processing or media capture.
 * Optional marker output is for onvif_simple_server's file-presence input.
 * A supervisor must stop the event service if this source exits/fails.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
static volatile sig_atomic_t stopping;
static void stop(int sig){(void)sig;stopping=1;}
static int get(int fd,uint32_t addr,void *buf,size_t size){return pread(fd,buf,size,(off_t)addr)==(ssize_t)size?0:-1;}
static int sample(int fd,int *motion,int *enabled){
    const uint32_t guards[][2]={{0x4bcb34,0x3c02010b},{0x4bcb38,0x244227c8},{0x4bcb3c,0x90430014},
        {0x4bbabc,0xa0430014},{0x4bbb44,0xa0400014},{0x5513a4,0xa0437198}};
    for(unsigned i=0;i<sizeof(guards)/sizeof(guards[0]);i++){
        uint32_t value;if(get(fd,guards[i][0],&value,4)||value!=guards[i][1])return -1;
    }
    uint32_t context;unsigned char value,on;
    if(get(fd,0x10b27c8,&context,4)||context<0x10000||context>0x7fff0000||
       get(fd,0x10b27dc,&value,1)||get(fd,0x1177198,&on,1)||value>1||on>1)return -1;
    *motion=value;*enabled=on;return 0;
}
static int marker(int dir,int value){
    if(dir<0)return 0;
    if(!value)return unlinkat(dir,"motion",0)==0||errno==ENOENT?0:-1;
    int f=openat(dir,"motion",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(f<0)return -1;
    return close(f);
}
static int identity(long pid){
    char path[80],name[160];snprintf(path,sizeof(path),"/proc/%ld/exe",pid);
    ssize_t n=readlink(path,name,sizeof(name)-1);if(n<0)return -1;name[n]=0;
    return strcmp(name,"/system/bin/home_security");
}
int main(int argc,char **argv){
    if(argc!=3&&argc!=4){fprintf(stderr,"usage: motion-event-source PID SECONDS(1..600) [PRIVATE_MARKER_DIRECTORY]\n");return 2;}
    char *end;long pid=strtol(argv[1],&end,10);if(*end||pid<2||pid>4194304)return 2;
    long seconds=strtol(argv[2],&end,10);if(*end||seconds>600||(seconds<1 && !(seconds==0 && getenv("EUFY_ONVIF_PERSISTENT") && !strcmp(getenv("EUFY_ONVIF_PERSISTENT"),"1")))||identity(pid))return 2;
    int dir=-1;
    if(argc==4){
        dir=open(argv[3],O_RDONLY|O_DIRECTORY|O_NOFOLLOW);struct stat st;
        if(dir<0||fstat(dir,&st)||st.st_uid!=geteuid()||(st.st_mode&077))return 2;
        /* Refuse an existing marker rather than overwrite another source. */
        struct stat existing;
        if(fstatat(dir,"motion",&existing,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT)return 2;
    }
    char path[80];snprintf(path,sizeof(path),"/proc/%ld/mem",pid);int fd=open(path,O_RDONLY);
    if(fd<0)return 3;
    signal(SIGTERM,stop);signal(SIGINT,stop);signal(SIGHUP,stop);
    struct timespec start,now,delay={0,100000000};clock_gettime(CLOCK_MONOTONIC,&start);
    int last=-1,last_enabled=-1,code=0;
    do{
        int value,on;
        if(identity(pid)||sample(fd,&value,&on)||!on){code=4;break;}
        if(value!=last){if(marker(dir,value)){code=5;break;}}
        if(last<0 && dir>=0){
            int ready=openat(dir,"source-ready",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
            if(ready<0||close(ready)){code=5;break;}
        }
        if(value!=last||on!=last_enabled){
            printf("{\"available\":true,\"motion\":%s,\"enabled\":%s}\n",value?"true":"false",on?"true":"false");fflush(stdout);
            last=value;last_enabled=on;
        }
        nanosleep(&delay,0);clock_gettime(CLOCK_MONOTONIC,&now);
    }while(!stopping&&(seconds==0||now.tv_sec-start.tv_sec+(now.tv_nsec-start.tv_nsec)/1e9<seconds));
    /* Do not synthesize motion=false when the source ends or fails.
     * The supervisor stops consumers before removing its private marker. */
    if(dir>=0)close(dir);
    close(fd);
    printf("{\"available\":false,\"reason\":\"%s\"}\n",code?"source-invalid":"observation-ended");
    return code;
}
