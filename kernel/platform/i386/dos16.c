/* SPDX-License-Identifier: BSD-2-Clause */
#include "dos16.h"
#include "dos_mz.h"
#include "launch.h"
#include "fpu.h"
#include "pit.h"
#include "shell_serial.h"
#include "vm32.h"
#include "../x86/cpuid32.h"
#ifdef K32_DOS16
#include <bsd/storage.h>
#endif
#include <string.h>

enum { GUEST_SEGMENT = 0x5000, CHILD_SEGMENT = 0x6000,
       SEGMENT_BYTES = 0x10000, GUEST_PAGES = SEGMENT_BYTES / K_PAGE_SIZE,
       PRESENT = 1, WRITABLE = 2, USER = 4, CARRY = 1, CR4_VME = 1, DOS_TEXT_LIMIT = 4096,
       PSP_JFT = 0x18, DOS_JFT_SIZE = 20, DOS_FIRST_FILE = 5,
       PSP_FCBS = 0x5c, DOS_FCB_BYTES = 16, EXEC_PARAMS_BYTES = 14, DOS_PATH_BYTES = 64 };

struct vm86_frame {
    struct k32_user_frame outer;
    uint32_t es, ds, fs, gs;
};
_Static_assert(sizeof(struct vm86_frame) == 92, "virtual-8086 frame");

#ifdef K32_DOS16
enum { DOS_READ_ONLY, DOS_WRITE_ONLY, DOS_READ_WRITE };
enum { DOS_FAIL_IF_PRESENT, DOS_OPEN_EXISTING, DOS_TRUNCATE_EXISTING, DOS_CREATE_MISSING = 0x10 };
enum { CHILD_ENV_SEGMENT = CHILD_SEGMENT + SEGMENT_BYTES / 16,
       PSP_ENV_SEGMENT = 0x2c, EXEC_ENV_LIMIT = 4096, DOS_LOCK_LIMIT = 32 };
enum { JFT_SEGMENT = CHILD_ENV_SEGMENT + 2 * K_PAGE_SIZE / 16,
       DOS_JFT_MAX = 64, DOS_FILE_SLOTS = DOS_JFT_MAX - DOS_FIRST_FILE };

struct exec_environment {
    const unsigned char *source;
    size_t length;
};

struct dos_file {
    struct k_fat_ref reference;
    uint32_t position, size;
    unsigned references;
    uint8_t access;
};

struct dos_record_lock {
    const struct dos_process *owner;
    struct k_fat_ref reference;
    uint32_t first, last;
};

#ifdef K32_FAT16_JOURNAL
/* The foreground monitor services one DOS call at a time. */
static unsigned char dos_file_stage[K_FAT_REPLACE_MAX];
#endif
#endif

struct dos_process {
    uint64_t physical;
    unsigned char *bytes;
    uint16_t segment, dta_segment, dta_offset;
    uint8_t status, drive;
    bool verify, break_check;
    bool mz;
    unsigned pages;
#ifdef K32_DOS16
    uint16_t child_status;
    uint64_t env_physical;
    unsigned char *environment;
    unsigned env_pages;
    uint64_t jft_physical;
    unsigned char *jft;
    unsigned jft_count;
    struct dos_file *handles[DOS_FILE_SLOTS];
#endif
};

static struct {
    uintptr_t stack_top;
    struct dos_process parent, *process;
    void (*write)(const char *, size_t);
    struct k32_launch_result *result;
    uint32_t budget, irqs;
    bool active;
    enum { DOS_KEY_NONE, DOS_KEY_PLAIN, DOS_KEY_ECHO } key;
    struct vm86_frame input_frame;
#ifdef K32_DOS16
    struct k_fat *volume;
    struct k_pmm *pmm;
    const struct k_hal *hal;
    uint32_t root, *table;
    struct dos_process child;
    struct vm86_frame parent_frame;
    struct k32_fp_context parent_fp;
    struct dos_file files[2 * DOS_FILE_SLOTS];
    char cwd[13];
    struct dos_record_lock locks[DOS_LOCK_LIMIT];
#endif
} vm86;

extern void k32_enter_vm86(uint32_t segment);
extern void k32_resume_user(const struct k32_user_frame *frame);

static void set_word(uint32_t *reg, uint16_t value)
{
    *reg = (*reg & 0xffff0000u) | value;
}

static void dos_error(struct k32_frame *frame, uint16_t code)
{
    set_word(&frame->eax, code);
    frame->eflags |= CARRY;
}

static void set_byte(uint32_t *reg, uint8_t value)
{
    *reg = (*reg & 0xffffff00u) | value;
}

static unsigned char *dos_bytes(uint32_t segment, uint16_t offset, size_t *limit)
{
    uint32_t linear = ((segment & 0xffff) << 4) + offset;
    const struct dos_process *process = vm86.process;
    uint32_t base = (uint32_t)process->segment << 4;
    size_t size = process->pages * K_PAGE_SIZE;
    unsigned char *bytes = process->bytes;
#ifdef K32_DOS16
    if (process->jft && linear >= (JFT_SEGMENT << 4)) {
        base = JFT_SEGMENT << 4;
        size = process->jft_count;
        bytes = process->jft;
    } else if (process->env_pages && linear >= (CHILD_ENV_SEGMENT << 4)) {
        base = CHILD_ENV_SEGMENT << 4;
        size = process->env_pages * K_PAGE_SIZE;
        bytes = process->environment;
    }
#endif
    *limit = 0;
    if (linear < base || linear >= base + size) return NULL;
    uint32_t start = linear - base;
    *limit = size - start;
    size_t segment_left = SEGMENT_BYTES - (size_t)offset;
    if (*limit > segment_left) *limit = segment_left;
    return bytes + start;
}

static void select_directory(uint32_t root)
{
    __asm__ volatile("movl %0, %%cr3" :: "r"(root) : "memory");
}

static unsigned guest_page(uint16_t segment)
{
    return ((unsigned)segment << 4) / K_PAGE_SIZE;
}

static void map_guest_pages(uint32_t *table, uint16_t segment, uint32_t physical,
                            unsigned pages, bool present)
{
    unsigned start = guest_page(segment);
    for (unsigned i = 0; i < pages; ++i)
        table[start + i] = present ? (physical + i * K_PAGE_SIZE) | PRESENT | WRITABLE | USER : 0;
}

static void map_guest(uint32_t *table, const struct dos_process *process, bool present)
{
    map_guest_pages(table, process->segment, (uint32_t)process->physical, process->pages, present);
#ifdef K32_DOS16
    map_guest_pages(table, CHILD_ENV_SEGMENT, (uint32_t)process->env_physical,
                    process->env_pages, present);
    if (process->jft)
        map_guest_pages(table, JFT_SEGMENT, (uint32_t)process->jft_physical, 1, present);
#endif
}

static void dos_print(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    size_t limit;
    const unsigned char *text = dos_bytes(guest->ds, (uint16_t)frame->edx, &limit);
    if (limit > DOS_TEXT_LIMIT) limit = DOS_TEXT_LIMIT;
    for (size_t n = 0; n < limit; ++n) {
        if (text[n] != '$') continue;
        if (n) vm86.write((const char *)text, n);
        set_word(&frame->eax, 0x0924);
        return;
    }
    dos_error(frame, 5);
}

static bool com_image(const unsigned char *bytes, size_t size)
{
    return size && (size < 2 || !((bytes[0] == 'M' && bytes[1] == 'Z') ||
                                  (bytes[0] == 'Z' && bytes[1] == 'M')));
}

static bool com_tail(const char *tail, size_t size)
{
    for (size_t i = 0; i < size; ++i)
        if (!tail[i] || tail[i] == '\r') return false;
    return true;
}

static void stage_psp(struct dos_process *process, uint16_t parent,
                      const struct k32_com_request *request, size_t bytes)
{
    unsigned char *psp = process->bytes;
    memset(psp, 0, process->pages * K_PAGE_SIZE);
    psp[0] = 0xcd;
    psp[1] = 0x20;
    const uint16_t top = process->segment + bytes / 16;
    psp[2] = (uint8_t)top;
    psp[3] = top >> 8;
    psp[0x16] = (uint8_t)parent;
    psp[0x17] = parent >> 8;
    memset(psp + PSP_JFT, 0xff, DOS_JFT_SIZE);
#ifdef K32_DOS16
    process->jft_count = DOS_JFT_SIZE;
#endif
    psp[0x32] = DOS_JFT_SIZE;
    psp[0x34] = PSP_JFT;
    psp[0x37] = process->segment >> 8;
    psp[0x80] = (uint8_t)request->tail_size;
    if (request->tail_size) memcpy(psp + 0x81, request->tail, request->tail_size);
    psp[0x81 + request->tail_size] = '\r';
    process->dta_segment = process->segment;
    process->dta_offset = 0x80;
}

