#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include "recorder_recovery.h"
#include "recovery_job.h"
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>

void rr_init(struct recorder_recovery *r){if(r)memset(r,0,sizeof(*r));}
void rr_close(struct recorder_recovery *r){if(r&&r->directory){closedir(r->directory);r->directory=0;}}
struct work_context {
 struct recorder_sink *sink;const char *name;
 int (*service)(void *);void *context;unsigned reason;
};
static int check(void *opaque,uint64_t bytes){
 struct work_context *w=opaque;struct recorder_sink *s=w->sink;
 if(w->service(w->context)){w->reason=3;return -1;}
 if(s->failed||s->lockfd<0||s->storage.dirfd<0){w->reason=3;return -1;}
 if(s->active&&!strcmp(s->file.name,w->name)){w->reason=3;return -1;}
 int available=sd_storage_available(&s->storage,s->mountpoint,s->device,bytes);
 if(available!=1){w->reason=available==0?1:2;return -1;}
 return 0;
}
static int media_name(const char *entry,char name[69]){
 if(strncmp(entry,".unfinished-",12))return 0;
 const char *p=entry+12;size_t n=strlen(p);
 if(n<5||n>68||strcmp(p+n-4,".mp4"))return 0;
 for(size_t i=0;i<n-4;i++){
  unsigned c=(unsigned char)p[i];
  if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'))return 0;
 }
 memcpy(name,p,n+1);return 1;
}
static void count(uint64_t *n){if(*n<UINT64_MAX)(*n)++;}
int rr_step(struct recorder_recovery *r,struct recorder_sink *s,uint64_t now,
            int (*service)(void *),void *context){
 if(!r||!s||!service||!now||s->failed||s->lockfd<0||s->storage.dirfd<0)return -1;
 if(!r->directory){
  if(s->recovery_generation!=r->requested_generation){
   r->requested_generation=s->recovery_generation;r->next_scan_ms=0;
  }
  if(now<r->next_scan_ms)return 0;
  if(service(context))return -1;
  int available=sd_storage_available(&s->storage,s->mountpoint,s->device,0);
  if(available<0)return -1;
  if(!available){count(&r->deferred);r->next_scan_ms=now+300000;return 0;}
  int fd=openat(s->storage.dirfd,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if(fd<0)return -1;
  r->directory=fdopendir(fd);if(!r->directory){close(fd);return -1;}
  r->scanned_generation=s->recovery_generation;r->retry=0;
 }
 for(unsigned i=0;i<128;i++){
  if(!(i%32)&&service(context))return -1;
  errno=0;struct dirent *e=readdir(r->directory);
  if(!e){
   int bad=errno;rr_close(r);
   /* service() may have closed an incomplete clip behind the directory cursor.
    * Do another pass in that case; do not lose the new marker at scan EOF. */
   r->next_scan_ms=s->recovery_generation!=r->scanned_generation?0:
       (bad||r->retry||s->recovery_generation==UINT64_MAX?now+300000:UINT64_MAX);
   return bad?-1:0;
  }
  count(&r->entries);char name[69];if(!media_name(e->d_name,name))continue;
  if(s->active&&!strcmp(name,s->file.name))continue;
  struct work_context w={s,name,service,context,0};struct mp4_recovery_plan plan;
  int result=recovery_job_run(s->storage.dirfd,name,check,&w,&plan);
  if(!result){count(&r->repaired);return 1;}
  r->retry=1;
  if(w.reason==3){count(&r->deferred);return -1;}
  if(w.reason==2){count(&r->io_failed);return -1;}
  if(w.reason==1){count(&r->deferred);return 1;}
  if(result==-1)count(&r->unsupported);else count(&r->io_failed);
  return 1;
 }
 return 1;
}
