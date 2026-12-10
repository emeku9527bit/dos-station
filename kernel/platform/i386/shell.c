/* SPDX-License-Identifier: BSD-2-Clause */
#include "launch.h"
#include "console.h"
#ifdef K32_RELEASE_MEDIA
#include "pmm_boot.h"
#endif
#include "pit.h"
#include "shell_parse.h"
#include "shell_serial.h"
#include "mmio.h"
#include "../../../sdk/common/path/associations.h"
#include "../x86/ahci.h"
#include <string.h>
#ifdef K32_VBE
#include "vbe.h"
#endif
#ifdef K32_OHCI_TEST
#include "../x86/ohci.h"
#endif
#ifdef K32_XHCI_TEST
#include "../x86/xhci.h"
#endif

static struct bsd_command_line line;
static struct k_hal app_hal;
static void (*debug_write)(const char *, size_t);
static const struct k_hal console = {.write = k32_console_write};

#if K32_XHCI_TEST == 14
static int read_hid_if_empty(int byte)
{
    if (byte >= 0 || byte == K32_SERIAL_LOSS) return byte;
    int hid = x86_xhci_console_read();
    if (hid >= 0 || x86_xhci_console_active()) return hid;
    return byte;
}

static int console_read(void)
{
    return read_hid_if_empty(k32_console_read());
}
#endif

static void app_write(const char *bytes, size_t length)
{
    debug_write(bytes,length);
    k32_console_write(bytes,length);
}

static void decimal(uint32_t n)
{
    char digits[10];
    size_t i = sizeof(digits);
    do {
        digits[--i] = '0' + n % 10;
        n /= 10;
    } while (n);
    k32_console_write(digits+i,sizeof(digits)-i);
}

static void signed_decimal(int32_t n)
{
    if (n < 0) k_log(&console,"-");
    decimal(n < 0 ? 0u-(uint32_t)n : (uint32_t)n);
}

static void error(const char *label, int code)
{
    k_log(&console,label);
    signed_decimal(code);
    k_log(&console,"\n");
}

#if defined(K32_OHCI_TEST) || defined(K32_XHCI_TEST)
static uint32_t device_enable_ticks(void)
{
    uint32_t flags;
    /* The controller deadlines use delivered PIT ticks. */
    __asm__ volatile("pushfl; popl %0; sti" : "=r"(flags) :: "memory");
    return flags;
}

static void device_restore_interrupts(uint32_t flags)
{
    if (!(flags & 0x200u)) __asm__ volatile("cli" ::: "memory");
}
#endif

static void directory(void)
{
    for (uint32_t i = 0;; ++i) {
        char name[13];
        uint32_t size;
        int e = k32_volume_list(i,name,&size);
        if (e == K_ERANGE) break;
        if (e == K_ENOENT) continue;
        if (e) {
            error("B: unavailable, DIR error=",e);
            break;
        }
        /* FAT names come from the medium. Keep terminal control bytes inert. */
        for (char *p = name; *p; ++p)
            if ((unsigned char)*p < 32 || (unsigned char)*p >= 127) *p = '?';
        k_log(&console,name);
        k_log(&console," ");
        decimal(size);
        k_log(&console," bytes\n");
    }
}

struct last_run {
    bool valid;
#if K32_OHCI_TEST == 7
    bool from_usb;
#endif
    int setup;
    struct k32_launch_result result;
};

