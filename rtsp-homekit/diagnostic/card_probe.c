/* Bounded, non-destructive SD staging check. Creates only a new exclusive file,
 * fsyncs 1 MiB, then verifies every byte using direct reads (not page cache).
 * Never formats, repairs, touches existing files, or writes a block device. */
#define _GNU_SOURCE
#include <sys/statfs.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <errno.h>

static const char *path="/media/mmcblk0p1/.eufy-card-probe-v1";
static double now(void) {
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t))return -1;
    return t.tv_sec+t.tv_nsec/1e9;
}
static void pattern(unsigned char *b,unsigned block) {
    uint32_t x=0x7e13ac49u^block;
    for(unsigned i=0;i<4096;i++){x^=x<<13;x^=x>>17;x^=x<<5;b[i]=(unsigned char)x;}
}
int main(void) {
    struct statfs fs;
    if(statfs("/media/mmcblk0p1",&fs)||fs.f_type!=0xef53){fputs("refusing non-ext filesystem\n",stderr);return 2;}
    void *buffer=NULL;
    if(posix_memalign(&buffer,4096,4096))return 2;
    int fd=open(path,O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW,0600),rc=1;
    if(fd<0){perror("exclusive file create");free(buffer);return 2;}
    /* A timeout may leave only our uniquely named probe file for inspection. */
    alarm(30);
    double begin=now(),written=-1,readback=-1;
    if(begin<0)goto done;
    for(unsigned block=0;block<256;block++) {
        pattern(buffer,block);
        if(write(fd,buffer,4096)!=4096)goto done;
    }
    if(fsync(fd))goto done;
    if(close(fd)){fd=-1;goto done;}fd=-1;
    written=now();
    fd=open(path,O_RDONLY|O_DIRECT|O_NOFOLLOW);
    if(fd<0)goto done;
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size!=1048576)goto done;
    for(unsigned block=0;block<256;block++) {
        unsigned char expected[4096];pattern(expected,block);
        if(read(fd,buffer,4096)!=4096||memcmp(buffer,expected,4096))goto done;
    }
    readback=now();rc=0;
done:
    if(rc)perror("card probe failed");
    if(fd>=0&&close(fd))rc=1;
    if(unlink(path))rc=1;
    alarm(0);free(buffer);
    printf("{\"bytes\":1048576,\"verified_direct_read\":%s,\"write_fsync_seconds\":%.3f,\"read_seconds\":%.3f,\"firmware_written\":false}\n",
           rc?"false":"true",written<0?-1:written-begin,readback<0?-1:readback-written);
    return rc;
}