static void stage_com(struct dos_process *process, uint16_t parent, const struct k32_com_request *request)
{
    stage_psp(process, parent, request, SEGMENT_BYTES);
    memcpy(process->bytes + 0x100, request->bytes, request->size);
}

#ifdef K32_DOS16
static void dos_success(struct k32_frame *frame, uint16_t value)
{
    set_word(&frame->eax, value);
    frame->eflags &= ~CARRY;
}

enum { DOS_CWD_BYTES = 64 };

static bool dos_b_available(void)
{
    return vm86.volume && vm86.volume->mounted;
}

static void dos_getcwd(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    unsigned drive = (uint8_t)frame->edx;
    if (!drive) drive = vm86.process->drive + 1;
    if (drive != 2 || !dos_b_available()) return dos_error(frame, 15);

    size_t limit;
    unsigned char *buffer = dos_bytes(guest->ds, (uint16_t)frame->esi, &limit);
    if (limit < DOS_CWD_BYTES) return dos_error(frame, 5);
    memcpy(buffer, vm86.cwd, strlen(vm86.cwd) + 1);
    dos_success(frame, 0);
}

static int dos_path(uint32_t segment, uint16_t offset, char path[DOS_PATH_BYTES], bool drive_relative)
{
    size_t limit;
    const unsigned char *input = dos_bytes(segment, offset, &limit);
    size_t n = 0;
    while (n < limit && n < DOS_PATH_BYTES && input[n]) ++n;
    if (n == limit) return 5;
    if (n == DOS_PATH_BYTES || !n) return 3;
    size_t start = 0;
    if (n > 1 && input[1] == ':') {
        if ((input[0] != 'B' && input[0] != 'b') || (!drive_relative && input[2] != '\\')) return 3;
        start = 2;
    } else if (vm86.process->drive != 1) return 3;
    size_t prefix = 0;
    if (input[start] == '\\') ++start;
    else if (vm86.cwd[0]) {
        prefix = strlen(vm86.cwd);
        memcpy(path, vm86.cwd, prefix);
        path[prefix++] = '\\';
    }
    if (prefix + n - start >= DOS_PATH_BYTES) return 3;
    memcpy(path + prefix, input + start, n - start + 1);
    return 0;
}

enum {
    DOS_SEARCH_SPECIAL = 0x16, DOS_SEARCH_LABEL = 0x08,
    DOS_SEARCH_ATTRS = DOS_SEARCH_SPECIAL | DOS_SEARCH_LABEL,
    DOS_SEARCH_CURSOR = 0x03ff, DOS_SEARCH_ATTR_SHIFT = 9,
    DOS_SEARCH_TAG = 0x8000, DOS_SEARCH_DIR_TAG = 0xc000,
    DOS_SEARCH_TAG_MASK = 0xc000,
};

struct __attribute__((packed)) dos_find_dta {
    unsigned char mask[11];
    uint64_t context; /* Root generation, or generation with a directory ID in the low ten bits. */
    uint16_t position; /* tag in bits 14–15, attributes in 10–13, next slot in 0–9 */
    uint8_t attributes;
    uint16_t write_time, write_date;
    uint32_t size;
    char name[13];
};
_Static_assert(sizeof(struct dos_find_dta) == 43 &&
               offsetof(struct dos_find_dta, attributes) == 21, "DOS search DTA layout");
_Static_assert(K_FAT_ROOT_MAX <= DOS_SEARCH_CURSOR, "DOS search cursor width");

static unsigned char dos_upper(unsigned char ch)
{
    return ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch;
}

static int dos_short_key(const char *name, unsigned char mask[11], bool wildcards)
{
    unsigned index = 0, end = 8;
    bool star = false;
    if (!*name) return 2;
    memset(mask, ' ', 11);
    for (; *name; ++name) {
        unsigned char ch = *name;
        if (ch == '.') {
            if (!index || end == 11) return 2;
            index = 8;
            end = 11;
            star = false;
            continue;
        }
        if (ch == '\\' || ch == '/') return 3;
        if (!wildcards && (ch == '*' || ch == '?')) return 2;
        if (ch <= ' ' || ch == 0x7f) return 2;
        for (const char *invalid = "\"+:;<=>[]|,"; *invalid; ++invalid)
            if (ch == (unsigned char)*invalid) return 2;
        if (star) continue;
        if (ch == '*') {
            star = true;
            while (index < end) mask[index++] = '?';
            continue;
        }
        if (index == end) return 2;
        mask[index++] = dos_upper(ch);
    }
    return 0;
}

static size_t dos_format_short_name(const unsigned char key[11], char name[13])
{
    size_t length = 0;
    for (unsigned i = 0; i < 8; ++i)
        if (key[i] != ' ') name[length++] = key[i];
    size_t stem_length = length;
    for (unsigned i = 8; i < 11; ++i) {
        if (key[i] == ' ') continue;
        if (length == stem_length) name[length++] = '.';
        name[length++] = key[i];
    }
    name[length] = '\0';
    return length;
}

static bool dos_separator(unsigned char ch)
{
    return ch == '\\' || ch == '/';
}

static int dos_normalize_path(uint32_t segment, uint16_t offset, bool allow_empty,
                              char canonical[DOS_CWD_BYTES], size_t *out_size)
{
    size_t limit;
    const unsigned char *path = dos_bytes(segment, offset, &limit);
    size_t size = 0;
    while (size < limit && size < DOS_CWD_BYTES && path[size]) ++size;
    if (size == DOS_CWD_BYTES) return 3;
    if (size == limit) return 5;
    if (!size && !allow_empty) return 3;

    bool on_b = vm86.process->drive == 1;
    if (size >= 2 && path[1] == ':') {
        on_b = dos_upper(path[0]) == 'B';
        path += 2;
    }
    if (!on_b || !dos_b_available()) return 15;

    memcpy(canonical, "B:\\", 4);
    size_t length = 3;
    if (!dos_separator(*path)) {
        size_t cwd_size = strlen(vm86.cwd);
        memcpy(canonical + length, vm86.cwd, cwd_size);
        length += cwd_size;
    }
    while (*path) {
        if (dos_separator(*path)) {
            ++path;
            continue;
        }
        size_t count = 0;
        while (path[count] && !dos_separator(path[count])) ++count;
        if (count > 12) return 3;
        if (path[0] == '.' && (count == 1 || (count == 2 && path[1] == '.'))) {
            if (count == 2) {
                while (length > 3 && canonical[length - 1] != '\\') --length;
                if (length > 3) --length;
            }
        } else {
            char component[13];
            unsigned char key[11];
            memcpy(component, path, count);
            component[count] = '\0';
            int error = dos_short_key(component, key, false);
            if (error) return error;
            size_t component_size = dos_format_short_name(key, component);
            size_t separation = length > 3 ? 1 : 0;
            if (length + separation + component_size >= DOS_CWD_BYTES) return 3;
            if (separation) canonical[length++] = '\\';
            memcpy(canonical + length, component, component_size);
            length += component_size;
        }
        path += count;
    }
    canonical[length] = '\0';
    *out_size = length + 1;
    return 0;
}

static void dos_truename(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    char canonical[DOS_CWD_BYTES];
    size_t size;
    int error = dos_normalize_path(guest->ds, (uint16_t)frame->esi, true, canonical, &size);
    if (error) return dos_error(frame, error);
    size_t limit;
    unsigned char *buffer = dos_bytes(guest->es, (uint16_t)frame->edi, &limit);
    if (limit < size) return dos_error(frame, 5);
    memcpy(buffer, canonical, size);
    dos_success(frame, 0);
}

static void dos_chdir(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    char canonical[DOS_CWD_BYTES];
    size_t size;
    int error = dos_normalize_path(guest->ds, (uint16_t)frame->edx, false, canonical, &size);
    if (error) return dos_error(frame, error == 5 ? 5 : 3);
    uint16_t directory;
    if (size - 3 > sizeof(vm86.cwd) || k_fat_dir_lookup(vm86.volume, canonical + 3, &directory))
        return dos_error(frame, 3);
    memcpy(vm86.cwd, canonical + 3, size - 3);
    dos_success(frame, 0);
}

