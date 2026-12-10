/* SPDX-License-Identifier: BSD-2-Clause */
#include "image_internal.h"
_Static_assert(K_ELF_IMAGE_PAGES<=K_IMAGE_MAX_PAGES,"ELF image ownership");
#include <string.h>

enum {
  ELF32 = 1, EM_386 = 3,
  ET_EXEC = 2, ET_DYN = 3,
  PT_LOAD = 1, PT_DYNAMIC = 2, PT_INTERP = 3, PT_TLS = 7,
  PF_EXEC = 1, PF_WRITE = 2, PF_READ = 4,
  MAX_SEGMENTS = 16, ELF32_LOAD_PAGES = 256
};

static uint16_t u16(const unsigned char *p) { return (uint16_t)p[0] | (uint16_t)p[1] << 8; }
static uint32_t u32(const unsigned char *p) { return (uint32_t)u16(p) | (uint32_t)u16(p + 2) << 16; }

struct segment {
  uint64_t address, offset, filesz, memsz, alignment;
  uint32_t flags;
};

struct region {
  uint64_t base, length, file_offset, file_size;
  size_t prefix;
  uint32_t flags;
};

static struct segment decode_segment(const unsigned char *p)
{
  return (struct segment){u32(p + 8), u32(p + 4), u32(p + 16), u32(p + 20),
                          u32(p + 28), u32(p + 24)};
}

static int plan_region(struct region *r, const struct segment *z,
                       size_t size, uint64_t base, uint64_t limit)
{
  const uint64_t mask = K_PAGE_SIZE - 1;
  size_t prefix = (size_t)(z->address & mask);
  if (!z->memsz || z->filesz > z->memsz || z->offset > size || z->filesz > size - z->offset ||
      z->address < base || z->address >= limit || z->memsz > limit - z->address ||
      (z->flags & ~7u) || !(z->flags & PF_READ) ||
      (z->flags & (PF_WRITE | PF_EXEC)) == (PF_WRITE | PF_EXEC) ||
      (prefix != (z->offset & mask)) ||
      (z->alignment > 1 && ((z->alignment & (z->alignment - 1)) ||
                            ((z->address ^ z->offset) & (z->alignment - 1)))))
    return K_EINVAL;

  uint64_t page = z->address - prefix;
  if (z->memsz > UINT64_MAX - prefix - mask) return K_EINVAL;
  uint64_t length = (prefix + z->memsz + mask) & ~mask;
  if (page < base || length > limit - page) return K_EINVAL;
  uint32_t flags = (z->flags & PF_WRITE ? K_VM_WRITE : 0) |
                   (z->flags & PF_EXEC ? K_VM_EXEC : 0);
  *r = (struct region){page, length, z->offset, z->filesz, prefix, flags};
  return K_OK;
}

int k_image_remove_page(struct k_image *i, struct k_pmm *p, const struct k_hal *h,
                        size_t index)
{
  if (index >= i->page_count) return K_EINVAL;
  struct k_image_page *page = &i->pages[index];
  bool borrowed=(page->flags&K_IMAGE_BORROWED)!=0;
  if (page->flags & K_VM_USER) {
    uint64_t actual;
    int error = h->unmap_page(page->virtual_address, &actual);
    if (error) return i->cleanup_error = error;
    if (actual != page->physical_address) return i->cleanup_error = K_EFAULT;
    page->flags &= K_IMAGE_OWNER_BITS;
  }
  if (page->flags & K_IMAGE_SEALED_CODE) {
    if (!h->code_alias_write) return i->cleanup_error = K_ENOSYS;
    int error=h->code_alias_write(page->physical_address,true);
    if (error) return i->cleanup_error = error;
    page->flags &= ~K_IMAGE_SEALED_CODE;
  }
  if (!borrowed) {
    int error = k_pages_free(p, page->physical_address, 1);
    if (error) return i->cleanup_error = error;
  }
  *page = i->pages[--i->page_count];
  i->pages[i->page_count] = (struct k_image_page){0};
  return K_OK;
}

