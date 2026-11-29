/* Vendor 2.3.2.4 only. Applied at exec-stop, never to running threads.
 * Threads return NULL before side effects; download/check calls return -1.
 * Blocking only zx_system_force_update is insufficient: its caller can reboot
 * even on failure, so all three update-thread entries are also disabled.
 */
static const struct patch_word updater_words[]={
    {0x0052441c,0x27bdff88,0x03e00008}, /* zx_system_update */
    {0x00524420,0xafbf0074,0x2402ffff},
    {0x00525854,0x27bdff88,0x03e00008}, /* zx_system_force_update */
    {0x00525858,0xafbf0074,0x2402ffff},
    {0x0052562c,0x27bdff90,0x03e00008}, /* zx_ota_version_check */
    {0x00525630,0xafbf006c,0x2402ffff},
    {0x00526700,0x27bdff98,0x03e00008}, /* system_update_thread */
    {0x00526704,0xafbf0064,0x24020000},
    {0x00526c04,0x27bdffb0,0x03e00008}, /* system_force_update_thread */
    {0x00526c08,0xafbf004c,0x24020000},
    {0x00526f30,0x27bdffb8,0x03e00008}, /* system_update_heartbeat_thread */
    {0x00526f34,0xafbf0044,0x24020000},
};
#define UPDATER_NWORDS (sizeof(updater_words)/sizeof(updater_words[0]))
#ifndef UPDATER_FLAG
#define UPDATER_FLAG "/data/eufy-control/updater-disabled"
#endif