static void dos_modify_directory(struct vm86_frame *guest, bool remove)
{
    struct k32_frame *frame = &guest->outer.core;
    char canonical[DOS_CWD_BYTES];
    size_t size;
    int error = dos_normalize_path(guest->ds, (uint16_t)frame->edx, false, canonical, &size);
    if (error) return dos_error(frame, error == 5 ? 5 : 3);
    if (size == 4) return dos_error(frame, 5);
    if (size - 3 > sizeof(vm86.cwd)) return dos_error(frame, 3);
    for (const char *name = canonical + 3; *name; ++name)
        if (*name == '\\') return dos_error(frame, 3);
    if (remove && !strcmp(vm86.cwd, canonical + 3)) return dos_error(frame, 16);
#ifdef K32_FAT16_JOURNAL
    error = remove ? k_fat_rmdir_root(vm86.volume, canonical + 3) :
                     k_fat_mkdir_root(vm86.volume, canonical + 3);
    switch (error) {
    case K_OK: return dos_success(frame, 0);
    case K_EINVAL: case K_ENOENT: return dos_error(frame, 3);
    case K_EEXIST: case K_ENOSPC: case K_EROFS: case K_EBUSY: case K_ERANGE:
        return dos_error(frame, 5);
    default: return dos_error(frame, 29);
    }
#else
    uint16_t directory;
    if (remove && k_fat_dir_lookup(vm86.volume, canonical + 3, &directory))
        return dos_error(frame, 3);
    dos_error(frame, 5);
#endif
}

static bool dos_search_matches(const struct dos_find_dta *result, const struct k_fat_dirent *entry,
                               unsigned attributes)
{
    if (entry->attributes & DOS_SEARCH_SPECIAL & ~attributes) return false;
    for (unsigned i = 0; i < sizeof(result->mask); ++i)
        if (result->mask[i] != '?' && result->mask[i] != dos_upper(entry->short_key[i])) return false;
    return true;
}

static void dos_find(struct vm86_frame *guest, bool first)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_process *process = vm86.process;
    struct dos_find_dta result = {0};
    size_t limit;
    unsigned char *dta = dos_bytes(process->dta_segment, process->dta_offset, &limit);
    if (limit < sizeof(result)) return dos_error(frame, 5);

    unsigned attributes;
    uint32_t cursor = 0;
    uint16_t directory = 0;
    if (first) {
        char path[DOS_PATH_BYTES];
        int error = dos_path(guest->ds, (uint16_t)frame->edx, path, true);
        /* DS:DX may point into the DTA. Resolve it before invalidating the token. */
        memset(dta + offsetof(struct dos_find_dta, position), 0, sizeof(result.position));
        if (error) return dos_error(frame, error);
        if (!vm86.volume) return dos_error(frame, 15);
        char *name = path;
        while (*name && *name != '\\') ++name;
        if (*name) {
            *name++ = '\0';
            if (k_fat_dir_lookup(vm86.volume, path, &directory)) return dos_error(frame, 3);
        } else name = path;
        error = dos_short_key(name, result.mask, true);
        if (error) return dos_error(frame, error);
        attributes = frame->ecx & DOS_SEARCH_ATTRS;
        result.context = vm86.volume->directory_generation;
        if (directory) {
            if (result.context > (UINT64_MAX >> 10)) return dos_error(frame, 18);
            result.context = (result.context << 10) | directory;
        }
    } else {
        memcpy(&result, dta, sizeof(result));
        if (!vm86.volume) return dos_error(frame, 18);
        unsigned tag = result.position & DOS_SEARCH_TAG_MASK;
        if (tag == DOS_SEARCH_DIR_TAG) {
            directory = result.context & DOS_SEARCH_CURSOR;
            if (!directory) return dos_error(frame, 18);
        } else if (tag != DOS_SEARCH_TAG) return dos_error(frame, 18);
        cursor = result.position & DOS_SEARCH_CURSOR;
        if (!cursor) return dos_error(frame, 18);
        attributes = (result.position >> DOS_SEARCH_ATTR_SHIFT) & DOS_SEARCH_ATTRS;
    }

    bool label = (attributes & DOS_SEARCH_LABEL) != 0;
    enum k_fat_dir_mode mode = label ? K_FAT_DIR_LABEL : K_FAT_DIR_DOS;
    struct k_fat_dirent entry;
    int error;
    uint64_t generation = directory ? result.context >> 10 : result.context;
    do {
        error = k_fat_dir_next(vm86.volume, generation, directory, &cursor, mode, &entry);
        if (error) {
            memset(dta + offsetof(struct dos_find_dta, position), 0, sizeof(result.position));
            return dos_error(frame, error == K_ENOENT || error == K_ESTALE || error == K_EINVAL ? 18 : 30);
        }
    } while (!dos_search_matches(&result, &entry, label ? 0 : attributes));

    unsigned tag = directory ? DOS_SEARCH_DIR_TAG : DOS_SEARCH_TAG;
    result.position = tag | (attributes << DOS_SEARCH_ATTR_SHIFT) | cursor;
    result.attributes = entry.attributes;
    result.write_time = entry.write_time;
    result.write_date = entry.write_date;
    result.size = entry.size;
    memset(result.name, 0, sizeof(result.name));
    dos_format_short_name(entry.short_key, result.name);
    memcpy(dta, &result, sizeof(result));
    dos_success(frame, 0);
}

static bool dos_writable(void)
{
#ifdef K32_FAT16_JOURNAL
    return vm86.volume->journal_version == 2 && !vm86.volume->block->read_only;
#else
    return false;
#endif
}

static unsigned dos_free_handle(const struct dos_process *process)
{
    unsigned handle = DOS_FIRST_FILE;
    while (handle < process->jft_count && process->handles[handle - DOS_FIRST_FILE]) ++handle;
    return handle;
}

static uint8_t dos_handle_id(const struct dos_file *file)
{
    return file ? DOS_FIRST_FILE + (file - vm86.files) : 0xff;
}

static void dos_bind_handle(struct dos_process *process, unsigned handle, struct dos_file *file)
{
    struct dos_file **entry = &process->handles[handle - DOS_FIRST_FILE];
    if (file) ++file->references;
    if (*entry) --(*entry)->references;
    *entry = file;
    uint8_t id = dos_handle_id(file);
    if (handle < DOS_JFT_SIZE) process->bytes[PSP_JFT + handle] = id;
    if (process->jft) process->jft[handle] = id;
}

static bool same_reference(const struct k_fat_ref *left, const struct k_fat_ref *right)
{
    return left->slot == right->slot && left->generation == right->generation &&
           left->volume == right->volume && left->mount_generation == right->mount_generation;
}

static void dos_unlock_all(const struct dos_process *owner, const struct k_fat_ref *reference)
{
    for (unsigned i = 0; i < DOS_LOCK_LIMIT; ++i) {
        struct dos_record_lock *lock = &vm86.locks[i];
        if (lock->owner == owner && (!reference || same_reference(&lock->reference, reference)))
            lock->owner = NULL;
    }
}

static bool dos_locked(const struct k_fat_ref *reference, uint32_t start, uint32_t length)
{
    if (!length) return false;
    for (unsigned i = 0; i < DOS_LOCK_LIMIT; ++i) {
        const struct dos_record_lock *lock = &vm86.locks[i];
        if (lock->owner && lock->owner != vm86.process && same_reference(&lock->reference, reference) &&
            start <= lock->last && lock->first <= start + length - 1) return true;
    }
    return false;
}

#ifdef K32_FAT16_JOURNAL
static void dos_publish_size(const struct k_fat_ref *reference, uint32_t size)
{
    for (unsigned i = 0; i < 2 * DOS_FILE_SLOTS; ++i) {
        struct dos_file *file = &vm86.files[i];
        if (file->references && same_reference(&file->reference, reference)) file->size = size;
    }
}
#endif

