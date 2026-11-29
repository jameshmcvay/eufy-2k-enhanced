/* Bounded HTTP transport for the ONVIF CGI. No shell, directory serving,
 * arbitrary executables, chunked requests, or persistent installation.
 * CGI emits complete HTTP responses. Maximum two children; parent exit kills
 * its own children. A separate supervisor owns discovery/event-source lifetime.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef EUFY_HTTP_HOST_TEST
#define PR_SET_PDEATHSIG 0
#define prctl(a,b) ((void)0)
#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0
#endif
#else
#include <sys/prctl.h>
#endif
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "onvif_subscription.h"
static volatile sig_atomic_t stopping;
static void stop(int sig){(void)sig;stopping=1;}
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static int sendall(int fd,const void *data,size_t size){const char *p=data;while(size){ssize_t n=write(fd,p,size);if(n<0&&errno==EINTR)continue;if(n<=0)return -1;p+=n;size-=n;}return 0;}
static void reject(int fd){const char *msg="HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";sendall(fd,msg,strlen(msg));}
static int allowed_ip(struct in_addr ip){unsigned a=ntohl(ip.s_addr);return (a>>24)==127||(a>>24)==10||(a>>20)==0xac1||(a>>16)==0xc0a8;}
static void request(int fd,const char *peer,const char *port,const char *config,const char *runtime){
    alarm(70);signal(SIGPIPE,SIG_DFL);
    char head[4096],body[16384];size_t used=0;int complete=0;
    while(used<sizeof(head)-1){ssize_t n=read(fd,head+used,1);if(n<=0)break;used++;
        if(used>=4&&!memcmp(head+used-4,"\r\n\r\n",4)){complete=1;break;}}
    head[used]=0;if(!complete){reject(fd);_exit(1);}
    char *save,*line=strtok_r(head,"\r\n",&save);char method[8],path[128],version[16],extra;
    if(!line||sscanf(line,"%7s %127s %15s %c",method,path,version,&extra)!=3||strcmp(method,"POST")||
       (strcmp(version,"HTTP/1.1")&&strcmp(version,"HTTP/1.0"))){reject(fd);_exit(1);}
    char *query=strchr(path,'?');if(query){*query++=0;if(strncmp(query,"sub=",4)||!query[4]){reject(fd);_exit(1);}
        int sub;char token[33];
        if(eufy_subscription_parse(query+4,strlen(query+4),&sub,token)){reject(fd);_exit(1);}}
    const char *service=NULL;
    if(!strcmp(path,"/onvif/device_service"))service="device_service";
    else if(!strcmp(path,"/onvif/media_service"))service="media_service";
    else if(!strcmp(path,"/onvif/media2_service"))service="media2_service";
    else if(!strcmp(path,"/onvif/events_service"))service="events_service";
    if(!service||(query&&strcmp(service,"events_service"))){reject(fd);_exit(1);}
    int length=-1;
    while((line=strtok_r(NULL,"\r\n",&save))){
        char *colon=strchr(line,':');if(!colon||line[0]==' '||line[0]=='\t'){reject(fd);_exit(1);}*colon++=0;
        while(*colon==' '||*colon=='\t')colon++;
        if(!strcasecmp(line,"Transfer-Encoding")||!strcasecmp(line,"Expect")){reject(fd);_exit(1);}
        if(!strcasecmp(line,"Content-Length")){
            if(length>=0||!*colon){reject(fd);_exit(1);}length=0;
            for(char *p=colon;*p;p++){if(!isdigit((unsigned char)*p)){reject(fd);_exit(1);}length=length*10+(*p-'0');if(length>=sizeof(body)){reject(fd);_exit(1);}}
        }
    }
    if(length<=0){reject(fd);_exit(1);}
    used=0;while(used<(size_t)length){ssize_t n=read(fd,body+used,length-used);if(n<=0){reject(fd);_exit(1);}used+=n;}
    char tmp[512];if(snprintf(tmp,sizeof(tmp),"%s/request-XXXXXX",runtime)>=sizeof(tmp)){reject(fd);_exit(1);}
    int input=mkstemp(tmp);if(input<0){reject(fd);_exit(1);}unlink(tmp);
    if(sendall(input,body,length)||lseek(input,0,SEEK_SET)<0){reject(fd);_exit(1);}
    setenv("REQUEST_METHOD","POST",1);setenv("REMOTE_ADDR",peer,1);setenv("SERVER_PORT",port,1);
    setenv("QUERY_STRING",query?query:"",1);setenv("SCRIPT_NAME",path,1);setenv("EUFY_ONVIF_RUNTIME",runtime,1);
    char size[16];snprintf(size,sizeof(size),"%d",length);setenv("CONTENT_LENGTH",size,1);
    if(dup2(input,STDIN_FILENO)<0||dup2(fd,STDOUT_FILENO)<0)_exit(1);
    close(input);close(fd);
    execl("./onvif_simple_server","onvif_simple_server","-c",config,service,(char*)NULL);_exit(127);
}
int main(int argc,char **argv){
    if(argc!=6){fprintf(stderr,"usage: onvif-http PRIVATE_IP PORT SECONDS CONFIG PRIVATE_RUNTIME (run in package directory)\n");return 2;}
    struct in_addr ip;if(inet_pton(AF_INET,argv[1],&ip)!=1||!allowed_ip(ip))return 2;
    char *end;long port=strtol(argv[2],&end,10);if(*end||port<1024||port>65535)return 2;
    long seconds=strtol(argv[3],&end,10);if(*end||seconds>600||(seconds<1 && !(seconds==0 && getenv("EUFY_ONVIF_PERSISTENT") && !strcmp(getenv("EUFY_ONVIF_PERSISTENT"),"1"))))return 2;
    struct stat st;if(lstat(argv[5],&st)||!S_ISDIR(st.st_mode)||st.st_uid!=geteuid()||(st.st_mode&077))return 2;
    if(lstat(argv[4],&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||(st.st_mode&077))return 2;
    int sock=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);if(sock<0)return 3;
    /* Permit a stopped listener to restart while its completed connections are
     * in TIME_WAIT. This does not allow a second listener on the same address;
     * deliberately do not enable SO_REUSEPORT. */
    int reuse=1;
    if(setsockopt(sock,SOL_SOCKET,SO_REUSEADDR,&reuse,sizeof(reuse))){close(sock);return 3;}
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(port),.sin_addr=ip};
    if(bind(sock,(struct sockaddr*)&addr,sizeof(addr))||listen(sock,2)){close(sock);return 3;}
    char ready_path[512];
    if(snprintf(ready_path,sizeof(ready_path),"%s/http-ready",argv[5])>=sizeof(ready_path)){close(sock);return 3;}
    int ready_fd=open(ready_path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(ready_fd<0){close(sock);return 3;}close(ready_fd);
    signal(SIGINT,stop);signal(SIGTERM,stop);signal(SIGHUP,stop);signal(SIGPIPE,SIG_IGN);
    pid_t children[2]={0};double deadline=now()+seconds;
    while(!stopping&&(seconds==0||now()<deadline)){
        for(int i=0;i<2;i++)if(children[i]&&waitpid(children[i],NULL,WNOHANG)==children[i])children[i]=0;
        struct pollfd pollfd={.fd=sock,.events=POLLIN};int ready=poll(&pollfd,1,100);if(ready<=0)continue;
        struct sockaddr_in peer;socklen_t len=sizeof(peer);int client=accept(sock,(struct sockaddr*)&peer,&len);if(client<0)continue;
        /* A worker can exit while poll/accept waits. Reap again before
         * rejecting a connection against the bounded worker count. */
        for(int i=0;i<2;i++)if(children[i]&&waitpid(children[i],NULL,WNOHANG)==children[i])children[i]=0;
        int slot=children[0]?(children[1]?-1:1):0;
        if(!allowed_ip(peer.sin_addr)){close(client);continue;}
        if(slot<0){
            /* Long-poll clients can occupy both bounded workers. Report
             * temporary capacity exhaustion instead of an unexplained EOF.
             * Never block the supervisor on a peer that does not read. */
            static const char busy[]="HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nRetry-After: 1\r\nConnection: close\r\n\r\n";
            send(client,busy,sizeof(busy)-1,MSG_DONTWAIT);
            close(client);continue;
        }
        pid_t parent=getpid(),child=fork();
        if(!child){prctl(PR_SET_PDEATHSIG,SIGKILL);if(getppid()!=parent)_exit(1);
            close(sock);signal(SIGINT,SIG_DFL);signal(SIGTERM,SIG_DFL);signal(SIGHUP,SIG_DFL);
            char remote[INET_ADDRSTRLEN];inet_ntop(AF_INET,&peer.sin_addr,remote,sizeof(remote));
            request(client,remote,argv[2],argv[4],argv[5]);_exit(1);}
        close(client);if(child>0)children[slot]=child;
    }
    close(sock);unlink(ready_path);for(int i=0;i<2;i++)if(children[i])kill(children[i],SIGKILL);
    for(int i=0;i<2;i++)if(children[i])while(waitpid(children[i],NULL,0)<0&&errno==EINTR){}
    return 0;
}
