/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_STORAGE_H
#define BSD_STORAGE_H
#include <bsd/kernel.h>
#include <bsd/fat_time.h>
#define K_EIO (-5)
#define K_ENODEV (-19)
#define K_ENOSPC (-28)
#define K_EEXIST (-17)
#define K_EROFS (-30)
#define K_ENOTEMPTY (-39)
#define K_ESTALE (-116)
#define K_EUNCERTAIN (-117)
#define K_EJOURNAL (-118)
#define K_FAT_REPLACE_MAX 4096u
#define K_FAT_REPLACE_V3_MAX (8u*64u*512u)
#define K_FAT_REPLACE_V4_MAX (1024u*1024u)
#define K_FAT_REPLACE_V5_MAX (2u*1024u*1024u)
#define K_FAT_REDO_MAX_LINKS 4096u
#define K_FAT_REPLACE_V6_MAX (K_FAT_REDO_MAX_LINKS*512u)
#define K_FAT_REPLACE_V7_MAX (4u*1024u*1024u)
#define K_FAT_REPLACE_V8_MAX (8u*1024u*1024u)
#define K_FAT_REPLACE_V9_MAX (16u*1024u*1024u)
#define K_FAT_MAX_CLUSTER_SECTORS 64u
#define K_FAT_REPLACE_GEOMETRY_MAX (K_FAT_REDO_MAX_LINKS*K_FAT_MAX_CLUSTER_SECTORS*512u)
#define K_FAT_JOURNAL_GEOMETRY 10u
#define K_FAT_MAX_SECTORS 256u
#define K_FAT_LABEL_BYTES 11u
#define K_FAT_FS_TYPE_BYTES 8u
#define K_FAT_BOOT_ID_BYTES (4u + K_FAT_LABEL_BYTES + K_FAT_FS_TYPE_BYTES)
#define K_BLOCK_MAX 128u
#define K_FAT_ROOT_MAX 512u
struct k_block {
  void *context;
  uint64_t sectors;
  int (*read)(void *,uint64_t,uint32_t,void *);
  int (*write)(void *,uint64_t,uint32_t,const void *);
  int (*flush)(void *);
  bool read_only; /* read required, write/flush absent on a read-only device */
};
int k_block_read(struct k_block *,uint64_t,uint32_t,void *);
int k_block_read_into(struct k_block *,uint64_t,uint32_t,void *,size_t);
int k_block_write(struct k_block *,uint64_t,uint32_t,const void *);
int k_block_flush(struct k_block *);
#define K_BOOT_VOLUME_MAX (16u * 1024u * 1024u)
#define K_BOOT_PUBLISH_MAX (16u * 1024u)
/* The backing bytes belong to the caller for the lifetime of the mount.
 * Flush completes writes in RAM. Persistence requires a separate disk. */
int k_boot_volume_init(struct k_block *, void *, size_t);
bool k_block_is_boot_volume(const struct k_block *);
struct k_mbr_partition {
  uint32_t start_lba, sectors;
  unsigned char type;
};
/* Select a primary data partition by its zero-based MBR slot. Validate
 * the complete table before returning a range. Output is set on success. */
int k_mbr_partition_at(struct k_block *,unsigned,struct k_mbr_partition *);
/* Select a zero-based logical partition in the specified primary extended
 * slot. Validate the entire EBR chain before publishing the device range. */
int k_mbr_logical_at(struct k_block *,unsigned,unsigned,struct k_mbr_partition *);
struct k_gpt_partition {
  uint64_t start_lba, sectors, attributes;
  unsigned char type_guid[16], unique_guid[16];
};
/* Select a zero-based entry on a stable 512-byte GPT disk. Both GPT copies
 * must agree. The reader never writes, and sets the output on success only. */
int k_gpt_partition_at(struct k_block *,unsigned,struct k_gpt_partition *);
typedef int (*k_root_file_sink)(void *,const unsigned char *,size_t);
/* Validate a selected FAT32 volume and root directory chain. Reject an
 * occupied prepared journal with K_EJOURNAL before publishing a mount. */