static void status(const struct last_run *last)
{
    if (!last->valid) {
        k_log(&console,"No RUN yet\n");
        return;
    }
    if (last->setup) {
#if K32_OHCI_TEST == 7
        if (last->from_usb) {
            if (last->setup == K_ENODEV) k_log(&console,"C: unavailable; ");
        } else
#endif
        if (last->setup == K_ENODEV || ahci_stats()->quarantined)
            k_log(&console,"B: unavailable; ");
        if (last->setup == K_EACCES) k_log(&console, "Elftrust rejected the executable or a library\n");
        error("RUN preparation error=",last->setup);
        const struct k_elf_link_error *link = &last->result.link;
        if (link->importer[0]) {
            k_log(&console, "Importer ");
            k_log(&console, link->importer);
            k_log(&console, "\n");
        }
        if (link->libraries[0][0]) {
            k_log(&console, "Libraries");
            for (size_t i = 0; i < K_ELF_MAX_DIRECT_LIBRARIES && link->libraries[i][0]; ++i) {
                k_log(&console, " ");
                k_log(&console, link->libraries[i]);
            }
            k_log(&console, "\n");
        }
        return;
    }
    const struct k32_launch_result *r = &last->result;
    const char *reason;
    switch (r->reason) {
    case K32_USER_EXITED: reason = "EXIT"; break;
    case K32_USER_FAULTED: reason = "FAULT"; break;
    case K32_USER_TIMED_OUT: reason = "TIMED_OUT"; break;
    default: __builtin_trap();
    }
    k_log(&console,reason);
    k_log(&console," status=");
    signed_decimal((int32_t)r->status);
    k_log(&console," cs=");
    k_log_hex(&console,r->cs);
    k_log(&console," irq=");
    decimal(r->delivered);
    if (r->reason == K32_USER_FAULTED) {
        k_log(&console," vector=");
        decimal(r->vector);
        k_log(&console," error=");
        decimal(r->error);
        k_log(&console," cr2=");
        k_log_hex(&console,r->cr2);
    }
    k_log(&console,"\n");
}

static void finish_run(struct last_run *last, int setup)
{
    last->setup = setup;
    last->valid = true;
    /* Separate the status from application output even if it omitted a newline. */
    if (!setup) k_log(&console, "\n");
    status(last);
}

static void run(const struct k32_shell_command *command, struct last_run *last)
{
    struct k32_arg args[BSD32_ARG_MAX];
    for (size_t i = 0; i < command->argc; ++i)
        args[i] = (struct k32_arg){(const unsigned char *)command->argv[i],command->lengths[i]};
    struct k32_launch_request request = {
        .path=command->argv[0], .mode=command->legacy ? K32_LEGACY : K32_STARTUP_V1,
        .args=command->legacy ? NULL : args, .argc=command->legacy ? 0 : command->argc,
        .budget=command->budget,
    };
#if K32_OHCI_TEST == 7
    last->from_usb = request.path[0] == 'C' || request.path[0] == 'c';
#endif
    finish_run(last, k32_launch(&request, &last->result));
}

static void open_associated(const struct k32_shell_command *command, struct last_run *last)
{
    char path[BSD_DOS_PATH_CAPACITY];
    size_t length = bsd_dos_path(command->argv[0], path);
    if (length <= 3) {
        k_log(&console, "Usage: OPEN [/BUDGET:n] [DRIVE:\\]NAME.EXT\n");
        return;
    }
    const char *extension = association_extension(path);
    if (!extension) {
        k_log(&console, "No file association\n");
        return;
    }

    char config[ASSOCIATION_MAX_BYTES + 1];
    size_t count;
    int result = k32_volume_read(BSD_ASSOCIATIONS_FILENAME, config, sizeof(config), &count);
    if (result) {
        error("OPEN configuration error=", result);
        return;
    }
    char program[BSD_DOS_PATH_CAPACITY] = "B:\\";
    int found = count >= sizeof(config) ? ASSOCIATION_INVALID :
        find_association(config, count, extension, program + 3);
    if (found != ASSOCIATION_FOUND) {
        k_log(&console, found == ASSOCIATION_INVALID ? "Invalid associations.ini\n" : "No file association\n");
        return;
    }

    const struct k32_shell_command handler = {
        .kind = SHELL_RUN, .budget = command->budget, .argc = 2,
        .argv = {program, path}, .lengths = {strlen(program), length},
    };
    run(&handler, last);
}

static const char trust_help[] =
    "ELFTRUST | ELFTRUST HASH path | ELFTRUST ADD path sha256 | ELFTRUST ADD *.ELF\n";

static char elftrust_glob(const char *path)
{
    char root[3];
    const char *name = bsd_dos_root_prefix(path, root);
    if (!name) return 0;
    const char *glob = "*.ELF";
    while (*glob && *glob == bsd_dos_upper(*name)) {
        ++glob;
        ++name;
    }
    return !*glob && !*name ? root[0] : 0;
}

