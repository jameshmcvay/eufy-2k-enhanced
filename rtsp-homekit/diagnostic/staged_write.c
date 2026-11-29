/* Bounded paced SD staging only. Never opens flash or OTA trigger paths. */
#define _GNU_SOURCE
#include <sys/stat.h>
#ifdef __APPLE__
#include <sys/mount.h>
#else
#include <sys/statfs.h>
#endif
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef STAGE_MOUNT
#define STAGE_MOUNT "/media/mmcblk0p1"
#endif
#ifndef STAGE_DIR
#error STAGE_DIR must be an explicit private staging directory
#endif
static unsigned char buffer[65536];
static double now(void) {
    struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return -1;
    return t.tv_sec+t.tv_nsec/1e9;
}
static int regular_owned(const struct stat *s,dev_t dev) {
    return S_ISREG(s->st_mode)&&s->st_uid==geteuid()&&s->st_nlink==1&&s->st_dev==dev;
}
int main(int argc,char **argv) {
    if(argc!=3||(strcmp(argv[1],"appfs.img")&&strcmp(argv[1],"uImage")))return 2;
    if(!*argv[2])return 2;
    for(const char *p=argv[2];*p;p++)if(*p<'0'||*p>'9')return 2;
    errno=0;char *end;unsigned long bytes=strtoul(argv[2],&end,10);
    unsigned long limit=!strcmp(argv[1],"appfs.img")?14680064:2621440;
    if(errno||*end||!bytes||bytes>limit)return 2;
    int mount=open(STAGE_MOUNT,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    if(mount<0)return 2;
    struct stat ms,ds,st;struct statfs fs;
    if(fstat(mount,&ms)||fstatfs(mount,&fs)){close(mount);return 2;}
#ifndef STAGED_WRITE_TEST
    if(fs.f_type!=0xef53){close(mount);return 2;}
#endif
    int dir=open(STAGE_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);close(mount);
    if(dir<0)return 2;
    if(fstat(dir,&ds)||ds.st_dev!=ms.st_dev||ds.st_uid!=geteuid()||(ds.st_mode&0077)){
        close(dir);return 2;
    }
    if(!fstatat(dir,argv[1],&st,AT_SYMLINK_NOFOLLOW)) {
        if(!regular_owned(&st,ms.st_dev)){close(dir);return 2;}
    }else if(errno!=ENOENT){close(dir);return 2;}
    char pending[64];snprintf(pending,sizeof(pending),".incoming-%s",argv[1]);
    int fd=openat(dir,pending,O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW,0600);
    if(fd<0){close(dir);return 2;}
    alarm(120);unsigned long total=0,maximum_offset=0;
    unsigned chunks=0,maximum_chunk=0,slow_syncs=0;
    double maximum=0,maximum_start=0,begin=now(),finished=0,finalize_ms=0;int rc=1;
    if(begin<0)goto done;
    while(total<bytes) {
        size_t wanted=bytes-total;if(wanted>sizeof(buffer))wanted=sizeof(buffer);
        size_t got=0;
        while(got<wanted) {
            ssize_t n=read(0,buffer+got,wanted-got);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)goto done;
            got+=(size_t)n;
        }
        size_t sent=0;
        while(sent<got) {
            ssize_t n=write(fd,buffer+sent,got-sent);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)goto done;
            sent+=(size_t)n;
        }
        double start=now();if(start<0||fdatasync(fd))goto done;
        double finish=now();if(finish<start)goto done;
        if(finish-start>=0.5)slow_syncs++;
        if(finish-start>maximum){
            maximum=finish-start;maximum_start=start;
            maximum_chunk=chunks;maximum_offset=total;
        }
        total+=got;chunks++;
        if(total<bytes) {
            struct timespec delay={0,100000000};
            while(nanosleep(&delay,&delay))if(errno!=EINTR)goto done;
        }
    }
    for(;;) {
        ssize_t n=read(0,buffer,1);
        if(n<0&&errno==EINTR)continue;
        if(n!=0)goto done;
        break;
    }
    if(fstat(fd,&st)||!regular_owned(&st,ms.st_dev)||(unsigned long)st.st_size!=bytes)goto done;
    if(close(fd)){fd=-1;goto done;}fd=-1;
    double finalize_start=now();if(finalize_start<0)goto done;
    if(renameat(dir,pending,dir,argv[1])||fsync(dir))goto done;
    finished=now();if(finished<finalize_start)goto done;
    finalize_ms=(finished-finalize_start)*1000;
    rc=0;
done:
    if(fd>=0)close(fd);
    if(rc)unlinkat(dir,pending,0);
    close(dir);alarm(0);
    if(!rc)printf("{\"bytes\":%lu,\"synced_chunks\":%u,\"max_sync_ms\":%.3f,\"paced\":true,\"flash_written\":false,\"timing_version\":1,\"begin_monotonic_s\":%.6f,\"end_monotonic_s\":%.6f,\"max_sync_start_monotonic_s\":%.6f,\"max_sync_chunk\":%u,\"max_sync_offset\":%lu,\"syncs_at_least_500ms\":%u,\"finalize_ms\":%.3f}\n",total,chunks,maximum*1000,begin,finished,maximum_start,maximum_chunk,maximum_offset,slow_syncs,finalize_ms);
    return rc;
}
