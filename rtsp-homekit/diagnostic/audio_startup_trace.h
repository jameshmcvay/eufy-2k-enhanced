/* Private trial only: bounded one-shot metadata, never audio or SDK logs.
 * Caller supplies an existing private regular file prepared by the boot gate. */
#ifndef EUFY_AUDIO_STARTUP_TRACE_H
#define EUFY_AUDIO_STARTUP_TRACE_H
/* MIPS o32 vendor libc ABI; avoid importing host/new-libc struct stat layouts. */
#ifdef __mips__
#define TRACE_FLAGS (1|0010|0200|0400000)
extern long lseek(int,long,int);
#else
#include <fcntl.h>
#define TRACE_FLAGS (O_WRONLY|O_APPEND|O_NOFOLLOW|O_NONBLOCK)
#endif
extern int fsync(int);
static int audio_trace_fd=-1;
static unsigned audio_trace_seen;
static void audio_trace_open(const char *path){
 audio_trace_fd=open(path,TRACE_FLAGS);
 if(audio_trace_fd<0)return;
 long length=lseek(audio_trace_fd,0,2);
 if(length<0||length>128){close(audio_trace_fd);audio_trace_fd=-1;}
}
static void audio_trace(unsigned phase,const char *text,unsigned length){
 if(audio_trace_fd<0||phase>=18||!length||length>48||(audio_trace_seen&(1u<<phase)))return;
 audio_trace_seen|=1u<<phase;
 if(write(audio_trace_fd,text,length)!=(long)length||fsync(audio_trace_fd)){close(audio_trace_fd);audio_trace_fd=-1;}
}
static void audio_trace_close(void){if(audio_trace_fd>=0)close(audio_trace_fd);audio_trace_fd=-1;}
#endif
