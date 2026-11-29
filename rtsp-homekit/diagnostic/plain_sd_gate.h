#ifndef EUFY_PLAIN_SD_GATE_H
#define EUFY_PLAIN_SD_GATE_H
#include <stdint.h>
/* Reviewed 2.3.2.4 only. Apply before native main/threads, never live patch.
 * Two SD-only admission predicates; caller must independently guard executable
 * identity and require the plain recorder request. No encryption primitive,
 * HomeKit, motion configuration, saved recording, or persistent setting changes.
 * All guards and page permissions are checked before either predicate changes.
 * A nonzero result is fatal to this startup attempt, not a usable partial mode.
 */
static const uintptr_t ps_sites[2]={0x4e7fb8,0x4f0a44};
static const uint32_t ps_stock[4]={0x27bdffd8,0xafbf0024,0xafbe0020,0x03a0f021};
static const uint32_t ps_disabled[2]={0x03e00008,0x00001021}; /* jr ra; move v0,zero */
typedef uint32_t (*ps_read_fn)(uintptr_t);
typedef void (*ps_write_fn)(uintptr_t,uint32_t);
typedef int (*ps_protect_fn)(uintptr_t,unsigned);
typedef int (*ps_flush_fn)(uintptr_t);
static inline int plain_sd_gate(ps_read_fn read_word,ps_write_fn write_word,
 ps_protect_fn protect_page,ps_flush_fn flush_page){
 if(!read_word||!write_word||!protect_page||!flush_page)return -1;
 for(unsigned s=0;s<2;s++)for(unsigned i=0;i<4;i++)
  if(read_word(ps_sites[s]+i*4)!=ps_stock[i])return -1;
 for(unsigned s=0;s<2;s++)if(protect_page(ps_sites[s]&~(uintptr_t)4095,7))return -2;
 for(unsigned s=0;s<2;s++)for(unsigned i=0;i<2;i++)write_word(ps_sites[s]+i*4,ps_disabled[i]);
 for(unsigned s=0;s<2;s++){
  uintptr_t page=ps_sites[s]&~(uintptr_t)4095;
  if(flush_page(page)||protect_page(page,5))return -3;
 }
 for(unsigned s=0;s<2;s++)for(unsigned i=0;i<4;i++)
  if(read_word(ps_sites[s]+i*4)!=(i<2?ps_disabled[i]:ps_stock[i]))return -4;
 return 0;
}
#endif
