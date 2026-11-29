#ifndef EUFY_ENCODER_BUFFER_GATE_H
#define EUFY_ENCODER_BUFFER_GATE_H
#include <stdint.h>
/* Optional one-boot trial primitive; normal startup is unchanged. Caller verifies the
 * executable and invoke BEFORE native main/channel creation. Never use against
 * a live process. A failure after mutation requires terminating this startup.
 * Only the video SetMaxStreamCnt immediate changes; JPEG keeps its stock count.
 * This site applies to both video channels, not just RTSP/SD. */
static const uintptr_t eb_sites[]={0x60a6a4,0x60a6a8,0x60a6ac,0x60a6b0,
 0x60a78c,0x60a790,0x60a794,0x60aadc,0x60aae0,0x60aae4,0x60aae8};
static const uint32_t eb_stock[]={0x8fc40078,0x24050001,0x0c20eff5,0,
 0x8fc40078,0x00402821,0x0c20e6bb,0x8fc4007c,0x24050001,0x0c20eff5,0};
static inline int encoder_buffer_gate_words(uint32_t argument, uint32_t delay,
 uint32_t (*read_word)(uintptr_t),void (*write_word)(uintptr_t,uint32_t),
 int (*protect_page)(uintptr_t,unsigned),int (*flush_page)(uintptr_t)){
 if(!read_word||!write_word||!protect_page||!flush_page)return -1;
 for(unsigned i=0;i<sizeof(eb_sites)/sizeof(*eb_sites);i++)
  if(read_word(eb_sites[i])!=eb_stock[i])return -1;
 if(protect_page(0x60a000,7))return -2;
 write_word(0x60a6a8,argument);
 if(delay)write_word(0x60a6b0,delay);
 /* Restore RX even if cache flushing fails. */
 int flushed=flush_page(0x60a000),protected=protect_page(0x60a000,5);
 if(flushed||protected)return -3;
 for(unsigned i=0;i<sizeof(eb_sites)/sizeof(*eb_sites);i++)
  if(read_word(eb_sites[i])!=(i==1?argument:i==3?delay:eb_stock[i]))return -4;
 return 0;
}
static inline int encoder_buffer_gate(unsigned count,
 uint32_t (*read_word)(uintptr_t),void (*write_word)(uintptr_t,uint32_t),
 int (*protect_page)(uintptr_t,unsigned),int (*flush_page)(uintptr_t)){
 if(count!=2&&count!=3)return -1;
 return encoder_buffer_gate_words(0x24050000|count,0,
  read_word,write_word,protect_page,flush_page);
}
/* Optional rtsp2 one-boot diagnostic; never selected by default.
 * a0 is the verified video channel id (0 or 1). Before jal, sltiu sets a1
 * to (a0 < 1); its delay slot adds one before the callee sees the argument.
 * Thus RTSP/SD channel0 gets two slots, Home channel1 keeps one. The JPEG
 * call site is guarded and unchanged. Never apply after channel creation. */
static inline int encoder_buffer_gate_rtsp2(
 uint32_t (*read_word)(uintptr_t),void (*write_word)(uintptr_t,uint32_t),
 int (*protect_page)(uintptr_t,unsigned),int (*flush_page)(uintptr_t)){
 return encoder_buffer_gate_words(0x2c850001,0x24a50001,
  read_word,write_word,protect_page,flush_page);
}
/* One-boot diagnostic only: both video channels get two slots; only Home
 * channel1's uncreated/count2 path gets a 700416-byte size override. This fits
 * two buffers in approximately the previous one-buffer budget, but does NOT
 * establish worst-case frame capacity. Never select by default.
 *
 * The guarded SDK setter replacement is a leaf: reject channels outside0..8,
 * reject created channels, store count, optionally store Home buffer size,
 * return0/-1. It retains SDK return semantics, omits SDK error logging, and
 * additionally rejects negative indexes before accessing the channel table.
 * Caller-saved t0..t2/HI/LO may change; stack and saved registers are untouched.
 * No other SDK entry, JPEG call site or resolution/bitrate/FPS is changed.
 * Entry guards cover the whole original 224-byte setter. Installation must
 * happen before main; any partial failure terminates startup, never resumes.
 */
