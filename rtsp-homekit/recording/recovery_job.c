#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include "recovery_job.h"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static int basename_ok(const char *name){
 if(!name)return 0;
 size_t n=strlen(name);if(n<5||n>68||strcmp(name+n-4,".mp4"))return 0;
 for(size_t i=0;i<n-4;i++){
  unsigned c=(unsigned char)name[i];
  if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'))return 0;
 }
 return 1;
}
/* 0 absent, 1 safe regular file, negative invalid/I/O. */
static int regular(int dir,const char *name,dev_t device,struct stat *st){
 if(fstatat(dir,name,st,AT_SYMLINK_NOFOLLOW))return errno==ENOENT?0:-2;
 return S_ISREG(st->st_mode)&&st->st_nlink==1&&st->st_dev==device&&st->st_size>=0?1:-1;
}
static int same(const struct stat *a,const struct stat *b){
 return a->st_dev==b->st_dev&&a->st_ino==b->st_ino&&a->st_size==b->st_size;
}
static int checked_open(int dir,const char *name,dev_t device,struct stat *st){
 int fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);if(fd<0)return -1;
 struct stat path;
 if(fstat(fd,st)||!S_ISREG(st->st_mode)||st->st_nlink!=1||st->st_dev!=device||st->st_size<0||
    regular(dir,name,device,&path)!=1||!same(st,&path)){close(fd);return -1;}
 return fd;
}
static int job_contents(int job){
 int fd=openat(job,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return -2;
 DIR *d=fdopendir(fd);if(!d){close(fd);return -2;}
 int r=0;struct dirent *e;
 for(;;){errno=0;e=readdir(d);if(!e){if(errno)r=-2;break;}
  if(strcmp(e->d_name,".")&&strcmp(e->d_name,"..")&&strcmp(e->d_name,"original.mp4")&&strcmp(e->d_name,"copy.mp4")){r=-1;break;}
 }
 closedir(d);return r;
}
int recovery_job_run(int pool,const char *name,mp4_recovery_check_fn check,void *context,
                     struct mp4_recovery_plan *plan){
 if(!basename_ok(name)||!check||!plan)return -1;
 char pending[96],jobname[96];
 snprintf(pending,sizeof(pending),".unfinished-%s",name);
 snprintf(jobname,sizeof(jobname),".recover-v1-%s",name);
 struct stat poolst,marker,path,original,source,stage,jobst;
 int job=-1,src=-1,dst=-1,result=-2,has_original,has_source,has_stage,has_marker;
 if(fstat(pool,&poolst)||!S_ISDIR(poolst.st_mode))return -1;
 has_marker=regular(pool,pending,poolst.st_dev,&marker);
 if(has_marker<0||(has_marker&&marker.st_size))return -1;
 if(check(context,0))return -2;
 if(has_marker&&mkdirat(pool,jobname,0700)&&errno!=EEXIST)return -2;
 job=openat(pool,jobname,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
 if(job<0)goto out;
 if(fstat(job,&jobst)||jobst.st_dev!=poolst.st_dev)goto out;
 result=job_contents(job);if(result)goto out;
 if(fsync(job)||fsync(pool)){result=-2;goto out;}
 has_original=regular(job,"original.mp4",poolst.st_dev,&original);
 has_source=regular(pool,name,poolst.st_dev,&source);
 has_stage=regular(job,"copy.mp4",poolst.st_dev,&stage);
 if(has_original<0||has_source<0||has_stage<0||(!has_original&&!has_source)){result=-1;goto out;}
 if(!has_marker&&!(has_original&&has_source&&!has_stage)){result=-1;goto out;}
 if(has_original&&has_source){
  /* Publication happened before interruption. Never replace an unexpected
   * destination: compare every repaired byte, not just container metadata. */
  if(has_stage){result=-1;goto out;}
  src=checked_open(job,"original.mp4",poolst.st_dev,&original);
  dst=checked_open(pool,name,poolst.st_dev,&source);
  if(src<0||dst<0){result=-2;goto out;}
  result=mp4_recovery_match(src,dst,plan,check,context);if(result)goto out;
  if(fsync(dst)||fsync(job)||fsync(pool)){result=-2;goto out;}
 }else{
  src=checked_open(has_original?job:pool,has_original?"original.mp4":name,poolst.st_dev,&source);
  if(src<0){result=-2;goto out;}
  /* Only reserved staging may be discarded. The source/backup is untouched. */
  if(check(context,0)||fsync(src)){result=-2;goto out;}
  if(has_stage){
   if(regular(job,"copy.mp4",poolst.st_dev,&path)!=1||!same(&stage,&path)||unlinkat(job,"copy.mp4",0)||fsync(job)){result=-2;goto out;}
  }
  dst=openat(job,"copy.mp4",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
  if(dst<0){result=-2;goto out;}
  result=mp4_recovery_copy_checked(src,dst,plan,check,context);if(result)goto out;
  int fd=dst;dst=-1;if(close(fd)||fsync(job)){result=-2;goto out;}
  if(check(context,0)){result=-2;goto out;}
  if(!has_original){
   if(regular(pool,name,poolst.st_dev,&path)!=1||!same(&source,&path)||
      regular(job,"original.mp4",poolst.st_dev,&path)!=0){result=-1;goto out;}
   if(renameat(pool,name,job,"original.mp4")||fsync(job)||fsync(pool)){result=-2;goto out;}
  }
  /* Pool lock excludes cooperating writers between absence check and rename.
   * Do not assume Linux renameat2 or hard links on the camera's SD filesystem. */
  if(check(context,0)){result=-2;goto out;}
  if(regular(pool,name,poolst.st_dev,&path)!=0){result=-1;goto out;}
  if(renameat(job,"copy.mp4",pool,name)||fsync(pool)||fsync(job)){result=-2;goto out;}
 }
 if(check(context,0)){result=-2;goto out;}
 if(has_marker){
  if(regular(pool,pending,poolst.st_dev,&path)!=1||!same(&marker,&path)){result=-1;goto out;}
  if(unlinkat(pool,pending,0)||fsync(pool)){result=-2;goto out;}
 }else if(regular(pool,pending,poolst.st_dev,&path)!=0){result=-1;goto out;}
 result=0;
out:
 if(dst>=0&&close(dst)&&!result)result=-2;
 if(src>=0&&close(src)&&!result)result=-2;
 if(job>=0&&close(job)&&!result)result=-2;
 return result;
}
