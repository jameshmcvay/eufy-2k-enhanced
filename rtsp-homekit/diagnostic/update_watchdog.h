/* Exact stock 2.3.2.4 only. Temporary OTA handoff, never part of boot firmware.
 * Run the native disable_wtd from the native main-loop feed call. Preserve
 * its FD on ioctl failure, allowing the caller to distinguish failure from
 * a successful disable. The existing main loop skips feeding when FD is -1.
 */
static const struct wd_word {uint32_t address,before,after;} wd_words[]={
    {0x4721c8,0x10000006,0x1000000e}, /* failed attempts: skip close/FD=-1 */
    {0x472238,0x00000000,0x00001021}, /* void native call returns 0 to feed caller */
    {0x479bac,0x0c291d80,0x0c11c82c}, /* ioctl -> native disable_wtd, installed last */
};