int k_fat32_check_volume_at(struct k_block *,uint64_t start_lba,uint64_t sectors);
/* Stream one 8.3 root file on a stable, 512-byte-sector FAT32 volume at
 * device LBA zero. Set the output size only on complete success. */
int k_fat32_read_root(struct k_block *,const char *,k_root_file_sink,void *,uint64_t *);
/* A caller-provided device range containing a FAT32 volume. Its BPB must
 * record the specified starting LBA. Partition discovery is the caller's. */
int k_fat32_read_root_at(struct k_block *,uint64_t start_lba,uint64_t sectors,
                        const char *,k_root_file_sink,void *,uint64_t *);
/* Resolve a rooted UTF-8 path of up to 259 UTF-16 units, then stream the
 * file. DOS aliases fold ASCII. Verified VFAT names use simple uppercase.
 * The caller keeps the volume stable. Size is set only on success. */
int k_fat32_read_path_at(struct k_block *,uint64_t start_lba,uint64_t sectors,
                        const char *,k_root_file_sink,void *,uint64_t *);
enum k_read_volume_format { K_READ_FAT32, K_READ_EXFAT };
struct k_exfat_upcase;
struct k_exfat_aliases;
struct k_read_volume {
  struct k_block *block;
  uint64_t start_lba, sectors, generation;
  enum k_read_volume_format format;
};
struct k_read_file {
  struct k_read_volume *volume;
  uint64_t generation, size, initialized, record_lba;
  uint32_t first_cluster;
  uint16_t record_offset;
  bool contiguous;
};
/* Initialize the mount workspace to zero. The owner serializes these
 * operations and keeps the workspace address and selected media stable.
 * A device read error retires the mount and all of its file references.
 * A sink error leaves the mount active. */
int k_read_volume_mount(struct k_read_volume *,struct k_block *,enum k_read_volume_format,
                        uint64_t start_lba,uint64_t sectors,struct k_exfat_upcase *);
/* Resolve and validate the file once. exFAT borrows the name workspace
 * only for lookup. Publish the reference on success. */
int k_read_volume_open(struct k_read_volume *,const char *,struct k_exfat_upcase *,
                       struct k_exfat_aliases *,struct k_read_file *);
/* Allocate and release the exFAT name workspace with the supplied PMM. */
int k_read_volume_open_pmm(struct k_read_volume *,const char *,struct k_pmm *,
                           const struct k_hal *,struct k_read_file *);
enum { K_READ_ROOT_END = 1 };
/* Return the indexed visible root alias or K_READ_ROOT_END at exhaustion. */
int k_read_volume_list_root_pmm(struct k_read_volume *,uint32_t index,char name[13],
                                struct k_pmm *,const struct k_hal *);
int k_read_file_check_live(const struct k_read_file *);
/* Read the retained file from offset, clamped to EOF. A successful prefix
 * may reach the sink before a device error. A stale reference fails before
 * calling the device or sink, including for zero-byte reads. */
int k_read_file_stream_at(const struct k_read_file *,uint64_t offset,uint64_t length,
                          k_root_file_sink,void *);
/* Copy a range into a kernel buffer and report the confirmed prefix. */
int k_read_file_read_at(const struct k_read_file *,uint64_t offset,void *,size_t,size_t *received);
int k_read_volume_read(struct k_read_volume *,const char *,struct k_exfat_upcase *,
                       k_root_file_sink,void *,uint64_t *);
int k_read_volume_read_alias(struct k_read_volume *,const char *,struct k_exfat_upcase *,
                             struct k_exfat_aliases *,k_root_file_sink,void *,uint64_t *);
int k_read_volume_unmount(struct k_read_volume *);

struct k_fat32_replace_plan {
  uint64_t target_lba, header_lba, payload_lba;
  uint32_t volume_serial, bytes;
};
/* Read-only admission for replacing a complete file of 1 to 512 bytes
 * on a prepared volume. The caller owns the device and keeps it stable.
 * The output is set only after successful validation. */
