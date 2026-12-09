/* SPDX-License-Identifier: BSD-2-Clause */
#include "ahci.h"
#include <bsd/fat_replace.h>
#include <string.h>
enum { AHCI_DMA_PAGES = 17 };
static struct ahci_stats stats;
const struct ahci_stats *ahci_stats(void) { return &stats; }
static struct {
  const struct k_hal *hal;
  volatile uint32_t *hba,*port;
  uint32_t pci;
  uint64_t dma, bus;
  bool translated;
  unsigned char *area,*bounce;
  bool dead,busy;
  struct k_block block;
} disk;
static uint32_t config_read(uint32_t dev,unsigned off) {
  bsd_out32(0xcf8,dev|(off&0xfcu));return bsd_in32(0xcfc);
}
static void config_write(uint32_t dev,unsigned off,uint32_t value) {
  bsd_out32(0xcf8,dev|(off&0xfcu));bsd_out32(0xcfc,value);
}
static inline void relax(void) {
#ifdef __x86_64__
  __asm__ volatile("pause" ::: "memory");
#else
  __asm__ volatile("" ::: "memory");
#endif
}
static int wait_bits(volatile uint32_t *p,uint32_t mask,uint32_t value) {
  uint64_t start=disk.hal->ticks();
  for (uint32_t i=0;i<20000000u;++i) {
    if ((*p&mask)==value) return 0;
    if (disk.hal->ticks()-start>200) return K_ETIMEDOUT;
    relax();
  }
  return K_ETIMEDOUT;
}
static int quarantine(int e) {
  disk.dead=true;
  disk.busy=false;
  stats.quarantined=true;
  k_log(disk.hal,"AHCI QUARANTINE error=");k_log_hex(disk.hal,(uint64_t)(int64_t)e);k_log(disk.hal,"\n");
  if (disk.port) {
    disk.port[6]&=~1u;(void)wait_bits(disk.port+6,1u<<15,0);
    disk.port[6]&=~(1u<<4);(void)wait_bits(disk.port+6,1u<<14,0);
  }
  uint32_t c=config_read(disk.pci,4);
  config_write(disk.pci,4,(c&0xffffu)&~4u);
  uint32_t pci_command=config_read(disk.pci,4)&0xffffu;
  x86_dma_fence();
  k_log(disk.hal,"AHCI quarantined PCI command=");k_log_hex(disk.hal,pci_command);
  k_log(disk.hal," held pages=");k_log_hex(disk.hal,stats.dma_pages);k_log(disk.hal,"\n");
  /* Never release these pages: even a controller that fails to stop retains
     only quarantined kernel buffers, never user/caller allocations. */
  return e;
}
static void w32(unsigned char *p,uint32_t v) {for (unsigned i=0;i<4;++i) p[i]=(unsigned char)(v>>(8*i));}
static void w64(unsigned char *p,uint64_t v) {w32(p,(uint32_t)v);w32(p+4,(uint32_t)(v>>32));}
static uint16_t word(unsigned n) {return (uint16_t)(disk.bounce[n*2]|(uint16_t)disk.bounce[n*2+1]<<8);}
static int command(uint8_t op,uint64_t lba,uint32_t sectors,bool write) {
  if (disk.dead) return K_EIO;
  volatile uint32_t *p=disk.port;
  int e=wait_bits(p+8,0x88,0);if (e) return quarantine(e);
  if (p[13] || p[14]) return quarantine(K_EBUSY);
  memset(disk.area,0,32);memset(disk.area+2048,0,256);
  unsigned char *table=disk.area+2048;
  table[0]=0x27;table[1]=0x80;table[2]=op;table[7]=0x40;
  table[4]=(unsigned char)lba;table[5]=(unsigned char)(lba>>8);table[6]=(unsigned char)(lba>>16);
  table[8]=(unsigned char)(lba>>24);table[9]=(unsigned char)(lba>>32);table[10]=(unsigned char)(lba>>40);
  table[12]=(unsigned char)sectors;table[13]=(unsigned char)(sectors>>8);
  uint32_t bytes=sectors*512;
  w32(disk.area,5u|(write ? 1u<<6:0)|(bytes ? 1u<<16:0));
  w64(disk.area+8,disk.bus+2048);
  if (bytes) {w64(table+128,disk.bus+4096);w32(table+140,bytes-1);}
  p[4]=UINT32_MAX;p[12]=UINT32_MAX;x86_dma_fence();p[14]=1;
  if (op==0x25) ++stats.reads;
  if (op==0x35) ++stats.writes;
  if (op==0xea) ++stats.flushes;
  uint64_t start=disk.hal->ticks();bool completed=false;
  for (unsigned i=0;i<20000000u;++i) {
    if (p[4]&0x7d800000u || p[8]&0x21u || (p[10]&0xf)!=3) return quarantine(K_EIO);
    if (!(p[14]&1)) {completed=true;break;}
    if (disk.hal->ticks()-start>200) break;
    relax();
  }
  if (!completed) return quarantine(K_ETIMEDOUT);
  x86_dma_fence();
  uint32_t transferred=*(volatile uint32_t *)(void *)(disk.area+4);
  if (bytes && transferred!=bytes) return quarantine(K_EIO);
  return 0;
}
static int transfer_range(uint64_t lba,uint32_t n,const void *buffer) {
  if (disk.dead) return K_EIO;
  if (!buffer || !n || n>K_BLOCK_MAX) return K_EINVAL;
  if (lba>=disk.block.sectors || n>disk.block.sectors-lba) return K_ERANGE;
  return K_OK;
}
static int read_disk(void *ctx,uint64_t lba,uint32_t n,void *out) {
  (void)ctx;if (disk.busy) return K_EBUSY;
  int e=transfer_range(lba,n,out);if (e) return e;
  disk.busy=true;
  e=command(0x25,lba,n,false);
  if (!e) memcpy(out,disk.bounce,(size_t)n*512);
  disk.busy=false;return e;
}
static int write_disk(void *ctx,uint64_t lba,uint32_t n,const void *in) {
  (void)ctx;if (disk.busy) return K_EBUSY;
  int e=transfer_range(lba,n,in);if (e) return e;
  disk.busy=true;memcpy(disk.bounce,in,(size_t)n*512);
  e=command(0x35,lba,n,true);
  disk.busy=false;return e;
}
static int flush_disk(void *ctx) {
  (void)ctx;if (disk.busy) return K_EBUSY;disk.busy=true;
  int e=command(0xea,0,0,false);
  disk.busy=false;return e;
}
static int initialize(struct k_pmm *memory,const struct k_hal *h,bool read_only,struct k_block **out) {
  disk.hal=h;
  bool found=false;
  for (unsigned bus=0;bus<256 && !found;++bus)
    for (unsigned slot=0;slot<32 && !found;++slot)
      for (unsigned fn=0;fn<8;++fn) {
        uint32_t dev=0x80000000u|(bus<<16)|(slot<<11)|(fn<<8);
        if ((config_read(dev,0)&0xffff)==0xffff) {if (!fn) break;continue;}
        if ((config_read(dev,8)>>8)==0x010601) {disk.pci=dev;found=true;break;}
        if (!fn && !(config_read(dev,12)&0x00800000u)) break;
      }
  if (!found) return K_ENODEV;
  /* Walk BAR pairs so BAR5 cannot accidentally be the upper half of BAR4. */
  for (unsigned off=0x10;off<0x24;off+=4) {
    if ((config_read(disk.pci,off)&7u)==4u) {
      if (off==0x20) return K_ENOSYS;
      off+=4;
    }
  }
  uint32_t old=config_read(disk.pci,4),bar=config_read(disk.pci,0x24);
  /* BAR5 is the last BAR; a 64-bit BAR here is malformed. Do not truncate it. */
  if ((bar&7u) || !(bar&~15u)) return K_ENOSYS;
  config_write(disk.pci,4,(old&0xffffu)&~6u);
  config_write(disk.pci,0x24,UINT32_MAX);
  uint32_t mask=config_read(disk.pci,0x24)&~15u;
  config_write(disk.pci,0x24,bar);
  uint32_t size=~mask+1u;
  if (!size || size>8192 || (size&(size-1)) || size<0x180 || ((bar&~15u)&(size-1))) {
    config_write(disk.pci,4,old&0xffffu);
    return K_ENOSYS;
  }
  volatile void *hba;
  int e=x86_device_mmio_map(bar&~15u,size,&hba);
  if (e) {
    config_write(disk.pci,4,old&0xffffu);
    return e;
  }
  disk.hba=hba;
  config_write(disk.pci,4,((old&0xffffu)|2u|0x400u)&~4u);
  volatile uint32_t *a=disk.hba;
  if ((a[4]>>16)>=1 && (a[9]&1)) {
    a[10]|=2;int e=wait_bits(a+10,0x11,0);if (e) return quarantine(e);
  }
  a[1]=0x80000000u;a[1]|=1;
  e=wait_bits(a+1,1,0);if (e) return quarantine(e);
  a[1]=0x80000000u; /* AHCI enabled, global interrupts disabled */
  uint32_t ports=a[3],cap=a[0];
  for (unsigned i=0;i<32;++i) if (ports&(1u<<i)) {
    if (0x100u+(i+1)*0x80u>size) return quarantine(K_EIO);
    volatile uint32_t *p=a+0x40+i*0x20;
    if ((p[10]&0xf)!=3) continue;
    disk.port=p;
    p[6]&=~1u;e=wait_bits(p+6,1u<<15,0);if (e) return quarantine(e);
    p[6]&=~(1u<<4);e=wait_bits(p+6,1u<<14,0);if (e) return quarantine(e);
    if (!disk.area) {
      e=cap&(1u<<31) ? k_pages_alloc(memory,AHCI_DMA_PAGES,&disk.dma)
                      : k_pages_alloc_below(memory,AHCI_DMA_PAGES,UINT64_C(1)<<32,&disk.dma);
      if (e) return e;
      if (disk.dma>UINT64_MAX-(AHCI_DMA_PAGES*K_PAGE_SIZE-1))
        e=K_ERANGE;
      else {
        size_t last=AHCI_DMA_PAGES*K_PAGE_SIZE-1;
        disk.area=h->phys_to_virt(disk.dma);
        if (!disk.area || (uintptr_t)disk.area>UINTPTR_MAX-last ||
            (uintptr_t)h->phys_to_virt(disk.dma+last)!=(uintptr_t)disk.area+last)
          e=K_EFAULT;
      }
      if (e) {
        if (k_pages_free(memory,disk.dma,AHCI_DMA_PAGES)) __builtin_trap();
        return e;
      }
      disk.bounce=disk.area+4096;
      memset(disk.area,0,AHCI_DMA_PAGES*K_PAGE_SIZE);
      stats.dma_pages=AHCI_DMA_PAGES;
      disk.bus=disk.dma;
      config_write(disk.pci,4,(config_read(disk.pci,4)&0xffffu)|6u);
    }
    memset(disk.area,0,4096);
    p[0]=(uint32_t)disk.bus;p[1]=(uint32_t)(disk.bus>>32);
    p[2]=(uint32_t)(disk.bus+1024);p[3]=(uint32_t)((disk.bus+1024)>>32);
    p[5]=0;p[4]=UINT32_MAX;p[12]=UINT32_MAX;
    /* Signature becomes valid only after the initial device-to-host FIS.
       Enable receive DMA before classifying SATA versus ATAPI. */
    p[6]|=(1u<<4)|6u;x86_dma_fence();
    bool received=false;uint64_t since=h->ticks();
    for (unsigned spin=0;spin<20000000u;++spin) {
      if (p[9] && p[9]!=UINT32_MAX) {received=true;break;}
      if (h->ticks()-since>200) break;
      relax();
    }
    k_log(h,"AHCI PORT signature=");k_log_hex(h,p[9]);k_log(h,"\n");
    if (!received) return quarantine(K_ETIMEDOUT);
    if (p[9]==0x101) {p[6]|=1u;break;}
    p[6]&=~(1u<<4);e=wait_bits(p+6,1u<<14,0);if (e) return quarantine(e);
    p[0]=p[1]=p[2]=p[3]=0;disk.port=NULL;
  }
  if (!disk.port) {
    config_write(disk.pci,4,(config_read(disk.pci,4)&0xffffu)&~4u);
    if (disk.translated) return quarantine(K_ENODEV);
    if (disk.area) {
      if (k_pages_free(memory,disk.dma,AHCI_DMA_PAGES)) __builtin_trap();
      disk.area=disk.bounce=NULL;stats.dma_pages=0;
    }
    return K_ENODEV;
  }
  e=command(0xec,0,1,false);if (e) return e;
  if (!(word(49)&0x100) || (word(83)&0xc000)!=0x4000 || !(word(83)&0x400) || (!read_only && !(word(83)&0x2000)) ||
      ((word(106)&0xc000)==0x4000 && (word(106)&0x1000) && (word(117)!=256 || word(118)))) return quarantine(K_ENOSYS);
  uint64_t sectors=word(100)|(uint64_t)word(101)<<16|(uint64_t)word(102)<<32|(uint64_t)word(103)<<48;
  if (!sectors || sectors>UINT64_C(0x1000000000000)) return quarantine(K_ERANGE);
  disk.block=(struct k_block){.sectors=sectors,.read=read_disk,.write=read_only ? NULL:write_disk,
                              .flush=read_only ? NULL:flush_disk,.read_only=read_only};
  *out=&disk.block;k_log(h,"AHCI SATA DMA IDENTIFY OK\n");return 0;
}

int ahci_storage(struct k_pmm *memory,const struct k_hal *h,bool read_only,struct k_block **out)
{
  static int initial_error;
  if (!memory || !h || !out) return K_EINVAL;
  *out=NULL;
  if (disk.dead) return K_EIO;
  if (disk.hal) return initial_error ? initial_error:K_EBUSY;
  initial_error=initialize(memory,h,read_only,out);
  return initial_error;
}