static int trim_pages(struct k_image *i, struct k_pmm *p, const struct k_hal *h,
                      size_t keep)
{
  while (i->page_count > keep) {
    int error = k_image_remove_page(i, p, h, i->page_count - 1);
    if (error) return error;
  }
  i->cleanup_error = K_OK;
  return K_OK;
}

int k_image_release_range(struct k_image *i, struct k_pmm *p, const struct k_hal *h,
                          uint64_t address, size_t pages)
{
  if (!i || !p || !h || !h->unmap_page || !pages || i->page_count > K_IMAGE_MAX_PAGES ||
      (address & (K_PAGE_SIZE - 1)) || pages > (UINT64_MAX - address) / K_PAGE_SIZE)
    return K_EINVAL;
  if (i->cleanup_error) return i->cleanup_error;
  const uint64_t end = address + (uint64_t)pages * K_PAGE_SIZE;
  size_t found = 0;
  for (size_t index = 0; index < i->page_count; ++index) {
    const struct k_image_page *page = &i->pages[index];
    if (page->virtual_address >= address && page->virtual_address < end) {
      if (!(page->flags & K_VM_USER)) return K_EFAULT;
      ++found;
    }
  }
  if (found != pages) return K_EINVAL;

  /* A swap from the tail moves only a page already checked by this loop. */
  for (size_t index = i->page_count; index; --index) {
    const uint64_t here = i->pages[index - 1].virtual_address;
    if (here < address || here >= end) continue;
    int error = k_image_remove_page(i, p, h, index - 1);
    if (error) return error;
  }
  return K_OK;
}

int k_image_unload(struct k_image *i, struct k_pmm *p, const struct k_hal *h)
{
  if (!i || !p || !h || !h->unmap_page) return K_EINVAL;
  i->entry = 0;
  i->stack = 0;
  i->syscall_abi = 0;
  return trim_pages(i, p, h, 0);
}

static int map_region(struct k_image *i, struct k_pmm *p, const struct k_hal *h,
                      const unsigned char *file, const struct region *r)
{
  size_t remaining = file ? (size_t)r->file_size : 0, prefix = r->prefix;
  const unsigned char *source = remaining ? file + (size_t)r->file_offset : NULL;
  for (uint64_t offset = 0; offset < r->length; offset += K_PAGE_SIZE) {
    uint64_t pa;
    int error = k_pages_alloc(p, 1, &pa);
    if (error) return error;
    uint64_t va = r->base + offset;
    struct k_image_page *page = &i->pages[i->page_count++];
    *page = (struct k_image_page){va, pa, 0};
    unsigned char *memory = h->phys_to_virt(pa);
    if (!memory) return K_EFAULT;
    memset(memory, 0, K_PAGE_SIZE);
    if (remaining) {
      size_t amount = K_PAGE_SIZE - prefix;
      if (amount > remaining) amount = remaining;
      memcpy(memory + prefix, source, amount);
      source += amount;
      remaining -= amount;
    }
    prefix = 0;
    error = h->map_page(va, pa, r->flags | K_VM_USER);
    if (error) return error;
    page->flags = r->flags | K_VM_USER;
  }
  return K_OK;
}

int k_image_map_zero(struct k_image *i, struct k_pmm *p, const struct k_hal *h,
                     uint64_t address, size_t pages, uint32_t flags)
{
  if (!i || !p || !h || !h->phys_to_virt || !h->map_page || !h->unmap_page ||
      flags & ~K_VM_WRITE || !pages ||
      (address & (K_PAGE_SIZE - 1)) || pages > (UINT64_MAX - address) / K_PAGE_SIZE)
    return K_EINVAL;
  if (i->cleanup_error) return i->cleanup_error;
  const size_t previous = i->page_count;
  if (previous > K_IMAGE_MAX_PAGES || pages > K_IMAGE_MAX_PAGES - previous)
    return K_ENOMEM;
  const struct region zero = {.base = address, .length = pages * K_PAGE_SIZE, .flags = flags};
  int error = map_region(i, p, h, NULL, &zero);
  if (!error) return K_OK;
  int cleanup = trim_pages(i, p, h, previous);
  return cleanup ? cleanup : error;
}