static void elftrust_add_all(char drive)
{
    size_t count;
    char failed[BSD_DOS_PATH_CAPACITY];
    int result = k32_elftrust_add_all(drive, &count, failed);
    if (result) {
        if (failed[0]) {
            k_log(&console, failed);
            k_log(&console, "\n");
        }
        error("ELFTRUST error=", result);
        return;
    }

    k_log(&console, "ELFTRUST added ");
    decimal(count);
    k_log(&console, " ELF files for this boot\n");
}

static void elftrust(const struct k32_shell_command *command, struct k_pmm *pmm,
                     const struct k_hal *hal)
{
    if (!command->argc) {
        k32_elftrust_list(&console);
        return;
    }
    bool add = !strcmp(command->argv[0], "ADD");
    if (add && command->argc == 2) {
        char drive = elftrust_glob(command->argv[1]);
        if (drive) elftrust_add_all(drive);
        else k_log(&console, trust_help);
        return;
    }
    add = add && command->argc == 3;
    if (!add && (command->argc != 2 || strcmp(command->argv[0], "HASH"))) {
        k_log(&console, trust_help);
        return;
    }
    uint8_t digest[K_SHA256_BYTES];
    int result = k32_elftrust_digest(command->argv[1], digest);
    if (!result && add)
        result = k32_elftrust_add(pmm, hal, command->argv[1], digest, command->argv[2]);
    if (result) error("ELFTRUST error=", result);
    else if (add) k_log(&console, "ELFTRUST added for this boot\n");
    else {
        char hex[K32_TRUST_HEX];
        k32_elftrust_hex(digest, hex);
        k_log(&console, hex);
        k_log(&console, "\n");
    }
}

#if K32_OHCI_TEST == 7
enum { USB_MOUNT_PAGES = 1 + (sizeof(struct k_fat) + K_PAGE_SIZE - 1) / K_PAGE_SIZE };

static void mount_usb(struct k_pmm *pmm, const struct k_hal *hal, uint32_t *baseline)
{
    uint32_t flags = device_enable_ticks();
    *baseline += x86_ohci_usb_poll();
    uint32_t before = pmm->available;
    int result = x86_ohci_probe(pmm, hal, 7);
    device_restore_interrupts(flags);

    if (*baseline != before || pmm->available > before) __builtin_trap();
    uint32_t retained = before - pmm->available;
    if (result ? retained > 1 : retained != USB_MOUNT_PAGES) __builtin_trap();
    *baseline -= retained;
    if (result) error("USBMOUNT error=", result);
    else k_log(&console,"C: mounted\n");
}

static void unmount_usb(const struct k_pmm *pmm, uint32_t *baseline)
{
    uint32_t flags = device_enable_ticks();
    int result = x86_ohci_usb_unmount();
    device_restore_interrupts(flags);

    if (pmm->available < *baseline) __builtin_trap();
    uint32_t released = pmm->available - *baseline;
    if (result ? released > USB_MOUNT_PAGES : released != USB_MOUNT_PAGES) __builtin_trap();
    *baseline += released;
    if (result) error("USBUNMOUNT error=", result);
    else k_log(&console,"C: unmounted\n");
}
#endif

