/* Keep a clock-controlling child from surviving its supervisor. */
#include <signal.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef CLOCK_CHILD_ENTRY
#define main eufy_clock_child_main
#endif
int main(int argc,char **argv) {
    if(argc<2) return 125;
    pid_t parent=getppid();
    if(parent<=1 || prctl(PR_SET_PDEATHSIG,SIGKILL,0,0,0)) return 125;
    /* Close the race where the supervisor died before prctl took effect. */
    if(getppid()!=parent) return 125;
    execv(argv[1],argv+1);
    return 127;
}
