#ifndef EUFY_MOTION_CACHE_START_H
#define EUFY_MOTION_CACHE_START_H
/* Explicit pre-worker opt-in only. Retain the module on every path: a failed
 * initializer may have installed hooks. The caller must exit on any error;
 * retrying, unloading or continuing native startup is not supported. */
static int motion_cache_start(const char *mode,void *capture_module){
 const char *request=getenv("EUFY_MOTION_CACHE");
 if(!request)return 0;
 const char *plain=getenv("EUFY_PLAIN_SD");
 if(strcmp(request,"released-v1")||strcmp(mode,"stream")||!capture_module||
    !plain||strcmp(plain,"1")||getenv("EUFY_NS48")||getenv("EUFY_JPEG_SOURCE2")||
    getenv("EUFY_ENCODER_BUFFERS")||getenv("EUFY_VIDEO_EARLY_RELEASE"))return -1;
 void *module=dlopen("/system/streaming-v1/motion-cache.so",2);
 int (*install)(unsigned)=module?(int(*)(unsigned))dlsym(module,"eufy_motion_cache_install"):0;
 if(!install||install(0))return -1;
 return 0;
}
#endif