static void dos_open_name(struct k32_frame *frame, const char *name, uint16_t action,
                          uint16_t access, uint16_t attributes, bool extended)
{
    if (!vm86.volume) return dos_error(frame, 15);
    unsigned existing = action & 3;
    bool can_write = dos_writable();
    if (access != DOS_READ_ONLY && !can_write) return dos_error(frame, 5);

    struct dos_process *process = vm86.process;
    unsigned handle = dos_free_handle(process);
    if (handle == process->jft_count) return dos_error(frame, 4);
    unsigned index = 0;
    while (index < 2 * DOS_FILE_SLOTS && vm86.files[index].references) ++index;
    if (index == 2 * DOS_FILE_SLOTS) return dos_error(frame, 4);

    bool truncate = existing == DOS_TRUNCATE_EXISTING;
    struct dos_file file = {.access = access};
    unsigned outcome = 1;
    int error = k_fat_stat_open_ref(vm86.volume, name, &file.size,
                                existing && (truncate || access != DOS_READ_ONLY), &file.reference);
    if (!error && existing == DOS_FAIL_IF_PRESENT) error = K_EEXIST;
    if (!error && truncate && !can_write) error = K_EROFS;
    bool create = (action & DOS_CREATE_MISSING) && error == K_ENOENT;
    if (create && !can_write) error = K_EROFS;
#ifdef K32_FAT16_JOURNAL
    if (create && can_write) {
        error = k_fat_create_prepared(vm86.volume, name, (uint8_t)attributes, &file.reference);
        if (attributes & 1u) file.access = DOS_READ_ONLY;
        outcome = 2;
    } else if (!error && (truncate || access != DOS_READ_ONLY) && file.size > K_FAT_REPLACE_MAX) {
        error = K_ERANGE;
    } else if (!error && truncate) {
        if (file.size) {
            if (dos_locked(&file.reference, 0, file.size)) return dos_error(frame, 33);
            error = k_fat_replace_ref(vm86.volume, &file.reference, NULL, 0);
            if (!error) {
                file.size = 0;
                dos_publish_size(&file.reference, 0);
            }
        }
        outcome = 3;
    }
#else
    (void)attributes;
#endif
    if (error) {
        switch (error) {
        case K_ENOENT: return dos_error(frame, 2);
        case K_EEXIST: return dos_error(frame, existing == DOS_FAIL_IF_PRESENT ? 80 : 5);
        case K_EINVAL: return dos_error(frame, 3);
        case K_ENOSPC: case K_EROFS: case K_ERANGE: return dos_error(frame, 5);
        default: return dos_error(frame, (!extended && (action & DOS_CREATE_MISSING)) || create || truncate ? 29 : 30);
        }
    }
    vm86.files[index] = file;
    dos_bind_handle(process, handle, &vm86.files[index]);
    if (extended) set_word(&frame->ecx, outcome);
    dos_success(frame, handle);
}

static void dos_open(struct vm86_frame *guest, uint16_t action, bool extended)
{
    struct k32_frame *frame = &guest->outer.core;
    bool legacy_create = action & DOS_CREATE_MISSING;
    uint16_t access = legacy_create ? DOS_READ_WRITE : (uint8_t)frame->eax;
    uint16_t attributes = legacy_create ? (uint16_t)frame->ecx : 0;
    uint16_t offset = (uint16_t)frame->edx;
    if (extended) {
        if ((uint8_t)frame->eax) return dos_error(frame, 1);
        access = (uint16_t)frame->ebx;
        if ((access & 0xf0) == 0x40) access &= ~0x40u; /* Deny none. */
        attributes = (uint16_t)frame->ecx;
        action = (uint16_t)frame->edx;
        offset = (uint16_t)frame->esi;
        if ((action & ~0x13u) || (action & 3) == 3 || access > DOS_READ_WRITE || (attributes & ~0x27u))
            return dos_error(frame, 87);
    } else if (access > DOS_READ_WRITE || (attributes & ~0x27u)) {
        return dos_error(frame, 5);
    }
    char name[DOS_PATH_BYTES];
    int error = dos_path(guest->ds, offset, name, false);
    if (error) return dos_error(frame, error);
    dos_open_name(frame, name, action, access, attributes, extended);
}

static void dos_temporary(struct vm86_frame *guest)
{
    static const char hex[] = "0123456789ABCDEF";
    static uint16_t sequence;
    struct k32_frame *frame = &guest->outer.core;
    uint16_t attributes = (uint16_t)frame->ecx;
    if (attributes & ~0x27u) return dos_error(frame, 5);
    size_t limit;
    unsigned char *output = dos_bytes(guest->ds, (uint16_t)frame->edx, &limit);
    char name[] = "B:\\TMP00000.TMP";
    if (limit < sizeof(name)) return dos_error(frame, 5);
    bool explicit_drive = (output[0] == 'B' || output[0] == 'b') && output[1] == ':';
    const unsigned char *path = output + (explicit_drive ? 2 : 0);
    if (!explicit_drive && vm86.process->drive != 1) return dos_error(frame, 3);
    if (*path == '\\') ++path;
    if (*path) return dos_error(frame, 3);

    for (unsigned attempt = 0; attempt <= K_FAT_ROOT_MAX; ++attempt) {
        uint16_t number = ++sequence;
        for (unsigned digit = 0; digit < 4; ++digit) {
            name[10 - digit] = hex[number & 15];
            number >>= 4;
        }
        dos_open_name(frame, name + 3, DOS_CREATE_MISSING, DOS_READ_WRITE, attributes, false);
        if (!(frame->eflags & CARRY)) {
            memcpy(output, name, sizeof(name));
            return;
        }
        if ((uint16_t)frame->eax != 80) return;
    }
}

static struct dos_file *dos_file_for(uint16_t handle)
{
    /* The PSP JFT is visible to guest code. Only this table grants access. */
    if (handle < DOS_FIRST_FILE || handle >= vm86.process->jft_count) return NULL;
    return vm86.process->handles[handle - DOS_FIRST_FILE];
}

static void drop_jft(struct dos_process *process)
{
    if (!process->jft) return;
    if (k_pages_free(vm86.pmm, process->jft_physical, 1)) __builtin_trap();
    process->jft = NULL;
    process->jft_physical = 0;
}

static void dos_resize_jft(struct k32_frame *frame)
{
    struct dos_process *process = vm86.process;
    unsigned count = (uint16_t)frame->ebx;
    if (count < DOS_JFT_SIZE) count = DOS_JFT_SIZE;
    if (count > DOS_JFT_MAX) return dos_error(frame, 8);
    for (unsigned handle = count; handle < process->jft_count; ++handle)
        if (dos_file_for(handle)) return dos_error(frame, 4);

    if (count > DOS_JFT_SIZE && !process->jft) {
        uint64_t physical;
        if (vm86.table[guest_page(JFT_SEGMENT)] || k_pages_alloc(vm86.pmm, 1, &physical))
            return dos_error(frame, 8);
        process->jft = vm86.hal->phys_to_virt(physical);
        if (!process->jft) __builtin_trap();
        process->jft_physical = physical;
        memset(process->jft, 0, K_PAGE_SIZE);
        map_guest_pages(vm86.table, JFT_SEGMENT, (uint32_t)physical, 1, true);
        select_directory(vm86.root);
    } else if (count == DOS_JFT_SIZE && process->jft) {
        map_guest_pages(vm86.table, JFT_SEGMENT, 0, 1, false);
        select_directory(vm86.root);
        drop_jft(process);
    }

    process->jft_count = count;
    if (process->jft) memset(process->jft, 0xff, DOS_FIRST_FILE);
    for (unsigned handle = DOS_FIRST_FILE; handle < count; ++handle) {
        uint8_t id = dos_handle_id(dos_file_for(handle));
        if (handle < DOS_JFT_SIZE) process->bytes[PSP_JFT + handle] = id;
        if (process->jft) process->jft[handle] = id;
    }
    uint16_t segment = process->jft ? JFT_SEGMENT : process->segment;
    process->bytes[0x32] = count;
    process->bytes[0x33] = 0;
    process->bytes[0x34] = process->jft ? 0 : PSP_JFT;
    process->bytes[0x35] = 0;
    process->bytes[0x36] = segment & 255;
    process->bytes[0x37] = segment >> 8;
    dos_success(frame, 0);
}

static void dos_read(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    if (file->access == DOS_WRITE_ONLY) return dos_error(frame, 5);
    uint16_t count = (uint16_t)frame->ecx;
    if (!count) return dos_success(frame, 0);
    size_t limit;
    unsigned char *data = dos_bytes(guest->ds, (uint16_t)frame->edx, &limit);
    if (count > limit) return dos_error(frame, 5);
    if (file->position >= file->size) return dos_success(frame, 0);

    uint32_t remaining = file->size - file->position;
    if (remaining < count) count = (uint16_t)remaining;
    if (dos_locked(&file->reference, file->position, count)) return dos_error(frame, 33);
    size_t used = 0;
    int error = k_fat_read_ref(vm86.volume, &file->reference, file->position, data, count, &used);
    if (error && !used) return dos_error(frame, error == K_ESTALE ? 6 : 30);
    file->position += (uint32_t)used;
    dos_success(frame, (uint16_t)used);
}

