/* SPDX-License-Identifier: BSD-2-Clause */
#include "dos16.h"
#include "dos_mz.h"
#include "launch.h"
#include "fpu.h"
#include "pit.h"
#include "vm32.h"
#include "vm86_clock.h"
#include "vm86_flags.h"
#include "../x86/cpuid32.h"
#ifdef K32_DOS16
#include "console.h"
#include "shell_serial.h"
#include "port_io.h"
#include <bsd/dos_cp437.h>
#include <bsd/dos_error_policy.h>
#include <bsd/dos_find.h>
#include <bsd/dos_local_share.h>
#include <bsd/dos_mcb.h>
#include <bsd/dos_record_lock.h>
#endif
#include <string.h>

enum { GUEST_SEGMENT = 0x5000, CHILD_SEGMENT = 0x6000,
       SEGMENT_BYTES = 0x10000, GUEST_PAGES = SEGMENT_BYTES / K_PAGE_SIZE,
       PRESENT = 1, WRITABLE = 2, USER = 4, CARRY = 1, CR4_VME = 1, DOS_TEXT_LIMIT = 4096,
       DOS_GUEST_FLAGS = K32_VM86_USER_FLAGS,
       PSP_JFT = 0x18, DOS_JFT_SIZE = 20, DOS_FIRST_FILE = 5,
       PSP_INT22 = 0x0a, PSP_FCBS = 0x5c, DOS_FCB_BYTES = 16, EXEC_PARAMS_BYTES = 14, DOS_PATH_BYTES = 64 };

struct vm86_frame {
    struct k32_user_frame outer;
    uint32_t es, ds, fs, gs;
};
_Static_assert(sizeof(struct vm86_frame) == 92, "virtual-8086 frame");

#ifdef K32_DOS16
enum { DOS_READ_ONLY, DOS_WRITE_ONLY, DOS_READ_WRITE, DOS_READ_PRESERVE_ACCESS_DATE = 4 };
enum { ZERO = 0x40 };
enum { PSP_HEADER_PARAGRAPHS = 16 };
enum { DOS_OPEN_ACCESS = 0x0f, DOS_OPEN_SHARE = 0x70, DOS_OPEN_NO_INHERIT = 0x80 };
enum { DOS_FILE_FAT, DOS_FILE_CONSOLE, DOS_FILE_NULL, DOS_FILE_PRINTER, DOS_FILE_AUX, DOS_FILE_UNAVAILABLE };
enum { DOS_FCB_RECORD_BYTES = 37, DOS_FCB_EXTENDED_HEADER = 7, DOS_FCB_PRIVATE_OFFSET = 24 };
enum { DOS_STDIN = 0, DOS_STDOUT = 1, DOS_STDERR = 2,
       DOS_CONSOLE_INPUT_INFO = 0x0081, DOS_CONSOLE_OUTPUT_INFO = 0x0082,
       DOS_NAMED_CONSOLE_INFO = 0x8093, DOS_CON_RAW = 0x20, DOS_CON_NO_EOF = 0x40,
       DOS_CON_MODE = DOS_CON_RAW | DOS_CON_NO_EOF, DOS_CON_BOOT = 1,
       DOS_NULL_INFO = 0x80c4, DOS_PRINTER_INFO = 0x80e0, DOS_AUX_INFO = 0x80e0, DOS_LOCAL_B_INFO = 1, DOS_FILE_NOT_WRITTEN = 0x0040 };
enum { DOS_FAIL_IF_PRESENT, DOS_OPEN_EXISTING, DOS_TRUNCATE_EXISTING, DOS_CREATE_MISSING = 0x10 };
enum { DOS_SHARING_VIOLATION = 32 };
enum { DOS_MESSAGE_SLOTS = 5, DOS_MESSAGE_FILE_SLOTS = 4, DOS_MESSAGE_FILE_SEGMENT = 1 };
enum { CHILD_ENV_SEGMENT = CHILD_SEGMENT + SEGMENT_BYTES / 16,
       PSP_ENV_SEGMENT = 0x2c, EXEC_ENV_LIMIT = 4096 };
/* Duplicated JFT bindings share a description. Keep the independent
 * 126-description pool and its public byte IDs at their existing size. */
enum { JFT_SEGMENT = CHILD_ENV_SEGMENT + 2 * K_PAGE_SIZE / 16,
       DOS_JFT_MAX = 128, DOS_FILE_SLOTS = 63 };
enum { SFT_SEGMENT = JFT_SEGMENT + K_PAGE_SIZE / 16,
       SFT_ROWS = DOS_FIRST_FILE + 2 * DOS_FILE_SLOTS, SFT_PAGES = 2 };
_Static_assert(SFT_ROWS <= 0xff && DOS_JFT_MAX <= 0xff, "reserve FFh for a closed JFT slot");
enum { RESIDENT_STACK_SEGMENT = SFT_SEGMENT + SFT_PAGES * K_PAGE_SIZE / 16,
       RESIDENT_STACK_SP = K_PAGE_SIZE - 6, RESIDENT_VECTOR = 0x60, RESIDENT_EXIT = 0x0300 };
enum { NLS_SEGMENT = RESIDENT_STACK_SEGMENT + K_PAGE_SIZE / 16 };

/* The public projection follows the Classic16 stride and field offsets. */
struct dos_sft_row {
    uint16_t references, mode;
    uint8_t attributes;
    uint16_t device_info;
    uint32_t dpb;
    uint16_t first_cluster;
    uint16_t time, date;
    uint32_t size, position;
    uint8_t reserved[7], name[11], tail[16];
} __attribute__((packed));

struct dos_block_header {
    uint32_t next;
    uint16_t attributes, strategy, interrupt;
    uint8_t units, reserved[7];
} __attribute__((packed));
_Static_assert(sizeof(struct dos_block_header) == 18, "DOS block device header");

struct dos_dpb {
    uint8_t drive, unit;
    uint16_t sector_bytes;
    uint8_t cluster_mask, cluster_shift;
    uint16_t first_fat;
    uint8_t copies;
    uint16_t root_entries, first_data, last_cluster, fat_sectors, first_root;
    uint32_t driver;
    uint8_t media, accessed;
    uint32_t next;
    uint16_t next_free, free_clusters;
} __attribute__((packed));
_Static_assert(sizeof(struct dos_dpb) == 33 && offsetof(struct dos_dpb, next) == 25,
               "DOS drive parameter block layout");

struct dos_cds {
    char path[3 + DOS_PATH_BYTES];
    uint16_t flags;
    uint32_t dpb;
    uint16_t directory, redirector[2], root_offset;
    uint8_t reserved[7];
} __attribute__((packed));
_Static_assert(sizeof(struct dos_cds) == 88 && offsetof(struct dos_cds, dpb) == 69,
               "DOS current directory structure layout");

enum { DOS_CDS_COUNT = 2, DOS_CDS_LOCAL = 0x4000 };

/* Classic16's default CP437 filename ranges and terminators. */
static const uint8_t cp437_filename[24] = {
    22, 0, 1, 33, 255, 0, 127, 127, 2, 14,
    '.', '"', '/', '\\', '[', ']', ':', '|', '<', '>', '+', '=', ';', ','
};

struct dos_sft {
    uint32_t next;
    uint16_t count;
    struct dos_sft_row rows[SFT_ROWS];
    struct dos_block_header block;
    uint8_t critical_error, in_dos;
    struct dos_dpb dpb;
    /* AH=52h points at first_dpb, following the current guest's first MCB. */
    uint16_t first_mcb;
    uint32_t first_dpb, first_sft;
    uint32_t clock_device, console_device;
    uint16_t sector_bytes;
    uint32_t buffer_info, first_cds, fcb_sft;
    uint16_t keep_fcb;
    uint8_t block_units, cds_count;
    uint8_t selected_jft[DOS_JFT_MAX];
    uint8_t media_descriptor;
    uint16_t dbcs_length, dbcs_end;
    uint8_t filename[sizeof(cp437_filename)];
    struct dos_cds cds[DOS_CDS_COUNT];
} __attribute__((packed));
_Static_assert(sizeof(struct dos_sft_row) == 59, "DOS SFT row stride");
_Static_assert(offsetof(struct dos_sft_row, dpb) == 7 && offsetof(struct dos_sft_row, name) == 32,
               "DOS SFT drive pointer and short name");
_Static_assert(offsetof(struct dos_sft, rows) == 6 && sizeof(struct dos_sft) <= SFT_PAGES * K_PAGE_SIZE,
               "DOS SFT header and page extent");
_Static_assert(offsetof(struct dos_sft, first_cds) - offsetof(struct dos_sft, first_dpb) == 22 &&
               offsetof(struct dos_sft, cds_count) - offsetof(struct dos_sft, first_dpb) == 33,
               "DOS list of lists drive fields");

/* Case conversion and collation share this read-only table page. */
extern const uint8_t k32_dos_country_case[12];
struct dos_nls_tables {
    uint16_t lower_length;
    uint8_t lower[256];
    uint16_t collate_length;
    uint8_t collate[256];
    uint8_t case_callback[sizeof(k32_dos_country_case)];
    uint16_t upper_length;
    uint8_t upper[sizeof(cp437_upper)];
};
_Static_assert(offsetof(struct dos_nls_tables, collate) == 0x104 &&
               sizeof(struct dos_nls_tables) <= K_PAGE_SIZE, "VM86 CP437 callback layout");

struct dos_country_reply {
    uint8_t selector;
    uint16_t length, country, page;
    uint8_t info[34];
} __attribute__((packed));
_Static_assert(sizeof(struct dos_country_reply) == 41, "DOS extended country record");

enum { DOS_DTA_SIGNATURE = 0xbd16, DOS_DTA_END = UINT16_MAX, DOS_DTA_DRIVE_B = 1 };

struct dos_dta_header {
    uint16_t signature, cursor;
    uint8_t attributes, mask[11];
    uint16_t directory;
    uint8_t drive;
    uint16_t token;
} __attribute__((packed));

_Static_assert(sizeof(struct dos_dta_header) == offsetof(struct bsd_dos_find_dta, attributes),
               "public DOS search header");

struct exec_environment {
    const unsigned char *source;
    size_t length;
};

struct dos_file {
    struct k_fat_ref reference;
    uint32_t position, size, fcb_generation;
    uint16_t references, fcb_owner, fcb_creator;
    uint8_t access, kind, sharing, console_mode;
    bool written : 1, no_inherit : 1, preserve_access_date : 1;
};
/* Two JFTs and a transient DUP2 reference. FCBs own separate descriptions. */
_Static_assert(2 * DOS_JFT_MAX + 1 <= UINT16_MAX, "DOS handle reference count");

enum { DOS_CON_TEXT_MAX = 254 };
struct dos_console_line {
    unsigned char bytes[DOS_CON_TEXT_MAX + 2];
    uint16_t used, next, end;
};

#endif

struct dos_process {
    uint64_t physical;
    unsigned char *bytes;
    size_t memory_bytes;
    uint16_t segment, dta_segment, dta_offset;
    uint16_t status;
    uint8_t drive;
    bool break_check;
    bool guest_if, mz;
#ifdef K32_DOS16
    uint16_t child_status;
    uint16_t last_error;
    uint64_t search_generation;
    uint16_t search_token;
    uint32_t message_addresses[DOS_MESSAGE_SLOTS];
    uint16_t break_handler;
    bool break_active;
    struct vm86_frame break_caller;
    /* One suspended INT 23h per PSP. FFh retires a replaced binding. */
    uint8_t break_length, break_line[DOS_CON_TEXT_MAX];
    uint32_t stdin_revision, line_revision;
    uint16_t line_owner;
    uint8_t line_length;
    uint16_t critical_handler;
    uint16_t resident_handler;
    uint64_t mcb_physical;
    unsigned char *mcb_page;
    struct bsd_dos_mcb_arena mcb;
    uint8_t critical_error;
    bool critical_active;
    struct vm86_frame critical_caller;
    char critical_open_path[DOS_PATH_BYTES];
    uint64_t env_physical;
    unsigned char *environment;
    unsigned env_pages;
    uint64_t jft_physical;
    unsigned char *jft;
    unsigned jft_count;
    struct dos_file *handles[DOS_JFT_MAX];
#endif
};

static struct {
    uintptr_t stack_top;
    struct dos_process parent, *process;
    void (*write)(const char *, size_t);
    struct k32_launch_result *result;
    uint32_t budget, irqs;
    struct k32_vm86_clock clock;
    bool active, verify;
#ifdef K32_DOS16
    bool input_wait;
    struct vm86_frame input_frame;
    struct k_fat *volume;
    struct k_block floppy;
    struct k_pmm *pmm;
    const struct k_hal *hal;
    uint32_t root, *table;
    uint64_t sft_physical;
    struct dos_sft *sft;
    uint64_t nls_physical;
    struct dos_nls_tables *nls;
    struct dos_process child, *selected_psp;
    uint8_t memory_strategy;
    bool dbcs_interim;
    uint16_t country;
    unsigned resident_pages;
    bool resident_active;
    struct vm86_frame parent_frame;
    struct k32_fp_context parent_fp;
    struct dos_file standard_input, standard_output, files[2 * DOS_FILE_SLOTS];
    struct dos_console_line *cooked;
    uint16_t raw_used;
    char cwd[13];
    uint16_t cwd_cluster;
    struct bsd_dos_lock_table locks;
#endif
} vm86;

#ifdef K32_DOS16
/* Tokens stay unique when EXEC or a later shell launch reuses a PSP segment. */
static uint16_t last_search_token;
static uint32_t last_fcb_token;
#endif

extern void k32_enter_vm86(uint32_t segment);
extern void k32_resume_user(const struct k32_user_frame *frame);

static void set_word(uint32_t *reg, uint16_t value)
{
    *reg = (*reg & 0xffff0000u) | value;
}

static void dos_error(struct k32_frame *frame, uint16_t code)
{
#ifdef K32_DOS16
    vm86.process->last_error = code;
#endif
    set_word(&frame->eax, code);
    frame->eflags |= CARRY;
}

static void set_byte(uint32_t *reg, uint8_t value)
{
    *reg = (*reg & 0xffffff00u) | value;
}

#ifdef K32_DOS16
static void dos_mux_error(struct k32_frame *frame, uint16_t code)
{
    dos_error(frame, code);
    set_word(&frame->eax, 0x1200 | code);
}

static void dos_extended_error(struct k32_frame *frame, uint16_t code)
{
    static const uint8_t policy[][4] = { BSD_DOS_ERROR_POLICY };
    uint16_t class_action = 0x0d04;
    uint16_t locus = 0x0100;
    for (unsigned i = 0; i < sizeof(policy) / sizeof(policy[0]); ++i) {
        if (policy[i][0] != code) continue;
        class_action = (uint16_t)policy[i][1] << 8 | policy[i][2];
        locus = (uint16_t)policy[i][3] << 8;
        break;
    }
    set_word(&frame->eax, code);
    set_word(&frame->ebx, class_action);
    set_word(&frame->ecx, locus | (uint8_t)frame->ecx);
}
#endif

static unsigned char *dos_bytes(uint32_t segment, uint16_t offset, size_t *limit)
{
    uint32_t linear = ((segment & 0xffff) << 4) + offset;
    const struct dos_process *process = vm86.process;
    uint32_t base = (uint32_t)process->segment << 4;
    size_t size = process->memory_bytes;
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

/* Stacks and callback frames must remain in the active program's private arena,
 * even when another mapped region is available to data pointers. */
static unsigned char *dos_stack_bytes(uint32_t segment, uint16_t offset, size_t *limit)
{
    const struct dos_process *process = vm86.process;
    uint32_t linear = ((segment & 0xffff) << 4) + offset;
    uint32_t base = (uint32_t)process->segment << 4;
    *limit = 0;
    if (linear < base || linear >= base + process->memory_bytes) return NULL;
    uint32_t start = linear - base;
    *limit = process->memory_bytes - start;
    size_t segment_left = SEGMENT_BYTES - (size_t)offset;
    if (*limit > segment_left) *limit = segment_left;
    return process->bytes + start;
}

static bool dos_stack_position(uint32_t segment, uint16_t offset)
{
    uint32_t linear = ((segment & 0xffff) << 4) + offset;
    uint32_t base = (uint32_t)vm86.process->segment << 4;
    return linear >= base && linear <= base + vm86.process->memory_bytes;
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
    const unsigned pages = (process->memory_bytes + K_PAGE_SIZE - 1) / K_PAGE_SIZE;
    map_guest_pages(table, process->segment, (uint32_t)process->physical, pages, present);
#ifdef K32_DOS16
    if (process->mcb_page)
        map_guest_pages(table, process->segment - K_PAGE_SIZE / 16,
                        (uint32_t)process->mcb_physical, 1, present);
    map_guest_pages(table, CHILD_ENV_SEGMENT, (uint32_t)process->env_physical,
                    process->env_pages, present);
    if (process->jft)
        map_guest_pages(table, JFT_SEGMENT, (uint32_t)process->jft_physical, 1, present);
#endif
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
                      const struct k32_com_request *request)
{
    process->guest_if = true;
    unsigned char *psp = process->bytes;
    memset(psp, 0, (process->memory_bytes + K_PAGE_SIZE - 1) & ~(K_PAGE_SIZE - 1));
    psp[0] = 0xcd;
    psp[1] = 0x20;
    const uint16_t top = process->segment + process->memory_bytes / 16;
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
#ifdef K32_DOS16
    memset(process->mcb_page, 0, K_PAGE_SIZE);
    if (!bsd_dos_mcb_init(&process->mcb, process->segment, top) ||
        !bsd_dos_mcb_publish(&process->mcb, process->mcb_page + K_PAGE_SIZE - 16,
                             process->bytes, process->memory_bytes)) __builtin_trap();
#endif
}

static uint16_t dos_visible_flags(const struct k32_frame *frame)
{
    return (uint16_t)((frame->eflags & ~K32_VM86_VIRTUAL_IF) |
                      (vm86.process->guest_if ? K32_VM86_VIRTUAL_IF : 0));
}

static void stage_com(struct dos_process *process, uint16_t parent, const struct k32_com_request *request)
{
    stage_psp(process, parent, request);
    memcpy(process->bytes + 0x100, request->bytes, request->size);
}

#ifdef K32_DOS16
static void dos_success(struct k32_frame *frame, uint16_t value)
{
    set_word(&frame->eax, value);
    frame->eflags &= ~CARRY;
}

static bool dos_admit_sft(void);
static bool dos_admit_nls(void);

static void dos_dbcs(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    switch ((uint8_t)frame->eax) {
    case 0:
        if (!dos_admit_sft()) {
            set_byte(&frame->eax, 0xff);
            break;
        }
        set_word(&guest->ds, SFT_SEGMENT);
        set_word(&frame->esi, offsetof(struct dos_sft, dbcs_end));
        break;
    case 1:
        vm86.dbcs_interim = (frame->edx & 1u) != 0;
        break;
    case 2:
        set_byte(&frame->edx, vm86.dbcs_interim);
        break;
    default:
        set_byte(&frame->eax, 0xff);
        break;
    }
}

static bool dos_country_supported(uint16_t country)
{
    return country == 1 || country == 44;
}

/* AH=38h returns just the 34-byte info field. AX=6501h includes
   the seven-byte prefix and reports only the bytes actually copied. */
static void dos_country_info(struct vm86_frame *guest, bool extended)
{
    struct k32_frame *frame = &guest->outer.core;
    const uint16_t bx = (uint16_t)frame->ebx, dx = (uint16_t)frame->edx;
    const uint8_t selector = (uint8_t)frame->eax;
    uint16_t country;
    if (extended) {
        if ((uint16_t)frame->ecx < 5) return dos_error(frame, 1);
        if (bx != UINT16_MAX && bx != 437) return dos_error(frame, 2);
        country = dx == UINT16_MAX ? vm86.country : dx;
    } else {
        country = selector == 0xff ? bx : selector == 0 ? vm86.country : selector;
    }
    if (!dos_country_supported(country)) return dos_error(frame, 2);
    if (!extended && dx == UINT16_MAX) {
        vm86.country = country;
    } else {
        const bool uk = country == 44;
        struct dos_country_reply reply = {
            .selector = 1, .country = country, .page = 437,
            .info = {[0] = uk, [2] = uk ? 0x9c : '$', [7] = ',', [9] = '.',
                     [11] = uk ? '-' : '/', [13] = ':', [16] = 2, [22] = ','},
        };
        size_t size = extended ? sizeof(reply) : sizeof(reply.info);
        if (extended && (uint16_t)frame->ecx < size) size = (uint16_t)frame->ecx;
        size_t limit;
        unsigned char *dest = extended ? dos_bytes(guest->es, (uint16_t)frame->edi, &limit) :
                                         dos_bytes(guest->ds, dx, &limit);
        if (limit < size) return dos_error(frame, 5);
        if (!dos_admit_nls()) return dos_error(frame, 8);
        const uint16_t callback[] = {offsetof(struct dos_nls_tables, case_callback), NLS_SEGMENT};
        memcpy(reply.info + 18, callback, sizeof(callback));
        reply.length = size - 3;
        memcpy(dest, extended ? (const void *)&reply : reply.info, size);
        if (extended) set_word(&frame->ecx, size);
    }
    if (!extended) set_word(&frame->ebx, country);
    frame->eflags &= ~CARRY;
}

static void dos_nls_table(struct vm86_frame *guest, uint16_t segment, uint16_t offset)
{
    struct k32_frame *frame = &guest->outer.core;
    const uint16_t page = (uint16_t)frame->ebx, country = (uint16_t)frame->edx;
    const uint16_t pointer[] = {offset, segment};
    const size_t size = 1 + sizeof(pointer);
    if ((uint16_t)frame->ecx < size) return dos_error(frame, 1);
    if ((page != UINT16_MAX && page != 437) ||
        (country != UINT16_MAX && !dos_country_supported(country)))
        return dos_error(frame, 2);

    size_t limit;
    unsigned char *record = dos_bytes(guest->es, (uint16_t)frame->edi, &limit);
    if (limit < size) return dos_error(frame, 5);
    if (!(segment == NLS_SEGMENT ? dos_admit_nls() : dos_admit_sft())) return dos_error(frame, 8);

    record[0] = (uint8_t)frame->eax;
    memcpy(record + 1, pointer, sizeof(pointer));
    set_word(&frame->ecx, size);
    frame->eflags &= ~CARRY;
}

static uint8_t dos_upper(uint8_t byte)
{
    return byte >= 0x80 ? cp437_upper[byte - 0x80] : bsd_dos_short_upper(byte);
}

static void dos_nls(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    uint8_t selector = (uint8_t)frame->eax;
    switch (selector) {
    case 1:
        return dos_country_info(guest, true);
    case 2: case 4:
        return dos_nls_table(guest, NLS_SEGMENT, offsetof(struct dos_nls_tables, upper_length));
    case 3:
        return dos_nls_table(guest, NLS_SEGMENT, offsetof(struct dos_nls_tables, lower_length));
    case 5:
        return dos_nls_table(guest, SFT_SEGMENT, offsetof(struct dos_sft, filename));
    case 6:
        return dos_nls_table(guest, NLS_SEGMENT, offsetof(struct dos_nls_tables, collate_length));
    case 7:
        return dos_nls_table(guest, SFT_SEGMENT, offsetof(struct dos_sft, dbcs_length));
    case 0x20: case 0xa0:
        set_byte(&frame->edx, dos_upper((uint8_t)frame->edx));
        break;
    case 0x21: case 0x22: case 0xa1: case 0xa2: {
        size_t limit, count = (uint16_t)frame->ecx;
        unsigned char *bytes = dos_bytes(guest->ds, (uint16_t)frame->edx, &limit);
        if (!bytes) return dos_error(frame, 5);
        if ((selector & 0x7fu) == 0x22) {
            for (count = 0; count < limit && bytes[count]; ++count) {}
            if (count == limit) return dos_error(frame, 5);
        } else if (count > limit) return dos_error(frame, 5);
        for (size_t i = 0; i < count; ++i) bytes[i] = dos_upper(bytes[i]);
        break;
    }
    case 0x23: {
        uint8_t byte = dos_upper((uint8_t)frame->edx);
        set_byte(&frame->eax, byte == 'Y' ? 1 : byte == 'N' ? 0 : 2);
        break;
    }
    default:
        return dos_error(frame, 1);
    }
    frame->eflags &= ~CARRY;
}

static void dos_code_page(struct k32_frame *frame)
{
    switch ((uint8_t)frame->eax) {
    case 1:
        set_word(&frame->ebx, 437);
        set_word(&frame->edx, 437);
        break;
    case 2:
        if ((uint16_t)frame->ebx != 437) return dos_error(frame, 2);
        break;
    default:
        return dos_error(frame, 1);
    }
    frame->eflags &= ~CARRY;
}

static void dos_memory(struct vm86_frame *guest, uint8_t function)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_process *process = vm86.process;
    uint16_t value = (uint16_t)frame->eax, largest = 0;
    bool changed = false;
    /* Allocations and changes to an unmapped arena cannot be returned safely. */
    if (vm86.selected_psp != process) return dos_error(frame, BSD_DOS_MCB_INVALID);
    if (!process->mcb_page ||
        !bsd_dos_mcb_check(&process->mcb, process->mcb_page + K_PAGE_SIZE - 16,
                           process->bytes, process->memory_bytes)) {
        dos_error(frame, BSD_DOS_MCB_DESTROYED);
        return;
    }
    int error;
    if (function == 0x48)
        error = bsd_dos_mcb_allocate(&process->mcb, (uint16_t)frame->ebx,
                                     vm86.memory_strategy, &value, &largest);
    else if (function == 0x49)
        error = bsd_dos_mcb_free(&process->mcb, (uint16_t)guest->es);
    else
        error = bsd_dos_mcb_resize(&process->mcb, (uint16_t)guest->es,
                                   (uint16_t)frame->ebx, &largest, &changed);
    if ((!error || changed) &&
        !bsd_dos_mcb_publish(&process->mcb, process->mcb_page + K_PAGE_SIZE - 16,
                             process->bytes, process->memory_bytes)) __builtin_trap();
    if (error) {
        if (error == BSD_DOS_MCB_NO_MEMORY) set_word(&frame->ebx, largest);
        dos_error(frame, error);
    } else {
        dos_success(frame, function == 0x48 ? value : 0);
    }
}

