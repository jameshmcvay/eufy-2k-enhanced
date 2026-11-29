/* Exact native instruction sites, shared by installation and readback.
 * Order is significant: the first two hooks are the NAS-only profile.
 */
#ifndef EUFY_CAPTURE_TIME_SITES_H
#define EUFY_CAPTURE_TIME_SITES_H
#define CAPTURE_TIME_SITES(X) \
 X(0x60db40,0x8fc20070,0x8fc30074,0xafa20020,0xafa30024,eufy_source_bridge) \
 X(0x5bf8f0,0x0c14ad20,0,0xafc20080,0xafc30084,eufy_wall_bridge) \
 X(0x4874dc,0x0c14ad20,0,0xafc20080,0xafc30084,eufy_home_wall_bridge) \
 X(0x4876d8,0x0c14ad20,0,0xafc20080,0xafc30084,eufy_home_wall_bridge) \
 X(0x60ed98,0x8fc20070,0x8fc30074,0xafa20020,0xafa30024,eufy_source_bridge)
#endif