static void dispatch(struct last_run *last, struct k_pmm *pmm, const struct k_hal *hal,
                     uint32_t *baseline)
{
    struct k32_shell_command command;
    enum k32_shell_error e = k32_shell_parse(&line,&command);
    if (e) {
        k_log(&console,e == SHELL_LIMIT ? "Command limit exceeded\n" : "Syntax error. See HELP\n");
        return;
    }
    switch (command.kind) {
    case SHELL_HELP:
        k_log(&console,"HELP | DIR | STATUS\n"
             "RUN [/LEGACY] [/BUDGET:n] B:\\NAME.ELF [arguments...]\n"
             "OPEN [/BUDGET:n] [DRIVE:\\]NAME.EXT\n"
             "Root .ELF names use 1-8 letters, digits, _, -, $ or ~.\n"
             "Default startup-v1, budget 64 IRQ0 deliveries (range 1-1024).\n"
             "Legacy takes no arguments. Quote spaces with double quotes; \"\" is empty.\n"
             "Limits: 4160 input bytes, 16 argv entries including path, 4096 argv bytes including NULs.\n");
        k_log(&console, trust_help);
#ifdef K32_DOS16
        k_log(&console,"DOS B:\\NAME.COM [command tail]\n");
#endif
#if K32_OHCI_TEST == 7
        k_log(&console,"RUN also accepts C:\\NAME.ELF on the read-only USB volume.\n"
             "USBTYPE NAME.EXT\nUSBMOUNT | USBUNMOUNT\n");
#endif
        break;
    case SHELL_DIR:
        directory();
        break;
    case SHELL_RUN:
        run(&command,last);
        break;
    case SHELL_OPEN:
        open_associated(&command, last);
        break;
    case SHELL_ELFTRUST: {
        uint32_t before = k32_elftrust_pages();
        elftrust(&command, pmm, hal);
        *baseline -= k32_elftrust_pages() - before;
        break;
    }
#ifdef K32_DOS16
    case SHELL_DOS: {
        struct last_run dos = {.valid = true};
        int setup = k32_launch_com(command.argv[0], command.dos_tail, command.dos_tail_size, &dos.result);
        if (setup) error("DOS preparation error=", setup);
        else {
            k_log(&console,"\n");
            status(&dos);
        }
        break;
    }
#endif
    case SHELL_STATUS:
        status(last);
        break;
#if K32_OHCI_TEST == 7
    case SHELL_USBMOUNT:
        mount_usb(pmm, hal, baseline);
        break;
    case SHELL_USBUNMOUNT:
        unmount_usb(pmm, baseline);
        break;
    case SHELL_USBTYPE: {
        uint32_t flags = device_enable_ticks();
        int result = x86_ohci_usb_type(command.argv[0], app_write);
        device_restore_interrupts(flags);
        if (result) error("USBTYPE error=", result);
        else k_log(&console,"\nUSBTYPE OK\n");
        break;
    }
#endif
    case SHELL_EMPTY:
        break;
    }
}

static void field(const struct k_hal *hal, const char *label, uint32_t value)
{
    k_log(hal,label);
    k_log_hex(hal,value);
}