enum { DOS_CWD_BYTES = BSD_DOS_PATH_BYTES };
enum dos_path_mode { DOS_PATH_FILE, DOS_PATH_DRIVE_RELATIVE, DOS_PATH_OPEN };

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

enum { PRINTER_STATUS = 1, PRINTER_CONTROL = 2, PRINTER_STROBE = 1,
       PRINTER_IO_FAILED = 31, PRINTER_RETRY_POLLS = 1024 };
static uint16_t printer_port;
enum { AUX_DATA = 0, AUX_IER = 1, AUX_FIFO = 2, AUX_LINE = 3, AUX_MODEM = 4,
       AUX_STATUS = 5, AUX_RX_READY = 1, AUX_TX_READY = 0x20, AUX_RX_ERRORS = 0x9e,
       AUX_FIFO_ENABLE = 1, AUX_FIFO_RESET_RX = 2, AUX_FIFO_RESET_TX = 4,
       AUX_RETRY_POLLS = 1024 };
static uint16_t aux_port;
static bool aux_line_error;

void k32_dos16_probe_bios_devices(void)
{
    uint16_t base;
    /* Snapshot the BIOS ports before low memory is unmapped. */
    __asm__ volatile("movw 0x408,%0" : "=r"(base) :: "memory");
    if ((base == 0x378 || base == 0x278 || base == 0x3bc) &&
        k32_in8(base + PRINTER_STATUS) != 0xff)
        printer_port = base;

    __asm__ volatile("movw 0x402,%0" : "=r"(base) :: "memory");
    if (base != 0x2f8 || k32_in8(base + AUX_STATUS) == 0xff) return;

    /* COM2 uses polling at 115200 8N1. IER and OUT2 remain clear. */
    aux_port = base;
    k32_out8(base + AUX_LINE, 3);
    k32_out8(base + AUX_IER, 0);
    k32_out8(base + AUX_MODEM, 3);
    k32_out8(base + AUX_LINE, 0x83);
    k32_out8(base + AUX_DATA, 1);
    k32_out8(base + AUX_IER, 0);
    k32_out8(base + AUX_LINE, 3);
    k32_out8(base + AUX_FIFO, AUX_FIFO_ENABLE | AUX_FIFO_RESET_RX | AUX_FIFO_RESET_TX);
}

static uint8_t dos_aux_status(void)
{
    if (!aux_port) return 0xff;
    uint8_t status = k32_in8(aux_port + AUX_STATUS);
    if (status != 0xff && (status & AUX_RX_ERRORS)) {
        aux_line_error = true;
        k32_out8(aux_port + AUX_FIFO, AUX_FIFO_ENABLE | AUX_FIFO_RESET_RX);
        status &= ~AUX_RX_READY;
    }
    return status;
}

static size_t dos_aux_write(const unsigned char *bytes, size_t count)
{
    size_t done = 0;
    unsigned retries = AUX_RETRY_POLLS;
    while (done < count) {
        uint8_t status = dos_aux_status();
        if (status == 0xff) break;
        if (!(status & AUX_TX_READY)) {
            if (!retries--) break;
            continue;
        }
        k32_out8(aux_port + AUX_DATA, bytes[done++]);
    }
    return done;
}

static bool dos_printer_ready_state(uint8_t status, uint8_t control)
{
    return (status & 0xb8) == 0x98 && (control & 0x3f) == 0x0c;
}

static bool dos_printer_ready(void)
{
    if (!printer_port) return false;
    uint8_t status = k32_in8(printer_port + PRINTER_STATUS);
    uint8_t control = k32_in8(printer_port + PRINTER_CONTROL);
    return dos_printer_ready_state(status, control);
}

static size_t dos_printer_write(const unsigned char *bytes, size_t count)
{
    size_t done = 0;
    unsigned retries = PRINTER_RETRY_POLLS;
    if (!printer_port) return 0;

    while (done < count) {
        uint8_t status = k32_in8(printer_port + PRINTER_STATUS);
        uint8_t control = k32_in8(printer_port + PRINTER_CONTROL);
        if (!dos_printer_ready_state(status, control)) {
            if (!retries--) break;
            continue;
        }
        k32_out8(printer_port, bytes[done++]);
        k32_out8(printer_port + PRINTER_CONTROL, control | PRINTER_STROBE);
        (void)k32_in8(printer_port + PRINTER_CONTROL);
        k32_out8(printer_port + PRINTER_CONTROL, control);
    }
    return done;
}

static uint8_t dos_character_kind(const char *name)
{
    unsigned char key[11];
    if (!bsd_dos_short_key(name, key, false)) {
        if (!memcmp(key, "NUL     ", 8)) return DOS_FILE_NULL;
        if (!memcmp(key, "CON     ", 8)) return DOS_FILE_CONSOLE;
        if (!memcmp(key, "AUX     ", 8) || !memcmp(key, "COM2    ", 8))
            return aux_port ? DOS_FILE_AUX : DOS_FILE_UNAVAILABLE;
        if (!memcmp(key, "PRN     ", 8) || !memcmp(key, "LPT1    ", 8))
            return printer_port ? DOS_FILE_PRINTER : DOS_FILE_UNAVAILABLE;
    }
    return DOS_FILE_FAT;
}

