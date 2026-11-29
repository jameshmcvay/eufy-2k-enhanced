/* Share static libc, not process state. Recovery forks its own independent
 * process before the recorder or camera process is launched. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#define main recording_process_main
#include "recording_process.c"
#undef main
#define main recording_launch_main
#include "recording_launch.c"
#undef main
#include "recording_stop.c"
#include "recording_supervise.c"
int main(int argc,char **argv){
 if(argc>1&&!strcmp(argv[1],"supervise"))return recording_supervise(argc,argv);
 if(argc==3&&!strcmp(argv[1],"stop-map"))return recording_stop_path(argv[2]);
 if(argc>1&&!strcmp(argv[1],"launch"))return recording_launch_main(argc-1,argv+1);
 return recording_process_main(argc,argv);
}