static void dos_write(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    if (file->access == DOS_READ_ONLY || !dos_writable()) return dos_error(frame, 5);
#ifdef K32_FAT16_JOURNAL
    uint16_t count = (uint16_t)frame->ecx;
    const unsigned char *data = NULL;
    if (count) {
        size_t limit;
        data = dos_bytes(guest->ds, (uint16_t)frame->edx, &limit);
        if (count > limit) return dos_error(frame, 5);
    }
    uint32_t position = file->position;
    if (position > K_FAT_REPLACE_MAX || count > K_FAT_REPLACE_MAX - position)
        return dos_error(frame, 112);
    if (!vm86.volume->mounted) return dos_error(frame, 29);
    uint32_t end = position + count;
    uint32_t size = count && file->size > end ? file->size : end;
    if (!count && size == file->size) return dos_success(frame, 0);
    uint32_t first = position < file->size ? position : file->size;
    uint32_t last = !count && position < file->size ? file->size : end;
    if (dos_locked(&file->reference, first, last - first)) return dos_error(frame, 33);

    uint32_t keep = file->size < size ? file->size : size;
    if (keep && (position || count < keep)) {
        size_t used;
        int error = k_fat_read_ref(vm86.volume, &file->reference, 0, dos_file_stage, keep, &used);
        if (error || used != keep) return dos_error(frame, error == K_ESTALE ? 6 : 30);
    }
    if (position > keep) memset(dos_file_stage + keep, 0, position - keep);
    if (count) memcpy(dos_file_stage + position, data, count);
    int error = k_fat_replace_ref(vm86.volume, &file->reference, dos_file_stage, size);
    /* A payload write reports disk-full as a short count. The redo planner
       needs a complete new chain, so this case transfers zero bytes. */
    if (error == K_ENOSPC && count) return dos_success(frame, 0);
    if (error) {
        switch (error) {
        case K_ESTALE: return dos_error(frame, 6);
        case K_EROFS: return dos_error(frame, 5);
        case K_ENOSPC: case K_ERANGE: return dos_error(frame, 112);
        default: return dos_error(frame, 29);
        }
    }
    dos_publish_size(&file->reference, size);
    file->position = end;
    dos_success(frame, count);
#endif
}

static void dos_seek(struct k32_frame *frame)
{
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    uint8_t origin = (uint8_t)frame->eax;
    if (origin > 2) return dos_error(frame, 1);
    uint32_t offset = (frame->ecx << 16) | (uint16_t)frame->edx;
    int64_t position = offset;
    if (origin) {
        if (offset & 0x80000000u) position -= INT64_C(1) << 32;
        position += origin == 1 ? file->position : file->size;
    }
    if (position < 0 || position > UINT32_MAX) return dos_error(frame, 25);
    file->position = (uint32_t)position;
    set_word(&frame->edx, (uint16_t)(file->position >> 16));
    dos_success(frame, (uint16_t)file->position);
}

static void dos_close(struct k32_frame *frame)
{
    uint16_t handle = (uint16_t)frame->ebx;
    struct dos_file *file = dos_file_for(handle);
    if (!file) return dos_error(frame, 6);
    dos_unlock_all(vm86.process, &file->reference);
    dos_bind_handle(vm86.process, handle, NULL);
    dos_success(frame, 0);
}

static void dos_duplicate(struct k32_frame *frame)
{
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    unsigned handle = dos_free_handle(vm86.process);
    if (handle == vm86.process->jft_count) return dos_error(frame, 4);
    dos_bind_handle(vm86.process, handle, file);
    dos_success(frame, handle);
}

static void dos_force_duplicate(struct k32_frame *frame)
{
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    unsigned target = (uint16_t)frame->ecx;
    if (!file || target < DOS_FIRST_FILE || target >= vm86.process->jft_count) return dos_error(frame, 6);
    const struct dos_file *replaced = dos_file_for(target);
    if (replaced && replaced != file) dos_unlock_all(vm86.process, &replaced->reference);
    dos_bind_handle(vm86.process, target, file);
    dos_success(frame, target);
}

static void dos_lock_record(struct k32_frame *frame)
{
    uint8_t mode = (uint8_t)frame->eax;
    if (mode > 1) return dos_error(frame, 1);
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    uint32_t first = (frame->ecx << 16) | (uint16_t)frame->edx;
    uint32_t length = (frame->esi << 16) | (uint16_t)frame->edi;
    if (!length || length - 1 > UINT32_MAX - first) return dos_error(frame, 33);
    uint32_t last = first + length - 1;
    struct dos_record_lock *free = NULL;
    for (unsigned i = 0; i < DOS_LOCK_LIMIT; ++i) {
        struct dos_record_lock *lock = &vm86.locks[i];
        if (!lock->owner) {
            free = lock;
        } else if (same_reference(&lock->reference, &file->reference)) {
            if (!mode && first <= lock->last && lock->first <= last) return dos_error(frame, 33);
            if (mode && lock->owner == vm86.process && first == lock->first && last == lock->last) {
                lock->owner = NULL;
                return dos_success(frame, 0);
            }
        }
    }
    if (mode) return dos_error(frame, 33);
    if (!free) return dos_error(frame, 36);
    *free = (struct dos_record_lock){vm86.process, file->reference, first, last};
    dos_success(frame, 0);
}

static void dos_commit(struct k32_frame *frame)
{
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    struct k_fat_info info;
    int error = k_fat_stat_ref(vm86.volume, &file->reference, &info);
    if (!error && file->access != DOS_READ_ONLY) error = k_fat_flush(vm86.volume);
    if (error) return dos_error(frame, error == K_ESTALE ? 6 : 29);
    dos_success(frame, 0);
}

static void dos_attributes(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    uint8_t mode = (uint8_t)frame->eax;
    if (mode > 1) return dos_error(frame, 1);
    uint16_t attributes = (uint16_t)frame->ecx;
    if (mode && (attributes & ~0x27u)) return dos_error(frame, 5);
    char name[DOS_PATH_BYTES];
    int error = dos_path(guest->ds, (uint16_t)frame->edx, name, false);
    if (error) return dos_error(frame, error);
    if (!vm86.volume) return dos_error(frame, 15);
    if (mode && !dos_writable()) return dos_error(frame, 5);

    struct k_fat_info info;
#ifdef K32_FAT16_JOURNAL
    if (mode) {
        uint32_t size;
        struct k_fat_ref reference;
        error = k_fat_stat_open_ref(vm86.volume, name, &size, false, &reference);
        if (!error && reference.slot >= K_FAT_ROOT_MAX) error = K_EROFS;
        if (!error) error = k_fat_attrs_set_prepared(vm86.volume, &reference, 0x27, attributes);
    } else
#endif
    {
        error = k_fat_stat_info(vm86.volume, name, &info);
        if (!error) set_word(&frame->ecx, (uint16_t)info.attributes);
    }
    switch (error) {
    case K_OK: return dos_success(frame, 0);
    case K_ENOENT: return dos_error(frame, 2);
    case K_EINVAL: return dos_error(frame, 3);
    case K_EROFS: return dos_error(frame, 5);
    default: return dos_error(frame, mode ? 29 : 30);
    }
}

static void dos_file_time(struct k32_frame *frame)
{
    uint8_t mode = (uint8_t)frame->eax;
    if (mode > 1) return dos_error(frame, 1);
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    if (mode && (file->access == DOS_READ_ONLY || !dos_writable())) return dos_error(frame, 5);

    struct k_fat_info info;
    int error = k_fat_stat_ref(vm86.volume, &file->reference, &info);
    if (error) return dos_error(frame, error == K_ESTALE ? 6 : (mode ? 29 : 30));
    if (!mode) {
        set_word(&frame->ecx, info.dos_modified_time);
        set_word(&frame->edx, info.dos_modified_date);
    }
#ifdef K32_FAT16_JOURNAL
    else {
        if (info.attributes & 1u) return dos_error(frame, 5);
        struct k_fat_time stamps[3] = {0};
        stamps[1] = k_fat_time_from_dos((uint16_t)frame->edx, (uint16_t)frame->ecx);
        if (!stamps[1].valid) return dos_error(frame, 87);
        error = k_fat_times_set_prepared(vm86.volume, &file->reference, stamps);
        if (error) return dos_error(frame, error == K_ESTALE ? 6 : 29);
    }
#endif
    dos_success(frame, 0);
}

#ifdef K32_FAT16_JOURNAL
static int dos_check_unshared(const char *name)
{
    uint32_t size;
    struct k_fat_ref reference;
    int error = k_fat_stat_open_ref(vm86.volume, name, &size, false, &reference);
    if (error) return error;
    for (unsigned i = 0; i < 2 * DOS_FILE_SLOTS; ++i) {
        const struct dos_file *file = &vm86.files[i];
        if (file->references && same_reference(&file->reference, &reference)) return K_EBUSY;
    }
    return K_OK;
}
#endif

static void dos_change_name(struct vm86_frame *guest, bool rename)
{
    struct k32_frame *frame = &guest->outer.core;
    char name[DOS_PATH_BYTES], target[DOS_PATH_BYTES];
    int error = dos_path(guest->ds, (uint16_t)frame->edx, name, false);
    if (!error && rename) error = dos_path(guest->es, (uint16_t)frame->edi, target, false);
    if (error) return dos_error(frame, error);
    if (!vm86.volume) return dos_error(frame, 15);
    if (!dos_writable()) return dos_error(frame, 5);
#ifdef K32_FAT16_JOURNAL
    error = dos_check_unshared(name);
    if (!error)
        error = rename ? k_fat_rename_prepared(vm86.volume, name, target) :
                         k_fat_unlink_prepared(vm86.volume, name);
#endif
    switch (error) {
    case K_OK: return dos_success(frame, 0);
    case K_ENOENT: return dos_error(frame, 2);
    case K_EINVAL: return dos_error(frame, 3);
    case K_EROFS: case K_ERANGE: case K_EEXIST: return dos_error(frame, 5);
    case K_EBUSY: return dos_error(frame, 32);
    default: return dos_error(frame, 29);
    }
}

