/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_ELF_LAUNCH_H
#define BSD_ELF_LAUNCH_H
#include <bsd/kernel.h>

#define K_ELF_MAX_DIRECT_LIBRARIES 4u
#define K_ELF_MAX_LIBRARIES 8u
#define K_ELF_MAX_DEPTH 4u
#define K_ELF_FILE_LIMIT (1024u * 1024u)
#define K_ELF_STAGING_LIMIT (2u * K_ELF_FILE_LIMIT)
#define K_ELF_SONAME_SIZE 13u

struct k_elf_file {
  const unsigned char *data;
  size_t size;
  uint64_t allocation;
};
struct k_elf_source {
  void *context;
  /* Reject files exceeding max_bytes before staging. Success transfers file ownership. */
  int (*read)(void *context, const char *name, size_t max_bytes, struct k_elf_file *file);
  void (*release)(void *, const struct k_elf_file *);
};
struct k_elf_link_error {
  char importer[K_ELF_SONAME_SIZE];
  char libraries[K_ELF_MAX_DIRECT_LIBRARIES][K_ELF_SONAME_SIZE];
};

int k_image_load_from_disk(struct k_image *, struct k_pmm *, const struct k_hal *,
                           const struct k_elf_file *, struct k_services *,
                           const struct k_elf_source *, struct k_elf_link_error *);
#endif
