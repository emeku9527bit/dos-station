/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_FAT_REPLACE_H
#define BSD_FAT_REPLACE_H
#include <bsd/storage.h>

#define K_FAT_REDO_BODY_LBA 3u
#define K_FAT_REDO_PACKED_SECTORS 4u
#define K_FAT_REDO_WIDE_SECTORS 35u
#define K_FAT_REPLACE_CHUNK_MAX 4096u
/* Keep both on-disk tags one byte wide. Unknown tags are invalid on
 * volumes whose OEM field starts with BSDJRNL. */
static inline unsigned k_fat_journal_version(unsigned char tag) {
  if (tag=='A') return K_FAT_JOURNAL_GEOMETRY;
  return tag>='1' && tag<='9' ? tag-'0':0;
}

enum k_replace_operation { K_REPLACE_BEGIN, K_REPLACE_APPEND, K_REPLACE_COMMIT, K_REPLACE_ABORT };

/* The owner zero-initializes this object and keeps it alive until commit or
 * abort. Pending clusters stay free in the published FAT. Other writers are
 * excluded, but readers can still use the old file. */
struct k_fat_replace_stream {
  struct k_fat *volume;
  uint32_t size, received, crc;
  unsigned char sector[512];
};

int k_fat_replace_begin(struct k_fat *, struct k_fat_replace_stream *, const char *, size_t);
int k_fat_replace_append(struct k_fat_replace_stream *, uint32_t offset, const void *, size_t);
int k_fat_replace_commit(struct k_fat_replace_stream *);
int k_fat_replace_abort(struct k_fat_replace_stream *);
#endif
