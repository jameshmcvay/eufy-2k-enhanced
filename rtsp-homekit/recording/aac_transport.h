#ifndef EUFY_AAC_TRANSPORT_H
#define EUFY_AAC_TRANSPORT_H
#include <stddef.h>
/* MPEG-4 AAC-LC mono, one 1024-sample raw access unit. No transcoding.
 * Returns bytes written, or -1 without touching output. Supports in-place
 * insertion when destination has seven bytes of spare capacity. The caller
 * applies its transport's tighter size limit through capacity (e.g. 1024).
 */
int aac_lc_adts(void *output,size_t capacity,const void *payload,size_t bytes,unsigned rate);
/* Two-byte AudioSpecificConfig for the same codec/rate. */
int aac_lc_asc(unsigned char output[2],unsigned rate);
/* Validate a complete mono LC ADTS frame, with no CRC or extra raw blocks. */
int aac_lc_adts_valid(const void *,size_t,unsigned rate);
#endif