static int dos_path(uint32_t segment, uint16_t offset, char path[DOS_PATH_BYTES],
                    enum dos_path_mode mode)
{
    size_t limit;
    const unsigned char *input = dos_bytes(segment, offset, &limit);
    size_t n = 0;
    while (n < limit && n < DOS_PATH_BYTES && input[n]) ++n;
    if (n == limit) return 5;
    if (n == DOS_PATH_BYTES || !n) return 3;
    if (mode == DOS_PATH_OPEN && dos_character_kind((const char *)input) != DOS_FILE_FAT) {
        memcpy(path, input, n + 1);
        return 0;
    }
    size_t start = 0;
    if (n > 1 && input[1] == ':') {
        if ((input[0] != 'B' && input[0] != 'b') || (mode != DOS_PATH_DRIVE_RELATIVE && input[2] != '\\')) return 3;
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

    if (!dos_b_available()) return 15;
    return bsd_dos_normalize_b_path((const char *)path, vm86.process->drive == 1,
                                    vm86.cwd, canonical, out_size);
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
    bsd_dos_path_uppercase_cp437(canonical, size, cp437_upper);
    memcpy(buffer, canonical, size);
    dos_success(frame, 0);
}

static const unsigned char *dos_mux_string(uint32_t segment, uint16_t offset, size_t *length)
{
    size_t limit;
    const unsigned char *bytes = dos_bytes(segment, offset, &limit);
    for (*length = 0; *length < limit; ++*length)
        if (!bytes[*length]) return bytes;
    return NULL;
}

static void dos_mux_normalize(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    size_t length, limit;
    const unsigned char *source = dos_mux_string(guest->ds, (uint16_t)frame->esi, &length);
    unsigned char *target = dos_bytes(guest->es, (uint16_t)frame->edi, &limit);
    if (!source || length >= limit) return dos_mux_error(frame, 5);

    memmove(target, source, length + 1);
    for (size_t i = 0; i < length; ++i) {
        unsigned char byte = target[i];
        target[i] = byte >= 128 ? cp437_upper[byte - 128] :
                    byte == '/' ? '\\' : bsd_dos_short_upper(byte);
    }
}

static void dos_mux_sft(struct vm86_frame *guest);

static size_t dos_owned_window(const struct dos_process *process, uint32_t linear)
{
    for (unsigned i = 0; i < process->mcb.count; ++i) {
        const struct bsd_dos_mcb_block *block = &process->mcb.blocks[i];
        const uint32_t start = (uint32_t)block->segment * 16;
        const uint32_t end = start + (uint32_t)block->paragraphs * 16;
        if (block->owned && linear >= start && linear < end) return end - linear;
    }
    return 0;
}

static bool dos_owned_payload(const struct dos_process *process, uint32_t linear, unsigned size)
{
    return size && size <= dos_owned_window(process, linear);
}

static bool dos_message_address_valid(const struct dos_process *process, unsigned slot, uint32_t address)
{
    const uint16_t segment = address >> 16;
    if (segment == DOS_MESSAGE_FILE_SEGMENT) return slot < DOS_MESSAGE_FILE_SLOTS;
    return !address || dos_owned_payload(process, (uint32_t)segment * 16 + (uint16_t)address, 1);
}

/* INT 21h/AH=29h writes only the drive and 8.3 prefix.
 * Kernel16 returns the zero-extended parse status in AX. */
static bool dos_fcb_delimiter(unsigned char byte)
{
    if (byte <= ' ') return true;
    switch (byte) {
    case '.': case ':': case ';': case ',': case '=': case '+':
    case '"': case '[': case ']': case '<': case '>': case '|':
    case '/': case '\\': return true;
    default: return false;
    }
}

static bool dos_fcb_field(const unsigned char *source, size_t limit, size_t *offset,
                          unsigned char *field, size_t width, uint8_t *status)
{
    size_t written = 0;
    memset(field, ' ', width);
    while (*offset < limit && !dos_fcb_delimiter(source[*offset])) {
        unsigned char byte = source[(*offset)++];
        if ((byte == '*' || byte == '?') && !*status) *status = 1;
        if (byte == '*') {
            memset(field + written, '?', width - written);
            written = width;
        } else if (written < width) {
            field[written++] = byte < 128 ? bsd_dos_short_upper(byte) : cp437_upper[byte - 128];
        }
    }
    return *offset < limit;
}

static bool dos_fcb_separator(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == ';' || byte == ',' ||
           byte == '=' || byte == '+';
}

static void dos_parse_fcb(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    uint8_t options = (uint8_t)frame->eax, status = 0;
    uint16_t si = (uint16_t)frame->esi, di = (uint16_t)frame->edi;
    size_t input_limit, output_limit;
    const unsigned char *source = dos_bytes(guest->ds, si, &input_limit);
    unsigned char *target = dos_bytes(guest->es, di, &output_limit);
    size_t owned = dos_owned_window(vm86.process, ((uint32_t)(uint16_t)guest->ds << 4) + si);
    if (input_limit > owned) input_limit = owned;
    unsigned char fields[12];
    if (output_limit < sizeof(fields) ||
        !dos_owned_payload(vm86.process, ((uint32_t)(uint16_t)guest->es << 4) + di,
                           sizeof(fields))) goto invalid;

    size_t offset = 0;
    if (options & 1u)
        while (offset < input_limit && dos_fcb_separator(source[offset])) ++offset;
    if (offset == input_limit) goto invalid;

    memcpy(fields, target, sizeof(fields));
    if (!(options & 2u)) fields[0] = 0;
    if (offset + 1 < input_limit && source[offset + 1] == ':' &&
        !dos_fcb_delimiter(source[offset])) {
        if (bsd_dos_short_upper(source[offset]) == 'B' && dos_b_available()) fields[0] = 2;
        else status = 0xff;
        offset += 2;
        if (offset == input_limit) goto invalid;
    }

    if (!dos_fcb_delimiter(source[offset])) {
        if (!dos_fcb_field(source, input_limit, &offset, fields + 1, 8, &status)) goto invalid;
    } else if (!(options & 4u)) {
        memset(fields + 1, ' ', 8);
    }
    if (source[offset] == '.') {
        ++offset;
        if (!dos_fcb_field(source, input_limit, &offset, fields + 9, 3, &status)) goto invalid;
    } else if (!(options & 8u)) {
        memset(fields + 9, ' ', 3);
    }
    memcpy(target, fields, sizeof(fields));
    set_word(&frame->esi, si + offset);
    set_word(&frame->eax, status);
    return;

invalid:
    set_word(&frame->eax, 0xff);
}

static void dos_mux_message_address(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_process *process = vm86.process;
    const uint8_t selector = frame->edx;
    const unsigned slot = selector / 2;
    if (slot >= DOS_MESSAGE_SLOTS) return dos_mux_error(frame, 1);

    if (selector & 1) {
        const uint32_t address = (uint32_t)(uint16_t)guest->es << 16 | (uint16_t)frame->edi;
        if (!dos_message_address_valid(process, slot, address)) return dos_mux_error(frame, 5);
        process->message_addresses[slot] = address;
    } else {
        uint32_t address = process->message_addresses[slot];
        if (!dos_message_address_valid(process, slot, address))
            address = process->message_addresses[slot] = 0;
        set_word(&guest->es, address >> 16);
        set_word(&frame->edi, (uint16_t)address);
    }
    frame->eflags &= ~CARRY;
}

static bool dos_multiplex(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_process *process = vm86.process;
    switch ((uint16_t)frame->eax) {
    case 0x1200:
        set_byte(&frame->eax, 0xff);
        break;
    case 0x1211:
        dos_mux_normalize(guest);
        break;
    case 0x1212: {
        size_t length;
        if (dos_mux_string(guest->es, (uint16_t)frame->edi, &length))
            set_word(&frame->ecx, (uint16_t)length);
        else
            dos_mux_error(frame, 5);
        break;
    }
    case 0x1216:
        dos_mux_sft(guest);
        break;
    case 0x1220: {
        const struct dos_process *owner = vm86.selected_psp;
        uint16_t index = (uint16_t)frame->ebx;
        if (index >= owner->jft_count) {
            dos_mux_error(frame, 6);
        } else if (owner != process) {
            if (!dos_admit_sft()) {
                dos_mux_error(frame, 8);
                break;
            }
            set_word(&guest->es, SFT_SEGMENT);
            set_word(&frame->edi, offsetof(struct dos_sft, selected_jft) + index);
            frame->eflags &= ~CARRY;
        } else {
            set_word(&guest->es, process->jft ? JFT_SEGMENT : process->segment);
            set_word(&frame->edi, (process->jft ? 0 : PSP_JFT) + index);
            frame->eflags &= ~CARRY;
        }
        break;
    }
    case 0x1221:
        dos_truename(guest);
        break;
    case 0x122e:
        dos_mux_message_address(guest);
        break;
    default:
        return false;
    }
    return true;
}

static bool dos_writable(void)
{
#ifdef K32_FAT16_JOURNAL
    return vm86.volume->journal_version == 2 && !vm86.volume->block->read_only;
#else
    return false;
#endif
}

static void dos_volume_boot_id(struct vm86_frame *guest, bool query, bool set)
{
    struct k32_frame *frame = &guest->outer.core;
    unsigned drive = (uint8_t)frame->ebx;
    if (!drive) drive = vm86.process->drive + 1;
    if (drive != 2 || !dos_b_available()) return dos_error(frame, 15);

    if (set && !dos_writable()) return dos_error(frame, 1);

    unsigned char *buffer = NULL;
    if (!query) {
        const uint16_t offset = (uint16_t)frame->edx;
        const uint16_t segment = (uint16_t)guest->ds;
        const unsigned size = 2 + K_FAT_BOOT_ID_BYTES;
        size_t limit;
        buffer = dos_bytes(segment, offset, &limit);
        if (limit < size || !dos_owned_payload(vm86.process, (uint32_t)segment * 16 + offset, size))
            return dos_error(frame, 5);
        if (buffer[0] || buffer[1]) return dos_error(frame, 13);
    }

    struct k_fat_volume_info info;
    int error = k_fat_volume_info(vm86.volume, &info);
    if (error) return dos_error(frame, error == K_EBUSY ? 32 : set ? 29 : 30);
    if (!info.boot_id_valid) return dos_error(frame, query ? 1 : 13);
    if (buffer && set) {
        uint32_t old_serial, new_serial;
        /* The guest record and the i386 adapter are both little-endian. */
        memcpy(&old_serial, info.boot_id, sizeof(old_serial));
        memcpy(&new_serial, buffer + 2, sizeof(new_serial));
        error = k_fat_set_serial(vm86.volume, info.mount_generation, old_serial, new_serial);
        switch (error) {
        case K_OK: break;
        case K_ENOSYS: case K_EROFS: return dos_error(frame, 1);
        case K_ESTALE: return dos_error(frame, 21);
        case K_EBUSY: return dos_error(frame, 32);
        default: return dos_error(frame, 29);
        }
    } else if (buffer) {
        memcpy(buffer + 2, info.boot_id, sizeof(info.boot_id));
    }
    dos_success(frame, query ? 0 : (uint16_t)frame->eax);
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
    vm86.cwd_cluster = directory;
    dos_success(frame, 0);
}

#ifdef K32_FAT16_JOURNAL
static bool dos_reserved_device_name(const char *name)
{
    return dos_character_kind(name) != DOS_FILE_FAT;
}
#endif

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
    const char *name = canonical + 3;
    if (dos_reserved_device_name(name)) {
        uint16_t directory;
        error = remove ? k_fat_dir_lookup(vm86.volume, name, &directory) : K_OK;
        if (!error) error = K_EROFS;
    } else {
        error = remove ? k_fat_rmdir_root_with_verify(vm86.volume, name, vm86.verify) :
                         k_fat_mkdir_root_with_verify(vm86.volume, name, vm86.verify);
    }
    switch (error) {
    case K_OK: return dos_success(frame, 0);
    case K_EINVAL: case K_ENOENT: return dos_error(frame, 3);
    case K_EEXIST: case K_ENOSPC: case K_EROFS: case K_EBUSY: case K_ERANGE: case K_ENOTEMPTY:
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

static uint16_t dos_search_token(struct dos_process *process, uint64_t generation)
{
    if (process->search_token && process->search_generation == generation)
        return process->search_token;
    if (last_search_token == UINT16_MAX) return 0;
    process->search_generation = generation;
    return process->search_token = ++last_search_token;
}

static uint16_t dos_find_begin(char *path, struct dos_dta_header *header,
                               struct bsd_dos_find_dta *result, unsigned char *raw)
{
    if (!vm86.volume) return 15;

    const uint64_t generation = vm86.volume->directory_generation;
    uint16_t error = bsd_dos_find_entry(vm86.volume, path, header->attributes, result, raw);
    if (error && error != 18) return (uint16_t)error;

    /* A resolved subdirectory packs its ID into the low ten context bits.
     * The backend clears position on exhaustion but retains this context. */
    if (result->context != generation) {
        if (result->context >> 10 != generation) return 18;
        header->directory = result->context & BSD_DOS_SEARCH_CURSOR;
    }
    memcpy(header->mask, result->mask, sizeof(header->mask));
    header->token = dos_search_token(vm86.process, generation);
    if (error) return (uint16_t)error;
    if (!header->token) return 8;
    header->cursor = result->position & BSD_DOS_SEARCH_CURSOR;
    return 0;
}

static uint16_t dos_find_next(struct dos_dta_header *header, struct bsd_dos_find_dta *result,
                              unsigned char *raw)
{
    const struct dos_process *process = vm86.process;
    if (!dos_b_available() || header->signature != DOS_DTA_SIGNATURE ||
        header->drive != DOS_DTA_DRIVE_B || !header->token || header->token != process->search_token ||
        process->search_generation != vm86.volume->directory_generation ||
        !header->cursor || header->cursor > BSD_DOS_SEARCH_CURSOR ||
        header->directory > BSD_DOS_SEARCH_CURSOR) return 18;

    const uint64_t generation = process->search_generation;
    if (header->directory && generation > (UINT64_MAX >> 10)) return 18;

    const unsigned attrs = header->attributes & BSD_DOS_SEARCH_ATTRS;
    const unsigned tag = header->directory ? BSD_DOS_SEARCH_DIR_TAG : BSD_DOS_SEARCH_TAG;
    result->context = header->directory ? (generation << 10) | header->directory : generation;
    result->position = tag | (attrs << BSD_DOS_SEARCH_ATTR_SHIFT) | header->cursor;
    memcpy(result->mask, header->mask, sizeof(result->mask));
    uint16_t error = bsd_dos_find_entry(vm86.volume, NULL, attrs, result, raw);
    header->cursor = error ? DOS_DTA_END : result->position & BSD_DOS_SEARCH_CURSOR;
    return error;
}

static void dos_find(struct vm86_frame *guest, bool first)
{
    struct k32_frame *frame = &guest->outer.core;
    const struct dos_process *process = vm86.process;
    size_t limit;
    unsigned char *dta = dos_bytes(process->dta_segment, process->dta_offset, &limit);
    const uint32_t linear = (uint32_t)process->dta_segment * 16 + process->dta_offset;
    if (limit < BSD_DOS_DTA_BYTES || !dos_owned_payload(process, linear, BSD_DOS_DTA_BYTES))
        return dos_error(frame, 5);

    struct bsd_dos_find_dta result = {0};
    struct dos_dta_header header = {
        .signature = DOS_DTA_SIGNATURE, .cursor = DOS_DTA_END,
        .attributes = (uint8_t)frame->ecx, .drive = DOS_DTA_DRIVE_B,
    };
    uint16_t error;
    /* Read the search path before publishing anything into an overlapping DTA. */
    if (first) {
        char path[DOS_PATH_BYTES];
        error = dos_path(guest->ds, (uint16_t)frame->edx, path, DOS_PATH_DRIVE_RELATIVE);
        if (!error) error = dos_find_begin(path, &header, &result, NULL);
    } else {
        memcpy(&header, dta, sizeof(header));
        error = dos_find_next(&header, &result, NULL);
    }
    memcpy(dta, &header, sizeof(header));
    if (error) return dos_error(frame, error);

    /* DOS keeps the bytes past the terminating NUL in the caller's DTA. */
    memcpy(dta + sizeof(header), (const unsigned char *)&result + sizeof(header),
           offsetof(struct bsd_dos_find_dta, name) - sizeof(header) + strlen(result.name) + 1);
    dos_success(frame, 0);
}

static bool dos_handle_slot(unsigned handle)
{
    return handle <= DOS_STDERR || handle >= DOS_FIRST_FILE;
}

static unsigned dos_free_handle(const struct dos_process *process)
{
    for (unsigned handle = DOS_STDIN; handle < process->jft_count; ++handle)
        if (dos_handle_slot(handle) && !process->handles[handle]) return handle;
    return process->jft_count;
}

static struct dos_file *dos_free_description(void)
{
    for (unsigned i = 0; i < 2 * DOS_FILE_SLOTS; ++i)
        if (!vm86.files[i].references) return &vm86.files[i];
    return NULL;
}

static uint8_t dos_handle_id(const struct dos_file *file)
{
    if (!file) return 0xff;
    if (file == &vm86.standard_input) return DOS_STDIN;
    if (file == &vm86.standard_output) return DOS_STDOUT;
    return DOS_FIRST_FILE + (file - vm86.files);
}

static uint16_t dos_file_device_info(const struct dos_file *file)
{
    if (file->kind == DOS_FILE_CONSOLE) {
        uint16_t base = file == &vm86.standard_input ? DOS_CONSOLE_INPUT_INFO :
                        file == &vm86.standard_output ? DOS_CONSOLE_OUTPUT_INFO : DOS_NAMED_CONSOLE_INFO;
        return base | (file->console_mode & DOS_CON_MODE);
    }
    if (file->kind == DOS_FILE_NULL) return DOS_NULL_INFO;
    if (file->kind == DOS_FILE_PRINTER) return DOS_PRINTER_INFO;
    if (file->kind == DOS_FILE_AUX) return DOS_AUX_INFO;
    return DOS_LOCAL_B_INFO | (file->written ? 0 : DOS_FILE_NOT_WRITTEN);
}

static void dos_sync_status(void)
{
    if (!vm86.sft) return;
    const struct dos_process *process = vm86.process;
    vm86.sft->critical_error = process->critical_active;
    vm86.sft->in_dos = process->break_active && !process->critical_active;
}

static uint8_t dos_file_mode(const struct dos_file *file)
{
    uint8_t access = file->preserve_access_date ? DOS_READ_PRESERVE_ACCESS_DATE : file->access;
    return access | file->sharing | (file->no_inherit ? DOS_OPEN_NO_INHERIT : 0);
}

static void dos_sync_sft_row(const struct dos_file *file)
{
    static const char device_names[][12] = {
        [DOS_FILE_CONSOLE] = "CON        ",
        [DOS_FILE_NULL] = "NUL        ",
        [DOS_FILE_PRINTER] = "PRN        ",
        [DOS_FILE_AUX] = "AUX        ",
    };
    struct dos_sft_row *row = &vm86.sft->rows[dos_handle_id(file)];
    if (row->references++ != 0) return;
    row->mode = dos_file_mode(file);
    row->device_info = dos_file_device_info(file);
    row->size = file->size;
    row->position = file->position;
    if (file->kind != DOS_FILE_FAT) {
        if (file->kind < sizeof(device_names) / sizeof(device_names[0]))
            memcpy(row->name, device_names[file->kind], sizeof(row->name));
        return;
    }
    struct k_fat_info info;
    row->dpb = UINT32_MAX;
    if (!k_fat_stat_ref_named(vm86.volume, &file->reference, &info, row->name)) {
        row->dpb = vm86.sft->first_dpb;
        row->attributes = (uint8_t)info.attributes;
        row->time = info.dos_modified_time;
        row->date = info.dos_modified_date;
    }
}

static void dos_sync_cds(void)
{
    if (!dos_b_available()) {
        vm86.sft->first_dpb = UINT32_MAX;
        vm86.sft->media_descriptor = 0;
        memset(&vm86.sft->dpb, 0, sizeof(vm86.sft->dpb));
    }
    struct dos_cds *b = &vm86.sft->cds[1];
    const bool online = vm86.sft->first_dpb != UINT32_MAX;
    vm86.sft->block_units = online;
    b->flags = online ? DOS_CDS_LOCAL : 0;
    b->dpb = online ? vm86.sft->first_dpb : 0;
    b->directory = online ? vm86.cwd_cluster : UINT16_MAX;
    memset(b->path + 3, 0, DOS_PATH_BYTES);
    if (online) memcpy(b->path + 3, vm86.cwd, strlen(vm86.cwd) + 1);
}

static void dos_sync_sft(void)
{
    if (!vm86.sft) return;
    dos_sync_cds();
    dos_sync_status();
    memset(vm86.sft->rows, 0, sizeof(vm86.sft->rows));
    const struct dos_process *owner = vm86.selected_psp;
    vm86.sft->first_mcb = vm86.process->segment - 1;
    memset(vm86.sft->selected_jft, 0xff, sizeof(vm86.sft->selected_jft));
    for (unsigned handle = DOS_STDIN; handle < owner->jft_count; ++handle) {
        const struct dos_file *file = owner->handles[handle];
        if (!file) continue;
        vm86.sft->selected_jft[handle] = dos_handle_id(file);
        dos_sync_sft_row(file);
    }
    for (unsigned i = 0; i < 2 * DOS_FILE_SLOTS; ++i) {
        const struct dos_file *file = &vm86.files[i];
        if (file->references && file->fcb_owner == owner->segment)
            dos_sync_sft_row(file);
    }
}

static void *dos_allocate_table(uint16_t segment, unsigned pages, uint64_t *physical)
{
    const unsigned first = guest_page(segment);
    for (unsigned i = 0; i < pages; ++i)
        if (vm86.table[first + i]) return NULL;

    if (k_pages_alloc(vm86.pmm, pages, physical)) return NULL;
    void *table = vm86.hal->phys_to_virt(*physical);
    if (!table) {
        if (k_pages_free(vm86.pmm, *physical, pages)) __builtin_trap();
        return NULL;
    }
    memset(table, 0, pages * K_PAGE_SIZE);
    return table;
}

static void dos_map_table(uint16_t segment, uint64_t physical, unsigned pages, bool visible)
{
    const unsigned first = guest_page(segment);
    for (unsigned i = 0; i < pages; ++i)
        vm86.table[first + i] = visible ? ((uint32_t)physical + i * K_PAGE_SIZE) | PRESENT | USER : 0;
}

static bool dos_admit_nls(void)
{
    if (vm86.nls) return true;
    struct dos_nls_tables *table = dos_allocate_table(NLS_SEGMENT, 1, &vm86.nls_physical);
    if (!table) return false;
    table->lower_length = sizeof(table->lower);
    table->collate_length = sizeof(table->collate);
    table->upper_length = sizeof(table->upper);
    memcpy(table->upper, cp437_upper, sizeof(table->upper));
    for (unsigned i = 0; i < sizeof(table->lower); ++i) {
        table->lower[i] = (uint8_t)i;
        table->collate[i] = dos_upper((uint8_t)i);
    }
    for (unsigned i = 0; i < sizeof(table->collate); ++i)
        if (table->collate[i] != i) table->lower[table->collate[i]] = (uint8_t)i;
    memcpy(table->case_callback, k32_dos_country_case, sizeof(table->case_callback));
    vm86.nls = table;
    dos_map_table(NLS_SEGMENT, vm86.nls_physical, 1, true);
    select_directory(vm86.root);
    return true;
}

static const struct k_fat *dos_dpb_volume(void);
static void dos_publish_dpb(const struct k_fat *volume);

static bool dos_admit_sft(void)
{
    if (vm86.sft) return true;
    struct dos_sft *table = dos_allocate_table(SFT_SEGMENT, SFT_PAGES, &vm86.sft_physical);
    if (!table) return false;
    table->next = UINT32_MAX;
    table->count = SFT_ROWS;
    table->block.next = UINT32_MAX;
    table->block.units = 1;
    table->first_dpb = UINT32_MAX;
    table->first_sft = (uint32_t)SFT_SEGMENT << 16;
    table->clock_device = table->console_device = table->buffer_info = table->fcb_sft = UINT32_MAX;
    table->sector_bytes = 512;
    table->first_cds = (uint32_t)SFT_SEGMENT << 16 | offsetof(struct dos_sft, cds);
    table->cds_count = DOS_CDS_COUNT;
    for (unsigned i = 0; i < DOS_CDS_COUNT; ++i) {
        table->cds[i] = (struct dos_cds){
            .path = {'A' + i, ':', '\\'}, .directory = UINT16_MAX,
            .redirector = {UINT16_MAX, UINT16_MAX}, .root_offset = 2
        };
    }
    memcpy(table->filename, cp437_filename, sizeof(table->filename));
    vm86.sft = table;
    /* INT 2Fh/1216h can be the first public table query. */
    const struct k_fat *volume = dos_dpb_volume();
    if (volume) dos_publish_dpb(volume);
    dos_sync_sft();
    dos_map_table(SFT_SEGMENT, vm86.sft_physical, SFT_PAGES, true);
    select_directory(vm86.root);
    return true;
}

static void dos_allocation_info(struct vm86_frame *guest, uint8_t function)
{
    struct k32_frame *frame = &guest->outer.core;
    unsigned drive = function == 0x1b ? 0 : (uint8_t)frame->edx;
    if (!drive) drive = vm86.process->drive + 1;
    const bool free_space = function == 0x36;
    struct k_fat_volume_info info;
    if (drive != 2 || !dos_b_available() || k_fat_volume_info(vm86.volume, &info) ||
        (!free_space && !dos_admit_sft())) {
        if (free_space) set_word(&frame->eax, UINT16_MAX);
        else set_byte(&frame->eax, UINT8_MAX);
        return;
    }
    set_word(&frame->ecx, 512);
    set_word(&frame->edx, info.cluster_count);
    if (free_space) {
        set_word(&frame->eax, info.sectors_per_cluster);
        set_word(&frame->ebx, info.free_clusters);
    } else {
        vm86.sft->media_descriptor = info.media_descriptor;
        set_byte(&frame->eax, info.sectors_per_cluster);
        set_word(&guest->ds, SFT_SEGMENT);
        set_word(&frame->ebx, offsetof(struct dos_sft, media_descriptor));
    }
}

static const struct k_fat *dos_dpb_volume(void)
{
    const struct k_fat *volume = vm86.volume;
    return dos_b_available() && volume->data_sector <= UINT16_MAX ? volume : NULL;
}

static uint8_t dos_cluster_shift(unsigned sectors)
{
    uint8_t shift = 0;
    for (; sectors > 1; sectors >>= 1) ++shift;
    return shift;
}

static void dos_publish_dpb(const struct k_fat *volume)
{
    vm86.sft->dpb = (struct dos_dpb){
        .drive = 1, .sector_bytes = 512,
        .cluster_mask = volume->spc - 1u, .cluster_shift = dos_cluster_shift(volume->spc),
        .first_fat = volume->fat_sector, .copies = volume->copies,
        .root_entries = volume->root_entries, .first_data = volume->data_sector,
        .last_cluster = volume->clusters + 1u, .fat_sectors = volume->fat_sectors,
        .first_root = volume->root_sector, .driver = UINT32_MAX, .media = volume->fat[0],
        .next = UINT32_MAX, .free_clusters = UINT16_MAX,
    };
    vm86.sft->first_dpb = (uint32_t)SFT_SEGMENT << 16 | offsetof(struct dos_sft, dpb);
}

static void dos_get_dpb(struct vm86_frame *guest, unsigned drive)
{
    struct k32_frame *frame = &guest->outer.core;
    if (!drive) drive = vm86.process->drive + 1;
    const struct k_fat *volume = dos_dpb_volume();
    if (drive != 2 || !volume || !dos_admit_sft()) {
        set_byte(&frame->eax, 0xff);
        return;
    }

    dos_publish_dpb(volume);
    set_word(&guest->ds, SFT_SEGMENT);
    set_word(&frame->ebx, offsetof(struct dos_sft, dpb));
    set_byte(&frame->eax, 0);
}

static void dos_mux_sft(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    const uint16_t index = (uint16_t)frame->ebx;
    if (index >= SFT_ROWS || !dos_admit_sft()) {
        frame->eflags |= CARRY;
        return;
    }
    set_word(&guest->es, SFT_SEGMENT);
    set_word(&frame->edi, offsetof(struct dos_sft, rows) + index * sizeof(struct dos_sft_row));
    frame->eflags &= ~CARRY;
}

static void dos_bind_handle(struct dos_process *process, unsigned handle, struct dos_file *file)
{
    struct dos_file **entry = &process->handles[handle];
    /* A close and reopen can reuse both the handle and its file slot. */
    if (handle == DOS_STDIN && *entry != file) ++process->stdin_revision;
    if (process->break_active && *entry != file &&
        handle == (uint16_t)process->break_caller.outer.core.ebx)
        process->break_length = UINT8_MAX;
    if (file) ++file->references;
    if (*entry) --(*entry)->references;
    *entry = file;
    uint8_t id = dos_handle_id(file);
    if (handle < DOS_JFT_SIZE) process->bytes[PSP_JFT + handle] = id;
    if (process->jft) process->jft[handle] = id;
}

static bool dos_locked(const struct k_fat_ref *reference, uint32_t start, uint32_t length)
{
    return bsd_dos_io_locked(&vm86.locks, vm86.selected_psp, reference, start, length);
}

static unsigned dos_share_error(const struct dos_file *requested)
{
    /* The supervisor owns both the active and suspended PSP's references. */
    for (unsigned i = 0; i < 2 * DOS_FILE_SLOTS; ++i) {
        const struct dos_file *old = &vm86.files[i];
        if (!old->references || old->kind != DOS_FILE_FAT ||
            !bsd_dos_same_file(&old->reference, &requested->reference)) continue;
        unsigned conflict = dos_local_share(dos_file_mode(old), dos_file_mode(requested), 0);
        if (conflict == DOS_SHARE_ALLOW) continue;
        if (old->access == DOS_READ_ONLY && requested->access == DOS_READ_ONLY &&
            (!old->sharing || !requested->sharing)) {
            struct k_fat_info info;
            int error = k_fat_stat_ref(vm86.volume, &requested->reference, &info);
            if (error) return error == K_ESTALE ? 6 : 30;
            if (dos_local_share(dos_file_mode(old), dos_file_mode(requested), info.attributes & 1u)
                == DOS_SHARE_ALLOW) continue;
        }
        return conflict == DOS_SHARE_CRITICAL ? DOS_SHARING_VIOLATION : 5;
    }
    return 0;
}

#ifdef K32_FAT16_JOURNAL
static void dos_publish_size(const struct k_fat_ref *reference, uint32_t size)
{
    for (unsigned i = 0; i < 2 * DOS_FILE_SLOTS; ++i) {
        struct dos_file *file = &vm86.files[i];
        if (file->references && bsd_dos_same_file(&file->reference, reference)) file->size = size;
    }
}
#endif

static bool dos_share_critical(struct vm86_frame *guest, const char *name);

static unsigned dos_open_error(int error, unsigned exists_error, unsigned io_error)
{
    switch (error) {
    case K_ENOENT: return 2;
    case K_EEXIST: return exists_error;
    case K_EINVAL: return 3;
    case K_ENOSPC: case K_EROFS: case K_ERANGE: return 5;
    default: return io_error;
    }
}

static void dos_open_name(struct vm86_frame *guest, const char *name, uint16_t action,
                          uint16_t mode, uint16_t attributes, bool extended, uint8_t kind)
{
    struct k32_frame *frame = &guest->outer.core;
    if (kind == DOS_FILE_UNAVAILABLE) return dos_error(frame, 2);
    const bool character = kind != DOS_FILE_FAT;
    if (!character && !vm86.volume) return dos_error(frame, 15);
    bool preserve_access_date = (mode & DOS_OPEN_ACCESS) == DOS_READ_PRESERVE_ACCESS_DATE;
    uint16_t access = preserve_access_date ? DOS_READ_ONLY : mode & DOS_OPEN_ACCESS;
    unsigned existing = action & 3;
    bool can_write = character || dos_writable();
    const bool write_denied = access != DOS_READ_ONLY && !can_write;
    bool lookup_only = extended && action == DOS_FAIL_IF_PRESENT && !character;
    bool create_only = extended && action == DOS_CREATE_MISSING && !character;
    if (write_denied && !lookup_only && !create_only) return dos_error(frame, 5);

    struct dos_process *owner = vm86.selected_psp;
    unsigned handle = lookup_only ? owner->jft_count : dos_free_handle(owner);
    struct dos_file *description = handle < owner->jft_count ? dos_free_description() : NULL;
    if (lookup_only || (create_only && (!description || write_denied))) {
        /* Refusing an existing file needs neither a JFT entry nor write access. */
        uint32_t size;
        int error = k_fat_stat_open(vm86.volume, name, &size, false);
        if (!error) return dos_error(frame, 80);
        if (lookup_only) return dos_error(frame, dos_open_error(error, 80, 30));
    }
    if (!description) return dos_error(frame, 4);
    if (write_denied) return dos_error(frame, 5);

    bool truncate = existing == DOS_TRUNCATE_EXISTING;
    struct dos_file file = {
        .kind = kind,
        .console_mode = kind == DOS_FILE_CONSOLE ? DOS_CON_NO_EOF : 0,
        .access = access,
        .sharing = mode & DOS_OPEN_SHARE,
        .no_inherit = (mode & DOS_OPEN_NO_INHERIT) != 0,
        /* The FAT16 read path already leaves the last-access date alone. */
        .preserve_access_date = preserve_access_date
    };
    unsigned outcome = 1;
    int error = K_OK;
    bool create = false;
    if (character) {
        if (extended && existing == DOS_FAIL_IF_PRESENT) return dos_error(frame, 80);
        if (truncate) outcome = 3;
    } else {
        error = k_fat_stat_open_ref(vm86.volume, name, &file.size,
                                    existing && (truncate || access != DOS_READ_ONLY), &file.reference);
        if (!error && existing == DOS_FAIL_IF_PRESENT) error = K_EEXIST;
        if (!error && truncate && !can_write) error = K_EROFS;
        if (!error) {
            unsigned denied = dos_share_error(&file);
            if (denied) {
                if (denied == DOS_SHARING_VIOLATION && dos_share_critical(guest, name)) return;
                return dos_error(frame, denied);
            }
        }
        create = (action & DOS_CREATE_MISSING) && error == K_ENOENT;
        if (create && !can_write) error = K_EROFS;
#ifdef K32_FAT16_JOURNAL
        if (create && can_write) {
            error = k_fat_create_prepared_with_verify(vm86.volume, name, (uint8_t)attributes,
                                                      &file.reference, vm86.verify);
            if (attributes & 1u) file.access = DOS_READ_ONLY;
            outcome = 2;
        } else if (!error && (truncate || access != DOS_READ_ONLY) && file.size > K_FAT_REPLACE_MAX) {
            error = K_ERANGE;
        } else if (!error && truncate) {
            if (file.size) {
                if (dos_locked(&file.reference, 0, file.size)) return dos_error(frame, 33);
                error = k_fat_replace_ref_with_status(vm86.volume, &file.reference, NULL, 0,
                                                      vm86.verify, NULL);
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
    }
    if (error) {
        unsigned exists_error = existing == DOS_FAIL_IF_PRESENT ? 80 : 5;
        unsigned io_error = (!extended && (action & DOS_CREATE_MISSING)) || create || truncate ? 29 : 30;
        return dos_error(frame, dos_open_error(error, exists_error, io_error));
    }
    *description = file;
    dos_bind_handle(owner, handle, description);
    if (extended) set_word(&frame->ecx, outcome);
    dos_success(frame, handle);
}

static bool dos_open_mode_valid(uint16_t mode, bool extended)
{
    unsigned access = mode & DOS_OPEN_ACCESS;
    return mode <= UINT8_MAX && (mode & DOS_OPEN_SHARE) <= 0x40u &&
           (access <= DOS_READ_WRITE || (extended && access == DOS_READ_PRESERVE_ACCESS_DATE));
}

static void dos_open(struct vm86_frame *guest, uint16_t action, bool extended)
{
    struct k32_frame *frame = &guest->outer.core;
    bool legacy_create = action & DOS_CREATE_MISSING;
    uint16_t mode = legacy_create ? DOS_READ_WRITE : (uint8_t)frame->eax;
    uint16_t attributes = legacy_create ? (uint16_t)frame->ecx : 0;
    uint16_t offset = (uint16_t)frame->edx;
    if (extended) {
        if ((uint8_t)frame->eax) return dos_error(frame, 1);
        mode = (uint16_t)frame->ebx;
        attributes = (uint16_t)frame->ecx;
        action = (uint16_t)frame->edx;
        offset = (uint16_t)frame->esi;
        if ((action & ~0x13u) || (action & 3) == 3 ||
            !dos_open_mode_valid(mode, true) || (attributes & ~0x27u))
            return dos_error(frame, 87);
    } else if (!dos_open_mode_valid(mode, false) || (attributes & ~0x27u)) {
        return dos_error(frame, 5);
    }
    char name[DOS_PATH_BYTES];
    int error = dos_path(guest->ds, offset, name, DOS_PATH_OPEN);
    if (error) return dos_error(frame, error);

    char *leaf = name;
    for (char *part = name; *part; ++part)
        if (bsd_dos_short_separator(*part)) leaf = part + 1;
    uint8_t kind = dos_character_kind(leaf);
    if (kind != DOS_FILE_FAT && leaf != name) {
        leaf[-1] = '\0';
        uint16_t directory;
        if (!dos_b_available() || k_fat_dir_lookup(vm86.volume, name, &directory))
            return dos_error(frame, 3);
    }
    dos_open_name(guest, name, action, mode, attributes, extended, kind);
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
        dos_open_name(guest, name + 3, DOS_CREATE_MISSING, DOS_READ_WRITE, attributes, false, DOS_FILE_FAT);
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
    const struct dos_process *owner = vm86.selected_psp;
    if (handle >= owner->jft_count) return NULL;
    return owner->handles[handle];
}

/* Keep the drive query separate from the inlined INT 21h dispatcher. */
static __attribute__((noinline)) void dos_ioctl_drive_info(struct k32_frame *frame, uint8_t mode)
{
    unsigned drive = (uint8_t)frame->ebx;
    if (!drive) drive = vm86.process->drive + 1;
    const bool available = drive == 1 ? vm86.floppy.sectors != 0 :
                           drive == 2 && dos_b_available();
    if (!available) return dos_error(frame, 15);

    if (mode == 8) set_word(&frame->eax, drive - 1);
    else set_word(&frame->edx, drive == 2 ? 0x0200 : 0);
    frame->eflags &= ~CARRY;
}

static uint16_t dos_fat_file_info(const struct dos_file *file, struct k_fat_info *info)
{
    switch (k_fat_stat_ref(vm86.volume, &file->reference, info)) {
    case K_OK: return 0;
    case K_ESTALE: return 6;
    case K_EBUSY: return 32;
    default: return 21;
    }
}

static void dos_ioctl_handle_info(struct k32_frame *frame, uint8_t mode)
{
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    if (mode == 1) {
        if (file->kind != DOS_FILE_CONSOLE) return dos_error(frame, 1);
        if (frame->edx & 0xff00) return dos_error(frame, 13);
        /* DUP and EXEC share the description. The guest cannot change device identity. */
        file->console_mode = frame->edx & DOS_CON_MODE;
        return dos_success(frame, (uint16_t)frame->eax);
    }
    bool input_ready = file->kind == DOS_FILE_NULL;
    if (file->kind == DOS_FILE_FAT) {
        struct k_fat_info info;
        uint16_t error = dos_fat_file_info(file, &info);
        if (error) return dos_error(frame, error);
        input_ready = file->position < info.size;
    }
    if (mode == 6 || mode == 7) {
        if (file == &vm86.standard_output) return dos_error(frame, 1);
        bool ready;
        if (file->kind == DOS_FILE_AUX) {
            uint8_t status = dos_aux_status();
            ready = status != 0xff && (mode == 7 ? (status & AUX_TX_READY) != 0 :
                                       aux_line_error || (status & AUX_RX_READY));
        } else {
            ready = mode == 7 ? (file->kind != DOS_FILE_PRINTER || dos_printer_ready()) :
                input_ready || (file->kind == DOS_FILE_CONSOLE && k32_console_peek() >= 0);
        }
        return dos_success(frame, (frame->eax & 0xff00) | (ready ? 0xff : 0));
    }
    set_word(&frame->edx, mode == 0x0a ? 0 : dos_file_device_info(file));
    dos_success(frame, (uint16_t)frame->eax);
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
    struct dos_process *process = vm86.selected_psp;
    const bool mapped = process == vm86.process;
    unsigned count = (uint16_t)frame->ebx;
    if (count < DOS_JFT_SIZE) count = DOS_JFT_SIZE;
    if (count > DOS_JFT_MAX) return dos_error(frame, 8);
    for (unsigned handle = count; handle < process->jft_count; ++handle)
        if (dos_file_for(handle)) return dos_error(frame, 4);

    if (count > DOS_JFT_SIZE && !process->jft) {
        uint64_t physical;
        if ((mapped && vm86.table[guest_page(JFT_SEGMENT)]) || k_pages_alloc(vm86.pmm, 1, &physical))
            return dos_error(frame, 8);
        process->jft = vm86.hal->phys_to_virt(physical);
        if (!process->jft) __builtin_trap();
        process->jft_physical = physical;
        memset(process->jft, 0, K_PAGE_SIZE);
        if (mapped) {
            map_guest_pages(vm86.table, JFT_SEGMENT, (uint32_t)physical, 1, true);
            select_directory(vm86.root);
        }
    } else if (count == DOS_JFT_SIZE && process->jft) {
        if (mapped) {
            map_guest_pages(vm86.table, JFT_SEGMENT, 0, 1, false);
            select_directory(vm86.root);
        }
        drop_jft(process);
    }

    process->jft_count = count;
    for (unsigned handle = 0; handle < count; ++handle) {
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
    dos_success(frame, (uint16_t)frame->eax);
}

enum { CRITICAL_FRAME_BYTES = 30, DOS_READ_FAULT = 30, DOS_WRITE_FAULT = 29,
       DOS_WRITE_FAILED_AFTER_CRITICAL = 31,
       DOS_CRITICAL_ABORT = 0x0200 };

static bool dos_file_critical(struct vm86_frame *guest, const unsigned char *data,
                              uint16_t count, uint8_t error)
{
    struct dos_process *process = vm86.process;
    const uint16_t sp = (uint16_t)guest->outer.esp;
    if (!process->critical_handler || sp < CRITICAL_FRAME_BYTES) return false;
    size_t limit;
    unsigned char *stack = dos_stack_bytes(guest->outer.ss, sp - CRITICAL_FRAME_BYTES, &limit);
    if (!stack || limit < CRITICAL_FRAME_BYTES) return false;
    if ((uintptr_t)data < (uintptr_t)stack + CRITICAL_FRAME_BYTES &&
        (uintptr_t)stack < (uintptr_t)data + count) return false;
    if (vm86.sft) dos_sync_sft();
    else if (!dos_admit_sft()) return false;

    struct k32_frame *frame = &guest->outer.core;
    const uint16_t words[] = {
        0, 0, dos_visible_flags(frame),  /* Supervisor-only return address. */
        (uint16_t)frame->eax, (uint16_t)frame->ebx, (uint16_t)frame->ecx,
        (uint16_t)frame->edx, (uint16_t)frame->esi, (uint16_t)frame->edi,
        (uint16_t)frame->ebp, (uint16_t)guest->ds, (uint16_t)guest->es,
        (uint16_t)(frame->eip + 2), (uint16_t)frame->cs, dos_visible_flags(frame),
    };
    _Static_assert(sizeof(words) == CRITICAL_FRAME_BYTES, "INT 24h frame");
    memcpy(stack, words, sizeof(words));
    process->critical_caller = *guest;
    process->critical_error = error;
    process->last_error = process->critical_error;
    process->critical_active = true;
    dos_sync_status();
    set_word(&guest->outer.esp, sp - CRITICAL_FRAME_BYTES);
    frame->cs = process->segment;
    frame->eip = process->critical_handler;
    const bool sharing = error == DOS_SHARING_VIOLATION;
    const bool writing = error == DOS_WRITE_FAULT;
    set_word(&frame->eax, sharing ? 0x1e01 : writing ? 0x0f01 : 0x0e01);
    set_word(&frame->edi, sharing ? 0x000d : writing ? 0x000a : 0x000b);
    set_word(&frame->ebp, SFT_SEGMENT);
    set_word(&frame->esi, offsetof(struct dos_sft, block));
    return true;
}

static uint16_t dos_critical_open_offset(const struct k32_frame *frame)
{
    return (uint8_t)(frame->eax >> 8) == 0x6c ? (uint16_t)frame->esi : (uint16_t)frame->edx;
}

static bool dos_share_critical(struct vm86_frame *guest, const char *name)
{
    if (!vm86.process->critical_handler) return false;
    uint16_t offset = dos_critical_open_offset(&guest->outer.core);
    size_t limit;
    const unsigned char *path = dos_bytes(guest->ds, offset, &limit);
    size_t length = 0;
    while (length < limit && length < DOS_PATH_BYTES && path[length]) ++length;
    if (length == limit || length == DOS_PATH_BYTES) return false;
    if (!dos_file_critical(guest, path, (uint16_t)(length + 1), DOS_SHARING_VIOLATION)) return false;
    memcpy(vm86.process->critical_open_path, name, strlen(name) + 1);
    return true;
}

static size_t dos_read_console_bytes(unsigned char *data, size_t count, int *stop)
{
    size_t used = 0;
    *stop = 0;
    while (used < count) {
        int byte = k32_console_read();
        if (byte < 0) {
            *stop = byte;
            break;
        }
        data[used++] = (uint8_t)byte;
    }
    return used;
}

static size_t dos_read_aux_bytes(unsigned char *data, size_t count, int *stop)
{
    size_t used = 0;
    *stop = 0;
    while (used < count) {
        uint8_t status = dos_aux_status();
        if (status == 0xff) { *stop = K32_SERIAL_DISABLED; break; }
        if (aux_line_error) {
            if (!used) { aux_line_error = false; *stop = K32_SERIAL_LOSS; }
            break;
        }
        if (!(status & AUX_RX_READY)) { *stop = K32_SERIAL_EMPTY; break; }
        data[used++] = k32_in8(aux_port + AUX_DATA);
    }
    return used;
}

enum dos_read_progress { DOS_READ_DONE, DOS_READ_RETRY, DOS_READ_WAIT, DOS_READ_BREAK };

/* A completed line belongs to the terminal. EOF belongs to the description.
 * Retry the INT after each edited byte so IRQ0 and the watchdog can run. */
static void dos_read_cooked(struct k32_frame *frame, struct dos_file *file, unsigned char *data,
                            uint16_t count, enum dos_read_progress *progress)
{
    struct dos_console_line *line = vm86.cooked;
    if (line->next == line->end) {
        int byte = k32_console_read();
        if (byte == K32_SERIAL_LOSS || byte == K32_SERIAL_DISABLED) {
            line->used = 0;
            return dos_error(frame, byte == K32_SERIAL_LOSS ? DOS_READ_FAULT : 21);
        }
        if (byte != '\r') {
            *progress = byte == K32_SERIAL_EMPTY ? DOS_READ_WAIT : DOS_READ_RETRY;
            if (byte == 3 && vm86.selected_psp == vm86.process && !vm86.process->break_active) {
                struct dos_process *owner = vm86.process;
                owner->break_length = (uint8_t)line->used;
                memcpy(owner->break_line, line->bytes, line->used);
                line->used = 0;
                *progress = DOS_READ_BREAK;
            } else if (byte == '\b' && line->used) {
                --line->used;
                vm86.write("\b \b", 3);
            } else if ((byte >= ' ' || byte == 0x1a) && line->used < sizeof(line->bytes) - 2) {
                line->bytes[line->used++] = (uint8_t)byte;
                vm86.write((const char *)&line->bytes[line->used - 1], 1);
            }
            return;
        }
        vm86.write("\r\n", 2);
        line->bytes[line->used++] = '\r';
        line->bytes[line->used++] = '\n';
        line->end = line->used;
        line->used = line->next = 0;
        if (line->bytes[0] == 0x1a) {
            data[0] = 0x1a;
            file->console_mode &= ~DOS_CON_NO_EOF;
            line->end = 0;
            return dos_success(frame, 0);
        }
    }
    if (count > line->end - line->next) count = line->end - line->next;
    memcpy(data, line->bytes + line->next, count);
    line->next += count;
    dos_success(frame, count);
}

static void dos_read_character(struct k32_frame *frame, unsigned char *data, uint16_t count,
                               struct dos_file *file, enum dos_read_progress *progress)
{
    int stop;
    size_t used;
    if (file->kind == DOS_FILE_AUX) {
        used = dos_read_aux_bytes(data, count, &stop);
    } else {
        if (!(file->console_mode & (DOS_CON_BOOT | DOS_CON_NO_EOF))) return dos_success(frame, 0);
        if (file->console_mode == DOS_CON_NO_EOF)
            return dos_read_cooked(frame, file, data, count, progress);
        /* A raw counted read may span multiple UART interrupts. Only the
         * unchanged, still suspended INT can resume this prefix. */
        used = vm86.raw_used;
        if (used > count) return dos_error(frame, 5);
        used += dos_read_console_bytes(data + used, count - used, &stop);
        if (stop == K32_SERIAL_EMPTY && (file->console_mode & DOS_CON_RAW)) {
            vm86.raw_used = (uint16_t)used;
            *progress = DOS_READ_WAIT;
            return;
        }
        vm86.raw_used = 0;
    }
    if (!used && stop) {
        if (stop == K32_SERIAL_EMPTY) *progress = DOS_READ_WAIT;
        else dos_error(frame, stop == K32_SERIAL_LOSS ? DOS_READ_FAULT : 21);
        return;
    }
    dos_success(frame, used);
}

/* Fetch at the shared position. The caller decides whether to consume
   the result, since a status poll normally leaves the cursor in place. */
static uint16_t dos_fetch_file_bytes(const struct dos_file *file, unsigned char *data, uint16_t count,
                                    size_t *used, bool *critical)
{
    *used = 0;
    if (dos_locked(&file->reference, file->position, count)) return 33;
    const bool mounted = vm86.volume->mounted;
    const int error = k_fat_read_ref(vm86.volume, &file->reference, file->position, data, count, used);
    if (error && !*used) {
        if (critical) *critical = error == K_EIO && mounted && !vm86.volume->mounted;
        return error == K_ESTALE ? 6 : DOS_READ_FAULT;
    }
    return 0;
}

static void dos_read(struct vm86_frame *guest, enum dos_read_progress *progress)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    if (file->access == DOS_WRITE_ONLY) return dos_error(frame, 5);
    uint16_t count = (uint16_t)frame->ecx;
    if (file->kind == DOS_FILE_NULL || !count) return dos_success(frame, 0);
    if (file->kind == DOS_FILE_PRINTER) return dos_error(frame, 5);
    size_t limit;
    unsigned char *data = dos_bytes(guest->ds, (uint16_t)frame->edx, &limit);
    if (count > limit) return dos_error(frame, 5);
    if (file->kind == DOS_FILE_CONSOLE || file->kind == DOS_FILE_AUX)
        return dos_read_character(frame, data, count, file, progress);
    if (file->position >= file->size) return dos_success(frame, 0);

    uint32_t remaining = file->size - file->position;
    if (remaining < count) count = (uint16_t)remaining;
    size_t used;
    bool critical = false;
    const uint16_t error = dos_fetch_file_bytes(file, data, count, &used, &critical);
    if (critical && dos_file_critical(guest, data, count, DOS_READ_FAULT)) return;
    if (error) return dos_error(frame, error);
    file->position += (uint32_t)used;
    dos_success(frame, (uint16_t)used);
}

enum { DOS_INPUT_EOF = -4 };

static uint16_t dos_take_stdin_byte(int *byte, bool text)
{
    struct dos_file *input = dos_file_for(DOS_STDIN);
    if (!input) return 6;
    if (input->access == DOS_WRITE_ONLY || input->kind == DOS_FILE_PRINTER) return 5;

    *byte = DOS_INPUT_EOF;
    unsigned char data;
    if (input->kind == DOS_FILE_CONSOLE) {
        *byte = k32_console_read();
        if (text && *byte == '\n') *byte = '\r';
    } else if (input->kind == DOS_FILE_AUX) {
        int stop;
        if (dos_read_aux_bytes(&data, 1, &stop)) *byte = data;
        else if (stop == K32_SERIAL_EMPTY) *byte = stop;
        else return stop == K32_SERIAL_LOSS ? DOS_READ_FAULT : 21;
    } else if (input->kind == DOS_FILE_FAT && input->position < input->size) {
        size_t used;
        const uint16_t error = dos_fetch_file_bytes(input, &data, 1, &used, NULL);
        if (error) return error;
        if (used) {
            ++input->position;
            *byte = data;
        }
    }
    return 0;
}

static void dos_direct_read(struct k32_frame *frame)
{
    int byte;
    const uint16_t error = dos_take_stdin_byte(&byte, false);
    if (error) return dos_error(frame, error);
    set_byte(&frame->eax, byte < 0 ? 0 : (uint8_t)byte);
    if (byte < 0) frame->eflags |= ZERO;
    else frame->eflags &= ~ZERO;
}

static bool dos_file_can_write(const struct dos_file *file)
{
    return file->access != DOS_READ_ONLY && (file->kind != DOS_FILE_FAT || dos_writable());
}

#ifdef K32_FAT16_JOURNAL
_Static_assert(K_FAT_REPLACE_MAX <= K_PAGE_SIZE, "DOS write staging fits one page");

/* Publish a complete replacement, returning a DOS error or K_ENOSPC. */
static int dos_replace_bytes(struct dos_file *file, uint32_t position,
                             const unsigned char *data, uint16_t count, bool *critical)
{
    if (position > K_FAT_REPLACE_MAX || count > K_FAT_REPLACE_MAX - position)
        return 112;
    if (!vm86.volume->mounted) return DOS_WRITE_FAULT;
    uint32_t end = position + count;
    uint32_t size = count && file->size > end ? file->size : end;
    if (!count && size == file->size) {
        /* DOS counts a successful zero-byte write even at the existing EOF. */
        struct k_fat_info info;
        int error = k_fat_stat_ref(vm86.volume, &file->reference, &info);
        if (error) return error == K_ESTALE ? 6 : DOS_WRITE_FAULT;
        file->written = true;
        return 0;
    }
    uint32_t first = position < file->size ? position : file->size;
    uint32_t last = !count && position < file->size ? file->size : end;
    if (dos_locked(&file->reference, first, last - first)) return 33;

    uint64_t physical;
    if (k_pages_alloc(vm86.pmm, 1, &physical)) return 8;
    unsigned char *stage = vm86.hal->phys_to_virt(physical);
    int error = K_ENOMEM;
    bool staging_fault = false;
    if (!stage) goto release;

    uint32_t keep = file->size < size ? file->size : size;
    if (keep && (position || count < keep)) {
        size_t used;
        error = k_fat_read_ref(vm86.volume, &file->reference, 0, stage, keep, &used);
        if (error || used != keep) {
            error = error == K_ESTALE ? K_ESTALE : DOS_READ_FAULT;
            goto release;
        }
    }
    if (position > keep) memset(stage + keep, 0, position - keep);
    if (count) memcpy(stage + position, data, count);
    error = k_fat_replace_ref_with_status(vm86.volume, &file->reference, stage,
                                         size, vm86.verify, &staging_fault);
release:
    if (k_pages_free(vm86.pmm, physical, 1)) __builtin_trap();
    if (error) {
        /* Only a pre-publication staging failure can request INT 24h. */
        if (critical) *critical = error == K_EIO && staging_fault && !vm86.volume->mounted;
        switch (error) {
        case K_ESTALE: return 6;
        case K_EROFS: return 5;
        case K_ENOMEM: return 8;
        case K_ERANGE: return 112;
        case K_ENOSPC: return K_ENOSPC;
        case DOS_READ_FAULT: return DOS_READ_FAULT;
        default: return DOS_WRITE_FAULT;
        }
    }
    dos_publish_size(&file->reference, size);
    file->written = true;
    return 0;
}
#endif

static void dos_write_bytes(struct vm86_frame *guest, struct dos_file *file,
                            const unsigned char *data, uint16_t count)
{
    struct k32_frame *frame = &guest->outer.core;
    if (file->kind == DOS_FILE_NULL) return dos_success(frame, count);
    if (file->kind == DOS_FILE_PRINTER || file->kind == DOS_FILE_AUX) {
        const bool printer = file->kind == DOS_FILE_PRINTER;
        size_t written = printer ? dos_printer_write(data, count) : dos_aux_write(data, count);
        if (count && !written) return dos_error(frame, printer ? PRINTER_IO_FAILED : DOS_WRITE_FAULT);
        return dos_success(frame, (uint16_t)written);
    }
    if (file->kind == DOS_FILE_CONSOLE) {
        if (count) vm86.write((const char *)data, count);
        return dos_success(frame, count);
    }
#ifdef K32_FAT16_JOURNAL
    bool critical = false;
    int error = dos_replace_bytes(file, file->position, data, count, &critical);
    /* The redo planner needs a complete new chain. A full disk transfers zero bytes. */
    if (error == K_ENOSPC && count) return dos_success(frame, 0);
    if (error) {
        if (count && critical && dos_file_critical(guest, data, count, DOS_WRITE_FAULT)) return;
        return dos_error(frame, error == K_ENOSPC ? 112 : error);
    }
    file->position += count;
    dos_success(frame, count);
#endif
}

static void dos_write(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    if (!dos_file_can_write(file)) return dos_error(frame, 5);
    uint16_t count = (uint16_t)frame->ecx;
    const unsigned char *data = NULL;
    if (count && file->kind != DOS_FILE_NULL) {
        size_t limit;
        data = dos_bytes(guest->ds, (uint16_t)frame->edx, &limit);
        if (count > limit) return dos_error(frame, 5);
    }
    dos_write_bytes(guest, file, data, count);
}

static void dos_seek(struct k32_frame *frame)
{
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file || file->kind != DOS_FILE_FAT) return dos_error(frame, 6);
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
    if (file->kind == DOS_FILE_FAT)
        bsd_dos_release_locks(&vm86.locks, vm86.selected_psp, &file->reference);
    dos_bind_handle(vm86.selected_psp, handle, NULL);
    dos_success(frame, 0);
}

static void dos_duplicate(struct k32_frame *frame)
{
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    struct dos_process *owner = vm86.selected_psp;
    unsigned handle = dos_free_handle(owner);
    if (handle == owner->jft_count) return dos_error(frame, 4);
    dos_bind_handle(owner, handle, file);
    dos_success(frame, handle);
}

static void dos_force_duplicate(struct k32_frame *frame)
{
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    unsigned target = (uint16_t)frame->ecx;
    struct dos_process *owner = vm86.selected_psp;
    if (!file || target >= owner->jft_count || !dos_handle_slot(target)) return dos_error(frame, 6);
    const struct dos_file *replaced = dos_file_for(target);
    if (replaced && replaced != file && replaced->kind == DOS_FILE_FAT)
        bsd_dos_release_locks(&vm86.locks, owner, &replaced->reference);
    dos_bind_handle(owner, target, file);
    dos_success(frame, target);
}

static void dos_lock_record(struct k32_frame *frame)
{
    uint8_t mode = (uint8_t)frame->eax;
    if (mode > 1) return dos_error(frame, 1);
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    if (file->kind != DOS_FILE_FAT) return dos_error(frame, 1);
    uint32_t first = (frame->ecx << 16) | (uint16_t)frame->edx;
    uint32_t length = (frame->esi << 16) | (uint16_t)frame->edi;
    if (!bsd_dos_lock_range_valid(first, length)) return dos_error(frame, 33);
    struct k_fat_info info;
    uint16_t error = dos_fat_file_info(file, &info);
    if (error) return dos_error(frame, error);
    error = bsd_dos_change_lock(&vm86.locks, vm86.selected_psp, &file->reference, first, length, mode == 1);
    if (error) return dos_error(frame, error);
    dos_success(frame, 0);
}

static void dos_commit(struct k32_frame *frame)
{
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    if (file->kind != DOS_FILE_FAT) return dos_success(frame, 0);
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
    int error = dos_path(guest->ds, (uint16_t)frame->edx, name, DOS_PATH_FILE);
    if (error) return dos_error(frame, error);
    if (!vm86.volume) return dos_error(frame, 15);
    if (mode && !dos_writable()) return dos_error(frame, 5);

    struct k_fat_info info;
#ifdef K32_FAT16_JOURNAL
    if (mode) {
        if (dos_reserved_device_name(name)) return dos_error(frame, 5);
        uint32_t size;
        struct k_fat_ref reference;
        error = k_fat_stat_open_ref(vm86.volume, name, &size, false, &reference);
        if (!error && reference.slot >= K_FAT_ROOT_MAX) error = K_EROFS;
        if (!error) error = k_fat_attrs_set_prepared_with_verify(vm86.volume, &reference, 0x27,
                                                                 attributes, vm86.verify);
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
    /* Classic16 checks BX first for timestamps and AL first for locks. */
    struct dos_file *file = dos_file_for((uint16_t)frame->ebx);
    if (!file) return dos_error(frame, 6);
    if (mode > 1 || file->kind != DOS_FILE_FAT) return dos_error(frame, 1);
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
        if (!stamps[1].valid) return dos_error(frame, 13);
        error = k_fat_times_set_prepared_with_verify(vm86.volume, &file->reference, stamps, vm86.verify);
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
        if (file->references && bsd_dos_same_file(&file->reference, &reference)) return K_EBUSY;
    }
    return K_OK;
}

static int dos_mutate_named(const char *name, const char *target)
{
    if (dos_reserved_device_name(name) || (target && dos_reserved_device_name(target)))
        return K_EROFS;
    int error = dos_check_unshared(name);
    if (error) return error;
    if (target) return k_fat_rename_prepared_with_verify(vm86.volume, name, target, vm86.verify);
    return k_fat_unlink_prepared_with_verify(vm86.volume, name, vm86.verify);
}
#endif

static unsigned dos_change_error(int error)
{
    switch (error) {
    case K_OK: return 0;
    case K_ENOENT: return 2;
    case K_EINVAL: return 3;
    case K_EROFS: case K_ERANGE: case K_EEXIST: return 5;
    case K_EBUSY: return 32;
    default: return 29;
    }
}

static void dos_change_name(struct vm86_frame *guest, bool rename)
{
    struct k32_frame *frame = &guest->outer.core;
    char name[DOS_PATH_BYTES], target[DOS_PATH_BYTES];
    int error = dos_path(guest->ds, (uint16_t)frame->edx, name, DOS_PATH_FILE);
    if (!error && rename) error = dos_path(guest->es, (uint16_t)frame->edi, target, DOS_PATH_FILE);
    if (error) return dos_error(frame, error);
    if (!vm86.volume) return dos_error(frame, 15);
    if (!dos_writable()) return dos_error(frame, 5);
#ifdef K32_FAT16_JOURNAL
    error = dos_mutate_named(name, rename ? target : NULL);
#endif
    if (error) return dos_error(frame, dos_change_error(error));
    dos_success(frame, 0);
}

static uint16_t little_word(const unsigned char *bytes)
{
    return bytes[0] | ((uint16_t)bytes[1] << 8);
}

static void dos_convert_bpb(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    size_t source_limit, dest_limit;
    const unsigned char *bpb = dos_bytes(guest->ds, (uint16_t)frame->esi, &source_limit);
    struct dos_dpb *dpb = (void *)dos_bytes(guest->es, (uint16_t)frame->ebp, &dest_limit);
    if (source_limit < 25 || dest_limit < sizeof(*dpb)) return dos_error(frame, 5);

    const uint16_t bytes = little_word(bpb), reserved = little_word(bpb + 3);
    const uint16_t entries = little_word(bpb + 6), fat_sectors = little_word(bpb + 11);
    const unsigned spc = bpb[2], copies = bpb[5], media = bpb[10];
    uint32_t total = little_word(bpb + 8);
    if (!total) total = little_word(bpb + 21) | (uint32_t)little_word(bpb + 23) << 16;
    if (bytes < 128 || bytes > 4096 || (bytes & (bytes - 1u)) ||
        !spc || (spc & (spc - 1u)) || !reserved || !copies || !entries || !fat_sectors)
        return dos_error(frame, 13);

    const uint32_t root = (uint32_t)copies * fat_sectors + reserved;
    const uint32_t first = root + ((uint32_t)entries * 32u + bytes - 1u) / bytes;
    if (first > UINT16_MAX || total <= first) return dos_error(frame, 13);
    const uint32_t clusters = (total - first) / spc;
    if (!clusters || clusters >= 65525u) return dos_error(frame, 13);
    const uint32_t slots = clusters + 2u;
    const uint32_t fat_bytes = clusters < 4085u ? (slots * 3u + 1u) / 2u : slots * 2u;
    if (fat_bytes > (uint32_t)fat_sectors * bytes) return dos_error(frame, 13);

    /* All source reads and validation precede the field updates, even in place. */
    dpb->sector_bytes = bytes;
    dpb->cluster_mask = spc - 1u;
    dpb->cluster_shift = dos_cluster_shift(spc);
    dpb->first_fat = reserved;
    dpb->copies = copies;
    dpb->root_entries = entries;
    dpb->first_data = first;
    dpb->last_cluster = clusters + 1u;
    dpb->fat_sectors = fat_sectors;
    dpb->first_root = root;
    dpb->media = media;
    dpb->next_free = 0;
    dpb->free_clusters = UINT16_MAX;
}

static bool dos_fcb_path(const unsigned char fields[11], char path[DOS_PATH_BYTES], uint8_t *kind,
                         uint16_t *name_error)
{
    char name[13];
    unsigned char key[11];
    size_t path_bytes;
    bsd_dos_format_short_name(fields, name);
    int error = bsd_dos_short_key(name, key, false);
    if (error) {
        /* AH=23h updates AH=59h for a malformed component. An empty
         * stem, unlike a syntax error, returns only the FCB status. */
        if (name_error && memcmp(fields, "        ", 8)) *name_error = error;
        return false;
    }
    for (unsigned i = 0; i < sizeof(key); ++i) {
        if (key[i] != bsd_dos_short_upper(fields[i])) return false;
    }
    if (kind) {
        if (!memcmp(key, "NUL        ", sizeof(key))) *kind = DOS_FILE_NULL;
        else if (!memcmp(key, "CON        ", sizeof(key))) *kind = DOS_FILE_CONSOLE;
        else {
            uint8_t device = dos_character_kind(name);
            *kind = device == DOS_FILE_PRINTER || device == DOS_FILE_AUX || device == DOS_FILE_UNAVAILABLE ?
                device : DOS_FILE_FAT;
        }
    }
    return bsd_dos_normalize_b_path(name, true, vm86.cwd, path, &path_bytes) == K_OK;
}

static unsigned char *dos_fcb_record(const struct vm86_frame *guest, unsigned *prefix)
{
    uint16_t offset = (uint16_t)guest->outer.core.edx;
    uint32_t linear = ((uint32_t)(uint16_t)guest->ds << 4) + offset;
    size_t limit;
    unsigned char *record = dos_bytes(guest->ds, offset, &limit);
    size_t owned = dos_owned_window(vm86.process, linear);
    if (limit > owned) limit = owned;
    if (limit < DOS_FCB_RECORD_BYTES) return NULL;
    unsigned length = record[0] == 0xff ? DOS_FCB_EXTENDED_HEADER : 0;
    if (limit < length + DOS_FCB_RECORD_BYTES) return NULL;
    record += length;
    if (prefix) *prefix = length;
    unsigned drive = record[0] ? record[0] : vm86.process->drive + 1;
    return drive == 2 ? record : NULL;
}

struct dos_fcb_token {
    uint16_t marker, index;
    uint32_t generation;
};
enum { DOS_FCB_TOKEN = 0xfc16 };
_Static_assert(sizeof(struct dos_fcb_token) == 8, "private FCB token");

static struct dos_file *dos_fcb_binding(const unsigned char *record)
{
    struct dos_fcb_token token;
    memcpy(&token, record + DOS_FCB_PRIVATE_OFFSET, sizeof(token));
    if (token.marker != DOS_FCB_TOKEN || !token.generation ||
        token.index >= 2 * DOS_FILE_SLOTS) return NULL;
    struct dos_file *file = &vm86.files[token.index];
    if (!file->references || file->fcb_owner != vm86.selected_psp->segment ||
        file->fcb_generation != token.generation) return NULL;
    return file;
}

/* The same copyable cursor as AH=4Eh/4Fh fits in the unopened FCB. */
static uint16_t dos_fcb_find(unsigned char *record, unsigned prefix, bool first)
{
    if (dos_fcb_binding(record)) return 5;
    struct dos_process *process = vm86.process;
    unsigned bytes = prefix + 33;
    size_t limit;
    unsigned char *dta = dos_bytes(process->dta_segment, process->dta_offset, &limit);
    uint32_t linear = (uint32_t)process->dta_segment * 16 + process->dta_offset;
    if (limit < bytes || !dos_owned_payload(process, linear, bytes)) return 5;
    struct bsd_dos_find_dta result = {0};
    struct dos_dta_header header = {
        .signature = DOS_DTA_SIGNATURE, .cursor = DOS_DTA_END, .drive = DOS_DTA_DRIVE_B,
        .attributes = prefix ? record[-1] : 0,
    };
    unsigned char output[DOS_FCB_EXTENDED_HEADER + 33] = {0};
    uint16_t error;
    if (first) {
        char path[DOS_PATH_BYTES], *name = path;
        if (!(header.attributes & BSD_DOS_SEARCH_LABEL) && vm86.cwd[0]) {
            size_t length = strlen(vm86.cwd);
            if (length + 14 > sizeof(path)) return 3;
            name = memcpy(path, vm86.cwd, length);
            name += length;
            *name++ = '\\';
        }
        bsd_dos_format_short_name(record + 1, name);
        /* Validate the leaf before the shared iterator interprets separators. */
        error = bsd_dos_short_key(name, result.mask, true);
        if (!error) error = dos_find_begin(path, &header, &result, output + prefix + 1);
    } else {
        memcpy(&header, record + 12, sizeof(header));
        error = dos_find_next(&header, &result, output + prefix + 1);
    }
    memcpy(record + 12, &header, sizeof(header));
    if (error) return error;
    if (prefix) {
        output[0] = 0xff;
        output[prefix - 1] = header.attributes;
    }
    record[0] = output[prefix] = 2;
    memcpy(dta, output, bytes);
    return 0;
}

#ifdef K32_FAT16_JOURNAL
static bool dos_fcb_pattern(const unsigned char fields[11], char pattern[13],
                            unsigned char mask[11])
{
    bsd_dos_format_short_name(fields, pattern);
    if (bsd_dos_short_key(pattern, mask, true)) return false;
    /* Validate padding before interpreting wildcards so a malformed FCB
       cannot address a different entry when the name is serialized. */
    for (unsigned i = 0; i < 11; ++i) {
        if (fields[i] == '*') {
            if (mask[i] != '?') return false;
            i = i < 8 ? 7 : 10;
        } else if (mask[i] != bsd_dos_short_upper(fields[i])) return false;
    }
    return true;
}
#endif

static unsigned dos_fcb_mutate(const unsigned char *record, unsigned prefix, bool rename)
{
#ifdef K32_FAT16_JOURNAL
    if (!dos_writable() || vm86.cwd[0]) return 5;
    unsigned attributes = prefix ? record[-1] : 0;
    if (attributes & ~0x27u) return 5;
    char pattern[13], target[13];
    unsigned char target_mask[11];
    struct bsd_dos_find_dta result = {0};
    if (!dos_fcb_pattern(record + 1, pattern, result.mask)) return 2;
    if (rename && !dos_fcb_pattern(record + 17, target, target_mask)) return 5;

    unsigned outcome = 2;
    uint16_t error = bsd_dos_find(vm86.volume, pattern, attributes & 6u, &result);
    while (!error) {
        if (rename) {
            unsigned char fields[11], key[11];
            if (bsd_dos_short_key(result.name, fields, false)) return 5;
            for (unsigned i = 0; i < sizeof(fields); ++i)
                if (target_mask[i] != '?') fields[i] = target_mask[i];
            if (!dos_fcb_pattern(fields, target, key) || !strcmp(result.name, target)) return 5;
        }
        unsigned denied = dos_change_error(dos_mutate_named(result.name, rename ? target : NULL));
        if (!denied) outcome = 0;
        else if (rename || (denied != 5 && denied != 32)) return denied;
        else if (outcome) outcome = denied;

        /* A committed mutation changes the generation but retains the slot order. */
        result.context = vm86.volume->directory_generation;
        error = bsd_dos_find(vm86.volume, NULL, attributes & 6u, &result);
    }
    return error == 18 ? outcome : error;
#else
    (void)record;
    (void)prefix;
    (void)rename;
    return 5;
#endif
}

static void dos_fcb_metadata(unsigned char *record, const struct k_fat_info *info)
{
    memcpy(record + 16, &info->size, sizeof(uint32_t));
    memcpy(record + 20, &info->dos_modified_date, sizeof(uint16_t));
    memcpy(record + 22, &info->dos_modified_time, sizeof(uint16_t));
}

static unsigned dos_fcb_admit(const char *name, struct dos_file *file)
{
    if (file->kind == DOS_FILE_UNAVAILABLE) return 2;
    if (file->kind != DOS_FILE_FAT) {
        file->access = DOS_READ_WRITE;
        return 0;
    }
    bool writing = dos_writable();
    file->access = writing ? DOS_READ_WRITE : DOS_READ_ONLY;
    int error = k_fat_stat_open_ref(vm86.volume, name, &file->size, writing, &file->reference);
    if (writing && (error == K_EROFS || (!error && file->size > K_FAT_REPLACE_MAX))) {
        file->access = DOS_READ_ONLY;
        error = k_fat_stat_open_ref(vm86.volume, name, &file->size, false, &file->reference);
    }
    switch (error) {
    case K_OK: return dos_share_error(file);
    case K_ENOENT: return 2;
    case K_EINVAL: return 3;
    case K_EROFS: return 5;
    default: return 30;
    }
}

#ifdef K32_FAT16_JOURNAL
static unsigned dos_fcb_create(struct dos_file *file, const char *name, uint8_t attributes)
{
    if (!dos_writable() || vm86.cwd[0] || dos_reserved_device_name(name)) return 5;
    unsigned error = dos_fcb_admit(name, file);
    if (error == 2) {
        int created = k_fat_create_prepared_with_verify(vm86.volume, name, attributes & 0x27u,
                                                        &file->reference, vm86.verify);
        if (created) return created == K_ENOSPC ? 5 : dos_change_error(created);
        file->access = attributes & 1u ? DOS_READ_ONLY : DOS_READ_WRITE;
        return 0;
    }
    if (error) return error;
    if (file->access == DOS_READ_ONLY) return 5;
    int in_use = dos_check_unshared(name);
    if (in_use) return dos_change_error(in_use);
    if (file->size) {
        int replaced = dos_replace_bytes(file, 0, NULL, 0, NULL);
        if (replaced) return replaced == K_ENOSPC ? 5 : replaced;
    }
    return 0;
}
static unsigned dos_fcb_open(unsigned char *record, bool create, uint8_t attributes)
#else
static unsigned dos_fcb_open(unsigned char *record)
#endif
{
    if (!dos_b_available()) return 15;
    if (dos_fcb_binding(record)) return 5;
    char path[DOS_PATH_BYTES];
    uint8_t kind;
    if (!dos_fcb_path(record + 1, path, &kind, NULL)) return 2;
    struct dos_file *description = dos_free_description();
    if (!description || last_fcb_token == UINT32_MAX) return 4;
    struct dos_file file = {
        .references = 1, .kind = kind, .no_inherit = true,
        .fcb_owner = vm86.selected_psp->segment, .fcb_creator = vm86.process->segment
    };
#ifdef K32_FAT16_JOURNAL
    unsigned error = create ? dos_fcb_create(&file, path + 3, attributes) :
                              dos_fcb_admit(path + 3, &file);
#else
    unsigned error = dos_fcb_admit(path + 3, &file);
#endif
    if (error) return error;
    struct k_fat_info info = {0};
    if (file.kind == DOS_FILE_FAT && k_fat_stat_ref(vm86.volume, &file.reference, &info)) {
#ifdef K32_FAT16_JOURNAL
        if (!create) return 30;
        /* Creation already committed. The published size is known. */
        info = (struct k_fat_info){.size = file.size};
#else
        return 30;
#endif
    }

    file.fcb_generation = ++last_fcb_token;
    struct dos_fcb_token token = {
        .marker = DOS_FCB_TOKEN, .index = description - vm86.files,
        .generation = file.fcb_generation
    };
    *description = file;
    record[0] = 2;
    memset(record + 12, 0, DOS_FCB_RECORD_BYTES - 12);
    record[14] = 128;
    dos_fcb_metadata(record, &info);
    memcpy(record + DOS_FCB_PRIVATE_OFFSET, &token, sizeof(token));
    return 0;
}

static uint8_t dos_fcb_close(unsigned char *record)
{
    struct dos_file *file = dos_fcb_binding(record);
    if (!file) return 0xff;
    struct k_fat_info info;
    if (file->kind == DOS_FILE_FAT && dos_b_available() &&
        !k_fat_stat_ref(vm86.volume, &file->reference, &info))
        dos_fcb_metadata(record, &info);
    memset(record + DOS_FCB_PRIVATE_OFFSET, 0, sizeof(struct dos_fcb_token));
    *file = (struct dos_file){0};
    return 0;
}

/* A rejected FCB has an AL status but no new extended error. Only
 * report errors from operations that got as far as a valid record. */
static uint8_t dos_fcb_directory(struct vm86_frame *guest, uint8_t function)
{
    unsigned prefix;
    unsigned char *record = dos_fcb_record(guest, &prefix);
    if (!record) return 0xff;
    unsigned error;
    switch (function) {
    case 0x10:
        return dos_fcb_close(record);
    case 0x11:
    case 0x12:
        error = dos_fcb_find(record, prefix, function == 0x11);
        break;
    case 0x0f:
#ifdef K32_FAT16_JOURNAL
    case 0x16:
        error = dos_fcb_open(record, function == 0x16, prefix ? record[-1] : 0);
#else
        error = dos_fcb_open(record);
#endif
        break;
    case 0x13:
    case 0x17:
        error = dos_fcb_mutate(record, prefix, function == 0x17);
        break;
    default:
        /* Includes create (16h) on the read-only profile. */
        error = 5;
        break;
    }
    if (error) vm86.process->last_error = error;
    return error ? 0xff : 0;
}

static uint16_t dos_fcb_record_size(const unsigned char *record)
{
    uint16_t size = little_word(record + 14);
    return size ? size : 128;
}

static uint32_t dos_fcb_sequential(const unsigned char *record)
{
    return (uint32_t)little_word(record + 12) * 128 + record[32];
}

static void dos_fcb_set_sequential(unsigned char *record, uint32_t number)
{
    uint16_t block = number / 128;
    memcpy(record + 12, &block, sizeof(block));
    record[32] = number % 128;
}

static void dos_fcb_set_random(unsigned char *record, uint16_t size, uint32_t number)
{
    /* i386 is little endian. Keep the fourth byte of a three-byte record number. */
    memcpy(record + 33, &number, size < 64 ? 4 : 3);
}

static void dos_fcb_confirm(struct k32_frame *frame, unsigned char *record, uint8_t function,
                            uint32_t number, uint16_t size, uint16_t completed)
{
    if (!completed) return;
    const uint32_t next = number + completed;
    if (function != 0x21 && function != 0x22) dos_fcb_set_sequential(record, next);
    if (function == 0x27 || function == 0x28) {
        dos_fcb_set_random(record, size, next);
        set_word(&frame->ecx, completed);
    }
}

static uint8_t dos_fcb_transfer(struct vm86_frame *guest, uint8_t function)
{
    struct k32_frame *frame = &guest->outer.core;
    bool block = function == 0x27 || function == 0x28;
    bool writing = function == 0x15 || function == 0x22 || function == 0x28;
    bool sequential = function == 0x14 || function == 0x15;
    uint16_t requested = block ? (uint16_t)frame->ecx : 1;
    if (block) set_word(&frame->ecx, 0);
    unsigned char *record = dos_fcb_record(guest, NULL);
    struct dos_file *file = record ? dos_fcb_binding(record) : NULL;
    struct dos_process *process = vm86.process;
    if (!file) return 0xff;
    uint16_t size = dos_fcb_record_size(record);
    uint32_t number = dos_fcb_sequential(record);
    if (!sequential) {
        number = little_word(record + 33) | (uint32_t)record[35] << 16;
        if (size < 64) number |= (uint32_t)record[36] << 24;
        dos_fcb_set_sequential(record, number);
    }

    if (!requested && !writing) return 0;
    uint32_t bytes = (uint32_t)requested * size;
    unsigned char *dta = NULL;
    if (bytes) {
        size_t limit;
        dta = dos_bytes(process->dta_segment, process->dta_offset, &limit);
        uint32_t linear = (uint32_t)process->dta_segment * 16 + process->dta_offset;
        if (limit < bytes || !dos_owned_payload(process, linear, bytes)) return 2;
    }
    if (file->kind == DOS_FILE_PRINTER && !writing) {
        process->last_error = 5;
        return 1;
    }
    if (writing && (file->kind == DOS_FILE_PRINTER || file->kind == DOS_FILE_AUX)) {
        const bool printer = file->kind == DOS_FILE_PRINTER;
        size_t used = printer ? dos_printer_write(dta, bytes) : dos_aux_write(dta, bytes);
        dos_fcb_confirm(frame, record, function, number, size, used / size);
        if (used == bytes) return 0;
        process->last_error = printer ? PRINTER_IO_FAILED : DOS_WRITE_FAULT;
        return 1;
    }
    if (file->kind != DOS_FILE_FAT) {
        size_t used = writing ? bytes : 0;
        int stop = 0;
        if (file->kind == DOS_FILE_CONSOLE) {
            if (!writing) used = dos_read_console_bytes(dta, bytes, &stop);
            else if (bytes) vm86.write((const char *)dta, bytes);
        } else if (file->kind == DOS_FILE_AUX) {
            used = dos_read_aux_bytes(dta, bytes, &stop);
        }
        const size_t partial = used % size;
        if (partial) memset(dta + used, 0, size - partial);
        dos_fcb_confirm(frame, record, function, number, size, used / size + (partial != 0));
        if (stop && stop != K32_SERIAL_EMPTY) {
            process->last_error = stop == K32_SERIAL_LOSS ? DOS_READ_FAULT : 21;
            return 1;
        }
        if (partial) return 3;
        return used == bytes ? 0 : 1;
    }
    if (writing) {
        int error = 5;
#ifdef K32_FAT16_JOURNAL
        uint16_t completed = 0;
        if (dos_file_can_write(file)) {
            if (number > UINT32_MAX / size) {
                error = 112;
            } else {
                uint32_t position = number * size;
                if (!requested) {
                    error = dos_replace_bytes(file, position, NULL, 0, NULL);
                } else {
                    /* Publish each record before counting it in the result. */
                    for (; completed < requested; ++completed) {
                        error = dos_replace_bytes(file, position, dta, size, NULL);
                        if (error) break;
                        position += size;
                        dta += size;
                    }
                }
            }
        }
        if (completed || !error) {
            struct k_fat_info info;
            if (!k_fat_stat_ref(vm86.volume, &file->reference, &info))
                dos_fcb_metadata(record, &info);
            else
                memcpy(record + 16, &file->size, sizeof(file->size));
        }
        dos_fcb_confirm(frame, record, function, number, size, completed);
        if (!error) return 0;
#endif
        process->last_error = error == K_ENOSPC ? 112 : error;
        return 1;
    }
    if (!dos_b_available()) {
        process->last_error = 21;
        return 1;
    }
    if (number > UINT32_MAX / size) return 1;
    uint32_t position = number * size;
    if (position >= file->size) return 1;

    uint32_t remaining = file->size - position;
    size_t count = remaining < bytes ? remaining : bytes;
    if (dos_locked(&file->reference, position, count)) {
        process->last_error = 33;
        return 1;
    }
    size_t used = 0;
    int error = k_fat_read_ref(vm86.volume, &file->reference, position, dta, count, &used);
    if (error) process->last_error = error == K_ESTALE ? 6 : DOS_READ_FAULT;

    uint16_t completed = used / size;
    /* The partial record at EOF is valid. A failed transfer confirms only full records. */
    size_t partial = error ? 0 : used % size;
    if (partial) {
        memset(dta + used, 0, size - partial);
        ++completed;
    }
    dos_fcb_confirm(frame, record, function, number, size, completed);
    if (partial) return 3;
    return !error && completed == requested ? 0 : 1;
}

static void dos_update_fcb_record(struct vm86_frame *guest, bool query_size)
{
    struct k32_frame *frame = &guest->outer.core;
    unsigned char *record = dos_fcb_record(guest, NULL);
    if (!record) goto invalid;
    uint16_t size = dos_fcb_record_size(record);
    uint32_t number;
    if (query_size) {
        if (!dos_b_available()) goto invalid;
        uint32_t bytes;
        char path[DOS_PATH_BYTES];
        if (!dos_fcb_path(record + 1, path, NULL, &vm86.process->last_error) ||
            k_fat_stat(vm86.volume, path + 3, &bytes))
            goto invalid;
        number = bytes / size + (bytes % size != 0);
        if (size >= 64 && number > 0xffffffu) goto invalid;
    } else {
        number = dos_fcb_sequential(record);
    }
    dos_fcb_set_random(record, size, number);
    set_byte(&frame->eax, 0);
    return;

invalid:
    set_byte(&frame->eax, 0xff);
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
    vm86.selected_psp = next;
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
    if (vm86.process != &vm86.parent || vm86.process->mz || vm86.resident_pages) return 8;
    char name[DOS_PATH_BYTES];
    int error = dos_path(guest->ds, (uint16_t)frame->edx, name, DOS_PATH_FILE);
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
    if (!result && k_pages_alloc(vm86.pmm, GUEST_PAGES + 1, &physical)) result = 8;
    if (result) {
        k32_release_com(vm86.pmm, &file);
        return result;
    }
    uint64_t env_physical = 0;
    if (env_pages && k_pages_alloc(vm86.pmm, env_pages, &env_physical)) {
        if (k_pages_free(vm86.pmm, physical, GUEST_PAGES + 1)) __builtin_trap();
        k32_release_com(vm86.pmm, &file);
        return 8;
    }
    unsigned char *bytes = vm86.hal->phys_to_virt(physical);
    uint64_t mcb_physical = physical + GUEST_PAGES * K_PAGE_SIZE;
    unsigned char *mcb_page = vm86.hal->phys_to_virt(mcb_physical);
    if (!bytes || !mcb_page) {
        if (env_pages && k_pages_free(vm86.pmm, env_physical, env_pages)) __builtin_trap();
        if (k_pages_free(vm86.pmm, physical, GUEST_PAGES + 1)) __builtin_trap();
        k32_release_com(vm86.pmm, &file);
        return 8;
    }
    vm86.child = (struct dos_process){.physical = physical, .bytes = bytes, .memory_bytes = SEGMENT_BYTES,
        .segment = CHILD_SEGMENT, .drive = vm86.parent.drive, .break_check = vm86.parent.break_check,
        .mcb_physical = mcb_physical, .mcb_page = mcb_page};
    request.bytes = file.data;
    request.size = file.size;
    stage_com(&vm86.child, vm86.parent.segment, &request);
    /* Only file offsets can cross into the child's isolated arena. */
    for (unsigned i = 0; i < DOS_MESSAGE_FILE_SLOTS; ++i) {
        const uint32_t address = vm86.parent.message_addresses[i];
        if ((address >> 16) == DOS_MESSAGE_FILE_SEGMENT) vm86.child.message_addresses[i] = address;
    }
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

    for (unsigned handle = DOS_STDIN; handle < DOS_JFT_SIZE; ++handle) {
        struct dos_file *inherited = vm86.parent.handles[handle];
        if (inherited && !inherited->no_inherit) dos_bind_handle(&vm86.child, handle, inherited);
    }
    dos_success(frame, 0);
    frame->eip = (uint16_t)(frame->eip + 2);
    const uint16_t termination[] = {(uint16_t)frame->eip, (uint16_t)frame->cs};
    memcpy(bytes + PSP_INT22, termination, sizeof(termination));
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
    dos_sync_sft();
    return 0;
}

static void drop_child(void)
{
    if (!vm86.child.bytes) return;
    bsd_dos_release_locks(&vm86.locks, &vm86.child, NULL);
    drop_jft(&vm86.child);
    for (unsigned handle = DOS_STDIN; handle < vm86.child.jft_count; ++handle) {
        struct dos_file *file = vm86.child.handles[handle];
        if (file) --file->references;
    }
    /* Tokens created in the child die with its arena, regardless of selection. */
    for (unsigned i = 0; i < 2 * DOS_FILE_SLOTS; ++i)
        if (vm86.files[i].fcb_creator == vm86.child.segment)
            vm86.files[i] = (struct dos_file){0};
    if (vm86.child.env_pages && k_pages_free(vm86.pmm, vm86.child.env_physical, vm86.child.env_pages))
        __builtin_trap();
    unsigned pages = vm86.resident_pages ? vm86.resident_pages + 1 : GUEST_PAGES + 1;
    if (k_pages_free(vm86.pmm, vm86.child.physical, pages)) __builtin_trap();
    vm86.child = (struct dos_process){0};
}

static bool dos_parent_target(const uint16_t termination[2])
{
    const struct k32_frame *parent = &vm86.parent_frame.outer.core;
    return termination[1] == parent->cs && (termination[0] >= 0x100 || termination[0] == parent->eip);
}

static void resume_parent(struct vm86_frame *guest, uint16_t status, bool exited)
{
    uint16_t termination[2];
    memcpy(termination, vm86.child.bytes + PSP_INT22, sizeof(termination));
    switch_guest(&vm86.parent);
    k32_fp_leave(&vm86.parent_fp);
    drop_child();
    dos_sync_sft();
    vm86.parent.child_status = status;
    *guest = vm86.parent_frame;
    if (exited && !dos_parent_target(termination))
        dos_error(&guest->outer.core, 9);
    else if (exited)
        guest->outer.core.eip = termination[0];
}

enum dos_callback { DOS_CALLBACK_FAULT, DOS_CALLBACK_RESUME, DOS_CALLBACK_EXIT, DOS_CALLBACK_WAIT };
enum { DOS_BREAK_EXIT = 0x0100, DOS_BREAK_FRAME_BYTES = 6 };

static uint16_t dos_stay_resident(struct vm86_frame *guest)
{
    struct dos_process *child = &vm86.child;
    const uint16_t bytes = (uint16_t)guest->outer.core.edx;
    if (vm86.selected_psp != child || !bytes || bytes % K_PAGE_SIZE ||
        child->break_active || child->critical_active || child->resident_handler >= bytes)
        return 9;
    /* The retained prefix must belong to the PSP block, not a separately
       allocated block or unowned space following a shrunken PSP. */
    if (!child->mcb_page ||
        !bsd_dos_mcb_check(&child->mcb, child->mcb_page + K_PAGE_SIZE - 16,
                           child->bytes, SEGMENT_BYTES))
        return BSD_DOS_MCB_DESTROYED;
    if ((uint32_t)bytes > (uint32_t)child->mcb.blocks[0].paragraphs * 16)
        return BSD_DOS_MCB_INVALID;
    uint16_t termination[2];
    memcpy(termination, child->bytes + PSP_INT22, sizeof(termination));
    if (!dos_parent_target(termination)) return 9;
    if (vm86.table[guest_page(RESIDENT_STACK_SEGMENT)]) return 8;

    /* PMM frees exact runs. Move the retained prefix into a new run whose
       last physical page belongs only to the resident callback stack. */
    const unsigned pages = bytes / K_PAGE_SIZE;
    uint64_t physical;
    if (k_pages_alloc(vm86.pmm, pages + 1, &physical)) return 8;
    unsigned char *kept = vm86.hal->phys_to_virt(physical);
    if (!kept) {
        if (k_pages_free(vm86.pmm, physical, pages + 1)) __builtin_trap();
        return 8;
    }
    memcpy(kept, child->bytes, bytes);
    uint16_t limit = CHILD_SEGMENT + bytes / 16;
    memcpy(kept + 2, &limit, sizeof(limit));
    switch_guest(&vm86.parent);
    k32_fp_leave(&vm86.parent_fp);
    if (k_pages_free(vm86.pmm, child->physical, GUEST_PAGES + 1)) __builtin_trap();
    child->physical = physical;
    child->bytes = kept;
    child->mcb_physical = 0;
    child->mcb_page = NULL;
    vm86.resident_pages = pages;
    dos_sync_sft();
    vm86.parent.child_status = RESIDENT_EXIT;
    *guest = vm86.parent_frame;
    guest->outer.core.eip = termination[0];
    return 0;
}

static void dos_map_resident(bool present)
{
    const uint32_t physical = (uint32_t)vm86.child.physical;
    map_guest_pages(vm86.table, CHILD_SEGMENT, physical, vm86.resident_pages, present);
    map_guest_pages(vm86.table, RESIDENT_STACK_SEGMENT,
                    physical + vm86.resident_pages * K_PAGE_SIZE, 1, present);
    if (vm86.sft) dos_map_table(SFT_SEGMENT, vm86.sft_physical, SFT_PAGES, !present);
    if (vm86.nls) dos_map_table(NLS_SEGMENT, vm86.nls_physical, 1, !present);
}

static bool dos_enter_resident(struct vm86_frame *guest)
{
    if (vm86.process != &vm86.parent || !vm86.resident_pages || !vm86.child.resident_handler)
        return false;
    struct k32_frame *frame = &guest->outer.core;
    frame->eip = (uint16_t)(frame->eip + 2);
    vm86.parent_frame = *guest;
    uint32_t flags;
    __asm__ volatile("pushfl; popl %0" : "=r"(flags));
    k32_fp_enter(&vm86.parent_fp, flags);
    unsigned char *stack = vm86.child.bytes + vm86.resident_pages * K_PAGE_SIZE;
    memset(stack, 0, K_PAGE_SIZE);
    uint16_t saved = dos_visible_flags(frame);
    memcpy(stack + RESIDENT_STACK_SP + 4, &saved, sizeof(saved));
    map_guest(vm86.table, &vm86.parent, false);
    dos_map_resident(true);
    select_directory(vm86.root);
    *guest = (struct vm86_frame){
        .outer = {.core = {.eax = frame->eax, .eip = vm86.child.resident_handler, .cs = CHILD_SEGMENT,
                           .eflags = K32_EFLAGS_VM | K32_USER_ENTRY_FLAGS | (saved & DOS_GUEST_FLAGS)},
                  .esp = RESIDENT_STACK_SP, .ss = RESIDENT_STACK_SEGMENT},
        .es = CHILD_SEGMENT, .ds = CHILD_SEGMENT,
    };
    vm86.resident_active = true;
    return true;
}

static bool dos_finish_resident(struct vm86_frame *guest)
{
    const struct k32_frame *frame = &guest->outer.core;
    if (frame->vector != 13 || frame->error || (uint16_t)frame->cs != CHILD_SEGMENT ||
        (uint16_t)guest->outer.ss != RESIDENT_STACK_SEGMENT || (uint16_t)guest->outer.esp != RESIDENT_STACK_SP ||
        frame->eip >= vm86.resident_pages * K_PAGE_SIZE || vm86.child.bytes[frame->eip] != 0xcf)
        return false;
    const unsigned char *stack = vm86.child.bytes + vm86.resident_pages * K_PAGE_SIZE + RESIDENT_STACK_SP;
    if (stack[0] || stack[1] || stack[2] || stack[3]) return false;
    const uint16_t flags = stack[4] | (uint16_t)stack[5] << 8;
    const uint16_t result = (uint16_t)frame->eax;
    dos_map_resident(false);
    map_guest(vm86.table, &vm86.parent, true);
    select_directory(vm86.root);
    k32_fp_leave(&vm86.parent_fp);
    *guest = vm86.parent_frame;
    set_word(&guest->outer.core.eax, result);
    guest->outer.core.eflags = (guest->outer.core.eflags & ~DOS_GUEST_FLAGS) | (flags & DOS_GUEST_FLAGS);
    vm86.parent.guest_if = (flags & K32_VM86_VIRTUAL_IF) != 0;
    vm86.resident_active = false;
    return true;
}

static enum dos_callback dos_start_break(struct vm86_frame *guest)
{
    struct dos_process *process = vm86.process;
    struct k32_frame *frame = &guest->outer.core;
    if (!process->break_handler) {
        process->status = DOS_BREAK_EXIT;
        return DOS_CALLBACK_EXIT;
    }
    const uint16_t sp = (uint16_t)guest->outer.esp;
    if (sp < DOS_BREAK_FRAME_BYTES) return DOS_CALLBACK_FAULT;
    size_t limit;
    unsigned char *stack = dos_stack_bytes(guest->outer.ss, sp - DOS_BREAK_FRAME_BYTES, &limit);
    if (!stack || limit < DOS_BREAK_FRAME_BYTES) return DOS_CALLBACK_FAULT;
    process->break_caller = *guest;
    process->break_active = true;
    dos_sync_status();
    /* PSP:0 reaches the monitor after a native RETF or RETF 2. */
    stack[0] = stack[1] = 0;
    stack[2] = (uint8_t)process->segment;
    stack[3] = process->segment >> 8;
    const uint16_t saved_flags = dos_visible_flags(frame);
    stack[4] = (uint8_t)saved_flags;
    stack[5] = (uint8_t)(saved_flags >> 8);
    set_word(&guest->outer.esp, sp - DOS_BREAK_FRAME_BYTES);
    frame->cs = process->segment;
    frame->eip = process->break_handler;
    frame->eflags &= ~CARRY;
    return DOS_CALLBACK_RESUME;
}

static enum dos_callback dos_console_status(struct vm86_frame *guest)
{
    const struct dos_process *process = vm86.process;
    struct k32_frame *frame = &guest->outer.core;
    const int byte = k32_console_peek();
    if (byte == K32_SERIAL_LOSS) (void)k32_console_read();
    if (byte == 3 && !process->break_active && !process->critical_active) {
        (void)k32_console_read();
        return dos_start_break(guest);
    }
    set_byte(&frame->eax, byte >= 0 ? 0xff : 0);
    frame->eip = (uint16_t)(frame->eip + 2);
    return DOS_CALLBACK_RESUME;
}

/* Keep the status path out of the line editor's retry dispatch. */
static __attribute__((noinline)) enum dos_callback dos_input_status(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_file *input = dos_file_for(DOS_STDIN);
    bool ready = false;
    uint16_t error = 0;
    if (!input) error = 6;
    else if (input->access == DOS_WRITE_ONLY) error = 5;
    else if (input->kind == DOS_FILE_CONSOLE) return dos_console_status(guest);
    else if (input->kind == DOS_FILE_FAT) {
        struct k_fat_info info;
        error = dos_fat_file_info(input, &info);
        if (!error && input->position < info.size) {
            unsigned char byte;
            size_t used;
            error = dos_fetch_file_bytes(input, &byte, 1, &used, NULL);
            ready = !error && used;
            if (ready && byte == 3 && vm86.selected_psp == vm86.process &&
                !vm86.process->break_active && !vm86.process->critical_active) {
                ++input->position;
                dos_sync_sft();
                return dos_start_break(guest);
            }
        }
    } else if (input->kind == DOS_FILE_AUX) {
        const uint8_t status = dos_aux_status();
        ready = status != 0xff && (aux_line_error || (status & AUX_RX_READY));
    }

    if (error) dos_error(frame, error);
    else set_byte(&frame->eax, ready ? 0xff : 0);
    frame->eip = (uint16_t)(frame->eip + 2);
    return DOS_CALLBACK_RESUME;
}

enum dos_echo_result { DOS_ECHO_OK, DOS_ECHO_FAILED, DOS_ECHO_CRITICAL };

static enum dos_echo_result dos_echo_input(struct vm86_frame *guest, unsigned char byte)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_file *output = dos_file_for(DOS_STDOUT);
    if (!output) dos_error(frame, 6);
    else if (!dos_file_can_write(output)) dos_error(frame, 5);
    else {
        const bool is_file = output->kind == DOS_FILE_FAT;
        if (is_file && vm86.process->critical_active) {
            dos_error(frame, DOS_WRITE_FAILED_AFTER_CRITICAL);
            return DOS_ECHO_FAILED;
        }
        const uint32_t carry = frame->eflags & CARRY;
        dos_write_bytes(guest, output, &byte, 1);
        if (is_file && vm86.process->critical_active) return DOS_ECHO_CRITICAL;
        if (frame->eflags & CARRY) return DOS_ECHO_FAILED;
        if ((uint16_t)frame->eax != 1) dos_error(frame, 112);
        else {
            set_word(&frame->eax, byte);
            frame->eflags = (frame->eflags & ~CARRY) | carry;
            return DOS_ECHO_OK;
        }
    }
    return DOS_ECHO_FAILED;
}

static enum dos_callback dos_finish_input(struct k32_frame *frame, uint16_t error)
{
    if (error) dos_error(frame, error);
    dos_sync_sft();
    frame->eip = (uint16_t)(frame->eip + 2);
    return DOS_CALLBACK_RESUME;
}

static bool dos_flush_console(void)
{
    vm86.cooked->used = vm86.cooked->next = vm86.cooked->end = 0;
    return k32_console_reset_input();
}

/* AH=0Ah or AX=0C0Ah consumes at most one byte per dispatch.
   Keeping IP at the INT between bytes bounds the work before IRQ0 can
   run, even when a record is longer than the caller's buffer. */
static enum dos_callback dos_buffered_line(struct vm86_frame *guest)
{
    struct dos_process *process = vm86.process, *owner = vm86.selected_psp;
    struct k32_frame *frame = &guest->outer.core;
    if (process->break_active || process->critical_active)
        return dos_finish_input(frame, 5);

    uint8_t used = process->line_owner ? process->line_length : 0;
    const bool changed = process->line_owner && (process->line_owner != owner->segment ||
                                                process->line_revision != owner->stdin_revision);
    process->line_owner = 0;
    if (changed) return dos_finish_input(frame, 6);
    size_t limit;
    const uint16_t offset = (uint16_t)frame->edx;
    unsigned char *buffer = dos_bytes(guest->ds, offset, &limit);
    const uint32_t linear = (uint32_t)(uint16_t)guest->ds * 16 + offset;
    if (!limit || !dos_owned_payload(process, linear, 1)) return dos_finish_input(frame, 5);
    const unsigned capacity = buffer[0];
    if (capacity && (used >= capacity || limit < capacity + 2 ||
                     !dos_owned_payload(process, linear, capacity + 2)))
        return dos_finish_input(frame, 5);
    if (!capacity && used) return dos_finish_input(frame, 5);
    const struct dos_file *input = dos_file_for(DOS_STDIN);
    const bool console = input && input->kind == DOS_FILE_CONSOLE;
    if (console && (uint16_t)frame->eax == 0x0c0a) {
        if (input->access == DOS_WRITE_ONLY) return dos_finish_input(frame, 5);
        if (!dos_flush_console()) return dos_finish_input(frame, 21);
        set_word(&frame->eax, 0x0a0a);
    }
    if (!capacity) return dos_finish_input(frame, 0);
    if (!input) return dos_finish_input(frame, 6);
    if (!console && input->kind != DOS_FILE_FAT && input->kind != DOS_FILE_NULL)
        return dos_finish_input(frame, 1);

    int byte;
    uint16_t error = dos_take_stdin_byte(&byte, false);
    if (error) return dos_finish_input(frame, error);
    if (byte == K32_SERIAL_LOSS) return dos_finish_input(frame, DOS_READ_FAULT);
    if (byte == K32_SERIAL_DISABLED) return dos_finish_input(frame, 21);
    const bool end = byte == '\r' || byte == DOS_INPUT_EOF;
    const bool interrupt = byte == 3 && process == owner;
    const bool store = !end && !interrupt && used < capacity - 1 &&
                       (console ? byte >= ' ' : byte != '\n');
    if (end) {
        buffer[1] = used;
        buffer[used + 2] = '\r';
    } else if (console && byte == '\b' && used) {
        --used;
        /* Only CON receives the visual erase sequence. */
        const struct dos_file *output = dos_file_for(DOS_STDOUT);
        if (output && output->kind == DOS_FILE_CONSOLE && dos_file_can_write(output))
            vm86.write("\b \b", 3);
    } else if (store) buffer[used + 2] = (uint8_t)byte;

    if (store || byte == '\r') {
        const uint16_t ax = (uint16_t)frame->eax;
        enum dos_echo_result result = dos_echo_input(guest, (uint8_t)byte);
        if (result == DOS_ECHO_CRITICAL) return DOS_CALLBACK_RESUME;
        if (result == DOS_ECHO_FAILED) return dos_finish_input(frame, 0);
        if (!end) set_word(&frame->eax, ax);
    }
    if (end) return dos_finish_input(frame, 0);

    process->line_owner = owner->segment;
    process->line_revision = owner->stdin_revision;
    process->line_length = used + store;
    if (interrupt) {
        dos_sync_sft();
        return dos_start_break(guest);
    }
    return byte == K32_SERIAL_EMPTY ? DOS_CALLBACK_WAIT : DOS_CALLBACK_RESUME;
}

static bool dos_print_character(struct vm86_frame *guest);

static enum dos_callback dos_input_service(struct vm86_frame *guest, uint8_t function)
{
    if (function == 0x0b) return dos_input_status(guest);
    const struct dos_process *process = vm86.process;
    struct k32_frame *frame = &guest->outer.core;
    if (function == 0x3f) {
        enum dos_read_progress progress = DOS_READ_DONE;
        dos_read(guest, &progress);
        if (progress == DOS_READ_BREAK) return dos_start_break(guest);
        if (progress == DOS_READ_WAIT) return DOS_CALLBACK_WAIT;
        if (progress == DOS_READ_RETRY || process->critical_active) return DOS_CALLBACK_RESUME;
        return dos_finish_input(frame, 0);
    }
    if (function == 0x0a || (uint16_t)frame->eax == 0x0c0a) return dos_buffered_line(guest);
    if (function == 0x0c) {
        const struct dos_file *input = dos_file_for(DOS_STDIN);
        if (!input) return dos_finish_input(frame, 6);
        if (input->access == DOS_WRITE_ONLY) return dos_finish_input(frame, 5);
        function = (uint8_t)frame->eax;
        if (input->kind == DOS_FILE_CONSOLE) {
            if (!dos_flush_console()) return dos_finish_input(frame, 21);
            /* Reissue only the selected read on an empty queue or IRET.
               A second flush could discard the key that wakes the caller. */
            if (function == 1 || function == 7 || function == 8)
                set_word(&frame->eax, (uint16_t)function << 8 | function);
        } else if (input->kind != DOS_FILE_FAT && input->kind != DOS_FILE_NULL) {
            return dos_finish_input(frame, 1);
        }
        if (function == 6) {
            if ((uint8_t)frame->edx == 0xff) dos_direct_read(frame);
            else if (dos_print_character(guest)) return DOS_CALLBACK_RESUME;
            return dos_finish_input(frame, 0);
        }
        if (function != 1 && function != 7 && function != 8) return dos_finish_input(frame, 0);
    }
    int byte;
    uint16_t error = dos_take_stdin_byte(&byte, function != 0x07);
    if (!error) {
        /* Leave the saved IP at INT 21h while the caller is waiting. */
        if (byte == K32_SERIAL_EMPTY) return DOS_CALLBACK_WAIT;
        if (byte == K32_SERIAL_LOSS) error = DOS_READ_FAULT;
        else if (byte == K32_SERIAL_DISABLED) error = 21;
        else if (function != 0x07 && byte == 3 && vm86.selected_psp == process &&
                 !process->break_active && !process->critical_active) {
            dos_sync_sft();
            return dos_start_break(guest);
        } else if (function == 0x01 && byte >= 0) {
            if (dos_echo_input(guest, (uint8_t)byte) == DOS_ECHO_CRITICAL) return DOS_CALLBACK_RESUME;
        } else if (byte == DOS_INPUT_EOF) {
            /* Classic16 clears AL and retains the outer AH, including a
               flush-and-read selector when the file or NUL is empty. */
            set_byte(&frame->eax, 0);
        } else set_word(&frame->eax, (uint8_t)byte);
    }
    return dos_finish_input(frame, error);
}

static enum dos_callback dos_return_break(struct vm86_frame *guest, bool iret)
{
    struct dos_process *process = vm86.process;
    const struct vm86_frame *caller = &process->break_caller;
    const uint16_t sp = (uint16_t)guest->outer.esp;
    const uint16_t caller_sp = (uint16_t)caller->outer.esp;
    const uint16_t saved_sp = caller_sp - DOS_BREAK_FRAME_BYTES;
    if ((uint16_t)guest->outer.ss != (uint16_t)caller->outer.ss) return DOS_CALLBACK_FAULT;
    if (iret ? sp != saved_sp : (sp != caller_sp && sp != caller_sp - 2))
        return DOS_CALLBACK_FAULT;
    size_t limit;
    const unsigned char *stack = dos_stack_bytes(caller->outer.ss, saved_sp, &limit);
    if (!stack || limit < DOS_BREAK_FRAME_BYTES) return DOS_CALLBACK_FAULT;
    if (stack[0] || stack[1] || (stack[2] | (uint16_t)stack[3] << 8) != process->segment)
        return DOS_CALLBACK_FAULT;
    bool abort = !iret && sp == caller_sp - 2 && (guest->outer.core.eflags & CARRY);
    uint16_t flags = stack[4] | (uint16_t)stack[5] << 8;
    *guest = *caller;
    guest->outer.core.eflags = (guest->outer.core.eflags & ~DOS_GUEST_FLAGS) |
                               (flags & DOS_GUEST_FLAGS);
    process->guest_if = (flags & K32_VM86_VIRTUAL_IF) != 0;
    process->break_active = false;
    dos_sync_status();
    if (abort) {
        process->status = DOS_BREAK_EXIT;
        return DOS_CALLBACK_EXIT;
    }
    const uint8_t function = (uint8_t)(guest->outer.core.eax >> 8);
    if (function == 0x3f) {
        const struct dos_file *file = dos_file_for((uint16_t)guest->outer.core.ebx);
        if (process->break_length == UINT8_MAX || !file || file->console_mode != DOS_CON_NO_EOF)
            return dos_finish_input(&guest->outer.core, 6);
        struct dos_console_line *line = vm86.cooked;
        line->used = process->break_length;
        memcpy(line->bytes, process->break_line, line->used);
    }
    return dos_input_service(guest, function);
}

/* The separate INT 24h return keeps the trap dispatcher within the BIOS layout. */
static __attribute__((noinline)) enum dos_callback dos_return_critical(struct vm86_frame *guest)
{
    struct dos_process *process = vm86.process;
    const struct vm86_frame *caller = &process->critical_caller;
    const uint16_t saved_sp = (uint16_t)caller->outer.esp - CRITICAL_FRAME_BYTES;
    if ((uint16_t)guest->outer.ss != (uint16_t)caller->outer.ss) return DOS_CALLBACK_FAULT;
    if ((uint16_t)guest->outer.esp != saved_sp) return DOS_CALLBACK_FAULT;
    size_t limit;
    const unsigned char *stack = dos_stack_bytes(caller->outer.ss, saved_sp, &limit);
    if (!stack || limit < CRITICAL_FRAME_BYTES) return DOS_CALLBACK_FAULT;
    if (stack[0] || stack[1] || stack[2] || stack[3]) return DOS_CALLBACK_FAULT;

    uint8_t action = (uint8_t)guest->outer.core.eax;
    uint16_t flags = (uint16_t)stack[28] | (uint16_t)stack[29] << 8;
    *guest = *caller;
    process->guest_if = (flags & K32_VM86_VIRTUAL_IF) != 0;
    process->critical_active = false;
    dos_sync_status();
    if (action == 2) {
        process->status = DOS_CRITICAL_ABORT;
        return DOS_CALLBACK_EXIT;
    }
    if (action == 1 && process->critical_error == DOS_SHARING_VIOLATION) {
        char path[DOS_PATH_BYTES];
        uint16_t offset = dos_critical_open_offset(&guest->outer.core);
        if (!dos_path(guest->ds, offset, path, DOS_PATH_OPEN) &&
            !strcmp(path, process->critical_open_path))
            return DOS_CALLBACK_RESUME; /* Reenter the saved INT 21h. */
    }
    /* Kernel16 reports 29 inside INT 24h, then 31 after Fail even when
       the original data was restored. Keep this DOS16 mapping local. */
    struct k32_frame *frame = &guest->outer.core;
    uint16_t error = process->critical_error == DOS_WRITE_FAULT ?
                     DOS_WRITE_FAILED_AFTER_CRITICAL : process->critical_error;
    const uint8_t function = (uint8_t)(frame->eax >> 8);
    if (function == 0x02 || function == 0x06 || (uint16_t)frame->eax == 0x0c06) {
        process->last_error = error;
        set_byte(&frame->eax, (uint8_t)frame->edx);
    } else {
        dos_error(frame, error);
    }
    frame->eip = (uint16_t)(frame->eip + 2);
    return DOS_CALLBACK_RESUME;
}

/* Legacy character output publishes write errors through AH=59h. */
static bool dos_print_character(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_file *file = dos_file_for(DOS_STDOUT);
    const uint16_t function = frame->eax & 0xff00u;
    unsigned char byte = (uint8_t)frame->edx;
    if (!file) {
        vm86.process->last_error = 6;
    } else if (!dos_file_can_write(file)) {
        vm86.process->last_error = 5;
    } else if (file->kind == DOS_FILE_CONSOLE) {
        vm86.write((const char *)&byte, 1);
        if (function == 0x0200 && byte == '\t') byte = ' ';
    } else if (vm86.process->critical_active && file->kind == DOS_FILE_FAT) {
        vm86.process->last_error = DOS_WRITE_FAILED_AFTER_CRITICAL;
    } else {
        const uint32_t carry = frame->eflags & CARRY;
        dos_write_bytes(guest, file, &byte, 1);
        if (vm86.process->critical_active && file->kind == DOS_FILE_FAT) return true;
        if (!(frame->eflags & CARRY) && !(uint16_t)frame->eax)
            vm86.process->last_error = 112;
        frame->eflags = (frame->eflags & ~CARRY) | carry;
    }
    set_word(&frame->eax, function | byte);
    return false;
}
#endif

/* Returns true when redirected output transfers control to INT 24h.
 * Keep this out of the dispatcher to fit the BIOS load window. */
static __attribute__((noinline)) bool dos_print(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    size_t limit;
    const unsigned char *text = dos_bytes(guest->ds, (uint16_t)frame->edx, &limit);
    if (limit > DOS_TEXT_LIMIT) limit = DOS_TEXT_LIMIT;
    size_t count = 0;
    while (count < limit && text[count] != '$') ++count;
    if (count == limit) {
        dos_error(frame, 5);
        return false;
    }
    if (count) {
#ifdef K32_DOS16
        struct dos_file *file = dos_file_for(DOS_STDOUT);
        if (!file || !dos_file_can_write(file)) {
            dos_error(frame, file ? 5 : 6);
            return false;
        }
        if (file->kind == DOS_FILE_CONSOLE) {
            vm86.write((const char *)text, count);
        } else if (file->kind == DOS_FILE_FAT || file->kind == DOS_FILE_AUX ||
                   file->kind == DOS_FILE_PRINTER) {
            const bool from_file = file->kind == DOS_FILE_FAT;
            if (from_file && vm86.process->critical_active) {
                dos_error(frame, DOS_WRITE_FAILED_AFTER_CRITICAL);
                return false;
            }
            const uint32_t carry = frame->eflags & CARRY;
            dos_write_bytes(guest, file, text, (uint16_t)count);
            if (from_file && vm86.process->critical_active) return true;
            if (frame->eflags & CARRY) return false;
            if ((uint16_t)frame->eax != count) {
                dos_error(frame, 112);
                return false;
            }
            frame->eflags |= carry;
        }
#else
        vm86.write((const char *)text, count);
#endif
    }
    set_word(&frame->eax, 0x0924);
    return false;
}

#ifdef K32_DOS16
static void dos_select_psp(struct k32_frame *frame)
{
    const uint16_t segment = (uint16_t)frame->ebx;
    struct dos_process *active = vm86.process;
    /* EXEC is the only producer of a second live arena. The parent stays
       registered while the child runs, without mapping its pages. */
    struct dos_process *target = active;
    if (active == &vm86.child && segment == vm86.parent.segment) target = &vm86.parent;
    if (target->segment != segment || active->break_active || active->critical_active ||
        !target->mcb_page || target->mcb.blocks[0].paragraphs < PSP_HEADER_PARAGRAPHS ||
        !bsd_dos_mcb_check(&target->mcb, target->mcb_page + K_PAGE_SIZE - 16,
                           target->bytes, target->memory_bytes)) {
        active->last_error = BSD_DOS_MCB_INVALID;
        set_byte(&frame->eax, 0xff);
        return;
    }
    vm86.selected_psp = target;
}
#endif

/* Returns true only for a completed DOS termination call. */
static bool dos_int21(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_process *process = vm86.process;
    const uint8_t function = (uint8_t)(frame->eax >> 8);
#ifdef K32_DOS16
    if (process->critical_active && (!function || (function > 0x0c && function != 0x30 && function != 0x59))) {
        /* Reject the nested call without replacing the INT 24h error
         * that the handler can still inspect through AH=59h. */
        set_word(&frame->eax, 5);
        frame->eflags |= CARRY;
        frame->eip = (uint16_t)(frame->eip + 2);
        return false;
    }
#endif
    switch (function) {
    case 0x00: case 0x4c:
#ifdef K32_DOS16
        if (vm86.selected_psp != process) {
            dos_error(frame, BSD_DOS_MCB_INVALID);
            break;
        }
#endif
        process->status = function ? (uint8_t)frame->eax : 0;
        return true;
#ifdef K32_DOS16
    case 0x02:
        if (dos_print_character(guest)) return false;
        break;
#endif
    case 0x09:
        if (dos_print(guest)) return false;
        break;
#ifdef K32_DOS16
    case 0x0d:
        if (dos_b_available() && dos_writable() && k_fat_flush(vm86.volume)) {
            process->last_error = 30;
            dos_sync_sft();
        }
        set_word(&frame->eax, 0x0d00);
        break;
#endif
    case 0x0e:
        if ((uint8_t)frame->edx < 2) process->drive = (uint8_t)frame->edx;
        set_byte(&frame->eax, 2);
        break;
#ifdef K32_DOS16
    case 0x0f:
    case 0x10:
    case 0x11:
    case 0x12:
    case 0x13:
    case 0x16:
    case 0x17:
        set_byte(&frame->eax, dos_fcb_directory(guest, function));
        break;
    case 0x14:
    case 0x15:
    case 0x21:
    case 0x22:
    case 0x27:
    case 0x28:
        set_byte(&frame->eax, dos_fcb_transfer(guest, function));
        break;
#endif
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
#ifdef K32_DOS16
    case 0x23:
    case 0x24:
        dos_update_fcb_record(guest, function == 0x23);
        break;
    case 0x29:
        dos_parse_fcb(guest);
        break;
#endif
    case 0x2e:
        /* Kernel16's public AH=2Eh state is AL bit zero. */
        vm86.verify = ((uint8_t)frame->eax & 1u) != 0;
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
    case 0x33: {
        const uint8_t subfunction = (uint8_t)frame->eax;
        const bool previous = process->break_check;
        if (subfunction == 1 || subfunction == 2)
            process->break_check = (uint8_t)frame->edx != 0;
        if (subfunction == 0 || subfunction == 2)
            set_byte(&frame->edx, previous);
        else if (subfunction == 1)
            set_byte(&frame->eax, 0);
        else if (subfunction == 5)
            set_byte(&frame->edx, 1);
        else if (subfunction == 6) {
            set_word(&frame->ebx, 0x1606);
            set_word(&frame->edx, 0);
        } else
            set_byte(&frame->eax, 0xff);
        break;
    }
#ifdef K32_DOS16
    case 0x1f:
    case 0x32:
        dos_get_dpb(guest, function == 0x1f ? 0 : (uint8_t)frame->edx);
        break;
    case 0x34:
    case 0x52:
        if (dos_admit_sft()) {
            uint16_t offset = offsetof(struct dos_sft, in_dos);
            if (function == 0x52) {
                const struct k_fat *volume = dos_dpb_volume();
                if (volume) dos_publish_dpb(volume);
                else vm86.sft->first_dpb = UINT32_MAX;
                offset = offsetof(struct dos_sft, first_dpb);
            }
            set_word(&guest->es, SFT_SEGMENT);
            set_word(&frame->ebx, offset);
        } else dos_error(frame, 8);
        break;
    case 0x37:
        if ((uint8_t)frame->eax == 0)
            set_byte(&frame->edx, '/');
        else
            set_byte(&frame->eax, 0xff);
        break;
    case 0x38:
        dos_country_info(guest, false);
        break;
    case 0x53:
        dos_convert_bpb(guest);
        break;
    case 0x59:
        if ((uint16_t)frame->ebx == 0)
            dos_extended_error(frame, process->last_error);
        else
            dos_error(frame, 1);
        break;
    case 0x06:
        if ((uint8_t)frame->edx == 0xff) dos_direct_read(frame);
        else if (dos_print_character(guest)) return false;
        break;
    case 0x25: case 0x35: {
        uint8_t vector = (uint8_t)frame->eax;
        if (vector == RESIDENT_VECTOR) {
            const uint16_t target = (uint16_t)frame->edx;
            if (function == 0x35) {
                uint16_t current = vm86.child.resident_handler;
                set_word(&frame->ebx, current);
                set_word(&guest->es, current ? CHILD_SEGMENT : 0);
            } else if (process != &vm86.child || (uint16_t)guest->ds != CHILD_SEGMENT || target < 0x100) {
                dos_error(frame, 5);
            } else {
                vm86.child.resident_handler = target;
            }
            break;
        }
        if (vector == 0x22 && function == 0x35) {
            bool child = process == &vm86.child;
            set_word(&frame->ebx, child ? (uint16_t)vm86.parent_frame.outer.core.eip : 0);
            set_word(&guest->es, child ? vm86.parent.segment : 0);
            break;
        }
        if (vector != 0x23 && vector != 0x24) {
            dos_error(frame, 1);
            break;
        }
        uint16_t *handler = vector == 0x23 ? &process->break_handler : &process->critical_handler;
        uint16_t target = (uint16_t)frame->edx;
        if (function == 0x35) {
            set_word(&frame->ebx, *handler);
            set_word(&guest->es, *handler ? process->segment : 0);
        } else if (!(uint16_t)guest->ds && !target) {
            *handler = 0;
        } else if ((uint16_t)guest->ds != process->segment ||
                   target < 0x100 || target >= process->memory_bytes) {
            dos_error(frame, 5);
        } else {
            *handler = target;
        }
        break;
    }
    case 0x1b: case 0x1c: case 0x36:
        dos_allocation_info(guest, function);
        break;
    case 0x39:
    case 0x3a:
        dos_modify_directory(guest, (uint8_t)(frame->eax >> 8) == 0x3a);
        break;
    case 0x3b:
        dos_chdir(guest);
        break;
    case 0x3c:
        dos_open(guest, DOS_CREATE_MISSING | DOS_TRUNCATE_EXISTING, false);
        if (process->critical_active) return false;
        break;
    case 0x3d:
        dos_open(guest, DOS_OPEN_EXISTING, false);
        if (process->critical_active) return false;
        break;
    case 0x3e:
        dos_close(frame);
        break;
    case 0x40:
        dos_write(guest);
        if (process->critical_active) return false;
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
    case 0x44: {
        const uint16_t request = (uint16_t)frame->ecx;
        const uint8_t mode = (uint8_t)frame->eax;
        if (mode <= 1 || mode == 6 || mode == 7 || mode == 0x0a)
            dos_ioctl_handle_info(frame, mode);
        else if (mode == 8 || mode == 9)
            dos_ioctl_drive_info(frame, mode);
        else if ((request == 0x0866 || request == 0x0846) && (mode == 0x0d || mode == 0x11))
            dos_volume_boot_id(guest, mode == 0x11, request == 0x0846);
        else
            dos_error(frame, 1);
        break;
    }
    case 0x45:
        dos_duplicate(frame);
        break;
    case 0x46:
        dos_force_duplicate(frame);
        break;
    case 0x47:
        dos_getcwd(guest);
        break;
    case 0x48: case 0x49: case 0x4a:
        dos_memory(guest, function);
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
    case 0x58: {
        const uint8_t subfunction = (uint8_t)frame->eax;
        const uint16_t strategy = (uint16_t)frame->ebx;
        if (!subfunction) {
            dos_success(frame, vm86.memory_strategy);
        } else if (subfunction == 1 && strategy <= 2) {
            vm86.memory_strategy = (uint8_t)strategy;
            dos_success(frame, 0);
        } else {
            dos_error(frame, 1);
        }
        break;
    }
    case 0x5a:
        dos_temporary(guest);
        break;
    case 0x5b:
        dos_open(guest, DOS_CREATE_MISSING | DOS_FAIL_IF_PRESENT, false);
        break;
    case 0x5c:
        dos_lock_record(frame);
        break;
    case 0x63:
        dos_dbcs(guest);
        break;
    case 0x65:
        dos_nls(guest);
        break;
    case 0x66:
        dos_code_page(frame);
        break;
    case 0x67:
        dos_resize_jft(frame);
        break;
    case 0x68: case 0x6a:
        dos_commit(frame);
        break;
    case 0x69: {
        const uint8_t mode = (uint8_t)frame->eax;
        if (mode <= 1)
            dos_volume_boot_id(guest, false, mode == 1);
        else
            dos_error(frame, 1);
        break;
    }
    case 0x6c:
        dos_open(guest, 0, true);
        if (process->critical_active) return false;
        break;
#endif
#ifdef K32_DOS16
    case 0x50:
        dos_select_psp(frame);
        break;
#endif
    case 0x51: case 0x62:
#ifdef K32_DOS16
        set_word(&frame->ebx, vm86.selected_psp->segment);
#else
        set_word(&frame->ebx, process->segment);
#endif
        break;
    case 0x54:
        set_byte(&frame->eax, vm86.verify);
        break;
    default:
        dos_error(frame, 1);
        break;
    }
#ifdef K32_DOS16
    dos_sync_sft();
#endif
    /* The two-byte instruction advances the guest's 16-bit IP. */
    frame->eip = (uint16_t)(frame->eip + 2);
    return false;
}

#ifdef K32_DOS16
static unsigned char *dos_floppy_span(uint16_t segment, uint16_t offset, size_t size)
{
    size_t limit;
    unsigned char *bytes = dos_stack_bytes(segment, offset, &limit);
    return size <= limit ? bytes : NULL;
}

static bool overlaps_saved_flags(const unsigned char *buffer, size_t size, const unsigned char *flags)
{
    return buffer < flags + 2 && flags < buffer + size;
}

static uint16_t dos_absolute_transfer(struct vm86_frame *guest, bool write, const unsigned char *flags)
{
    struct k32_frame *frame = &guest->outer.core;
    if ((uint8_t)frame->eax == 1) return 0x0103;
    if ((uint8_t)frame->eax || !vm86.floppy.sectors) return 0x0101;
    if (vm86.process->critical_active) return 0x0805;
    uint16_t count = (uint16_t)frame->ecx;
    uint16_t segment = (uint16_t)guest->ds, offset = (uint16_t)frame->ebx;
    uint32_t lba = (uint16_t)frame->edx;
    if (count == 0xffff) {
        uint16_t request[5];
        const unsigned char *packet = dos_floppy_span(segment, offset, sizeof(request));
        if (!packet || overlaps_saved_flags(packet, sizeof(request), flags)) return 0x0805;
        memcpy(request, packet, sizeof(request));
        lba = request[0] | (uint32_t)request[1] << 16;
        count = request[2];
        offset = request[3];
        segment = request[4];
    }
    const uint32_t sectors = K32_DOS_FLOPPY_BYTES / 512;
    if (lba >= sectors || count > sectors - lba) return 0x0408;
    if (!count) return 0;
    const size_t size = (size_t)count * 512;
    unsigned char *buffer = dos_floppy_span(segment, offset, size);
    if (!buffer || overlaps_saved_flags(buffer, size, flags)) return 0x0805;
    int error = write ? k_block_write(&vm86.floppy, lba, count, buffer) :
                        k_block_read_into(&vm86.floppy, lba, count, buffer, size);
    return error ? (write ? 0x200a : 0x200b) : 0;
}
#endif

static bool dos_video(const struct k32_frame *frame)
{
    uint8_t row = frame->edx >> 8, column = frame->edx;
    switch ((uint8_t)(frame->eax >> 8)) {
    case 0x02: {
        if (!vm86.process->mz || (uint8_t)(frame->ebx >> 8) || row >= 25 || column >= 80)
            return false;
        char cursor[] = "\033[00;00H";
        cursor[2] += (row + 1) / 10;
        cursor[3] += (row + 1) % 10;
        cursor[5] += (column + 1) / 10;
        cursor[6] += (column + 1) % 10;
        vm86.write(cursor, sizeof(cursor) - 1);
        return true;
    }
    case 0x06:
        if (!vm86.process->mz || (uint8_t)frame->eax || (uint16_t)frame->ecx || row != 24 || column != 79)
            return false;
        vm86.write("\033[2J", 4);
        return true;
    case 0x0e: {
        const char byte = (char)frame->eax;
        vm86.write(&byte, 1);
        return true;
    }
    default:
        return false;
    }
}

static bool dos_local_interrupt(struct vm86_frame *guest, uint8_t vector)
{
    struct k32_frame *frame = &guest->outer.core;
    switch (vector) {
    case 0x10:
        if (!dos_video(frame)) return false;
        break;
    case 0x1a: {
        if ((uint8_t)(frame->eax >> 8) != 0) return false;
        bool midnight;
        const uint32_t ticks = k32_vm86_clock_read(&vm86.clock, k32_pit_ticks(), &midnight);
        set_word(&frame->eax, midnight);
        set_word(&frame->ecx, ticks >> 16);
        set_word(&frame->edx, ticks);
        break;
    }
    case 0x25: case 0x26: {
        /* The DOS far return leaves the caller's FLAGS word on its stack. */
        uint16_t sp = (uint16_t)(guest->outer.esp - 2);
        size_t limit;
        unsigned char *stack = dos_stack_bytes(guest->outer.ss, sp, &limit);
        if (!stack || limit < 2) return false;
        const uint16_t saved_flags = dos_visible_flags(frame);
        stack[0] = (uint8_t)saved_flags;
        stack[1] = (uint8_t)(saved_flags >> 8);
        set_word(&guest->outer.esp, sp);
#ifdef K32_DOS16
        uint16_t error = dos_absolute_transfer(guest, vector == 0x26, stack);
        if (error) {
            dos_error(frame, error);
            vm86.process->last_error = 19 + (uint8_t)error;
        } else frame->eflags &= ~CARRY;
#else
        dos_error(frame, (uint8_t)frame->eax == 1 ? 0x0103 : 0x0101);
#endif
        break;
    }
#ifdef K32_DOS16
    case 0x27: {
        if (vm86.process != &vm86.child) return false;
        uint16_t error = dos_stay_resident(guest);
        if (!error) return true;
        dos_error(frame, error);
        break;
    }
    case RESIDENT_VECTOR:
        return dos_enter_resident(guest);
#endif
    case 0x2f:
#ifdef K32_DOS16
        if (dos_multiplex(guest)) break;
#endif
        /* AL remains zero when no Windows enhanced-mode provider is present. */
        if ((uint16_t)frame->eax != 0x1600) return false;
        break;
    default:
        return false;
    }
    frame->eip = (uint16_t)(frame->eip + 2);
    return true;
}

/* IOPL zero traps 16-bit PUSHF in virtual-8086 mode. Expose the saved
 * guest FLAGS without changing the monitor's interrupt/privilege state. */
static bool dos_push_flags(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    uint16_t sp = (uint16_t)(guest->outer.esp - 2);
    size_t limit;
    unsigned char *stack = dos_stack_bytes(guest->outer.ss, sp, &limit);
    if (!stack || limit < 2) return false;
    const uint16_t saved_flags = dos_visible_flags(frame);
    stack[0] = (uint8_t)saved_flags;
    stack[1] = (uint8_t)(saved_flags >> 8);
    set_word(&guest->outer.esp, sp);
    frame->eip = (uint16_t)(frame->eip + 1);
    return true;
}

/* Restore guest arithmetic flags, DF and virtual IF while keeping physical
 * IF set. Refuse unsupported debug/task states before changing guest state. */
static bool dos_pop_flags(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    uint16_t sp = (uint16_t)guest->outer.esp;
    size_t limit;
    const unsigned char *stack = dos_stack_bytes(guest->outer.ss, sp, &limit);
    if (!stack || limit < 2) return false;
    uint16_t flags = (uint16_t)stack[0] | (uint16_t)stack[1] << 8;
    uint32_t restored;
    bool virtual_if;
    if (!k32_vm86_popf_result(frame->eflags, flags, &restored, &virtual_if)) return false;
    frame->eflags = restored;
    vm86.process->guest_if = virtual_if;
    set_word(&guest->outer.esp, (uint16_t)(sp + 2));
    frame->eip = (uint16_t)(frame->eip + 1);
    return true;
}

#ifdef K32_DOS16
static bool dos_guest_iret(struct vm86_frame *guest)
{
    struct k32_frame *frame = &guest->outer.core;
    struct dos_process *process = vm86.process;
    const uint16_t sp = (uint16_t)guest->outer.esp;
    const uint32_t stack_start = (uint32_t)(uint16_t)guest->outer.ss * 16 + sp;
    size_t limit;
    const unsigned char *stack = dos_stack_bytes(guest->outer.ss, sp, &limit);
    uint16_t saved[3];
    if (!stack || limit < sizeof(saved) ||
        !dos_owned_payload(process, stack_start, sizeof(saved))) return false;
    memcpy(saved, stack, sizeof(saved));
    if (saved[1] != (uint16_t)frame->cs ||
        !dos_owned_payload(process, (uint32_t)saved[1] * 16 + saved[0], 1)) return false;

    uint32_t restored;
    bool virtual_if;
    if (!k32_vm86_popf_result(frame->eflags, saved[2], &restored, &virtual_if)) return false;
    frame->eflags = restored;
    process->guest_if = virtual_if;
    frame->eip = saved[0];
    set_word(&guest->outer.esp, (uint16_t)(sp + sizeof(saved)));
    return true;
}
#endif

static const unsigned char *dos_trap_code(const struct vm86_frame *guest, size_t *limit)
{
    const struct k32_frame *frame = &guest->outer.core;
    const struct dos_process *process = vm86.process;
    if (frame->vector != 13 || frame->error || frame->eip >= SEGMENT_BYTES ||
        (!process->mz && (uint16_t)frame->cs != process->segment) ||
        !dos_stack_position(guest->outer.ss, (uint16_t)guest->outer.esp))
        return NULL;
    return dos_stack_bytes(frame->cs, (uint16_t)frame->eip, limit);
}

int k32_dos16_trap(struct k32_frame *frame, uint32_t cr2)
{
    if (!vm86.active || (uintptr_t)frame != vm86.stack_top - sizeof(struct vm86_frame)) return 0;
    struct vm86_frame *guest = (void *)frame;
    if (frame->eflags & 0x3000u) return 0;

    struct dos_process *process = vm86.process;
    enum k32_user_reason reason = K32_USER_FAULTED;
    size_t code_bytes;
    const unsigned char *code;
    if (k32_pic_dispatch(frame->vector)) {
        if (frame->vector != K32_IRQ0_VECTOR || ++vm86.irqs < vm86.budget) return 1;
        reason = K32_USER_TIMED_OUT;
#ifdef K32_DOS16
    } else if (vm86.resident_active) {
        if (dos_finish_resident(guest)) return 1;
#endif
    } else if ((code = dos_trap_code(guest, &code_bytes))) {
        const uint8_t opcode = code[0];
        const bool interrupt = opcode == 0xcd && code_bytes >= 2;
        const uint8_t service = interrupt ? code[1] : 0;
        if (opcode == 0x9c && dos_push_flags(guest)) return 1;
        if (opcode == 0x9d && dos_pop_flags(guest)) return 1;
        if (opcode == 0xfa || opcode == 0xfb) {
            process->guest_if = opcode == 0xfb;
            frame->eip = (uint16_t)(frame->eip + 1);
            return 1;
        }
#ifdef K32_DOS16
        const uint16_t sp = (uint16_t)guest->outer.esp;
        const uint16_t caller_sp = (uint16_t)process->break_caller.outer.esp;
        const bool callback_return = process->break_active &&
            (opcode == 0xcf || ((uint16_t)frame->cs == process->segment &&
                frame->eip == 0 && service == 0x20 &&
                (sp == caller_sp || sp == caller_sp - 2)));
        const bool critical_return = process->critical_active && opcode == 0xcf;
        const uint8_t function = (uint8_t)(frame->eax >> 8);
        const bool input_service = service == 0x21 &&
            (function == 0x01 || function == 0x07 || function == 0x08 || function == 0x0a ||
             function == 0x0b || function == 0x0c ||
             (function == 0x3f && !process->critical_active));
        if (critical_return || callback_return || input_service) {
            enum dos_callback action = critical_return ? dos_return_critical(guest) :
                callback_return ? dos_return_break(guest, opcode == 0xcf) : dos_input_service(guest, function);
            if (action == DOS_CALLBACK_RESUME) return 1;
            if (action == DOS_CALLBACK_EXIT) reason = K32_USER_EXITED;
            if (action == DOS_CALLBACK_WAIT) {
                vm86.input_wait = true;
                vm86.input_frame = *guest;
                return 2;
            }
        } else if (opcode == 0xcf && dos_guest_iret(guest)) {
            return 1;
        } else
#endif
        if (interrupt) {
            if (service == 0x20) {
#ifdef K32_DOS16
                if (!process->critical_active && vm86.selected_psp != process) {
                    dos_error(frame, BSD_DOS_MCB_INVALID);
                    frame->eip = (uint16_t)(frame->eip + 2);
                    return 1;
                }
                if (!process->critical_active)
#endif
                reason = K32_USER_EXITED;
            } else if (service == 0x21) {
                if (!dos_int21(guest)) return 1;
                reason = K32_USER_EXITED;
            } else if (dos_local_interrupt(guest, service)) {
                return 1;
            }
        }
    }
#ifdef K32_DOS16
    if (process == &vm86.child && reason != K32_USER_TIMED_OUT) {
        bool exited = reason == K32_USER_EXITED;
        uint16_t status = exited ? process->status : 0x0200 | (uint8_t)frame->vector;
        resume_parent(guest, status, exited);
        return 1;
    }
#endif
    vm86.result->reason = reason;
    vm86.result->status = reason == K32_USER_EXITED ? (uint8_t)process->status :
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
    const size_t memory_bytes = mz ? mz->memory_bytes : SEGMENT_BYTES;
    const unsigned pages = (memory_bytes + K_PAGE_SIZE - 1) / K_PAGE_SIZE;
    uint32_t flags;
    __asm__ volatile("pushfl; popl %0" : "=r"(flags));
    if ((flags & 0x600) || vm86.active || !k32_pit_armed()) return K_EBUSY;
    const struct k32_vm *vm = k32_hal_elf_vm();
    const uint32_t *original = hal->phys_to_virt(vm->tables);
    if (!original || vm->pmm != pmm || vm->user_first || vm->elf_pages) return K_EFAULT;
    /* Promoting PDE0 must not expose any existing supervisor mappings. */
    for (unsigned i = 0; i < K_PAGE_SIZE / sizeof(*original); ++i)
        if (original[i] & USER) return K_EBUSY;
#ifdef K32_DOS16
    if (original[guest_page(GUEST_SEGMENT) - 1]) return K_EBUSY;
#endif
    for (unsigned i = 0; i < pages; ++i)
        if (original[guest_page(GUEST_SEGMENT) + i]) return K_EBUSY;
#ifdef K32_DOS16
    if (!mz)
        for (unsigned i = 0; i < GUEST_PAGES; ++i)
            if (original[guest_page(CHILD_SEGMENT) + i]) return K_EBUSY;
#endif

    uint32_t available = pmm->available;
    uint64_t first;
    unsigned allocation_pages = 2 + pages;
#ifdef K32_DOS16
    ++allocation_pages;
#endif
    int error = k_pages_alloc(pmm, allocation_pages, &first);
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
        .memory_bytes = memory_bytes, .segment = GUEST_SEGMENT, .drive = 1, .mz = mz != NULL};
#ifdef K32_DOS16
    vm86.parent.mcb_physical = first + (2 + pages) * K_PAGE_SIZE;
    vm86.parent.mcb_page = hal->phys_to_virt(vm86.parent.mcb_physical);
    if (!vm86.parent.mcb_page) { error = K_EFAULT; goto free; }
#endif
#ifdef K32_DOS16
    vm86.country = 1;
    /* The foreground launch frame lives across guest execution and input waits.
     * Trap handlers run on the distinct privilege-transition stack. */
    struct dos_console_line cooked = {0};
    vm86.cooked = &cooked;
#endif
    map_guest(table, &vm86.parent, true);
    const uint16_t load_segment = GUEST_SEGMENT + K32_MZ_PSP_BYTES / 16;
    if (mz) {
        stage_psp(&vm86.parent, GUEST_SEGMENT, request);
        k32_mz_load(request->bytes, mz, bytes + K32_MZ_PSP_BYTES, load_segment);
    } else {
        stage_com(&vm86.parent, GUEST_SEGMENT, request);
    }
#ifdef K32_DOS16
    vm86.standard_input = (struct dos_file){.kind = DOS_FILE_CONSOLE, .access = DOS_READ_ONLY,
                                           .console_mode = DOS_CON_BOOT};
    vm86.standard_output = (struct dos_file){.kind = DOS_FILE_CONSOLE, .access = DOS_WRITE_ONLY,
                                            .console_mode = DOS_CON_BOOT};
    dos_bind_handle(&vm86.parent, DOS_STDIN, &vm86.standard_input);
    dos_bind_handle(&vm86.parent, DOS_STDOUT, &vm86.standard_output);
    dos_bind_handle(&vm86.parent, DOS_STDERR, &vm86.standard_output);
#endif
    vm86.process = &vm86.parent;
#ifdef K32_DOS16
    vm86.selected_psp = &vm86.parent;
#endif
    vm86.stack_top = stack_top;
    vm86.write = hal->write;
    vm86.result = result;
    vm86.budget = request->budget;
#ifdef K32_DOS16
    vm86.volume = request->volume;
    if (request->floppy && k_boot_volume_init(&vm86.floppy, request->floppy, K32_DOS_FLOPPY_BYTES))
        __builtin_trap();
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
#ifdef K32_DOS16
    /* Wait in the supervisor so the guest's CPU budget covers its execution.
     * Retry the INT after an IRQ has had a chance to deliver input. */
    while (vm86.input_wait) {
        if (!hal->idle) { error = K_ENODEV; break; }
        hal->idle();
        vm86.input_wait = false;
        k32_resume_user(&vm86.input_frame.outer);
    }
#endif
    select_directory((uint32_t)vm->root);
    if (cr4 & CR4_VME) __asm__ volatile("mov %0,%%cr4" :: "r"(cr4) : "memory");
    k32_fp_leave(&fp);
    if ((!error && vm86.active) || k32_pic_irq0_in_service()) error = K_EFAULT;
#ifdef K32_DOS16
    drop_child();
    drop_jft(&vm86.parent);
    if (vm86.sft && k_pages_free(pmm, vm86.sft_physical, SFT_PAGES)) __builtin_trap();
    if (vm86.nls && k_pages_free(pmm, vm86.nls_physical, 1)) __builtin_trap();
#endif
    memset(&vm86, 0, sizeof(vm86));
free:
    if (k_pages_free(pmm, first, allocation_pages) || pmm->available != available) __builtin_trap();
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
