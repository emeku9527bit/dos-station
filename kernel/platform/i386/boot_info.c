/* SPDX-License-Identifier: BSD-2-Clause */
#include "boot_info.h"
#include <string.h>
static uint32_t u32(const unsigned char *p) {
 return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static uint64_t u64(const unsigned char *p) {return u32(p)|((uint64_t)u32(p+4)<<32);}
int k32_bios_decode(const void *input,size_t bytes,struct k_boot_info *out) {
 if (!input || !out || bytes<K32_BIOS_BYTES) return K_EINVAL;
 const unsigned char *p=input;
 if(u32(p)!=0x3242494b || u32(p+4)!=1 || u32(p+8)!=K32_BIOS_BYTES ||
    !u32(p+12) || u32(p+12)>64 || u32(p+16)!=24 || u32(p+20)!=1 ||
    u32(p+24)!=1 || !u32(p+28) || u32(p+28)>128) return K_EINVAL;
 struct k_boot_info b={.version=K_BOOT_VERSION,.range_count=u32(p+12)};
 for(uint32_t i=0;i<b.range_count;++i) {
  const unsigned char *e=p+32+24*i;
  if(u32(e+20)!=1) return K_EINVAL;
  b.ranges[i]=(struct k_memory_range){u64(e),u64(e+8),u32(e+16)==1 ? K_MEM_USABLE:0};
 }
 /* Existing validator rejects all overlaps, including reserved-over-usable.
  * Firmware ordering is irrelevant; unknown types remain unavailable. */
 int error=k_boot_validate(&b);if(error)return error;
 *out=b;return K_OK;
}
int k32_bios_layout(const struct k_boot_info *b,uint64_t start,uint64_t end) {
 if(k_boot_validate(b) || start>=end || end>0x100000000ull)return K_EINVAL;
 /* Adjacent usable entries may jointly cover a request, independent of order. */
 while(start<end) {
  uint64_t next=start;
  for(uint32_t i=0;i<b->range_count;++i) {
   const struct k_memory_range *r=&b->ranges[i];
   if(r->type==K_MEM_USABLE && r->base<=start && r->base+r->length>next)next=r->base+r->length;
  }
  if(next==start)return K_ENOMEM;
  start=next;
 }
 return K_OK;
}