int k_fat32_plan_replace_at(struct k_block *,uint64_t start_lba,uint64_t sectors,
                           const char *,struct k_fat32_replace_plan *);
struct k_fat32_growth_plan {
  uint64_t start_lba, entry_lba, journal_lba;
  uint32_t first_cluster, clusters, sectors_per_cluster;
  uint32_t old_first_cluster, old_bytes, volume_serial;
  uint16_t entry_offset;
};
/* Plan a fresh contiguous allocation for growing an existing file.
 * A fragmented original can use up to 42 clusters. Success identifies a
 * free run and the directory record. This call only reads and makes no
 * reservation. The caller holds exclusive access to stable media. */
int k_fat32_plan_growth_at(struct k_block *,uint64_t start_lba,uint64_t sectors,
                           const char *,uint32_t new_bytes,struct k_fat32_growth_plan *);
/* With atomic 512-byte writes, flush and exclusive ownership, stage a
 * larger full file and commit its FAT and directory metadata. After
 * K_EUNCERTAIN recover the prepared volume before exposing it. */
int k_fat32_grow_file_at(struct k_block *,uint64_t start_lba,uint64_t sectors,
                         const char *,const unsigned char *,uint32_t new_bytes);
/* Replace an existing prepared file at any size. An empty result releases
 * its chain. A fragmented original can use up to 42 clusters. */
int k_fat32_replace_prepared_at(struct k_block *,uint64_t start_lba,uint64_t sectors,
                                const char *,const unsigned char *,uint32_t new_bytes);
/* Publish a new 8.3 file in a vacant root directory slot. The same
 * prepared-media and exclusive ownership rules apply as for growth. */
int k_fat32_create_prepared_at(struct k_block *,uint64_t start_lba,uint64_t sectors,
                               const char *,const unsigned char *,uint32_t bytes);
int k_fat32_recover_growth_at(struct k_block *,uint64_t start_lba,uint64_t sectors);
/* Replace the whole file at its existing length and replay a pending
 * fixed-size or growth transaction before exposing the volume. These
 * prepared writes use ASCII paths and require atomic 512-byte writes,
 * working flush and exclusive ownership. */
int k_fat32_replace_file_at(struct k_block *,uint64_t start_lba,uint64_t sectors,
                            const char *,const unsigned char *,size_t);
int k_fat32_recover_at(struct k_block *,uint64_t start_lba,uint64_t sectors);
struct k_fat_replace_stream;

/* Supervisor-only read cursor. Zero-initialize at a stable address, then
 * close after the last read or error. An open cursor owns the volume lock;
 * reading or closing it from a recursively called block callback is busy. */
struct k_fat_reader {
  struct k_fat *volume;
  uint32_t size, offset, cluster, within;
  bool reading;
};

/* Private replacement workspace. Mount and the volume's single writer
 * share it. Readers use only the published FAT and root. */
struct replace_record {
  uint16_t index, old_end, state, clusters[2][K_FAT_REDO_MAX_LINKS];
  unsigned count[2];
  uint32_t root_crc, fat_crc[K_FAT_MAX_SECTORS];
  union {
    uint32_t data_crc[8];
    uint32_t stream_crc;
  };
  unsigned char before[32], after[32];
};

/* Directory-enabled read-only mounts use the writer workspace as an index. */
#define K_FAT_SUBDIR_SECTORS 16u
struct k_fat_child {
  uint16_t parent;
  unsigned char entry[32];
};
struct k_fat_directory_cache {
  struct k_fat_child entries[K_FAT_SUBDIR_SECTORS*16u];
};
/* One foreground owner serializes each volume across its block callbacks.
 * Block I/O callbacks complete synchronously, keeping their buffers valid
 * throughout the call. IRQ handlers do not call volume operations. */