static uint16_t little_word(const unsigned char *bytes)
{
    return bytes[0] | ((uint16_t)bytes[1] << 8);
}

static const unsigned char *exec_pointer(const unsigned char *pointer, size_t *limit)
{
    return dos_bytes(little_word(pointer + 2), little_word(pointer), limit);
}

static int exec_environment(uint16_t segment, struct exec_environment *environment)
{
    if (!segment) return 0;
    if (segment < vm86.process->segment || segment >= vm86.process->segment + SEGMENT_BYTES / 16)
        return 10;
    size_t limit;
    const unsigned char *source = dos_bytes(segment, 0, &limit);
    if (limit > EXEC_ENV_LIMIT) limit = EXEC_ENV_LIMIT;
    for (size_t i = 1; i < limit; ++i) {
        if (source[i - 1] || source[i]) continue;
        *environment = (struct exec_environment){source, i + 1};
        return 0;
    }
    return 10;
}

static int exec_parameters(const struct vm86_frame *guest, struct k32_com_request *request,
                           const unsigned char *fcbs[2], struct exec_environment *environment)
{
    size_t limit;
    const unsigned char *block = dos_bytes(guest->es, (uint16_t)guest->outer.core.ebx, &limit);
    if (limit < EXEC_PARAMS_BYTES) return 13;
    int error = exec_environment(little_word(block), environment);
    if (error) return error;
    if (little_word(block + 2) || little_word(block + 4)) {
        const unsigned char *tail = exec_pointer(block + 2, &limit);
        if (!limit || tail[0] > K32_DOS_TAIL_MAX || limit < (size_t)tail[0] + 2 ||
            tail[tail[0] + 1] != '\r' || !com_tail((const char *)tail + 1, tail[0])) return 13;
        request->tail = (const char *)tail + 1;
        request->tail_size = tail[0];
    }
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned char *pointer = block + 6 + i * 4;
        if (!little_word(pointer) && !little_word(pointer + 2)) continue;
        fcbs[i] = exec_pointer(pointer, &limit);
        if (limit < DOS_FCB_BYTES) return 13;
    }
    return 0;
}

static int exec_file_error(int error)
{
    switch (error) {
    case K_ENOENT: return 2;
    case K_EINVAL: return 3;
    case K_ERANGE: case K_ENOMEM: return 8;
    default: return 30;
    }
}

static void switch_guest(struct dos_process *next)
{
    /* The VM86 segment registers can address either arena. Give the CPU
       access only to the current process, including across the TLB. */
    map_guest(vm86.table, vm86.process, false);
    map_guest(vm86.table, next, true);
    select_directory(vm86.root);
    vm86.process = next;
}

static void stage_environment(struct dos_process *child, const struct exec_environment *environment,
                              const char *name)
{
    unsigned char *bytes = child->environment;
    memset(bytes, 0, child->env_pages * K_PAGE_SIZE);
    memcpy(bytes, environment->source, environment->length);
    unsigned char *trailer = bytes + environment->length;
    trailer[0] = 1; /* One extra NUL-terminated string follows the count word. */
    memcpy(trailer + 2, "B:\\", 3);
    for (size_t i = 0; name[i]; ++i) {
        unsigned char c = (unsigned char)name[i];
        trailer[5 + i] = c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c;
    }
    child->bytes[PSP_ENV_SEGMENT] = CHILD_ENV_SEGMENT & 255;
    child->bytes[PSP_ENV_SEGMENT + 1] = CHILD_ENV_SEGMENT >> 8;
}

static int dos_exec(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    if ((uint8_t)frame->eax) return 1;
    if (vm86.process != &vm86.parent || vm86.process->mz) return 8;
    char name[DOS_PATH_BYTES];
    int error = dos_path(guest->ds, (uint16_t)frame->edx, name, false);
    if (error) return error;
    struct k32_com_request request = {0};
    const unsigned char *fcbs[2] = {0};
    struct exec_environment environment = {0};
    error = exec_parameters(guest, &request, fcbs, &environment);
    if (error) return error;
    if (!vm86.volume) return 15;

    uint32_t size;
    error = k_fat_stat(vm86.volume, name, &size);
    if (error) return exec_file_error(error);
    size_t length = strlen(name);
    if (!size || length < 5 || name[length - 4] != '.' ||
        (name[length - 3] & ~0x20) != 'C' || (name[length - 2] & ~0x20) != 'O' ||
        (name[length - 1] & ~0x20) != 'M') return 11;
    unsigned env_pages = 0;
    if (environment.length) {
        size_t bytes = environment.length + 2 + sizeof("B:\\") + length;
        env_pages = (bytes + K_PAGE_SIZE - 1) / K_PAGE_SIZE;
        for (unsigned i = 0; i < env_pages; ++i)
            if (vm86.table[guest_page(CHILD_ENV_SEGMENT) + i]) return 8;
    }

    struct k_elf_file file;
    error = k32_stage_com(vm86.pmm, vm86.hal, vm86.volume, name, &file);
    if (error) return exec_file_error(error);
    uint64_t physical = 0;
    int result = com_image(file.data, file.size) ? 0 : 11;
    if (!result && k_pages_alloc(vm86.pmm, GUEST_PAGES, &physical)) result = 8;
    if (result) {
        k32_release_com(vm86.pmm, &file);
        return result;
    }
    uint64_t env_physical = 0;
    if (env_pages && k_pages_alloc(vm86.pmm, env_pages, &env_physical)) {
        if (k_pages_free(vm86.pmm, physical, GUEST_PAGES)) __builtin_trap();
        k32_release_com(vm86.pmm, &file);
        return 8;
    }
    unsigned char *bytes = vm86.hal->phys_to_virt(physical);
    if (!bytes) __builtin_trap();
    vm86.child = (struct dos_process){.physical = physical, .bytes = bytes,
        .segment = CHILD_SEGMENT, .drive = vm86.parent.drive,
        .pages = GUEST_PAGES,
        .verify = vm86.parent.verify, .break_check = vm86.parent.break_check};
    request.bytes = file.data;
    request.size = file.size;
    stage_com(&vm86.child, vm86.parent.segment, &request);
    if (env_pages) {
        vm86.child.env_pages = env_pages;
        vm86.child.env_physical = env_physical;
        vm86.child.environment = vm86.hal->phys_to_virt(env_physical);
        if (!vm86.child.environment) __builtin_trap();
        stage_environment(&vm86.child, &environment, name);
    }
    for (unsigned i = 0; i < 2; ++i)
        if (fcbs[i]) memcpy(bytes + PSP_FCBS + i * DOS_FCB_BYTES, fcbs[i], DOS_FCB_BYTES);
    k32_release_com(vm86.pmm, &file);

    for (unsigned i = 0; i < DOS_JFT_SIZE - DOS_FIRST_FILE; ++i) {
        struct dos_file *inherited = vm86.parent.handles[i];
        if (inherited) dos_bind_handle(&vm86.child, DOS_FIRST_FILE + i, inherited);
    }
    dos_success(frame, 0);
    frame->eip = (uint16_t)(frame->eip + 2);
    vm86.parent_frame = *guest;
    uint32_t flags;
    __asm__ volatile("pushfl; popl %0" : "=r"(flags));
    k32_fp_enter(&vm86.parent_fp, flags);
    *guest = (struct vm86_frame){
        .outer = {.core = {.eip = 0x100, .cs = CHILD_SEGMENT, .eflags = K32_EFLAGS_VM | K32_USER_ENTRY_FLAGS},
                  .esp = 0xfffe, .ss = CHILD_SEGMENT},
        .es = CHILD_SEGMENT, .ds = CHILD_SEGMENT, .fs = CHILD_SEGMENT, .gs = CHILD_SEGMENT,
    };
    switch_guest(&vm86.child);
    return 0;
}

static void drop_child(void)
{
    if (!vm86.child.bytes) return;
    dos_unlock_all(&vm86.child, NULL);
    drop_jft(&vm86.child);
    for (unsigned i = 0; i < DOS_FILE_SLOTS; ++i) {
        struct dos_file *file = vm86.child.handles[i];
        if (file) --file->references;
    }
    if (vm86.child.env_pages && k_pages_free(vm86.pmm, vm86.child.env_physical, vm86.child.env_pages))
        __builtin_trap();
    if (k_pages_free(vm86.pmm, vm86.child.physical, GUEST_PAGES)) __builtin_trap();
    vm86.child = (struct dos_process){0};
}