int k_image_add_page(struct k_image *i, struct k_pmm *p, const struct k_hal *h,
                     uint64_t address, uint32_t flags)
{
  if (i->page_count == K_IMAGE_MAX_PAGES) return K_ENOMEM;
  const size_t before = i->page_count;
  const struct region page={.base=address,.length=K_PAGE_SIZE,.flags=flags};
  int error=map_region(i,p,h,NULL,&page);
  if (error && i->page_count != before) {
    int rollback=k_image_remove_page(i,p,h,before);
    if (rollback) return rollback;
  }
  return error;
}

int k_image_add_alias(struct k_image *image,const struct k_hal *hal,uint64_t address,
                       uint64_t physical,uint32_t flags)
{
  if (image->page_count>=K_IMAGE_MAX_PAGES) return K_ENOMEM;
  if (flags&~K_VM_WRITE) return K_EINVAL;
  int error=hal->map_page(address,physical,flags|K_VM_USER);
  if (!error)
    image->pages[image->page_count++]=(struct k_image_page){address,physical,flags|K_VM_USER|K_IMAGE_BORROWED};
  return error;
}

int k_image_map_segments(struct k_image *i, struct k_pmm *p, const struct k_hal *h,
                         const unsigned char *bytes, struct k_services *s,
                         const struct image_segment *segments, size_t count)
{
  const size_t span_limit = sizeof(s->spans) / sizeof(s->spans[0]);
  if (s->span_count > span_limit || count > span_limit - s->span_count)
    return K_ENOMEM;
  for (size_t j = 0; j < count; ++j) {
    const struct image_segment *segment = &segments[j];
    if (segment->rounded / K_PAGE_SIZE > K_IMAGE_MAX_PAGES - i->page_count)
      return K_ENOMEM;
    const uint32_t flags = (segment->flags & ELF_W ? K_VM_WRITE : 0) |
                           (segment->flags & ELF_X ? K_VM_EXEC : 0);
    const struct region region = {
      .base = segment->address,
      .length = segment->rounded,
      .file_offset = segment->offset,
      .file_size = segment->filesz,
      .flags = flags,
    };
    const int error = map_region(i, p, h, bytes, &region);
    if (error) return error;
    s->spans[s->span_count++] = (struct k_caller_span){
      region.base, region.length, (flags & K_VM_WRITE) != 0
    };
  }
  return K_OK;
}

int k_image_map_stack(struct k_image *i,struct k_pmm *p,const struct k_hal *h,
                      struct k_services *s,uint64_t entry,uint64_t stack_top) {
  const uint64_t size=K_IMAGE_STACK_PAGES*K_PAGE_SIZE;
  const struct image_segment stack={.address=stack_top-size,.rounded=size,.flags=ELF_R|ELF_W};
  int error=k_image_map_segments(i,p,h,0,s,&stack,1);
  if (error) return error;
  i->entry=entry;i->stack=stack_top;return K_OK;
}

int k_image_abort(struct k_image *i,struct k_pmm *p,const struct k_hal *h,
                  struct k_services *s,int error) {
  int cleanup=k_image_unload(i,p,h);
  s->span_count=0;
  return cleanup ? cleanup:error;
}

