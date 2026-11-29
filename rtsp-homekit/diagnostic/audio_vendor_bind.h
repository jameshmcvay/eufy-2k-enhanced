#ifndef AUDIO_VENDOR_BIND_H
#define AUDIO_VENDOR_BIND_H
/* Native home_security exports a different AAC implementation. Resolve this
 * library explicitly rather than allowing executable-global interposition.
 * The private dispatcher must not DT_NEEDED-link FDK before this dlopen.
 */
extern int strcmp(const char *,const char *);
extern void *dlopen(const char *,int);
extern void *dlsym(void *,const char *);
extern char *dlerror(void);
extern int printf(const char *,...);
extern int dlclose(void *);
struct audio_dl_info {const char *filename;void *base;const char *symbol;void *address;};
extern int dladdr(const void *,struct audio_dl_info *);
static const struct af_api *audio_vendor_api(void){
 static struct af_api api;static void *library;static int attempted;
 if(attempted)return library?&api:0;
 attempted=1;
 library=dlopen("/system/lib/libfdk-aac.so.2.0.0",2); /* NOW; each exported entry is verified below. */
 if(!library){printf("codec bind open failed: %s\n",dlerror());return 0;}
 const char *names[]={"aacEncOpen","aacEncClose","aacEncoder_SetParam","aacEncEncode","aacEncInfo"};
 void *functions[5];void *base=0;
 for(unsigned i=0;i<5;i++){
  struct audio_dl_info info={0};
  functions[i]=dlsym(library,names[i]);
  if(!functions[i]||!dladdr(functions[i],&info)||!info.filename||
     strcmp(info.filename,"/system/lib/libfdk-aac.so.2.0.0")||
     (i&&info.base!=base)){printf("codec bind symbol failed: %s path=%s\n",names[i],functions[i]&&info.filename?info.filename:"unavailable");dlclose(library);library=0;return 0;}
  base=info.base;
 }
 api.open=(__typeof__(api.open))functions[0];api.close=(__typeof__(api.close))functions[1];
 api.set=(__typeof__(api.set))functions[2];api.encode=(__typeof__(api.encode))functions[3];api.info=(__typeof__(api.info))functions[4];
 return &api;
}
#endif
