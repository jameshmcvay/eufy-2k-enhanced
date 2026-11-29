/* Private attended capability-refresh test. Exact vendor 2.3.2.4 only.
 * Applied at exec-stop only when a root-owned opt-in flag is present.
 * Replace AppAccessoryServerStart's logging-only block with a call to the
 * native HAPAccessoryServerIncrementCN(server->keyValueStore), then continue
 * to the original HAPAccessoryServerStart. Pairing keys are not accessed.
 * Every opted-in boot increments CN, including return to normal audio.
 * This is a diagnostic, not the final change-aware release policy.
 */
static const struct patch_word hap_refresh_words[]={
    {0x004bd10c,0x24040004,0x3c04010b},
    {0x004bd110,0x00002821,0x8c8427c8},
    {0x004bd114,0x0c137127,0x8c84000c},
    {0x004bd118,0x00000000,0x0c199b07},
    {0x004bd11c,0x10400017,0x00000000},
    {0x004bd120,0x00000000,0x0812f45f},
    {0x004bd124,0x0c137111,0x00000000},
    {0x004bd128,0x00000000,0x00000000},
    {0x004bd12c,0x10400013,0x00000000},
    {0x004bd130,0x00000000,0x00000000},
    {0x004bd134,0x240206d4,0x00000000},
    {0x004bd138,0xafa20010,0x00000000},
    {0x004bd13c,0x24020028,0x00000000},
    {0x004bd140,0xafa20014,0x00000000},
    {0x004bd144,0x3c020091,0x00000000},
    {0x004bd148,0x24421510,0x00000000},
    {0x004bd14c,0xafa20018,0x00000000},
    {0x004bd150,0x3c020091,0x00000000},
    {0x004bd154,0x24421b08,0x00000000},
    {0x004bd158,0xafa2001c,0x00000000},
    {0x004bd15c,0x3c020091,0x00000000},
    {0x004bd160,0x244411c8,0x00000000},
    {0x004bd164,0x24050011,0x00000000},
    {0x004bd168,0x3c020091,0x00000000},
    {0x004bd16c,0x24461b08,0x00000000},
    {0x004bd170,0x24070017,0x00000000},
    {0x004bd174,0x0c292340,0x00000000},
    {0x004bd178,0x00000000,0x00000000},
    {0x004bd0f0,0x27bdffc8,0x27bdffc8},
    {0x004bd0f4,0xafbf0034,0xafbf0034},
    {0x004bd0f8,0xafbe0030,0xafbe0030},
    {0x004bd0fc,0x03a0f021,0x03a0f021},
    {0x004bd100,0x3c0200b4,0x3c0200b4},
    {0x004bd104,0x8c429944,0x8c429944},
    {0x004bd108,0xafc2002c,0xafc2002c},
    {0x004bd17c,0x3c02010b,0x3c02010b},
    {0x004bd180,0x8c4227c8,0x8c4227c8},
    {0x004bd184,0x00402021,0x00402021},
    {0x004bd188,0x3c020091,0x3c020091},
    {0x004bd18c,0x24451188,0x24451188},
    {0x004bd190,0x0c199a34,0x0c199a34},
    {0x004bd194,0x00000000,0x00000000},
    {0x00666c1c,0x3c1c00b4,0x3c1c00b4},
    {0x00666c20,0x27bdffb8,0x27bdffb8},
    {0x00666c24,0x279c0a90,0x279c0a90},
    {0x00666c28,0xafb10040,0xafb10040},
    {0x00666c2c,0xafbf0044,0xafbf0044},
    {0x00666c30,0xafb0003c,0xafb0003c},
    {0x00666c34,0xafbc0020,0xafbc0020},
    {0x00666c38,0x14800007,0x14800007},
};
#define HAP_REFRESH_NWORDS (sizeof(hap_refresh_words)/sizeof(hap_refresh_words[0]))
#ifndef HAP_REFRESH_FLAG
#define HAP_REFRESH_FLAG "/data/eufy-streaming/homekit-refresh-trial"
#endif

#ifndef HAP_REFRESH_OWNER
#define HAP_REFRESH_OWNER 0
#endif
/* -1 rejects an unsafe request; 0 leaves stock startup; 1 selects the hook. */
static int hap_refresh_requested(void) {
    struct stat st;
    if(lstat(HAP_REFRESH_FLAG,&st))return errno==ENOENT?0:-1;
    if(!S_ISREG(st.st_mode)||st.st_uid!=HAP_REFRESH_OWNER||(st.st_mode&0077))return -1;
    int fd=open(HAP_REFRESH_FLAG,O_RDONLY|O_NOFOLLOW);char value[3];
    if(fd<0)return -1;
    ssize_t length=read(fd,value,sizeof(value));close(fd);
    return length==2&&!memcmp(value,"1\n",2)?1:-1;
}
