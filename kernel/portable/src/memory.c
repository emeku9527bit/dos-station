/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/kernel.h>
#include <string.h>
#include <stdalign.h>

int k_boot_validate(const struct k_boot_info *b) {
  if (!b || b->version != K_BOOT_VERSION || !b->range_count || b->range_count>K_MAX_RANGES) return K_EINVAL;
  for (uint32_t i=0;i<b->range_count;++i) {
    const struct k_memory_range *r=&b->ranges[i];
    if (!r->length || r->base>UINT64_MAX-r->length) return K_ERANGE;
    for (uint32_t j=0;j<i;++j) {
      const struct k_memory_range *s=&b->ranges[j];
      if (r->base < s->base+s->length && s->base < r->base+r->length) return K_EINVAL;
    }
  }
  return K_OK;
}
static uint64_t usable_pages(const struct k_memory_range *r, uint64_t floor, uint64_t *base) {
  if (r->type!=K_MEM_USABLE) return 0;
  uint64_t start=r->base<floor ? floor : r->base;
  if (start>UINT64_MAX-(K_PAGE_SIZE-1)) return 0;
  start=(start+K_PAGE_SIZE-1)&~(uint64_t)(K_PAGE_SIZE-1);
  uint64_t end=(r->base+r->length)&~(uint64_t)(K_PAGE_SIZE-1);
  if (start>=end) return 0;
  *base=start;
  return (end-start)/K_PAGE_SIZE;
}

int k_pmm_init(struct k_pmm *p, const struct k_boot_info *b) {
  if (!p) return K_EINVAL;
  memset(p,0,sizeof(*p));
  int error=k_boot_validate(b); if (error) return error;
  for (uint32_t i=0;i<b->range_count;++i) {
    uint64_t start=0;
    uint64_t n=usable_pages(&b->ranges[i],b->allocation_floor,&start);
    if (n>K_MAX_PAGES) n=K_MAX_PAGES;
    if (n>p->pages) { p->base=start; p->pages=(uint32_t)n; }
  }
  p->available=p->pages;
  return p->pages ? K_OK : K_ENOMEM;
}

#if UINTPTR_MAX > UINT32_MAX
int k_pmm_init_regions(struct k_pmm *p, const struct k_boot_info *b,
                       void *(*phys_to_virt)(uint64_t)) {
  if (!p) return K_EINVAL;
  int error=k_boot_validate(b);
  if (error) return error;

  struct k_pmm_region regions[K_MAX_RANGES];
  uint32_t count=0, total=0;
  for (uint32_t i=0;i<b->range_count;++i) {
    uint64_t base;
    uint64_t pages=usable_pages(&b->ranges[i],b->allocation_floor,&base);
    if (!pages) continue;
    if (pages>=UINT32_MAX-total) return K_ERANGE; /* Keep UINT32_MAX as continuation. */
    uint32_t slot=count++;
    while (slot && base<regions[slot-1].base) {
      regions[slot]=regions[slot-1];
      --slot;
    }
    regions[slot]=(struct k_pmm_region){.base=base,.pages=(uint32_t)pages};
    total+=(uint32_t)pages;
  }
  if (!count) return K_ENOMEM;

  uint32_t *runs=p->runs;
  if (total>K_MAX_PAGES) {
    uint64_t bytes=(uint64_t)total*sizeof(*runs);
    uint32_t reserve=(uint32_t)((bytes+K_PAGE_SIZE-1)/K_PAGE_SIZE);
    uint32_t index=count;
    /* Place the table as high as possible, keeping low pages for DMA32. */
    while (index && regions[index-1].pages<=reserve) --index;
    if (!index || !phys_to_virt) return K_ENOMEM;
    struct k_pmm_region *region=&regions[index-1];
    uint64_t base=region->base+(uint64_t)(region->pages-reserve)*K_PAGE_SIZE;
    uint64_t extent=(uint64_t)reserve*K_PAGE_SIZE;
    runs=phys_to_virt(base);
    if (!runs || (uintptr_t)runs%alignof(uint32_t) || extent-1>UINTPTR_MAX-(uintptr_t)runs ||
        (uintptr_t)phys_to_virt(base+extent-1)!=(uintptr_t)runs+extent-1)
      return K_EFAULT;
    region->pages-=reserve;
    total-=reserve;
    memset(runs,0,(size_t)total*sizeof(*runs));
  }

  memset(p,0,sizeof(*p));
  p->base=regions[0].base;
  p->pages=p->available=total;
  p->region_count=count;
  for (uint32_t i=0;i<count;++i) {
    p->regions[i]=regions[i];
    p->regions[i].runs=runs;
    runs+=regions[i].pages;
  }
  return K_OK;
}
#endif

