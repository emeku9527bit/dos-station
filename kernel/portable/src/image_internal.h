/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_IMAGE_INTERNAL_H
#define BSD_IMAGE_INTERNAL_H
#include <bsd/kernel.h>

enum { ELF_X = 1, ELF_W = 2, ELF_R = 4 };
enum { ELF_DOS_OSABI = 0xb5, ELF_DOS_ABI = 1, ELF_DOS_ABI_V2 = 2 };
enum { DT_ELFDOS_SYSCALL_ABI = 0x6000b501 };
/* Owner-table bit, never a HAL mapping flag. The object owns this frame. */
#define K_IMAGE_BORROWED 8u
#define K_IMAGE_OWNER_BITS (K_IMAGE_BORROWED|K_IMAGE_SEALED_CODE)

struct image_segment {
  uint64_t address, offset, filesz, memsz, rounded;
  uint32_t flags;
};

int k_image_load_static(struct k_image *, struct k_pmm *, const struct k_hal *,
                        const void *, size_t, struct k_services *, uint8_t syscall_abi);
int k_image_add_page(struct k_image *,struct k_pmm *,const struct k_hal *,uint64_t,uint32_t);
int k_image_add_alias(struct k_image *,const struct k_hal *,uint64_t address,uint64_t physical,uint32_t flags);
int k_image_remove_page(struct k_image *,struct k_pmm *,const struct k_hal *,size_t);
/* NULL bytes reserves and zeroes the segments for a streamed source. */
int k_image_map_segments(struct k_image *, struct k_pmm *, const struct k_hal *,
                         const unsigned char *, struct k_services *,
                         const struct image_segment *, size_t);
int k_image_map_stack(struct k_image *, struct k_pmm *, const struct k_hal *,
                      struct k_services *, uint64_t entry, uint64_t stack_top);
int k_image_abort(struct k_image *, struct k_pmm *, const struct k_hal *,
                  struct k_services *, int error);

static inline uint16_t elf_u16(const unsigned char *p) {
  return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}
static inline uint32_t elf_u32(const unsigned char *p) {
  return elf_u16(p) | (uint32_t)elf_u16(p+2) << 16;
}
static inline uint64_t elf_u64(const unsigned char *p) {
  return elf_u32(p) | (uint64_t)elf_u32(p+4) << 32;
}

/* The caller has validated the 52-byte ELF32 header. A stripped image
 * may omit sections. Allocated relocations and TLS need dynamic admission. */
static inline int k_elf32_sections(const unsigned char *b, size_t size, bool static_only) {
  uint32_t offset = elf_u32(b + 32);
  uint16_t count = elf_u16(b + 48), strings = elf_u16(b + 50), stride = elf_u16(b + 46);
  if (!offset) return count || strings || (stride && stride != 40) ? K_EINVAL : K_OK;
  if (offset < 52 || offset > size || !count || count >= 0xff00 ||
      stride != 40 || (size_t)count * 40 > size - offset || strings >= count)
    return K_EINVAL;
  if (!static_only) return K_OK;
  for (uint16_t j = 0; j < count; ++j) {
    const unsigned char *header = b + offset + (size_t)j * 40;
    uint32_t type = elf_u32(header + 4), flags = elf_u32(header + 8);
    if ((flags & 0x400u) || type == 6 ||
        ((flags & 2u) && (type == 4 || type == 9 || type == 19)))
      return K_ENOSYS;
  }
  return K_OK;
}
#endif