static void resume_parent(struct vm86_frame *guest, uint16_t status)
{
    switch_guest(&vm86.parent);
    k32_fp_leave(&vm86.parent_fp);
    drop_child();
    vm86.parent.child_status = status;
    *guest = vm86.parent_frame;
}
#endif

/* Returns true only for a completed DOS termination call. */
static bool dos_int21(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_process *process = vm86.process;
    switch ((frame->eax >> 8) & 0xff) {
    case 0x00:
        process->status = 0;
        return true;
    case 0x01: case 0x07: case 0x08:
        vm86.key = (uint8_t)(frame->eax >> 8) == 1 ? DOS_KEY_ECHO : DOS_KEY_PLAIN;
        break;
    case 0x02: {
        char byte = (uint8_t)frame->edx;
        vm86.write(&byte, 1);
        set_byte(&frame->eax, (uint8_t)byte);
        break;
    }
    case 0x09:
        dos_print(guest);
        break;
    case 0x0e:
        if ((uint8_t)frame->edx < 2) process->drive = (uint8_t)frame->edx;
        set_byte(&frame->eax, 2);
        break;
    case 0x19:
        set_byte(&frame->eax, process->drive);
        break;
    case 0x1a: {
        size_t limit;
        if (dos_bytes(guest->ds, (uint16_t)frame->edx, &limit)) {
            process->dta_segment = (uint16_t)guest->ds;
            process->dta_offset = (uint16_t)frame->edx;
        } else dos_error(frame, 5);
        break;
    }
    case 0x2e:
        process->verify = (uint8_t)frame->eax != 0;
        break;
    case 0x2f:
        set_word(&guest->es, process->dta_segment);
        set_word(&frame->ebx, process->dta_offset);
        break;
    case 0x30:
        set_word(&frame->eax, 0x1606);
        set_word(&frame->ebx, 0);
        set_word(&frame->ecx, 0);
        break;
    case 0x33:
        if (!(uint8_t)frame->eax) set_byte(&frame->edx, process->break_check);
        else if ((uint8_t)frame->eax == 1) process->break_check = (uint8_t)frame->edx != 0;
        else dos_error(frame, 1);
        break;
#ifdef K32_DOS16
    case 0x39:
    case 0x3a:
        dos_modify_directory(guest, (uint8_t)(frame->eax >> 8) == 0x3a);
        break;
    case 0x3b:
        dos_chdir(guest);
        break;
    case 0x3c:
        dos_open(guest, DOS_CREATE_MISSING | DOS_TRUNCATE_EXISTING, false);
        break;
    case 0x3d:
        dos_open(guest, DOS_OPEN_EXISTING, false);
        break;
    case 0x3e:
        dos_close(frame);
        break;
    case 0x3f:
        dos_read(guest);
        break;
    case 0x40:
        dos_write(guest);
        break;
    case 0x41:
        dos_change_name(guest, false);
        break;
    case 0x42:
        dos_seek(frame);
        break;
    case 0x43:
        dos_attributes(guest);
        break;
    case 0x45:
        dos_duplicate(frame);
        break;
    case 0x46:
        dos_force_duplicate(frame);
        break;
    case 0x47:
        dos_getcwd(guest);
        break;
    case 0x4b: {
        int error = dos_exec(guest);
        if (!error) return false;
        dos_error(frame, (uint16_t)error);
        break;
    }
    case 0x4d:
        set_word(&frame->eax, process->child_status);
        process->child_status = 0;
        break;
    case 0x4e:
    case 0x4f:
        dos_find(guest, ((frame->eax >> 8) & 0xff) == 0x4e);
        break;
    case 0x60:
        dos_truename(guest);
        break;
    case 0x56:
        dos_change_name(guest, true);
        break;
    case 0x57:
        dos_file_time(frame);
        break;
    case 0x5a:
        dos_temporary(guest);
        break;
    case 0x5b:
        dos_open(guest, DOS_CREATE_MISSING | DOS_FAIL_IF_PRESENT, false);
        break;
    case 0x5c:
        dos_lock_record(frame);
        break;
    case 0x67:
        dos_resize_jft(frame);
        break;
    case 0x68: case 0x6a:
        dos_commit(frame);
        break;
    case 0x6c:
        dos_open(guest, 0, true);
        break;
#endif
    case 0x4c:
        process->status = (uint8_t)frame->eax;
        return true;
    case 0x51: case 0x62:
        set_word(&frame->ebx, process->segment);
        break;
    case 0x54:
        set_byte(&frame->eax, process->verify);
        break;
    default:
        dos_error(frame, 1);
        break;
    }
    /* The two-byte instruction advances the guest's 16-bit IP. */
    frame->eip = (uint16_t)(frame->eip + 2);
    return false;
}

static bool dos_video(struct k32_frame *frame)
{
    uint8_t row = frame->edx >> 8, column = frame->edx;
    switch ((uint8_t)(frame->eax >> 8)) {
    case 0x02: {
        if ((uint8_t)(frame->ebx >> 8) || row >= 25 || column >= 80) return false;
        char cursor[] = "\033[00;00H";
        cursor[2] += (row + 1) / 10;
        cursor[3] += (row + 1) % 10;
        cursor[5] += (column + 1) / 10;
        cursor[6] += (column + 1) % 10;
        vm86.write(cursor, sizeof(cursor) - 1);
        return true;
    }
    case 0x06:
        if ((uint8_t)frame->eax || (uint16_t)frame->ecx || row != 24 || column != 79) return false;
        vm86.write("\033[2J", 4);
        return true;
    case 0x0e: {
        char byte = (uint8_t)frame->eax;
        vm86.write(&byte, 1);
        return true;
    }
    default:
        return false;
    }
}

static int software_interrupt(const struct vm86_frame *guest)
{
    const struct k32_frame *frame = &guest->outer.core;
    const struct dos_process *process = vm86.process;
    if (frame->vector != 13 || frame->error || frame->eip > UINT16_MAX - 1) return -1;
    if (!process->mz && ((uint16_t)frame->cs != process->segment ||
                         (uint16_t)guest->outer.ss != process->segment)) return -1;
    size_t limit;
    const unsigned char *code = dos_bytes(frame->cs, frame->eip, &limit);
    return limit >= 2 && code[0] == 0xcd ? code[1] : -1;
}

int k32_dos16_trap(struct k32_frame *frame, uint32_t cr2)
{
    if (!vm86.active || (uintptr_t)frame != vm86.stack_top - sizeof(struct vm86_frame)) return 0;
    struct vm86_frame *guest = (void *)frame;
    if (frame->eflags & 0x3000u) return 0;

    struct dos_process *process = vm86.process;
    enum k32_user_reason reason = K32_USER_FAULTED;
    if (k32_pic_dispatch(frame->vector)) {
        if (frame->vector != K32_IRQ0_VECTOR || ++vm86.irqs < vm86.budget) return 1;
        reason = K32_USER_TIMED_OUT;
    } else {
        int service = software_interrupt(guest);
        if (service == 0x20) reason = K32_USER_EXITED;
        if (service == 0x21) {
            if (!dos_int21(guest)) {
                if (vm86.key == DOS_KEY_NONE) return 1;
                vm86.input_frame = *guest;
                return 2;
            }
            reason = K32_USER_EXITED;
        }
        if (service == 0x10 && process->mz && dos_video(frame)) {
            frame->eip = (uint16_t)(frame->eip + 2);
            return 1;
        }
    }
#ifdef K32_DOS16
    if (process == &vm86.child && reason != K32_USER_TIMED_OUT) {
        uint16_t status = reason == K32_USER_EXITED ? process->status : 0x0200 | (uint8_t)frame->vector;
        resume_parent(guest, status);
        return 1;
    }
#endif
    vm86.result->reason = reason;
    vm86.result->status = reason == K32_USER_EXITED ? process->status :
                          reason == K32_USER_TIMED_OUT ? K_ETIMEDOUT : K_EFAULT;
    vm86.result->vector = frame->vector;
    vm86.result->error = frame->error;
    vm86.result->cs = frame->cs & 0xffff;
    vm86.result->eip = frame->eip;
    vm86.result->cr2 = cr2;
    vm86.result->delivered = vm86.irqs;
    vm86.active = false;
    return 2;
}

