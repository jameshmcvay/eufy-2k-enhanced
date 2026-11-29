/* Bounded, read-only HomeKit codec observation for exact T8410 2.3.2.4.
 * No ptrace, process stopping, memory writes, camera commands or media capture.
 * Reads only validated layout words, status/configuration fields and cached H.264 SPS metadata.
 * Does not read SRTP keys, endpoints, packet payloads or session identifiers.
 */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef PROC_ROOT
#define PROC_ROOT "/proc"
#endif
#ifdef HOMEKIT_OBSERVE_ENTRY
#define main eufy_homekit_observe
#endif

static int fd;
static int read_at(uint32_t address,void *out,size_t size){
    if(address<0x10000||address>0x7ffff000||size>128)return -1;
    return pread(fd,out,size,(off_t)address)==(ssize_t)size?0:-1;
}
static int word(uint32_t address,uint32_t *out){return read_at(address,out,4);}
static int identity(long pid){
    char path[sizeof(PROC_ROOT)+80],exe[128];snprintf(path,sizeof(path),PROC_ROOT "/%ld/exe",pid);
    ssize_t size=readlink(path,exe,sizeof(exe)-1);
    if(size<0)return -1;exe[size]=0;
    return strcmp(exe,"/system/bin/home_security");
}
static double monotonic(void){
    struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))exit(3);
    return t.tv_sec+t.tv_nsec/1e9;
}
struct snapshot {uint32_t flags,length,timestamp,packets,octets;unsigned char sps[128];};
static int snapshot(uint32_t base,struct snapshot *out){
    struct snapshot a={0},b={0};
    if(word(base,&a.flags)||word(base+0x1a0,&a.length))return -1;
    if(a.length>=128)return -1;
    if(a.length&&read_at(base+0x120,a.sps,a.length))return -1;
    if(word(base+0x60,&a.timestamp))return -1; /* RTP last payload timestamp */
    if(word(base+0x78,&a.packets)||word(base+0x7c,&a.octets))return -1;
    if(word(base,&b.flags)||word(base+0x1a0,&b.length))return -1;
    if(a.flags!=b.flags||a.length!=b.length)return 1;
    if(b.length&&read_at(base+0x120,b.sps,b.length))return -1;
    if(memcmp(a.sps,b.sps,a.length))return 1;
    if(a.length&&(a.length<4||(a.sps[0]&31)!=7||(a.sps[0]&128)))return -1;
    *out=a;return 0;
}
int main(int argc,char **argv){
    if(argc!=3){fprintf(stderr,"usage: homekit_observe PID SECONDS(1..600)\n");return 2;}
    char *end;long pid=strtol(argv[1],&end,10);if(*end||pid<2||pid>4194304)return 2;
    long seconds=strtol(argv[2],&end,10);if(*end||seconds<1||seconds>600||identity(pid))return 2;
    char path[sizeof(PROC_ROOT)+80];snprintf(path,sizeof(path),PROC_ROOT "/%ld/mem",pid);fd=open(path,O_RDONLY);
    if(fd<0){perror("read-only process memory");return 3;}
    const uint32_t guards[][2]={{0x4b78d8,0x3c0200b4},{0x4b78dc,0x2442a5b0},
        {0x49b31c,0x8c45001c},{0x49b384,0x24420388},{0x6afcb8,0x26040118},
        {0x6afccc,0xae110198},{0x6afcf8,0xae11021c},
        {0x6aeee8,0xae220070},{0x6aeef8,0xae340074},
        {0x4c1c68,0x8c420038},{0x4c1d0c,0x904300d8},
        {0x4c0d08,0xa443019a},{0x4c0d14,0xa443019c},
        {0x4b3580,0xa04302ee},{0x4875bc,0x8c420014},
        {0x4c0d6c,0xac4301a0},{0x4c0d74,0xa44001a4}};
    for(unsigned i=0;i<sizeof(guards)/sizeof(guards[0]);i++){
        uint32_t value;if(word(guards[i][0],&value)||value!=guards[i][1])return 4;
    }
    uint32_t streams,count;
    if(word(0xb3a5cc,&streams)||word(0xb3a5d0,&count)||count!=2||
       streams<0x10000||streams>0x7fff0000||(streams&3))return 4;
    double start=monotonic();unsigned samples=0,retries=0;
    do{
        if(identity(pid))return 5;
        uint32_t current;if(word(0xb3a5cc,&current)||current!=streams)return 5;
        for(unsigned slot=0;slot<2;slot++){
            struct snapshot s;int result=snapshot(streams+slot*0x718,&s);
            if(result<0)return 5;if(result>0){retries++;continue;}
            uint32_t vendor=0xb39afc+slot*0x2a4,width,fps,bitrate;
            if(word(vendor+0x1fc,&width)||word(vendor+0x224,&fps)||
               word(vendor+0x228,&bitrate))return 5;
            printf("{\"elapsed_seconds\":%.3f,\"slot\":%u,\"active\":%s,\"rtp_timestamp\":%u,\"rtp_packets\":%u,\"rtp_payload_octets\":%u,\"requested_width\":%u,\"vendor_fps\":%u,\"vendor_bitrate_field\":%u,\"cached_sps_hex\":\"",monotonic()-start,slot,(s.flags&2)?"true":"false",s.timestamp,s.packets,s.octets,width,fps,bitrate);
            for(unsigned i=0;i<s.length;i++)printf("%02x",s.sps[i]);
            printf("\"}\n");
        }
        uint32_t recorder,again,vendor_active,vendor_stream,recording_flag;
        unsigned char state,record_sps[64];uint16_t dimensions[2],record_sps_length;
        uint32_t record_sps_pointer;
        if(word(0xb3a5e8,&recorder)||recorder<0x10000||recorder>0x7fff0000||(recorder&3)||
           read_at(recorder+0xd8,&state,1)||read_at(recorder+0x19a,dimensions,4)||
           word(0xb3a074,&vendor_active)||word(0xb3a068,&vendor_stream)||
           word(0x12fc910,&recording_flag)||word(0xb3a5e8,&again))return 5;
        if(word(recorder+0x1a0,&record_sps_pointer)||record_sps_pointer!=recorder+0x118||
           read_at(recorder+0x1a4,&record_sps_length,2)||record_sps_length>64||
           (record_sps_length&&read_at(record_sps_pointer,record_sps,record_sps_length)))return 5;
        if(again==recorder){
            printf("{\"elapsed_seconds\":%.3f,\"event\":\"recording_metadata\",\"native_recorder_state\":%u,\"vendor_recorder_active\":%u,\"vendor_logical_stream\":%d,\"cached_recording_enabled\":%u,\"configured_clip_width\":%u,\"configured_clip_height\":%u,\"encoded_clip_verified\":false,\"recorder_sps_hex\":\"",monotonic()-start,state,vendor_active,(int32_t)vendor_stream,(recording_flag>>16)&255,dimensions[0],dimensions[1]);
            for(unsigned i=0;i<record_sps_length;i++)printf("%02x",record_sps[i]);
            printf("\"}\n");
        }else retries++;
        fflush(stdout);samples++;
        struct timespec delay={1,0};nanosleep(&delay,0);
    }while(monotonic()-start<seconds);
    close(fd);
    printf("{\"event\":\"completed\",\"samples\":%u,\"raced_snapshots_skipped\":%u,\"process_paused\":false,\"memory_written\":false,\"media_saved\":false}\n",samples,retries);
    return 0;
}
