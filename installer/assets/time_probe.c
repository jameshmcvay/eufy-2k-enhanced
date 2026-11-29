/* Read-only, one-peer SNTP evidence. No clock-setting calls or daemon state.
 * RFC 5905 sections 8 and 11. This is not an NTP clock discipline algorithm. */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static uint32_t word(const unsigned char *p) {
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}
static void putword(unsigned char *p,uint32_t v) {
    p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;
}
static double now(clockid_t clock) {
    struct timespec t;
    if(clock_gettime(clock,&t)) return -1;
    return (double)t.tv_sec + (double)t.tv_nsec/1e9;
}
static int private_peer(const char *text,struct in_addr *addr) {
    if(inet_pton(AF_INET,text,addr)!=1) return 0;
    uint32_t x=ntohl(addr->s_addr);
#ifdef EUFY_NTP_TEST
    if(x==0x7f000001) return 1;
#endif
    return (x>>24)==10 || (x>>20)==0xac1 || (x>>16)==0xc0a8;
}
/* Fixed supported era window: 2000-01-01 through 2099-12-31. Do not infer
 * the era from a camera clock that may have lost its time after power loss. */
static double stamp(const unsigned char *p) {
    uint32_t seconds=word(p),fraction=word(p+4);
    if(!seconds && !fraction) return -1;
    double unix_seconds=(double)seconds-2208988800.0;
    if(unix_seconds<946684800.0) unix_seconds+=4294967296.0;
    if(unix_seconds<946684800.0 || unix_seconds>=4102444800.0) return -1;
    return unix_seconds+(double)fraction/4294967296.0;
}
struct sample { double offset,delay,uncertainty,server_epoch; unsigned stratum; };
static int validate(const unsigned char *p,size_t size,const unsigned char *sent,
                    double t1,double t4,double elapsed,struct sample *out) {
    if(size!=48 || (p[0]&7)!=4 || ((p[0]>>3)&7)<3 || ((p[0]>>3)&7)>4 ||
       (p[0]>>6)==3 || p[1]<1 || p[1]>15 || memcmp(p+24,sent+40,8)) return 0;
    double reference=stamp(p+16),t2=stamp(p+32),t3=stamp(p+40);
    if(reference<0 || t2<0 || t3<0 || reference>t3 || t3-reference>86400 || t3<t2) return 0;
    /* A wall-clock step during observation invalidates the measurement. */
    if(elapsed<0 || elapsed>30 || fabs((t4-t1)-elapsed)>.1) return 0;
    double processing=t3-t2;
    if(processing>elapsed+.002) return 0;
    double rootdelay=(double)(int32_t)word(p+4)/65536.0;
    double dispersion=(double)word(p+8)/65536.0;
    if(rootdelay<0 || rootdelay/2+dispersion>1.5) return 0;
    double delay=elapsed-processing;
    if(delay<0) delay=0;
    out->offset=((t2-t1)+(t3-t4))/2;
    out->delay=delay;
    /* Include observed wall/monotonic disagreement below the rejection limit
     * rather than reporting false precision during a small clock adjustment. */
    out->uncertainty=delay/2+rootdelay/2+dispersion+.001+fabs((t4-t1)-elapsed)/2;
    out->server_epoch=t3;
    out->stratum=p[1];
    return isfinite(out->offset) && isfinite(out->uncertainty);
}
static int fail(const char *reason,int fd) {
    if(fd>=0) close(fd);
    printf("{\"schema\":1,\"valid_reply\":false,\"clock_changed\":false,\"error\":\"%s\"}\n",reason);
    return 1;
}
#ifdef CLOCK_CHILD_ENTRY
extern int eufy_clock_child_main(int,char **);
#endif
#ifndef EUFY_NTP_UNIT
int main(int argc,char **argv) {
#ifdef CLOCK_CHILD_ENTRY
    const char *entry=strrchr(argv[0],'/');entry=entry?entry+1:argv[0];
    if(!strcmp(entry,"clock-child"))return eufy_clock_child_main(argc,argv);
#endif
    struct sockaddr_in peer={0};peer.sin_family=AF_INET;peer.sin_port=htons(123);
    if(argc!=3 || !private_peer(argv[1],&peer.sin_addr)) return fail("private_ipv4_required",-1);
    char *end=NULL;long seconds=strtol(argv[2],&end,10);
    if(!*argv[2] || *end || seconds<1 || seconds>30) return fail("timeout_must_be_1_to_30_seconds",-1);
#ifdef EUFY_NTP_TEST
    const char *port=getenv("EUFY_TEST_NTP_PORT");
    if(port) { long n=strtol(port,&end,10);if(*end||n<1024||n>65535)return fail("invalid_test_port",-1);peer.sin_port=htons(n); }
#endif
    unsigned char packet[48]={0},reply[512],random[2];packet[0]=0x23;
    int entropy=open("/dev/urandom",O_RDONLY);
    if(entropy<0) return fail("random_source_unavailable",-1);
    ssize_t n=read(entropy,random,sizeof(random));close(entropy);
    if(n!=sizeof(random)) return fail("random_source_unavailable",-1);
    int fd=socket(AF_INET,SOCK_DGRAM,0);
    if(fd<0) return fail("socket_failed",-1);
    if(fcntl(fd,F_SETFL,O_NONBLOCK))return fail("nonblocking_failed",fd);
    /* Connected UDP filters replies by the exact requested address and port. */
    if(connect(fd,(struct sockaddr*)&peer,sizeof(peer)))return fail("connect_failed",fd);
    double mono=now(CLOCK_MONOTONIC),t1=now(CLOCK_REALTIME);
    if(mono<0 || t1<0 || t1>=4102444800.0)return fail("clock_read_failed",fd);
    double ntp=t1+2208988800.0;
    uint64_t whole=(uint64_t)ntp;
    putword(packet+40,(uint32_t)whole);
    uint32_t fraction=(uint32_t)((ntp-whole)*4294967296.0);
    /* Randomize only the least significant 16 fraction bits (under 16 us). */
    putword(packet+44,(fraction&0xffff0000u)|((uint32_t)random[0]<<8)|random[1]);
    if(send(fd,packet,sizeof(packet),0)!=sizeof(packet))return fail("send_failed",fd);
    struct pollfd pollfd={fd,POLLIN,0};unsigned rejected=0;
    while(rejected<16) {
        double current=now(CLOCK_MONOTONIC);
        if(current<mono)return fail("monotonic_clock_changed",fd);
        double remaining=mono+seconds-current;
        if(remaining<=0)break;
        int ready=poll(&pollfd,1,(int)(remaining*1000)+1);
        if(ready<0) { if(errno==EINTR)continue;return fail("poll_failed",fd); }
        if(!ready)break;
        n=recv(fd,reply,sizeof(reply),0);
        if(n<0) { if(errno==EINTR||errno==EAGAIN)continue;return fail("receive_failed",fd); }
        double t4=now(CLOCK_REALTIME),elapsed=now(CLOCK_MONOTONIC)-mono;
        struct sample sample;
        if(validate(reply,(size_t)n,packet,t1,t4,elapsed,&sample)) {
            close(fd);
            printf("{\"schema\":1,\"valid_reply\":true,\"clock_changed\":false,"
                   "\"stratum\":%u,\"offset_seconds\":%.6f,\"round_trip_seconds\":%.6f,"
                   "\"uncertainty_seconds\":%.6f,\"server_epoch_seconds\":%.6f,"
                   "\"rejected_packets\":%u,\"source_authenticated\":false}\n",
                   sample.stratum,sample.offset,sample.delay,sample.uncertainty,sample.server_epoch,rejected);
            return 0;
        }
        rejected++;
    }
    return fail(rejected?"no_valid_reply":"timeout",fd);
}
#endif
