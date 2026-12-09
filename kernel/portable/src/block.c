/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/storage.h>
#include <string.h>
static int range(struct k_block *b,uint64_t lba,uint32_t n,const void *p) {
  if (!b || !b->read || !b->sectors ||
      (b->read_only ? (b->write || b->flush) : (!b->write || !b->flush))) return K_ENODEV;
  if (!p || !n || n>K_BLOCK_MAX) return K_EINVAL;
  if (lba>=b->sectors || n>b->sectors-lba) return K_ERANGE;
  return 0;
}
int k_block_read_into(struct k_block *b,uint64_t lba,uint32_t n,void *p,size_t capacity) {
  int e=range(b,lba,n,p);if (e) return e;
  if (n>capacity/512) return K_ERANGE;
  return b->read(b->context,lba,n,p);
}
int k_block_read(struct k_block *b,uint64_t lba,uint32_t n,void *p) {
  /* Original interface: the caller supplies n complete sectors. */
  return k_block_read_into(b,lba,n,p,SIZE_MAX);
}
int k_block_write(struct k_block *b,uint64_t lba,uint32_t n,const void *p) {
  int e=range(b,lba,n,p);return e ? e:b->read_only ? K_EROFS:b->write(b->context,lba,n,p);
}
int k_block_flush(struct k_block *b) {
  if (b && b->read_only) return K_EROFS;
  return !b || !b->flush ? K_ENODEV:b->flush(b->context);
}

static int boot_volume_read(void *data, uint64_t lba, uint32_t count, void *out) {
  memcpy(out, (const unsigned char *)data + (size_t)lba * 512, (size_t)count * 512);
  return K_OK;
}

static int boot_volume_write(void *data, uint64_t lba, uint32_t count, const void *in) {
  memcpy((unsigned char *)data + (size_t)lba * 512, in, (size_t)count * 512);
  return K_OK;
}

static int boot_volume_flush(void *data) {
  (void)data;
  return K_OK;
}

bool k_block_is_boot_volume(const struct k_block *block) {
  return block && block->read == boot_volume_read && block->write == boot_volume_write &&
         block->flush == boot_volume_flush;
}

int k_boot_volume_init(struct k_block *block, void *data, size_t bytes) {
  if (!block || !data || !bytes || bytes > K_BOOT_VOLUME_MAX || bytes % 512)
    return K_EINVAL;
  *block = (struct k_block){
    .context = data, .sectors = bytes / 512, .read = boot_volume_read,
    .write = boot_volume_write, .flush = boot_volume_flush,
  };
  return K_OK;
}