struct k_fat {
  struct k_block *block;
  struct k_fat_replace_stream *stream;
  struct k_fat_reader *reader;
  uint32_t total,clusters,data_sector,root_sector,fat_sector;
  uint16_t fat_sectors,root_entries;
  uint8_t copies,spc,journal_version;
  bool mounted,busy,recovered,readonly_dirs;
  uint16_t child_count, directory_sectors;
  struct k_fat_directory_cache *dir_cache;
  uint32_t boot_crc;
  uint64_t mount_generation,directory_generation;
  unsigned char boot_label[K_FAT_LABEL_BYTES];
  /* Raw FAT16 extended BPB fields from a boot sector with signature 29h. */
  unsigned char boot_id[K_FAT_BOOT_ID_BYTES];
  bool boot_id_valid;
  uint32_t slot_generation[K_FAT_ROOT_MAX];
  unsigned char fat[K_FAT_MAX_SECTORS*512u],root[16384],seen[8192],scratch[512];
  union {
    struct replace_record redo;
    struct k_fat_directory_cache inline_dirs;
  };
};
struct k_fat_ref {
  uint32_t slot,generation;
  const struct k_fat *volume;
  uint64_t mount_generation;
};
struct k_fat_dirent {
  struct k_fat_ref reference;
  uint32_t attributes,size,name_bytes;
  uint16_t write_time,write_date;
  unsigned char short_key[11];
  char name[13];
};
enum k_fat_dir_mode { K_FAT_DIR_NATIVE, K_FAT_DIR_DOS, K_FAT_DIR_LABEL };
struct k_fat_volume_info {
  uint64_t total_bytes,free_bytes,data_bytes,mount_generation;
  uint32_t first_root_sector,first_data_sector;
  uint16_t sectors_per_cluster,cluster_count,free_clusters;
  uint16_t reserved_sectors,root_entries,sectors_per_fat;
  uint8_t media_descriptor,fat_copies;
  unsigned label_bytes;
  char label[K_FAT_LABEL_BYTES];
  unsigned char boot_id[K_FAT_BOOT_ID_BYTES];
  bool boot_id_valid;
};
struct k_fat_info {
  uint64_t size,allocated,generation;
  uint32_t index,attributes;
  uint16_t dos_modified_date,dos_modified_time;
  struct k_fat_time created,modified,accessed;
};
/* Initialize the volume workspace once at a stable address. Mount and
 * unmount retain its generation history across changes of medium. */
int k_fat_mount(struct k_fat *,struct k_block *);
/* DOS-003/FS-003: atomic serial update on a writable BSDJRNL2 volume.
 * The expected serial and mount generation are rechecked under its lock. */
int k_fat_set_serial(struct k_fat *,uint64_t generation,uint32_t expected,uint32_t serial);
/* Mount only a writable BSDJRNL2 volume. Ordinary FAT16 is refused. */
int k_fat_mount_journal2(struct k_fat *,struct k_block *);
/* The caller retains this cache separately from the redo workspace until unmount. */
int k_fat_mount_journal2_dirs(struct k_fat *,struct k_block *,struct k_fat_directory_cache *);
/* Admit one level of validated subdirectories on a read-only block device. */
int k_fat_mount_readonly_dirs(struct k_fat *,struct k_block *);
int k_fat_create(struct k_fat *,const char *);
int k_fat_create_prepared(struct k_fat *,const char *,uint8_t attributes,struct k_fat_ref *);
int k_fat_create_prepared_with_verify(struct k_fat *,const char *,uint8_t attributes,struct k_fat_ref *,bool verify);
int k_fat_read(struct k_fat *,const char *,uint32_t,void *,size_t,size_t *);
int k_fat_read_ref(struct k_fat *,const struct k_fat_ref *,uint32_t,void *,size_t,size_t *);
int k_fat_reader_open(struct k_fat *,const char *,struct k_fat_reader *);
int k_fat_reader_open_ref(struct k_fat *,const struct k_fat_ref *,struct k_fat_reader *);
int k_fat_reader_read(struct k_fat_reader *,void *,size_t,size_t *);
int k_fat_reader_close(struct k_fat_reader *);
/* A zero-length replacement is supported on prepared BSDJRNL2 only. */
int k_fat_copy(struct k_fat *,const char *source,const char *destination,bool verify,uint32_t *checksum);
int k_fat_replace(struct k_fat *,const char *,const void *,size_t);
int k_fat_publish_new(struct k_fat *,const char *,const void *,size_t);
/* Replace an existing file on BSDJRNL2, retaining its reference. */
int k_fat_replace_ref(struct k_fat *,const struct k_fat_ref *,const void *,size_t);
/* Report a staging I/O fault before any attempt to publish the redo anchor. */
int k_fat_replace_ref_with_status(struct k_fat *,const struct k_fat_ref *,const void *,size_t,
                                  bool verify,bool *staging_fault);
