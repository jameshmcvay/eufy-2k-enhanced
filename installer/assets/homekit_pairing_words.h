/* Pairing with Home without the Eufy app (vendor 2.3.2.6), applied at
 * exec-stop like the profile, on the profile and on stock streaming alike:
 * a camera removed from Home boots outside the profile. One instruction in
 * HAPPlatformKeyValueStoreEnumerate; the rest are guards, written back as
 * they are. homekit_pairing.c holds the same words for the emulation tests.
 */
static const struct patch_word pairing_words[]={
    {0x004ce48c,0x3c020130,0x3c020130},{0x004ce490,0x2442c624,0x2442c624}, /* ghomekit_indoorcamera_info */
    {0x004ce494,0x904302da,0x904302da},{0x004ce498,0x24020001,0x24020001}, /* bind type == 1, bound by Eufy */
    {0x004ce49c,0x146200a8,0x100000a8},                                    /* bne v1,v0 -> b 0x4ce740 */
    {0x004ce4a0,0x00000000,0x00000000},                                    /* the delay slot */
    {0x004ce4ac,0x904202e5,0x904202e5},{0x004ce4c0,0x904302ff,0x904302ff}, /* the gate's other two tests */
    {0x004ce740,0xafc00040,0xafc00040},{0x004ce744,0x10000068,0x10000068}, /* where the stored pairings are read */
};
#define PAIRING_NWORDS (sizeof(pairing_words)/sizeof(pairing_words[0]))
#ifndef PAIRING_FLAG
#define PAIRING_FLAG "/data/eufy-streaming/homekit-pairing"
#endif
#ifndef PAIRING_OWNER
#define PAIRING_OWNER 0
#endif
/* 1 when the owner saved direct pairing, 0 without the file, -1 for anything else (treated as not saved). */
static int pairing_requested(void) {
    struct stat st;
    if(lstat(PAIRING_FLAG,&st))return errno==ENOENT?0:-1;
    if(!S_ISREG(st.st_mode)||st.st_uid!=PAIRING_OWNER||(st.st_mode&0077))return -1;
    int fd=open(PAIRING_FLAG,O_RDONLY|O_NOFOLLOW);char value[11];
    if(fd<0)return -1;
    ssize_t length=read(fd,value,sizeof(value));close(fd);
    return length==10&&!memcmp(value,"direct-v1\n",10)?1:-1;
}
