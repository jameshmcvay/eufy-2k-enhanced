#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include "mp4_recovery_file.h"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <string.h>
_Static_assert(sizeof(off_t)>=8,"64-bit recovery file offsets required");
static int read_at(void *opaque,uint64_t offset,void *data,size_t size){
    int fd=*(int *)opaque;unsigned char *p=data;
    if(offset>INT64_MAX||size>(uint64_t)INT64_MAX-offset)return -1;
    while(size){
        ssize_t n=pread(fd,p,size,(off_t)offset);
        if(n<0&&errno==EINTR)continue;
        if(n<=0||(size_t)n>size)return -1;
        offset+=(size_t)n;p+=n;size-=(size_t)n;
    }
    return 0;
}
static int write_at(int fd,uint64_t offset,const void *data,size_t size){
    const unsigned char *p=data;
    while(size){
        ssize_t n=pwrite(fd,p,size,(off_t)offset);
        if(n<0&&errno==EINTR)continue;
        if(n<=0||(size_t)n>size)return -1;
        offset+=(size_t)n;p+=n;size-=(size_t)n;
    }
    return 0;
}
static int same_file(const struct stat *a,const struct stat *b){
    if(a->st_dev!=b->st_dev||a->st_ino!=b->st_ino||a->st_size!=b->st_size)return 0;
#if defined(__APPLE__)
    return a->st_mtimespec.tv_sec==b->st_mtimespec.tv_sec&&a->st_mtimespec.tv_nsec==b->st_mtimespec.tv_nsec&&
           a->st_ctimespec.tv_sec==b->st_ctimespec.tv_sec&&a->st_ctimespec.tv_nsec==b->st_ctimespec.tv_nsec;
#else
    return a->st_mtim.tv_sec==b->st_mtim.tv_sec&&a->st_mtim.tv_nsec==b->st_mtim.tv_nsec&&
           a->st_ctim.tv_sec==b->st_ctim.tv_sec&&a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
#endif
}
struct plan_reader {int fd;mp4_recovery_check_fn check;void *context;};
static int plan_read(void *opaque,uint64_t offset,void *data,size_t size){
    struct plan_reader *r=opaque;
    if(r->check&&r->check(r->context,0))return -1;
    return read_at(&r->fd,offset,data,size);
}
static int transfer(int source_fd,int destination_fd,struct mp4_recovery_plan *plan,
                    mp4_recovery_check_fn check,void *context,int match){
    if(!plan)return -1;
    struct stat source,destination,after;
    if(fstat(source_fd,&source)||fstat(destination_fd,&destination))return -2;
    int flags=fcntl(destination_fd,F_GETFL);
    if(flags<0)return -2;
    if(!S_ISREG(source.st_mode)||source.st_size<0||!S_ISREG(destination.st_mode)||destination.st_size<0||
       (source.st_dev==destination.st_dev&&source.st_ino==destination.st_ino)||
       (!match&&(destination.st_size||(flags&O_ACCMODE)==O_RDONLY||(flags&O_APPEND))))return -1;
    struct plan_reader reader={source_fd,check,context};
    int result=mp4_recovery_plan(plan_read,&reader,(uint64_t)source.st_size,plan);
    if(result)return result;
    if(match&&(uint64_t)destination.st_size!=plan->complete_size)return -1;
    if(check&&check(context,match?0:plan->complete_size))return -2;
    unsigned char buffer[16384];uint64_t offset=0;
    while(offset<plan->complete_size){
        size_t size=plan->complete_size-offset>sizeof(buffer)?sizeof(buffer):(size_t)(plan->complete_size-offset);
        if(check&&check(context,match?0:size))return -2;
        if(read_at(&source_fd,offset,buffer,size))return -2;
        if(!offset){
            for(unsigned i=0;i<plan->update_count;i++){
                uint64_t at=plan->updates[i].offset,value=plan->updates[i].value;
                if(at>size||size-at<8)return -1;
                for(unsigned j=0;j<8;j++)buffer[at+j]=(unsigned char)(value>>(56-8*j));
            }
        }
        if(plan->free_count>18)return -1;
        for(unsigned i=0;i<plan->free_count;i++){
            uint64_t at=plan->free_offsets[i];
            if(at>plan->complete_size||plan->complete_size-at<4)return -1;
            uint64_t start=at>offset?at:offset,end=at+4<offset+size?at+4:offset+size;
            static const char free_type[4]={'f','r','e','e'};
            if(start<end)memcpy(buffer+(size_t)(start-offset),free_type+(size_t)(start-at),(size_t)(end-start));
        }
        if(match){
            unsigned char actual[16384];
            if(read_at(&destination_fd,offset,actual,size))return -2;
            if(memcmp(buffer,actual,size))return -1;
        }else if(write_at(destination_fd,offset,buffer,size))return -2;
        offset+=size;
    }
    if(fstat(source_fd,&after)||!same_file(&source,&after))return -2;
    if(match){if(fstat(destination_fd,&after)||!same_file(&destination,&after))return -2;}
    else if(fsync(destination_fd))return -2;
    if(check&&check(context,0))return -2;
    return 0;
}
int mp4_recovery_copy(int source,int destination,struct mp4_recovery_plan *plan){
    return transfer(source,destination,plan,0,0,0);
}
int mp4_recovery_copy_checked(int source,int destination,struct mp4_recovery_plan *plan,
                            mp4_recovery_check_fn check,void *context){
    return check?transfer(source,destination,plan,check,context,0):-1;
}
int mp4_recovery_match(int source,int destination,struct mp4_recovery_plan *plan,
                      mp4_recovery_check_fn check,void *context){
    return check?transfer(source,destination,plan,check,context,1):-1;
}
