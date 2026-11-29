#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include "sd_storage.h"
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>

static int device_matches(int fd,const char *device){
 struct stat mounted,block;
 return !fstat(fd,&mounted)&&S_ISDIR(mounted.st_mode)&&
        !lstat(device,&block)&&S_ISBLK(block.st_mode)&&mounted.st_dev==block.st_rdev;
}
static int space(int fd,uint64_t reserve,uint64_t next){
 struct statvfs fs;
 if(fstatvfs(fd,&fs)||(fs.f_flag&ST_RDONLY)||!fs.f_frsize||next>UINT64_MAX-reserve)return -1;
 /* Division avoids multiplication overflow on large capacity reports. */
 uint64_t needed=reserve+next, blocks=needed/fs.f_frsize+(needed%fs.f_frsize!=0);
 return fs.f_bavail>=blocks?1:0;
}
void sd_storage_close(struct sd_storage *s){
 if(!s)return;
 if(s->dirfd>=0)close(s->dirfd);
 if(s->mountfd>=0)close(s->mountfd);
 s->dirfd=s->mountfd=-1;
}
int sd_storage_available(struct sd_storage *s,const char *path,const char *device,uint64_t next){
 if(!s||s->mountfd<0||s->dirfd<0||!path||!device)return -1;
 int current=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
 if(current<0)return -1;
 struct stat pinned,now,dir;
 int ok=!fstat(s->mountfd,&pinned)&&!fstat(current,&now)&&!fstat(s->dirfd,&dir)&&
        pinned.st_dev==now.st_dev&&pinned.st_ino==now.st_ino&&dir.st_dev==pinned.st_dev&&
        device_matches(current,device);
 close(current);
 return ok?space(s->dirfd,s->reserve_bytes,next):-1;
}
int sd_storage_check(struct sd_storage *s,const char *path,const char *device,uint64_t next){
 return sd_storage_available(s,path,device,next)==1?0:-1;
}
static int open_storage(struct sd_storage *s,const char *path,const char *device,uint64_t reserve,int managed,
 const char *top,const char *leaf){
 if(!s)return -1;
 s->mountfd=s->dirfd=-1;s->reserve_bytes=reserve;
 if(!path||!device)return -1;
 s->mountfd=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
 if(s->mountfd<0)return -1;
 if(!device_matches(s->mountfd,device))goto fail;
 int available=space(s->mountfd,reserve,4096);
 if(available<0||(!managed&&!available))goto fail;
 if(available&&mkdirat(s->mountfd,top,0700)&&errno!=EEXIST)goto fail;
 s->dirfd=openat(s->mountfd,top,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
 if(s->dirfd<0||sd_storage_available(s,path,device,4096)<0)goto fail;
 if(leaf){
  if(available&&mkdirat(s->dirfd,leaf,0700)&&errno!=EEXIST)goto fail;
  int pool=openat(s->dirfd,leaf,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if(pool<0)goto fail;
  close(s->dirfd);s->dirfd=pool;
 }
 available=sd_storage_available(s,path,device,4096);
 if(available<0||(!managed&&!available))goto fail;
 return 0;
fail:sd_storage_close(s);return -1;
}
int sd_storage_open(struct sd_storage *s,const char *path,const char *device,uint64_t reserve){
 return open_storage(s,path,device,reserve,0,"eufy-mp4",0);
}
int sd_storage_open_managed(struct sd_storage *s,const char *path,const char *device,uint64_t reserve){
 return open_storage(s,path,device,reserve,1,"eufy-mp4","rolling-v1");
}
static int plain_name(const char *n){
 if(!n||!n[0]||n[0]=='.')return 0;
 for(;*n;n++)if(!((*n>='a'&&*n<='z')||(*n>='A'&&*n<='Z')||(*n>='0'&&*n<='9')))return 0;
 return 1;
}
int sd_storage_open_folder(struct sd_storage *s,const char *path,const char *device,uint64_t reserve,
 int managed,const char *top,const char *leaf){
 if(!plain_name(top)||(leaf&&!plain_name(leaf))){if(s)s->mountfd=s->dirfd=-1;return -1;}
 return open_storage(s,path,device,reserve,managed,top,leaf);
}
