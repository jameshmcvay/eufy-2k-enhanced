#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include "mp4_file.h"
#include <sys/stat.h>
#include <sys/uio.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
_Static_assert(sizeof(off_t)>=8,"64-bit SD file offsets required");

int mp4_file_open(struct mp4_file *f,int dirfd,const char *id){
    if(!f)return -1;
    memset(f,0,sizeof(*f));f->fd=-1;f->dirfd=-1;f->failed=1;
    if(!id||!id[0]||strlen(id)>64)return -1;
    for(const char *p=id;*p;p++)
        if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='-'||*p=='_'))return -1;
    struct stat st;
    if(fstat(dirfd,&st)||!S_ISDIR(st.st_mode))return -1;
    snprintf(f->name,sizeof(f->name),"%s.mp4",id);
    f->dirfd=fcntl(dirfd,F_DUPFD_CLOEXEC,0);if(f->dirfd<0)return -1;
    f->fd=openat(f->dirfd,f->name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(f->fd<0){close(f->dirfd);f->dirfd=-1;return -1;}
    f->failed=0;return 0;
}
int mp4_file_write(void *opaque,const void *data,size_t size){
    struct mp4_file *f=opaque;
    if(!f||f->fd<0||f->failed||(!data&&size))return -1;
    const unsigned char *p=data;
    while(size){
        ssize_t n=write(f->fd,p,size);
        if(n<0&&errno==EINTR)continue;
        if(n<=0){f->failed=1;return -1;}
        p+=n;size-=(size_t)n;
    }
    return 0;
}
int mp4_file_sync(struct mp4_file *f){
    if(!f||f->fd<0||f->failed)return -1;
    if(fsync(f->fd)){f->failed=1;return -1;}
    return 0;
}
static int pending_name(const struct mp4_file *f,char out[112]){
    if(!f||!f->name[0]||!memchr(f->name,0,sizeof(f->name)))return -1;
    int n=snprintf(out,112,".unfinished-%s",f->name);
    return n>0&&n<112?0:-1;
}
static int pending_stat(struct mp4_file *f,const char *name,struct stat *out){
    struct stat dir;
    return fstat(f->dirfd,&dir)||fstatat(f->dirfd,name,out,AT_SYMLINK_NOFOLLOW)||
           !S_ISREG(out->st_mode)||out->st_nlink!=1||out->st_size||out->st_dev!=dir.st_dev?-1:0;
}
int mp4_file_track(struct mp4_file *f){
    char name[112];struct stat st;
    if(!f||f->fd<0||f->failed||pending_name(f,name))return -1;
    if(fstat(f->fd,&st)||!S_ISREG(st.st_mode)||st.st_size)goto fail;
    int marker=openat(f->dirfd,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(marker<0)goto fail;
    int bad=fsync(marker);if(close(marker))bad=1;
    if(bad||fsync(f->dirfd))goto fail;
    return 0;
fail:f->failed=1;return -1;
}
/* Experimental build only: release clean pages after the normal final fsync.
 * Advice is optional, never a durability operation or a reason to lose a clip.
 * Keep the existing close/marker/directory-sync order and failure handling. */
static void release_finished_cache(int fd){
#ifdef EUFY_MP4_DROP_CLEAN
    int saved_errno=errno;
    (void)posix_fadvise(fd,0,0,POSIX_FADV_DONTNEED);
    errno=saved_errno;
#else
    (void)fd;
#endif
}
int mp4_file_finish_tracked(struct mp4_file *f){
    char name[112];struct stat before,after;
    if(!f||f->fd<0||f->failed||pending_name(f,name))return -1;
    if(pending_stat(f,name,&before)||mp4_file_sync(f))goto fail;
    release_finished_cache(f->fd);
    int fd=f->fd;f->fd=-1;
    if(close(fd))goto fail;
    /* The exclusive pool owner keeps this marker stable. Recheck its identity
     * immediately before unlink so an ordinary replacement is not adopted. */
    if(pending_stat(f,name,&after)||before.st_dev!=after.st_dev||before.st_ino!=after.st_ino||
       unlinkat(f->dirfd,name,0)||fsync(f->dirfd))goto fail;
    mp4_file_close(f);return 0;
fail:f->failed=1;return -1;
}
int mp4_file_write_at(void *opaque,uint64_t offset,const void *data,size_t size){
    struct mp4_file *f=opaque;
    if(!f||f->fd<0||f->failed||!data||!size||offset>4096||size>4096-offset)return -1;
    struct stat st;
    if(fstat(f->fd,&st)||!S_ISREG(st.st_mode)||st.st_size<0||
       offset+size>(uint64_t)st.st_size){f->failed=1;return -1;}
    const unsigned char *p=data;
    while(size){
        ssize_t n=pwrite(f->fd,p,size,(off_t)offset);
        if(n<0&&errno==EINTR)continue;
        if(n<=0||(size_t)n>size){f->failed=1;return -1;}
        offset+=(size_t)n;p+=n;size-=(size_t)n;
    }
    return 0;
}
int mp4_file_write_pair(void *opaque,const void *first,size_t first_size,const void *second,size_t second_size){
    struct mp4_file *f=opaque;
    if(!f||f->fd<0||f->failed||(!first&&first_size)||(!second&&second_size)||
       first_size>(size_t)SSIZE_MAX||second_size>(size_t)SSIZE_MAX-first_size)return -1;
    struct iovec spans[2]={{(void *)first,first_size},{(void *)second,second_size}};
    size_t remaining=first_size+second_size;unsigned at=0;
    while(remaining){
        while(at<2&&!spans[at].iov_len)at++;
        ssize_t n=writev(f->fd,spans+at,(int)(2-at));
        if(n<0&&errno==EINTR)continue;
        if(n<=0||(size_t)n>remaining){f->failed=1;return -1;}
        remaining-=(size_t)n;size_t used=(size_t)n;
        while(at<2&&used>=spans[at].iov_len){used-=spans[at].iov_len;at++;}
        if(at<2){spans[at].iov_base=(char *)spans[at].iov_base+used;spans[at].iov_len-=used;}
    }
    return 0;
}
void mp4_file_close(struct mp4_file *f){
    if(!f)return;
    if(f->fd>=0)close(f->fd);
    if(f->dirfd>=0)close(f->dirfd);
    f->fd=f->dirfd=-1;
}
int mp4_file_finish(struct mp4_file *f){
    if(mp4_file_sync(f))return -1;
    if(fsync(f->dirfd)){f->failed=1;return -1;}
    release_finished_cache(f->fd);
    int fd=f->fd;f->fd=-1;
    int result=close(fd);
    if(result)f->failed=1;
    mp4_file_close(f);return result?-1:0;
}
static uint32_t be32(const unsigned char *p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
static int header(int fd,int64_t at,unsigned char *p){
    size_t n=0;
    while(n<8){ssize_t r=pread(fd,p+n,8-n,(off_t)(at+(int64_t)n));
        if(r<0&&errno==EINTR)continue;
        if(r<0)return -1;
        if(!r)return 0;
        n+=(size_t)r;
    }
    return 1;
}
int64_t mp4_file_complete_prefix(int fd){
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<0)return -1;
    const char *names[]={"ftyp","moov","moof","mdat"};
    int stage=0;int64_t at=0,complete=0;
    while(at<st.st_size){
        unsigned char h[8];int r=header(fd,at,h);
        if(r<0)return -1;
        if(!r)return complete;
        uint32_t size=be32(h);
        if(size<8||memcmp(h+4,names[stage],4))return -1;
        if((stage==0&&size!=28)||(stage==1&&size>4096)||
           (stage==2&&size!=100&&size!=128)||(stage==3&&size>2*1024*1024+8))return -1;
        if(size>(uint64_t)(st.st_size-at))return complete;
        if(stage==2&&size==128){
            /* Timed AAC fragments add exactly this roll sample association.
             * Do not treat arbitrary larger moofs as our recoverable layout. */
            unsigned char m[128];size_t used=0;
            while(used<sizeof(m)){
                ssize_t n=pread(fd,m+used,sizeof(m)-used,(off_t)(at+(int64_t)used));
                if(n<0&&errno==EINTR)continue;
                if(n<=0)return -1;
                used+=(size_t)n;
            }
            static const unsigned char group[28]={0,0,0,28,'s','b','g','p',0,0,0,0,
                'r','o','l','l',0,0,0,1,0,0,0,1,0,0,0,1};
            if(be32(m+24)!=104||memcmp(m+28,"traf",4)||be32(m+32)!=16||
               memcmp(m+36,"tfhd",4)||be32(m+44)!=2||memcmp(m+100,group,28))return -1;
        }
        at+=size;
        if(stage==3){complete=at;stage=2;}else stage++;
    }
    return complete;
}