static const uint32_t eb_compact_stock[]={
 0x27bdffc0,0x28820009,0x10400028,0xafbf003c,
 0x00041940,0x000431c0,0x00c31823,0x00641821,
 0x3c020120,0x000318c0,0x2442ef88,0x00431021,
 0x8c430000,0x04610006,0x00000000,0xac450230,
 0x00001021,0x8fbf003c,0x03e00008,0x27bd0040,
 0x0c20b444,0xafa40030,0x3c0300a2,0x2463e310,
 0xafa30010,0x24030a16,0xafa30014,0x3c0300a2,
 0x246307c4,0xafa30018,0x3c0300a2,0x2463fd48,
 0x8fa40030,0x3c07009e,0x00402821,0xafa40020,
 0xafa3001c,0x24040006,0x24060002,0x0c20b521,
 0x24e79050,0x1000ffe7,0x2402ffff,0x0c20b444,
 0xafa40030,0x3c0300a2,0x2463e310,0xafa30010,
 0x24030a10,0xafa30014,0x3c0300a2,0x246307c4,
 0xafa30018,0x3c0300a2,0x1000ffe9,0x2463f914
};
static const uint32_t eb_compact_code[]={
 0x2c880009,0x11000013,0x00000000,0x24080308,
 0x70884802,0x3c080120,0x2508ef88,0x01094021,
 0x8d090000,0x0521000b,0x00000000,0xad050230,
 0x2489ffff,0x15200005,0x24aafffe,0x15400003,
 0x3c09000b,0x2529b000,0xad090234,0x03e00008,
 0x00001021,0x03e00008,0x2402ffff
};
#define EB_COMPACT 0x83bfd4u
#define EB_COMPACT_WORDS (sizeof(eb_compact_stock)/sizeof(*eb_compact_stock))
/* The rewritten routine may cross a page boundary; both pages become writable. */
static inline int encoder_buffer_gate_compact(
 uint32_t (*read_word)(uintptr_t),void (*write_word)(uintptr_t,uint32_t),
 int (*protect_page)(uintptr_t,unsigned),int (*flush_page)(uintptr_t)){
 if(!read_word||!write_word||!protect_page||!flush_page)return -1;
 const uintptr_t first=EB_COMPACT&~(uintptr_t)0xfff,last=(EB_COMPACT+4*EB_COMPACT_WORDS-1)&~(uintptr_t)0xfff;
 for(unsigned i=0;i<sizeof(eb_sites)/sizeof(*eb_sites);i++)
  if(read_word(eb_sites[i])!=eb_stock[i])return -1;
 for(unsigned i=0;i<EB_COMPACT_WORDS;i++)
  if(read_word(EB_COMPACT+4*i)!=eb_compact_stock[i])return -1;
 if(protect_page(first,7))return -2;
 if(last!=first&&protect_page(last,7))return protect_page(first,5)?-3:-2;
 if(protect_page(0x60a000,7)){
  /* No writes yet; nevertheless attempt to return the routine's pages to RX. */
  int restored=!protect_page(first,5)&&(last==first||!protect_page(last,5));
  return restored?-2:-3;
 }
 for(unsigned i=0;i<sizeof(eb_compact_code)/sizeof(*eb_compact_code);i++)
  write_word(EB_COMPACT+4*i,eb_compact_code[i]);
 write_word(0x60a6a8,0x24050002);
 int f0=flush_page(first),f2=last!=first?flush_page(last):0,f1=flush_page(0x60a000);
 int p0=protect_page(first,5),p2=last!=first?protect_page(last,5):0,p1=protect_page(0x60a000,5);
 if(f0||f1||f2||p0||p1||p2)return -3;
 for(unsigned i=0;i<sizeof(eb_sites)/sizeof(*eb_sites);i++)
  if(read_word(eb_sites[i])!=(i==1?0x24050002:eb_stock[i]))return -4;
 for(unsigned i=0;i<EB_COMPACT_WORDS;i++)
  if(read_word(EB_COMPACT+4*i)!=(i<sizeof(eb_compact_code)/sizeof(*eb_compact_code)?eb_compact_code[i]:eb_compact_stock[i]))return -4;
 return 0;
}
#endif
