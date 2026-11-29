/* Read only a whitelisted staged firmware file using O_DIRECT. Binary stdout.
 * This cannot read recordings or arbitrary paths, format, repair or flash. */
#define _GNU_SOURCE
#include <sys/statfs.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#ifndef STAGE_DIR
#define STAGE_DIR "/media/mmcblk0p1/.eufy-persistence-v1"
#endif
int main(int argc,char **argv){
    if(argc!=2||(strcmp(argv[1],"appfs.img")&&strcmp(argv[1],"rollback-appfs.img")&&strcmp(argv[1],"uImage")))return 2;
    struct statfs fs;if(statfs("/media/mmcblk0p1",&fs)||fs.f_type!=0xef53)return 2;
    char path[160];snprintf(path,sizeof(path),STAGE_DIR "/%s",argv[1]);
    int fd=open(path,O_RDONLY|O_DIRECT|O_NOFOLLOW);if(fd<0)return 2;
    struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<1||st.st_size>14680064){close(fd);return 2;}
    void *buffer=NULL;if(posix_memalign(&buffer,4096,65536)){close(fd);return 2;}
    alarm(60);off_t total=0;int rc=0;
    while(total<st.st_size){
        ssize_t n=read(fd,buffer,65536);if(n<=0||total+n>st.st_size){rc=1;break;}
        ssize_t sent=0;while(sent<n){ssize_t w=write(1,(char*)buffer+sent,n-sent);if(w<=0){rc=1;break;}sent+=w;}
        if(rc)break;total+=n;
    }
    if(close(fd))rc=1;free(buffer);return rc;
}