int k_pages_alloc(struct k_pmm *p, size_t n, uint64_t *address) {
  return k_pages_alloc_below(p,n,UINT64_MAX,address);
}
static bool alloc_region(uint64_t base, uint32_t total, uint32_t *first_free,
                         uint32_t *runs, size_t n, uint64_t limit, uint64_t *address) {
  if (limit<=base) return false;
  uint64_t below=(limit-base)/K_PAGE_SIZE;
  uint32_t pages=below<total ? (uint32_t)below : total;
  if (*first_free>=pages || n>pages-*first_free) return false;
  size_t run=0;
  for (uint32_t i=*first_free;i<pages;++i) {
    run=runs[i] ? 0 : run+1;
    if (run==n) {
      uint32_t start=i+1-(uint32_t)n;
      runs[start]=(uint32_t)n;
      for (uint32_t j=start+1;j<=i;++j) runs[j]=UINT32_MAX;
      if (start==*first_free) {
        uint32_t next=i+1;
        while (next<total && runs[next]) ++next;
        *first_free=next;
      }
      *address=base+(uint64_t)start*K_PAGE_SIZE;
      return true;
    }
  }
  return false;
}

int k_pages_alloc_below(struct k_pmm *p, size_t n, uint64_t limit, uint64_t *address) {
  if (!p || !address || !n) return K_EINVAL;
  if (n>p->available) return K_ENOMEM;
#if UINTPTR_MAX > UINT32_MAX
  if (p->region_count) {
    for (uint32_t i=0;i<p->region_count && p->regions[i].base<limit;++i) {
      struct k_pmm_region *r=&p->regions[i];
      if (alloc_region(r->base,r->pages,&r->first_free,r->runs,n,limit,address)) {
        p->available-=(uint32_t)n;
        return K_OK;
      }
    }
    return K_ENOMEM;
  }
#endif
  if (!alloc_region(p->base,p->pages,&p->first_free,p->runs,n,limit,address)) return K_ENOMEM;
  p->available-=(uint32_t)n;
  return K_OK;
}

static bool free_run(uint32_t *runs, uint32_t *first_free, uint32_t pages, uint32_t index, size_t n) {
  if (n>pages-index || runs[index]!=n) return false;
  for (size_t i=1;i<n;++i) if (runs[index+i]!=UINT32_MAX) return false;
  for (size_t i=0;i<n;++i) runs[index+i]=0;
  if (index<*first_free) *first_free=index;
  return true;
}

int k_pages_free(struct k_pmm *p, uint64_t a, size_t n) {
  if (!p || !n || n>p->pages || a<p->base || a%K_PAGE_SIZE) return K_EINVAL;
#if UINTPTR_MAX > UINT32_MAX
  if (p->region_count) {
    for (uint32_t i=0;i<p->region_count && p->regions[i].base<=a;++i) {
      struct k_pmm_region *r=&p->regions[i];
      uint64_t index=(a-r->base)/K_PAGE_SIZE;
      if (index>=r->pages) continue;
      if (!free_run(r->runs,&r->first_free,r->pages,(uint32_t)index,n)) return K_EINVAL;
      p->available+=(uint32_t)n;
      return K_OK;
    }
    return K_EINVAL;
  }
#endif
  uint64_t index=(a-p->base)/K_PAGE_SIZE;
  if (index>=p->pages || !free_run(p->runs,&p->first_free,p->pages,(uint32_t)index,n)) return K_EINVAL;
  p->available+=(uint32_t)n;
  return K_OK;
}
struct k_heap_block {
  size_t size;
  struct k_heap_block *next;
  bool free;
};
#define H_ALIGN 16u
#define H_HEADER ((sizeof(struct k_heap_block)+H_ALIGN-1)&~(size_t)(H_ALIGN-1))
int k_heap_init(struct k_heap *h, void *arena, size_t n) {
  if (!h || !arena || (uintptr_t)arena%H_ALIGN || n<H_HEADER+H_ALIGN || (uintptr_t)arena>UINTPTR_MAX-n) return K_EINVAL;
  n&=~(size_t)(H_ALIGN-1);h->base=(uintptr_t)arena;h->end=h->base+n;
  h->first=arena;h->first->size=n-H_HEADER;h->first->next=NULL;h->first->free=true;return K_OK;
}
void *k_alloc(struct k_heap *h, size_t n) {
  if (!h || !h->first || !n || n>SIZE_MAX-(H_ALIGN-1)) return NULL;
  n=(n+H_ALIGN-1)&~(size_t)(H_ALIGN-1);
  for (struct k_heap_block *b=h->first;b;b=b->next) {
    if (!b->free || b->size<n) continue;
    if (b->size-n>=H_HEADER+H_ALIGN) {
      struct k_heap_block *tail=(void *)((unsigned char *)b+H_HEADER+n);
      tail->size=b->size-n-H_HEADER;tail->next=b->next;tail->free=true;b->next=tail;b->size=n;
    }
    b->free=false;return (unsigned char *)b+H_HEADER;
  }
  return NULL;
}
int k_free(struct k_heap *h, void *p) {
  if (!h || !p || (uintptr_t)p<h->base+H_HEADER || (uintptr_t)p>=h->end) return K_EINVAL;
  struct k_heap_block *found=NULL;
  for (struct k_heap_block *b=h->first;b;b=b->next) {
    if ((unsigned char *)b+H_HEADER==(unsigned char *)p) { found=b;break; }
  }
  if (!found || found->free) return K_EINVAL;
  found->free=true;
  for (struct k_heap_block *b=h->first;b && b->next;) {
    if (b->free && b->next->free) { b->size+=H_HEADER+b->next->size;b->next=b->next->next; }
    else b=b->next;
  }
  return K_OK;
}