size_t k_fat_replace_limit(const struct k_fat *);
int k_fat_write(struct k_fat *,const char *,uint32_t,const void *,size_t);
int k_fat_truncate(struct k_fat *,const char *,uint32_t);
int k_fat_unlink(struct k_fat *,const char *);
int k_fat_unlink_prepared(struct k_fat *,const char *);
int k_fat_unlink_prepared_with_verify(struct k_fat *,const char *,bool verify);
int k_fat_rename_prepared(struct k_fat *,const char *,const char *);
int k_fat_rename_prepared_with_verify(struct k_fat *,const char *,const char *,bool verify);
int k_fat_flush(struct k_fat *);
int k_fat_unmount(struct k_fat *);
int k_fat_stat(struct k_fat *,const char *,uint32_t *);
int k_fat_stat_open_ref(struct k_fat *,const char *,uint32_t *,bool writing,struct k_fat_ref *);
int k_fat_stat_info(struct k_fat *,const char *,struct k_fat_info *);
int k_fat_stat_ref(struct k_fat *,const struct k_fat_ref *,struct k_fat_info *);
/* Copy the DOS key and metadata from the same live directory entry under the mount lock. */
int k_fat_stat_ref_named(struct k_fat *,const struct k_fat_ref *,struct k_fat_info *,unsigned char key[11]);
struct k_fat_time k_fat_time_from_dos(uint16_t date,uint16_t time);
int k_fat_attrs_set_prepared(struct k_fat *,const struct k_fat_ref *,uint32_t mask,uint32_t value);
int k_fat_attrs_set_prepared_with_verify(struct k_fat *,const struct k_fat_ref *,uint32_t mask,uint32_t value,bool verify);
/* Ordered creation, modification and access times. Invalid entries must be zero. */
int k_fat_times_set_prepared(struct k_fat *,const struct k_fat_ref *,const struct k_fat_time[3]);
int k_fat_times_set_prepared_with_verify(struct k_fat *,const struct k_fat_ref *,const struct k_fat_time[3],bool verify);
int k_fat_list_size(struct k_fat *,uint32_t,char[13],uint32_t *);
int k_fat_stat_open(struct k_fat *,const char *,uint32_t *,bool);
int k_fat_list(struct k_fat *,uint32_t,char[13]);
/* A directory ID is zero for the root or the first-level directory's root slot plus one. */
int k_fat_dir_lookup(struct k_fat *,const char *,uint16_t *directory);
int k_fat_mkdir_root(struct k_fat *,const char *);
int k_fat_mkdir_root_with_verify(struct k_fat *,const char *,bool verify);
int k_fat_rmdir_root(struct k_fat *,const char *);
int k_fat_rmdir_root_with_verify(struct k_fat *,const char *,bool verify);
int k_fat_dir_next(struct k_fat *,uint64_t generation,uint16_t directory,uint32_t *cursor,
                   enum k_fat_dir_mode,struct k_fat_dirent *);
int k_fat_dir_next_entry(struct k_fat *,uint64_t generation,uint16_t directory,uint32_t *cursor,
                         enum k_fat_dir_mode,struct k_fat_dirent *,unsigned char entry[32]);
int k_fat_volume_info(struct k_fat *,struct k_fat_volume_info *);
#endif