_Noreturn void k32_shell(struct k_pmm *pmm, const struct k_hal *hal)
{
    const uint32_t before = pmm->available;
    struct k_block *disk;
    struct last_run last = {0};
    debug_write = hal->write;
    app_hal = *hal;
    app_hal.write = app_write;
    app_hal.read_char = k32_console_init() ? k32_console_read : NULL;
    if (!app_hal.read_char) k_log(hal,"K32 console input unavailable\n");
#if K32_XHCI_TEST == 14
    app_hal.read_char = console_read;
#endif
#ifdef K32_FAT16_JOURNAL
    const bool read_only = false;
#else
    const bool read_only = true;
#endif
    int e = ahci_storage(pmm,hal,read_only,&disk);
#ifdef K32_MMIO_TEST
    if (!e) e = k32_mmio_probe(pmm, hal);
#endif
#ifdef K32_OHCI_TEST
    const uint32_t before_ohci = pmm->available;
    uint32_t flags = device_enable_ticks();
    const int probe = x86_ohci_probe(pmm, hal, K32_OHCI_TEST);
    device_restore_interrupts(flags);
    k_log(hal, "OHCI result=");
    k_log_hex(hal, (uint64_t)(int64_t)probe);
    field(hal, " PMM before=", before_ohci);
    field(hal, " after=", pmm->available);
    k_log(hal, "\n");
#endif
#ifdef K32_XHCI_TEST
    const uint32_t before_xhci = pmm->available;
    uint32_t xhci_flags = device_enable_ticks();
    const int xhci = x86_xhci_probe(pmm, hal, K32_XHCI_TEST);
    device_restore_interrupts(xhci_flags);
    k_log(hal, "xHCI result=");
    k_log_hex(hal, (uint64_t)(int64_t)xhci);
    field(hal, " PMM before=", before_xhci);
    field(hal, " after=", pmm->available);
    k_log(hal, "\n");
#endif
#ifdef K32_VBE
    k32_vbe_init(hal);
    k32_console_attach(k32_vbe_framebuffer());
#endif
#ifdef K32_RELEASE_MEDIA
    int mount_error = k32_volume_init(pmm, &app_hal, k32_boot_disk());
    if (!mount_error) {
        k_log(hal, "BOOT APPLICATIONS B: FAT16 MOUNT OK (RAM)\n");
        static const char startup_path[] = "B:\\COMMAND.ELF";
        const struct k32_arg arg = {(const unsigned char *)startup_path, sizeof(startup_path) - 1};
        const struct k32_launch_request startup = {
            .path = startup_path, .mode = K32_STARTUP_V1, .args = &arg, .argc = 1,
            .budget = K32_USER_MAX_BUDGET,
        };
        k_log(&console, "Autostart ");
        k_log(&console, startup_path);
        k_log(&console, "\n");
        finish_run(&last, k32_launch_boot(&startup, e ? NULL : disk, &last.result));
    } else if (!e) {
        int external = k32_volume_replace(disk);
        if (!external) mount_error = K_OK;
        else error("External B: mount error=", external);
    }
#else
    int mount_error = k32_volume_init(pmm, &app_hal, e ? NULL : disk);
#endif
    if (mount_error) error("B: unavailable, mount error=", mount_error);
    uint32_t baseline = pmm->available;
    field(hal,"B: mount=",mount_error);
    field(hal," dma_pages=",ahci_stats()->dma_pages);
    field(hal," storage_pages=",before-baseline);
    field(hal," baseline=",baseline);
    k_log(hal,"\n");
    for (;;) {
#if K32_OHCI_TEST == 7
        flags = device_enable_ticks();
        baseline += x86_ohci_usb_poll();
        device_restore_interrupts(flags);
#endif
#if K32_XHCI_TEST == 14
        baseline += x86_xhci_console_reclaim();
#endif
        const struct ahci_stats *stats = ahci_stats();
        if (pmm->available != baseline || k32_user_active() || k32_hal_elf_vm()->elf_pages ||
            k32_pic_irq0_in_service() || !k32_pit_armed()) __builtin_trap();
        field(hal,"B: reads=",stats->reads);
        field(hal," writes=",stats->writes);
        field(hal," flushes=",stats->flushes);
        field(hal," quarantined=",stats->quarantined);
        field(hal," available=",pmm->available);
        field(hal," ticks=",(uint32_t)hal->ticks());
        k_log(hal,"\n");
        k_log(&console,"B:\\> ");
        for (;;) {
#if K32_XHCI_TEST == 14
            baseline += x86_xhci_console_reclaim();
            int byte = read_hid_if_empty(k32_console_read());
#else
            int byte = k32_console_read();
#endif
            if (byte == K32_SERIAL_EMPTY || byte == K32_SERIAL_DISABLED) {
                /* IF has been clear since the empty check. STI defers
                   pending maskable interrupts until HLT has executed. */
                hal->idle();
                continue;
            }
            if (byte == K32_SERIAL_LOSS) {
                line.discard = true;
                line.after_cr = false;
                continue;
            }
            k32_console_show_text();
            switch (bsd_line_feed(&line,(unsigned char)byte)) {
            case BSD_LINE_ECHO: {
                char echo = byte == '\t' ? ' ' : (char)byte;
                k32_console_write(&echo,1);
                continue;
            }
            case BSD_LINE_ERASE:
                k_log(&console,"\b \b");
                continue;
            case BSD_LINE_IGNORE:
                continue;
            case BSD_LINE_EOL:
                k_log(&console,"\n");
                dispatch(&last, pmm, hal, &baseline);
                break;
            case BSD_LINE_DROPPED:
                k_log(&console,"\nInput discarded (too long or invalid bytes)\n");
                break;
            }
            bsd_line_reset(&line);
            break;
        }
    }
}
