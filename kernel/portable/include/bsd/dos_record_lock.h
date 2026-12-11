/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_DOS_RECORD_LOCK_H
#define BSD_DOS_RECORD_LOCK_H
#include <bsd/storage.h>

/* One table per DOS sharing domain. The caller serializes access and
 * supplies a stable PSP owner and live FAT file reference. */
#define BSD_DOS_RECORD_LOCKS 32u
struct bsd_dos_record_lock {
    const void *owner;
    struct k_fat_ref file;
    uint32_t first, last;
};

struct bsd_dos_lock_table {
    struct bsd_dos_record_lock entries[BSD_DOS_RECORD_LOCKS];
};

static inline bool bsd_dos_same_file(const struct k_fat_ref *a, const struct k_fat_ref *b)
{
    return a->volume == b->volume && a->mount_generation == b->mount_generation &&
           a->slot == b->slot && a->generation == b->generation;
}

static inline void bsd_dos_release_locks(struct bsd_dos_lock_table *table, const void *owner,
                                         const struct k_fat_ref *file)
{
    for (unsigned i = 0; i < BSD_DOS_RECORD_LOCKS; ++i) {
        struct bsd_dos_record_lock *lock = &table->entries[i];
        if (lock->owner == owner && (!file || bsd_dos_same_file(&lock->file, file)))
            lock->owner = NULL;
    }
}

static inline bool bsd_dos_io_locked(const struct bsd_dos_lock_table *table, const void *owner,
                                     const struct k_fat_ref *file, uint32_t first, uint32_t length)
{
    if (!length) return false;
    uint64_t last = (uint64_t)first + length - 1;
    for (unsigned i = 0; i < BSD_DOS_RECORD_LOCKS; ++i) {
        const struct bsd_dos_record_lock *lock = &table->entries[i];
        if (lock->owner && lock->owner != owner && bsd_dos_same_file(&lock->file, file) &&
            first <= lock->last && lock->first <= last) return true;
    }
    return false;
}

static inline bool bsd_dos_lock_range_valid(uint32_t first, uint32_t length)
{
    return length && length - 1 <= UINT32_MAX - first;
}

/* Return the DOS error reported in AX, or zero. Both endpoints are inclusive. */
static inline uint16_t bsd_dos_change_lock(struct bsd_dos_lock_table *table, const void *owner,
                                           const struct k_fat_ref *file, uint32_t first,
                                           uint32_t length, bool unlock)
{
    if (!bsd_dos_lock_range_valid(first, length)) return 33;
    uint32_t last = first + (length - 1);
    struct bsd_dos_record_lock *free_entry = NULL;
    for (unsigned i = 0; i < BSD_DOS_RECORD_LOCKS; ++i) {
        struct bsd_dos_record_lock *lock = &table->entries[i];
        if (!lock->owner) {
            free_entry = lock;
        } else if (bsd_dos_same_file(&lock->file, file)) {
            if (!unlock && first <= lock->last && lock->first <= last) return 33;
            if (unlock && lock->owner == owner && lock->first == first && lock->last == last) {
                lock->owner = NULL;
                return 0;
            }
        }
    }
    if (unlock) return 33;
    if (!free_entry) return 36;
    *free_entry = (struct bsd_dos_record_lock){owner, *file, first, last};
    return 0;
}
#endif
