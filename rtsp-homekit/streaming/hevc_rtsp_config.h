#ifndef EUFY_HEVC_RTSP_CONFIG_H
#define EUFY_HEVC_RTSP_CONFIG_H
#include <stddef.h>
/* Exact native server bridge format: three little-endian length-prefixed NALs
 * (VPS,SPS,PPS), max 256 bytes. Separate from MP4 hvcC. No pointers retained.
 * Extract all sets from one complete Annex B access unit: positive packed size,
 * 0 if any set is absent, -1 malformed/unsupported/too large. Output unchanged
 * unless successful. Caller publishes this under the native writer lock. */
int hevc_rtsp_parameters(void *,size_t,const void *,size_t);
/* Video media description, including m=/rtpmap/fmtp, terminated with CRLF.
 * Returns bytes excluding NUL, or -1. Output unchanged on failure. */
int hevc_rtsp_sdp(char *,size_t,const void *,size_t);
#endif
