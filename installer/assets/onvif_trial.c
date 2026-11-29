/* Supervise an optional bounded ONVIF trial. No boot hook or persistent writes.
 * Owns only its forked helpers, private RAM directory and namespaced IPC.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef EUFY_ONVIF_HOST_TEST
#define PR_SET_PDEATHSIG 0
#define prctl(a,b) ((void)0)
#else
#include <sys/prctl.h>
#endif
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef RUNTIME
#define RUNTIME "/tmp/eufy-onvif"
#endif
static volatile sig_atomic_t stopping;
static void stop(int sig){(void)sig;stopping=1;}
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static pid_t spawn(char *const args[]){
    pid_t parent=getpid(),pid=fork();
    if(!pid){prctl(PR_SET_PDEATHSIG,SIGKILL);if(getppid()!=parent)_exit(1);
        signal(SIGTERM,SIG_DFL);signal(SIGINT,SIG_DFL);signal(SIGHUP,SIG_DFL);
        int fd=open("/dev/null",O_RDWR);if(fd<0)_exit(1);dup2(fd,0);dup2(fd,1);dup2(fd,2);if(fd>2)close(fd);
        execv(args[0],args);_exit(127);}
    return pid;
}
static int alive(pid_t pid,int *status){return pid>0&&waitpid(pid,status,WNOHANG)==0;}
static int ready(pid_t pid,const char *path,double deadline,int *child_status){
    while(!stopping&&now()<deadline){
        if(!alive(pid,child_status))return 0;
        if(access(path,F_OK)==0)return 1;
        usleep(20000);
    }
    return 0;
}
static void status(const char *s){
    int f=open(RUNTIME "/status.new",O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);
    if(f>=0){dprintf(f,"%s\n",s);close(f);rename(RUNTIME "/status.new",RUNTIME "/status");}
}
int main(int argc,char **argv){
    if(argc!=7){fprintf(stderr,"usage: onvif-trial IP INTERFACE PORT SECONDS CONFIG MAIN_PID (run in package directory)\n");return 2;}
    pid_t owner=getppid();
    struct in_addr addr;if(inet_pton(AF_INET,argv[1],&addr)!=1)return 2;
    unsigned ip=ntohl(addr.s_addr);if((ip>>24)!=127&&(ip>>24)!=10&&(ip>>20)!=0xac1&&(ip>>16)!=0xc0a8)return 2;
    if(!argv[2][0]||strlen(argv[2])>15||strspn(argv[2],"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")!=strlen(argv[2]))return 2;
    char *end;long port=strtol(argv[3],&end,10);if(*end||port<1024||port>65535)return 2;
    long seconds=strtol(argv[4],&end,10);if(*end||seconds>600||(seconds<10 && !(seconds==0 && getenv("EUFY_ONVIF_PERSISTENT") && !strcmp(getenv("EUFY_ONVIF_PERSISTENT"),"1"))))return 2;
    if(seconds==0){
        if(owner<=1)return 2;
        signal(SIGTERM,stop); prctl(PR_SET_PDEATHSIG,SIGTERM);
        if(getppid()!=owner)return 2;
    }
    long mainpid=strtol(argv[6],&end,10);if(*end||mainpid<2||mainpid>4194304)return 2;
    struct stat st;if(lstat(argv[5],&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||(st.st_mode&077))return 2;
    if(access("/dev/shm/eufy_onvif_subscription",F_OK)==0||access("/dev/shm/sem.eufy_onvif_lock",F_OK)==0)return 3;
    umask(077);if(mkdir(RUNTIME,0700))return 3;
    setenv("EUFY_ONVIF_RUNTIME",RUNTIME,1);unsetenv("LD_PRELOAD");
    signal(SIGTERM,stop);signal(SIGINT,stop);signal(SIGHUP,stop);
    int lock=open(RUNTIME "/supervisor.pid",O_WRONLY|O_CREAT|O_EXCL,0600);
    if(lock<0)return 3;dprintf(lock,"%ld\n",(long)getpid());close(lock);
    status("starting");
    double deadline=now()+seconds;
    pid_t children[4]={0};int code=0,failed_component=-1,child_status=0,announced=0;
    char *notify[]={"./onvif_notify_server","-f","-c",argv[5],"-p",RUNTIME "/notify.pid","-t","./notify_files",NULL};
    children[0]=spawn(notify);
    if(!ready(children[0],RUNTIME "/notify-ready",now()+2,&child_status)){code=4;failed_component=0;goto cleanup;}
    char *motion[]={"./motion-event-source",argv[6],argv[4],RUNTIME,NULL};
    children[1]=spawn(motion);
    if(!ready(children[1],RUNTIME "/events-ready",now()+2,&child_status)){code=4;failed_component=1;goto cleanup;}
    char *http[]={"./onvif-http",argv[1],argv[3],argv[4],argv[5],RUNTIME,NULL};
    children[2]=spawn(http);
    if(!ready(children[2],RUNTIME "/http-ready",now()+2,&child_status)){code=4;failed_component=2;goto cleanup;}
    char xaddr[128];snprintf(xaddr,sizeof(xaddr),"http://%%s:%ld/onvif/device_service",port);
    char *wsd[]={"./wsd_simple_server","-f","-i",argv[2],"-x",xaddr,"-p",RUNTIME "/wsd.pid","-t","./wsd_files","-m","Eufy-local",NULL};
    children[3]=spawn(wsd);
    while(!stopping&&(seconds==0||now()<deadline)){
        int failed=0;
        for(int i=0;i<4;i++)if(!alive(children[i],&child_status)){children[i]=0;failed=1;failed_component=i;}
        if(failed){code=4;break;}
        if(!announced){status("running");announced=1;}usleep(200000);
    }
cleanup:
    status("stopping");
    for(int i=0;i<4;i++)if(children[i]>0)kill(children[i],SIGTERM);
    usleep(200000);
    for(int i=0;i<4;i++)if(children[i]>0){
        if(waitpid(children[i],NULL,WNOHANG)==0){kill(children[i],SIGKILL);while(waitpid(children[i],NULL,0)<0&&errno==EINTR){}}
    }
    unlink("/dev/shm/eufy_onvif_subscription");unlink("/dev/shm/sem.eufy_onvif_lock");
    DIR *dir=opendir(RUNTIME);if(dir){struct dirent *e;while((e=readdir(dir))){
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
        unlinkat(dirfd(dir),e->d_name,0);
    }closedir(dir);}rmdir(RUNTIME);
    printf("{\"trial_stopped\":true,\"component_failure\":%s,\"failed_component\":%d,\"child_status\":%d}\n",code?"true":"false",failed_component,child_status);return code;
}