static int wait_key(const struct k_hal *hal)
{
    if (!hal->read_char || !hal->idle) return K_ENODEV;
    int byte;
    while ((byte = hal->read_char()) == K32_SERIAL_EMPTY) hal->idle();
    if (byte < 0) return K_EIO;
    if (byte == '\n') byte = '\r';
    if (vm86.key == DOS_KEY_ECHO) {
        char echo = (char)byte;
        vm86.write(&echo, 1);
    }
    set_byte(&vm86.input_frame.outer.core.eax, byte);
    vm86.input_frame.outer.core.eflags &= ~CARRY;
    vm86.key = DOS_KEY_NONE;
    return K_OK;
}

int k32_dos16_run(struct k_pmm *pmm, const struct k_hal *hal, uintptr_t stack_top,
                  const struct k32_com_request *request, struct k32_launch_result *result)
{
    if (!request || !result || !request->bytes || !request->size || !request->budget ||
        request->budget > K32_USER_MAX_BUDGET || !hal->write ||
        (request->tail_size && !request->tail)) return K_EINVAL;
    const struct k32_mz_image *mz = request->mz;
    if ((!mz && request->size > K32_DOS_COM_MAX) || request->tail_size > K32_DOS_TAIL_MAX)
        return K_ERANGE;
    if ((!mz && !com_image(request->bytes, request->size)) ||
        !com_tail(request->tail, request->tail_size)) return K_EINVAL;
    unsigned pages = mz ? (mz->memory_bytes + K_PAGE_SIZE - 1) / K_PAGE_SIZE : GUEST_PAGES;
    uint32_t flags;
    __asm__ volatile("pushfl; popl %0" : "=r"(flags));
    if ((flags & 0x600) || vm86.active || !k32_pit_armed()) return K_EBUSY;
    const struct k32_vm *vm = k32_hal_elf_vm();
    const uint32_t *original = hal->phys_to_virt(vm->tables);
    if (!original || vm->pmm != pmm || vm->user_first || vm->elf_pages) return K_EFAULT;
    /* Promoting PDE0 must not expose any existing supervisor mappings. */
    for (unsigned i = 0; i < K_PAGE_SIZE / sizeof(*original); ++i)
        if (original[i] & USER) return K_EBUSY;
    for (unsigned i = 0; i < pages; ++i)
        if (original[guest_page(GUEST_SEGMENT) + i]) return K_EBUSY;
#ifdef K32_DOS16
    if (!mz)
        for (unsigned i = 0; i < GUEST_PAGES; ++i)
            if (original[guest_page(CHILD_SEGMENT) + i]) return K_EBUSY;
#endif

    uint32_t available = pmm->available;
    uint64_t first;
    int error = k_pages_alloc(pmm, 2 + pages, &first);
    if (error) return error;
    uint32_t *directory = hal->phys_to_virt(first);
    uint32_t *table = hal->phys_to_virt(first + K_PAGE_SIZE);
    unsigned char *bytes = hal->phys_to_virt(first + 2 * K_PAGE_SIZE);
    if (!directory || !table || !bytes) {
        error = K_EFAULT;
        goto free;
    }
    memcpy(directory, vm->directory, K_PAGE_SIZE);
    memcpy(table, original, K_PAGE_SIZE);
    directory[0] = ((uint32_t)first + K_PAGE_SIZE) | PRESENT | WRITABLE | USER;
    vm86.parent = (struct dos_process){.physical = first + 2 * K_PAGE_SIZE, .bytes = bytes,
                                       .segment = GUEST_SEGMENT, .drive = 1, .pages = pages, .mz = mz != NULL};
    map_guest(table, &vm86.parent, true);
    const uint16_t load_segment = GUEST_SEGMENT + K32_MZ_PSP_BYTES / 16;
    if (mz) {
        stage_psp(&vm86.parent, GUEST_SEGMENT, request, mz->memory_bytes);
        k32_mz_load(request->bytes, mz, bytes + K32_MZ_PSP_BYTES, load_segment);
    } else {
        stage_com(&vm86.parent, GUEST_SEGMENT, request);
    }
    vm86.process = &vm86.parent;
    vm86.stack_top = stack_top;
    vm86.write = hal->write;
    vm86.result = result;
    vm86.budget = request->budget;
#ifdef K32_DOS16
    vm86.volume = request->volume;
    vm86.pmm = pmm;
    vm86.hal = hal;
    vm86.root = (uint32_t)first;
    vm86.table = table;
#endif
    vm86.active = true;

    struct k32_fp_context fp;
    k32_fp_enter(&fp, flags);
    uint32_t cr4 = 0;
    if (x86_i386_cpu_features(flags) & X86_CPUID_VME) {
        __asm__ volatile("mov %%cr4,%0" : "=r"(cr4) :: "memory");
        if (cr4 & CR4_VME) __asm__ volatile("mov %0,%%cr4" :: "r"(cr4 & ~CR4_VME) : "memory");
    }
    select_directory((uint32_t)first);
    if (mz) {
        const struct vm86_frame entry = {
            .outer = {
                .core = {.eip = mz->ip, .cs = load_segment + mz->cs,
                         .eflags = K32_EFLAGS_VM | K32_USER_ENTRY_FLAGS,
                         .ds = 16, .es = 16, .fs = 16, .gs = 16},
                .esp = mz->sp, .ss = load_segment + mz->ss,
            },
            .es = GUEST_SEGMENT, .ds = GUEST_SEGMENT, .fs = GUEST_SEGMENT, .gs = GUEST_SEGMENT,
        };
        k32_resume_user(&entry.outer);
    } else {
        k32_enter_vm86(GUEST_SEGMENT);
    }
    while (vm86.key != DOS_KEY_NONE) {
        error = wait_key(hal);
        if (error) break;
        k32_resume_user(&vm86.input_frame.outer);
    }
    select_directory((uint32_t)vm->root);
    if (cr4 & CR4_VME) __asm__ volatile("mov %0,%%cr4" :: "r"(cr4) : "memory");
    k32_fp_leave(&fp);
    if ((!error && vm86.active) || k32_pic_irq0_in_service()) error = K_EFAULT;
#ifdef K32_DOS16
    drop_child();
    drop_jft(&vm86.parent);
#endif
    memset(&vm86, 0, sizeof(vm86));
free:
    if (k_pages_free(pmm, first, 2 + pages) || pmm->available != available) __builtin_trap();
    return error;
}

#ifdef K32_VM86_TEST
extern const unsigned char k32_dos21_fixture[], k32_dos21_fixture_end[];

int k32_vm86_probe(struct k_pmm *pmm, const struct k_hal *hal, uintptr_t stack_top)
{
    /* Return via the PSP, try OUT, read a supervisor page, loop, and exit. */
    const unsigned char programs[][7] = {
        {0xc3}, {0xe6, 0x80}, {0x31, 0xc0, 0x8e, 0xd8, 0xa1, 0x00, 0x50}, {0xeb, 0xfe},
        {0xc3}, {0xb4, 0x00, 0xcd, 0x21}
    };
    const uint32_t vectors[] = {13, 13, 14, K32_IRQ0_VECTOR, 13, 13, 13};
    const uint32_t ips[] = {0, 0x100, 0x104, 0x100, 0, 0x102, 0};
    const unsigned service_case = sizeof(programs) / sizeof(programs[0]);
    const size_t service_bytes = (uintptr_t)k32_dos21_fixture_end - (uintptr_t)k32_dos21_fixture;
    for (unsigned i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        struct k32_com_request request = {
            .bytes = i == service_case ? k32_dos21_fixture : programs[i],
            .size = i == service_case ? service_bytes : sizeof(programs[i]),
            .budget = 3,
        };
        struct k32_launch_result result = {0};
        int error = k32_dos16_run(pmm, hal, stack_top, &request, &result);
        if (error) return error;
        enum k32_user_reason reason = i == 0 || i >= 4 ? K32_USER_EXITED :
                                      i == 3 ? K32_USER_TIMED_OUT : K32_USER_FAULTED;
        uint32_t status = i == service_case ? 0x2a : reason == K32_USER_EXITED ? 0 :
                          reason == K32_USER_TIMED_OUT ? K_ETIMEDOUT : K_EFAULT;
        if (result.reason != reason || result.vector != vectors[i] || result.status != status ||
            (i != service_case && result.eip != ips[i]) || result.cs != GUEST_SEGMENT ||
            result.cr2 != (i == 2 ? 0x5000u : 0) || (i == 3 && result.delivered != 3)) return K_EFAULT;
        k_log(hal, "K32 VM86 case=");
        k_log_hex(hal, i);
        k_log(hal, " vector=");
        k_log_hex(hal, result.vector);
        k_log(hal, " irqs=");
        k_log_hex(hal, result.delivered);
        k_log(hal, " status=");
        k_log_hex(hal, reason == K32_USER_EXITED ? result.status : 0);
        k_log(hal, "\n");
    }
    k_log(hal, "K32 VM86 isolation and restart OK\n");
    return K_OK;
}
#endif
