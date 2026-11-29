/* Keep the anonymous capture mapping alive across bounded writer restarts.
 * Only the worker owns its file lock and queue consumer cursors. */
static volatile sig_atomic_t supervisor_stop;
static void supervisor_signal(int sig){(void)sig;supervisor_stop=1;}
static int recording_supervise(int argc,char **argv){
 unsigned fd,seconds;struct stat st;struct recording_view v;
 if(argc!=7||number(argv[2],3,1024,&fd)||number(argv[6],1,3600,&seconds))return 2;
 if(fstat((int)fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||
    (st.st_mode&0777)!=0600||st.st_nlink>1||st.st_size!=(off_t)sizeof(struct recording_shared))return 3;
 void *mem=mmap(0,sizeof(struct recording_shared),PROT_READ|PROT_WRITE,MAP_SHARED,(int)fd,0);
 if(mem==MAP_FAILED)return 3;
 if(ri_bind(&v,mem,sizeof(struct recording_shared))||v.shared->worker_state!=RI_CREATED){munmap(mem,sizeof(struct recording_shared));return 4;}
 signal(SIGTERM,supervisor_signal);signal(SIGINT,supervisor_signal);signal(SIGHUP,SIG_IGN);
 unsigned attempts=0;int result=1;
 for(;;){
  if(supervisor_stop||ri_stop_requested(&v))break;
  char prefix[64];int n=attempts?snprintf(prefix,sizeof(prefix),"%s-r%u",argv[5],attempts):snprintf(prefix,sizeof(prefix),"%s",argv[5]);
  if(n<1||(size_t)n>=sizeof(prefix))break;
  pid_t child=fork();if(child<0)break;
  if(!child){char *args[]={argv[0],attempts?"resume":"run",argv[2],argv[3],argv[4],prefix,argv[6],0};execv(argv[0],args);_exit(127);}
  int status=0;unsigned stop_ticks=0;
  for(;;){
   if(supervisor_stop){
    (void)ri_request_stop(&v);
    /* Admission also observes signals; an unresponsive writer cannot keep
     * failed camera-launch cleanup alive indefinitely. */
    if(!stop_ticks)kill(child,SIGTERM);
    if(++stop_ticks==22)kill(child,SIGKILL);
    if(stop_ticks>27)goto out;
   }
   pid_t r=waitpid(child,&status,WNOHANG);
   if(r==child)break;
   if(r<0&&errno!=EINTR)goto out;
   struct timespec delay={0,100000000};nanosleep(&delay,0);
  }
  unsigned state=__atomic_load_n(&v.shared->worker_state,__ATOMIC_ACQUIRE);
  if(state==RI_STOPPED){result=0;goto out;}
  if(state!=RI_READY||supervisor_stop||ri_stop_requested(&v)||
     __atomic_load_n(&v.shared->producer_done,__ATOMIC_ACQUIRE)||
     __atomic_load_n(&v.shared->producer_error,__ATOMIC_ACQUIRE)||
     __atomic_load_n(&v.shared->error,__ATOMIC_ACQUIRE)||attempts>=3)break;
  /* Never retry a deliberate successful exit, nor a startup exec failure. */
  if(WIFEXITED(status)&&(WEXITSTATUS(status)==0||WEXITSTATUS(status)==127))break;
  attempts++;
  printf("{\"state\":\"restarting-writer\",\"attempt\":%u}\n",attempts);fflush(stdout);
 }
 /* No live child remains here. Publish failure so shutdown can observe that
  * the writer is gone even when its last state was READY. */
 (void)ri_worker_state(&v,RI_FAILED,11);
out:munmap(mem,sizeof(struct recording_shared));close((int)fd);return result;
}