int k_image_load_static(struct k_image *i, struct k_pmm *p, const struct k_hal *h,
                        const void *bytes, size_t size, struct k_services *s, uint8_t syscall_abi)
{
  if (!i || i->page_count || !p || !h || !h->map_page || !h->unmap_page ||
      !h->phys_to_virt || !s || !bytes) return K_EINVAL;
  const unsigned char *b = bytes;
  const unsigned ehsize = 52, phsize = 32;
  if (h->elf_machine != EM_386 || size < ehsize ||
      memcmp(b, "\177ELF", 4) || b[4] != ELF32 ||
      b[5] != 1 || b[6] != 1 || b[7] != ELF_DOS_OSABI ||
      (syscall_abi && b[8] != syscall_abi) ||
      (b[8] != ELF_DOS_ABI && !(b[8] == ELF_DOS_ABI_V2 && h->native32_v2)) ||
      u16(b + 18) != EM_386 || u32(b + 20) != 1 ||
      u16(b + 40) != ehsize || u16(b + 42) != phsize)
    return K_EINVAL;
  uint16_t type = u16(b + 16);
  if (type == ET_DYN) return K_ENOSYS;
  if (type != ET_EXEC || u32(b + 36)) return K_EINVAL;
  uint32_t ph = u32(b + 28), entry = u32(b + 24);
  uint16_t count = u16(b + 44);
  if (!count || count > MAX_SEGMENTS || ph < ehsize || ph > size ||
      (size_t)count * phsize > size - ph || h->vm_size < 16 * K_PAGE_SIZE ||
      h->vm_base > UINT64_MAX - h->vm_size)
    return K_EINVAL;
  uint64_t top = h->vm_base + h->vm_size;
  if (top > UINT32_MAX || ((h->vm_base | top) & (K_PAGE_SIZE - 1))) return K_EINVAL;
  int sections = k_elf32_sections(b, size, true);
  if (sections) return sections;

  struct region regions[MAX_SEGMENTS + 1];
  size_t n = 0, total = 0;
  const size_t load_pages = b[8] == ELF_DOS_ABI_V2 ? K_ELF_LOAD_PAGES : ELF32_LOAD_PAGES;
  bool executable = false, too_many_pages = false;
  const uint64_t stack = top - K_IMAGE_STACK_PAGES * K_PAGE_SIZE;
  const uint64_t limit = stack - K_PAGE_SIZE;
  for (uint16_t j = 0; j < count; ++j) {
    const unsigned char *q = b + (size_t)ph + (size_t)j * phsize;
    uint32_t kind = u32(q);
    if (kind == PT_DYNAMIC || kind == PT_INTERP || kind == PT_TLS ||
        (kind == 0x6474e551u && (u32(q + 24) & PF_EXEC)))
      return K_ENOSYS;
    if (kind != PT_LOAD) continue;
    struct segment z = decode_segment(q);
    struct region *r = &regions[n];
    int error = plan_region(r, &z, size, h->vm_base, limit);
    if (error) return error;
    for (size_t k = 0; k < n; ++k) {
      const struct region *previous = &regions[k];
      if (r->base < previous->base + previous->length && previous->base < r->base + r->length)
        return K_EINVAL;
    }
    uint64_t pages = r->length / K_PAGE_SIZE;
    if (pages > load_pages - total) {
      too_many_pages = true;
    } else {
      total += (size_t)pages;
    }
    if ((z.flags & PF_EXEC) && entry >= z.address && entry - z.address < z.memsz)
      executable = true;
    ++n;
  }
  if (!executable) return K_EINVAL;
  if (too_many_pages) return K_ENOMEM;

  regions[n++] = (struct region){.base = stack, .length = K_IMAGE_STACK_PAGES * K_PAGE_SIZE, .flags = K_VM_WRITE};
  for (size_t j = 0; j < n; ++j) {
    int error = map_region(i, p, h, b, &regions[j]);
    if (error) {
      /* The original error and the cleanup status are independently available. */
      k_image_unload(i, p, h);
      return error;
    }
  }
  for (size_t j = 0; j < n; ++j)
    s->spans[j] = (struct k_caller_span){regions[j].base, regions[j].length,
                                       (regions[j].flags & K_VM_WRITE) != 0};
  s->span_count = n;
  i->entry = entry;
  i->stack = top;
  i->syscall_abi = b[8];
  return K_OK;
}

int k_image_load(struct k_image *i, struct k_pmm *p, const struct k_hal *h,
                 const void *bytes, size_t size, struct k_services *s)
{
  return k_image_load_static(i,p,h,bytes,size,s,0);
}
