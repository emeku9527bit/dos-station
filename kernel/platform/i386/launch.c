/* SPDX-License-Identifier: BSD-2-Clause */
#include "launch.h"
#ifdef K32_VBE
#include "vbe.h"
#endif
#ifdef K32_DOS16
#include "dos16.h"
#endif
#ifdef K32_SHELL
#include "console.h"
#include "shell_serial.h"
#endif
#if K32_OHCI_TEST == 7
#include "../x86/ohci.h"
#endif
#if K32_XHCI_TEST == 14
#include "../x86/xhci.h"
#endif
#include <string.h>

#if K32_XHCI_TEST == 14
static bool reset_console_input(void)
{
    bool serial = k32_console_reset_input();
    bool keyboard = x86_xhci_console_discard();
    return serial || keyboard;
}

#ifdef K32_PROCESSES
static int console_input_state(void)
{
    int serial = k32_console_input_state();
    if (!serial || x86_xhci_console_pending()) return 0;
    return x86_xhci_console_active() ? K32_SERIAL_EMPTY : serial;
}
#endif
#endif

static struct k_fat *volume;
static uint64_t volume_allocation;
static struct k_pmm *memory;
static const struct k_hal *hal;
static bool launching;
static struct k32_v2_process v2_process;
static uint64_t last_process_generation;

struct launch_source {
    struct k_fat *fat;
    struct k_pmm *pmm;
    const struct k_hal *platform;
    uint64_t usb_instance;
};

static size_t pages_for(size_t bytes)
{
    return bytes / K_PAGE_SIZE + (bytes % K_PAGE_SIZE != 0);
}
static void release(struct k_pmm *pmm, uint64_t pa, size_t pages)
{
    if (k_pages_free(pmm,pa,pages)) __builtin_trap();
}
static size_t volume_pages(void)
{
    size_t volume_bytes = sizeof(*volume);
#if defined(K32_FAT16_JOURNAL) && defined(K32_DOS16)
    volume_bytes += sizeof(struct k_fat_directory_cache);
#endif
    return pages_for(volume_bytes);
}

static int mount_volume(struct k_block *disk, bool keep_previous)
{
    if (!disk) return K_ENODEV;
#ifndef K32_FAT16_JOURNAL
    if (!disk->read_only) return K_EINVAL;
#endif
    size_t pages = volume_pages();
    uint64_t pa;
    int e = k_pages_alloc(memory,pages,&pa);
    if (e) return e;
    struct k_fat *fs = hal->phys_to_virt(pa);
    if (!fs) __builtin_trap();
    memset(fs,0,sizeof(*fs));
#if defined(K32_FAT16_JOURNAL) && defined(K32_DOS16)
    e = k_fat_mount_journal2_dirs(fs,disk,(void *)(fs+1));
#elif defined(K32_FAT16_JOURNAL)
    e = k_fat_mount_journal2(fs,disk);
#elif defined(K32_DOS16)
    e = k_fat_mount_readonly_dirs(fs,disk);
#else
    e = k_fat_mount(fs,disk);
#endif
    if (e) {
        release(memory,pa,pages);
        return e;
    }
    if (volume && !keep_previous) release(memory, volume_allocation, pages);
    volume = fs;
    volume_allocation = pa;
    return K_OK;
}

int k32_volume_init(struct k_pmm *pmm,const struct k_hal *platform,struct k_block *disk)
{
    if (volume || launching) return K_EBUSY;
    if (!pmm || !platform) return K_EINVAL;
    memory = pmm;
    hal = platform;
    return mount_volume(disk, false);
}

int k32_volume_replace(struct k_block *disk)
{
    if (!memory || !hal) return K_ENODEV;
    if (launching || k32_user_active()) return K_EBUSY;
    return mount_volume(disk, false);
}
#ifdef K32_SHELL
int k32_volume_list(uint32_t index,char name[13],uint32_t *size)
{
    if (!volume) return K_ENODEV;
    return k_fat_list_size(volume,index,name,size);
}

int k32_volume_read(const char *name,void *bytes,size_t capacity,size_t *used)
{
    if (!volume) return K_ENODEV;
    return k_fat_read(volume, name, 0, bytes, capacity, used);
}
#endif

static int read_snapshot(struct k_fat_reader *reader,unsigned char *dest)
{
    while (reader->offset < reader->size) {
        size_t count = reader->size-reader->offset, used = 0;
        if (count > 65536) count = 65536;
        int e = k_fat_reader_read(reader,dest+reader->offset,count,&used);
        if (e) return e;
        if (count != used) return K_EIO;
    }
    return K_OK;
}

static bool source_online(const struct launch_source *source)
{
#if K32_OHCI_TEST == 7
    uint64_t instance = source->usb_instance;
    return !instance || x86_ohci_usb_volume(&instance, false) == source->fat;
#else
    (void)source;
    return true;
#endif
}

static int stage_snapshot(const struct launch_source *source, const char *name,
                          const struct k_fat_ref *reference, size_t limit, struct k_elf_file *file)
{
    if (!source_online(source)) return K_ENODEV;
    struct k_fat_reader reader = {0};
    int error = reference ? k_fat_reader_open_ref(source->fat, reference, &reader)
                          : k_fat_reader_open(source->fat, name, &reader);
    if (error) return error;
    uint32_t size = reader.size;
    if (!size) { error = K_EINVAL; goto close; }
    if (size > K32_FILE_LIMIT || size > limit) { error = K_ERANGE; goto close; }
#if K32_OHCI_TEST == 7
    if (source->usb_instance) {
        error = x86_ohci_usb_prepare_file(source->usb_instance, size);
        if (error) goto close;
    }
#endif
    size_t pages = pages_for(size);
    uint64_t pa;
    error = k_pages_alloc(source->pmm, pages, &pa);
    if (error) goto close;
    unsigned char *bytes = source->platform->phys_to_virt(pa);
    if (!bytes) __builtin_trap();
    error = read_snapshot(&reader, bytes);
    if (error) {
        release(source->pmm, pa, pages);
        goto close;
    }
    *file = (struct k_elf_file){.data = bytes, .size = size, .allocation = pa};
close:
    if (k_fat_reader_close(&reader)) __builtin_trap();
    return error;
}

static void release_file(void *context, const struct k_elf_file *file)
{
    const struct launch_source *source = context;
    release(source->pmm, file->allocation, pages_for(file->size));
}

static int stage_trusted(const struct launch_source *source, const char *name,
                         const struct k_fat_ref *reference, size_t limit, struct k_elf_file *file)
{
    int error = stage_snapshot(source, name, reference, limit, file);
    if (error) return error;
    error = k32_elftrust_check(source->usb_instance ? 'C' : 'B', name, file->data, file->size);
    if (error) {
        release_file((void *)source, file);
        *file = (struct k_elf_file){0};
    }
    return error;
}

static int stage_file(void *context, const char *name, size_t limit, struct k_elf_file *file)
{
    return stage_trusted(context, name, NULL, limit, file);
}

static struct launch_source elftrust_source(char drive)
{
    struct launch_source source = {.pmm = memory, .platform = hal};
    if (drive == 'B') source.fat = volume;
#if K32_OHCI_TEST == 7
    if (drive == 'C') source.fat = x86_ohci_usb_volume(&source.usb_instance, false);
#endif
    return source;
}

static int snapshot_digest(const struct launch_source *source, const char *name,
                           const struct k_fat_ref *ref, uint8_t digest[K_SHA256_BYTES])
{
    struct k_elf_file file = {0};
    int error = stage_snapshot(source, name, ref, K32_FILE_LIMIT, &file);
    if (error) return error;
    k_sha256(file.data, file.size, digest);
    release_file((void *)source, &file);
    return K_OK;
}

int k32_elftrust_digest(const char *path, uint8_t digest[K_SHA256_BYTES])
{
    char canonical[BSD_DOS_PATH_CAPACITY];
    if (!k32_elftrust_path(path, canonical)) return K_EINVAL;
    if (launching || k32_user_active()) return K_EBUSY;
    const struct launch_source source = elftrust_source(canonical[0]);
    if (!source.fat) return K_ENODEV;
    return snapshot_digest(&source, canonical + 3, NULL, digest);
}

int k32_elftrust_add_all(char drive, size_t *count, char failed[BSD_DOS_PATH_CAPACITY])
{
    *count = 0;
    failed[0] = 0;
    if (launching || k32_user_active()) return K_EBUSY;
    const struct launch_source source = elftrust_source(drive);
    if (!source.fat) return K_ENODEV;

    const size_t pages = pages_for(source.fat->root_entries * sizeof(struct k32_trust_entry));
    uint64_t allocation;
    int error = k_pages_alloc(memory, pages, &allocation);
    if (error) return error;
    struct k32_trust_entry *entries = hal->phys_to_virt(allocation);
    if (!entries) __builtin_trap();
    const uint64_t generation = source.fat->directory_generation;
    uint32_t cursor = 0;
    size_t found = 0;
    for (;;) {
        struct k_fat_dirent dirent;
        error = k_fat_dir_next(source.fat, generation, 0, &cursor, K_FAT_DIR_NATIVE, &dirent);
        if (error == K_ENOENT) {
            error = K_OK;
            break;
        }
        if (error) break;
        if (memcmp(dirent.short_key + 8, "ELF", 3)) continue;

        struct k32_trust_entry *entry = &entries[found];
        *entry = (struct k32_trust_entry){.path = {drive, ':', '\\'}};
        memcpy(entry->path + 3, dirent.name, dirent.name_bytes);
        error = snapshot_digest(&source, NULL, &dirent.reference, entry->digest);
        if (error) {
            strcpy(failed, entry->path);
            break;
        }
        ++found;
    }
    if (!error) {
        error = source_online(&source) ? k32_elftrust_approve(memory, hal, entries, found) : K_ENODEV;
        if (!error) *count = found;
    }
    release(memory, allocation, pages);
    return error;
}

#ifdef K32_DOS16
int k32_stage_com(struct k_pmm *pmm, const struct k_hal *platform, struct k_fat *fat,
                  const char *name, struct k_elf_file *file)
{
    struct launch_source source = {.fat = fat, .pmm = pmm, .platform = platform};
    return stage_snapshot(&source, name, NULL, K32_DOS_COM_MAX, file);
}

void k32_release_com(struct k_pmm *pmm, const struct k_elf_file *file)
{
    release(pmm, file->allocation, pages_for(file->size));
}

static bool dos_root_path(const char *path)
{
    return path && (path[0] == 'B' || path[0] == 'b') && path[1] == ':' && path[2] == '\\';
}

int k32_launch_com(const char *path, const char *tail, size_t tail_size,
                   const char *floppy_path, struct k32_launch_result *result)
{
    if (!result || !dos_root_path(path) || (floppy_path && !dos_root_path(floppy_path)))
        return K_EINVAL;
    if (launching || k32_user_active()) return K_EBUSY;
    if (!volume) return K_ENODEV;
    *result = (struct k32_launch_result){0};
    const uint32_t before = memory->available;
    struct k_elf_file file = {0}, floppy = {0};
    const struct launch_source source = {.fat = volume, .pmm = memory, .platform = hal};
    launching = true;
    int error = k32_stage_com(memory, hal, volume, path + 3, &file);
    if (!error && floppy_path) {
        error = stage_snapshot(&source, floppy_path + 3, NULL, K32_DOS_FLOPPY_BYTES, &floppy);
        if (!error && floppy.size != K32_DOS_FLOPPY_BYTES) error = K_EINVAL;
    }
    if (!error) {
        struct k32_com_request request = {.bytes = file.data, .size = file.size, .tail = tail,
                                          .tail_size = tail_size, .budget = 64, .volume = volume};
        if (floppy.data) request.floppy = hal->phys_to_virt(floppy.allocation);
        error = k32_run_com(memory, hal, &request, result);
    }
    if (floppy.data) release_file((void *)&source, &floppy);
    if (file.data) k32_release_com(memory, &file);
    if (memory->available != before || k32_hal_elf_vm()->elf_pages) __builtin_trap();
    launching = false;
    return error;
}
#endif

static int stack_alias(const void *context,uint32_t va,unsigned char **out)
{
    if (k32_vm_elf_alias(k32_hal_elf_vm(),context,va,true,out)) __builtin_trap();
    return K_OK;
}
static int map_page(uint64_t va,uint64_t pa,uint32_t flags)
{
    if (k32_hal_elf_map(va,pa,flags)) __builtin_trap();
    return K_OK;
}

static struct k_hal elf_loader(void)
{
    return (struct k_hal){.elf_machine=hal->elf_machine, .vm_base=K32_ELF_BASE,
        .vm_size=K32_USER_TOP-K32_ELF_BASE, .phys_to_virt=hal->phys_to_virt,
        .map_page=map_page, .unmap_page=k32_hal_elf_unmap, .native32_v2=true,
#ifdef K32_PAE
        .code_alias_write=k32_hal_code_alias_write,
#endif
    };
}

static struct k32_native native_app(struct k_image *owned, struct k32_v2_process *process)
{
    struct k32_native native = {
        .vm = k32_hal_elf_vm(), .image = owned, .write = hal->write, .process = process,
    };
    if (!process) return native;
    native.diagnostic_write = k32_write_bytes;
#ifdef K32_VBE
    native.framebuffer = k32_vbe_framebuffer();
#endif
#if defined(K32_VBE) || defined(K32_PROCESSES)
    native.ticks = hal->ticks;
#endif
#ifdef K32_PROCESSES
    native.idle = hal->idle;
#if K32_XHCI_TEST == 14
    native.console_input_state = console_input_state;
#else
    native.console_input_state = k32_console_input_state;
#endif
#endif
#ifdef K32_SHELL
    native.read_console = hal->read_char;
#if K32_XHCI_TEST == 14
    native.reset_console_input = reset_console_input;
#else
    native.reset_console_input = k32_console_reset_input;
#endif
#endif
    return native;
}

#ifdef K32_PROCESSES
int k32_child_create(struct k32_child **out)
{
    uint64_t physical;
    int error = k_pages_alloc(memory, pages_for(sizeof(struct k32_child)), &physical);
    if (error) return error;
    struct k32_child *child = hal->phys_to_virt(physical);
    if (!child) __builtin_trap();
    memset(child, 0, sizeof(*child));
    child->physical = physical;
    *out = child;
    return K_OK;
}

static void switch_child(struct k32_child *child)
{
    if (k32_hal_elf_space_swap(&child->space)) __builtin_trap();
}

static void unload_child(struct k32_child *child, const struct k_hal *loader)
{
    if (k_image_unload(&child->image, memory, loader)) __builtin_trap();
    switch_child(child);
    if (k32_vm_elf_space_destroy(k32_hal_elf_vm(), &child->space)) __builtin_trap();
}

int k32_child_load(struct k32_child *child, struct k_fat *fat, const struct k32_v2_open_object *file)
{
    if (!fat) return K_ENODEV;
    if (last_process_generation == UINT64_MAX) return K_ERANGE;
    const uint64_t instance = file->usb_instance;
    const struct k_hal loader = elf_loader();
    struct launch_source stage = {.fat = fat, .pmm = memory, .platform = hal, .usb_instance = instance};
    const struct k_elf_source source = {.context = &stage, .read = stage_file, .release = release_file};
    struct k_elf_file app = {0};
    int error = stage_trusted(&stage, file->name, &file->file, K32_FILE_LIMIT, &app);
    if (error) return error;
    error = k32_vm_elf_space_create(k32_hal_elf_vm(), &child->space);
    if (!error) {
        switch_child(child);
        struct k_services services = {0};
        error = k_image_load_from_disk(&child->image, memory, &loader, &app, &services,
                                       &source, &child->result.link);
        if (child->image.cleanup_error) __builtin_trap();
        if (!error && !source_online(&stage)) error = K_ENODEV;
        if (!error && child->image.syscall_abi != BSD32_V2_MAJOR) error = K_EINVAL;
        if (!error)
            error = k32_startup_prepare(K32_ELF_GUARD + K_PAGE_SIZE, child->image.stack,
                                        child->argc, child->args, stack_alias, &child->image, &child->stack);
        if (error == K32_VM_CORRUPT) __builtin_trap();
        if (error) unload_child(child, &loader);
        else switch_child(child);
    } else if (error == K32_VM_CORRUPT) {
        __builtin_trap();
    }
    release_file(&stage, &app);
    if (error) return error;
    memcpy(child->name, file->name, sizeof(child->name));
    child->process = (struct k32_v2_process){
        .volume = volume, .image = &child->image,
        .executing_name = instance ? NULL : child->name,
        .startup_on_usb = instance != 0, .cwd_usb_instance = instance,
        .argv = child->args, .argc = child->argc,
        .generation = ++last_process_generation,
    };
#if K32_OHCI_TEST == 7
    child->process.usb_volume = x86_ohci_usb_volume;
#endif
    return K_OK;
}

#ifdef K32_DOS16
int k32_child_load_mz(struct k32_child *child, struct k_fat *fat, const struct k32_v2_open_object *file)
{
    if (fat != volume || file->usb_instance || !fat) return K_ENODEV;
    if (child->argc > 2 || (child->argc == 2 && child->args[1].length > K32_DOS_TAIL_MAX))
        return K_EINVAL;
    if (last_process_generation == UINT64_MAX) return K_ERANGE;
    const struct launch_source source = {.fat = fat, .pmm = memory, .platform = hal};
    int error = stage_snapshot(&source, NULL, &file->file, K32_MZ_MEMORY_MAX, &child->dos_file);
    if (error) return error;
    error = k32_mz_inspect(child->dos_file.data, child->dos_file.size, &child->dos_image);
    if (!error) error = k32_vm_elf_space_create(k32_hal_elf_vm(), &child->space);
    if (error == K32_VM_CORRUPT) __builtin_trap();
    if (!error) child->process.generation = ++last_process_generation;
    return error;
}
#endif

void k32_child_run(struct k32_child *child)
{
    const struct k_hal loader = elf_loader();
    child->process.loader = &loader;
    switch_child(child);
#if defined(K32_VBE) && defined(K32_SHELL)
    if (child->process.parent->presented_graphics) k32_console_show_text();
#endif
#ifdef K32_DOS16
    if (child->dos_file.size) {
        const struct k32_com_request request = {
            .bytes = child->dos_file.data, .size = child->dos_file.size,
            .mz = &child->dos_image, .volume = volume, .budget = K32_USER_MAX_BUDGET,
            .tail = child->argc == 2 ? (const char *)child->args[1].bytes : NULL,
            .tail_size = child->argc == 2 ? child->args[1].length : 0,
        };
        int error = k32_run_com(memory, hal, &request, &child->result);
        if (error) child->result = (struct k32_launch_result){.reason = K32_USER_FAULTED, .status = error};
        unload_child(child, &loader);
        return;
    }
#endif
    const struct k32_native native = native_app(&child->image, &child->process);
    if (k32_run_loaded(&native, child->stack, K32_USER_MAX_BUDGET, &child->result)) __builtin_trap();
    if (child->process.child) k32_child_release(child->process.child);
#ifdef K32_RELEASE_MEDIA
    k32_native_cleanup(&native);
#endif
    if (child->process.owns_console_input) native.reset_console_input();
    memset(&child->process, 0, sizeof(child->process));
    unload_child(child, &loader);
}

void k32_child_release(struct k32_child *child)
{
    if (child->space.window) {
        const struct k_hal loader = elf_loader();
        switch_child(child);
        unload_child(child, &loader);
    }
#ifdef K32_DOS16
    if (child->dos_file.size)
        release(memory, child->dos_file.allocation, pages_for(child->dos_file.size));
#endif
    release(memory, child->physical, pages_for(sizeof(*child)));
}
#endif

static int launch(const struct k32_launch_request *request, struct k32_launch_result *result,
                  struct k_fat *boot_source)
{
    if (!result || !request) return K_EINVAL;
    *result = (struct k32_launch_result){0};
    if (launching || k32_user_active()) return K_EBUSY;
    if (!hal) return K_ENODEV;
    const char *path = request->path;
    if (!path || !*path || path[1] != ':') return K_EINVAL;
    struct launch_source stage = {.pmm = memory, .platform = hal};
    switch (*path) {
    case 'B': case 'b':
        stage.fat = boot_source ? boot_source : volume;
        break;
#if K32_OHCI_TEST == 7
    case 'C': case 'c':
        stage.fat = x86_ohci_usb_volume(&stage.usb_instance, false);
        break;
#endif
    default:
        return K_ENODEV;
    }
    if (!stage.fat) return K_ENODEV;
    if (path[2] != '\\' || !request->budget || request->budget > K32_USER_MAX_BUDGET ||
        (request->mode != K32_STARTUP_V1 && (request->mode != K32_LEGACY || request->argc)))
        return K_EINVAL;

    if (k32_hal_elf_vm()->user_first) return K_EBUSY;
    if (k32_hal_elf_vm()->elf_pages) __builtin_trap();
    const uint32_t before = memory->available;
    const size_t image_pages = pages_for(sizeof(struct k_image));
    uint64_t image_physical;
    int e = k_pages_alloc(memory, image_pages, &image_physical);
    if (e) return e;
    struct k_image *image = hal->phys_to_virt(image_physical);
    if (!image) __builtin_trap();
    memset(image, 0, sizeof(*image));
    launching = true;
    struct k_elf_file app = {0};
    const struct k_elf_source source = {.context = &stage, .read = stage_file, .release = release_file};
    struct k_services services = {0};
    const struct k_hal loader = elf_loader();
    e = stage_file(&stage, path + 3, K32_FILE_LIMIT, &app);
    if (e) goto finish;
    e = k_image_load_from_disk(image, memory, &loader, &app, &services, &source, &result->link);
    if (image->cleanup_error) __builtin_trap();
    if (e) goto finish;
    if (!source_online(&stage)) {
        e = K_ENODEV;
        goto finish;
    }

    uint32_t esp = image->stack;
    if (request->mode == K32_STARTUP_V1) {
        e = k32_startup_prepare(K32_ELF_GUARD+K_PAGE_SIZE,esp,request->argc,request->args,
                                stack_alias,image,&esp);
        if (e == K32_STARTUP_CORRUPT) __builtin_trap();
        if (e) goto finish;
    }
    if (v2_process.handle_count || v2_process.volume || v2_process.owns_console_input ||
        v2_process.generation) __builtin_trap();
    if (image->syscall_abi == BSD32_V2_MAJOR) {
        if (last_process_generation == UINT64_MAX) { e = K_ERANGE; goto finish; }
        v2_process.generation = ++last_process_generation;
        v2_process.volume = volume;
#if K32_OHCI_TEST == 7
        v2_process.usb_volume = x86_ohci_usb_volume;
#endif
        v2_process.image = image;
        v2_process.loader = &loader;
        v2_process.executing_name = stage.usb_instance ? NULL : path + 3;
        v2_process.cwd_usb_instance = stage.usb_instance;
        v2_process.startup_on_usb = stage.usb_instance != 0;
        /* The synchronous foreground caller keeps its validated argument
         * snapshot alive until the user run returns. */
        v2_process.argv = request->args;
        v2_process.argc = request->argc;
    }
    const struct k32_native native = native_app(image, v2_process.generation ? &v2_process : NULL);
    e = k32_run_loaded(&native,esp,request->budget,result);
    /* EXIT, fault and timeout all unwind here. No close packet is required. */
    if (native.process) {
#ifdef K32_PROCESSES
        if (v2_process.child) k32_child_release(v2_process.child);
#endif
#ifdef K32_RELEASE_MEDIA
        k32_native_cleanup(&native);
#endif
        if (v2_process.owns_console_input) native.reset_console_input();
        memset(&v2_process, 0, sizeof(v2_process));
    }
finish:
    if (k_image_unload(image,memory,&loader)) __builtin_trap();
    release(memory, image_physical, image_pages);
    if (app.size) release_file(&stage, &app);
    if (memory->available != before || k32_hal_elf_vm()->elf_pages) __builtin_trap();
    launching = false;
    return e;
}

int k32_launch(const struct k32_launch_request *request, struct k32_launch_result *result)
{
    return launch(request, result, NULL);
}

#ifdef K32_RELEASE_MEDIA
int k32_launch_boot(struct k_block *external, struct k32_launch_result *result)
{
    if (!volume) return K_ENODEV;
    if (launching || k32_user_active()) return K_EBUSY;
    struct k_fat *boot = volume;
    const uint64_t allocation = volume_allocation;
    /* Run the selected application from the trusted boot volume with B: as its data volume. */
    if (external && mount_volume(external, true))
        k_log(hal, "External B: mount failed. Using the boot volume.\n");

    const char *path = "B:\\COMMAND.ELF";
    static const char start[] = "autostart=start\n";
    char config[sizeof(start)];
    size_t used;
    if (!k32_volume_read("DESKTOP.CFG", config, sizeof(config), &used) &&
        used == sizeof(start) - 1 && !memcmp(config, start, used))
        path = "B:\\DESKTOP.ELF";
    const struct k32_arg arg = {(const unsigned char *)path, strlen(path)};
    const struct k32_launch_request request = {
        .path = path, .mode = K32_STARTUP_V1, .args = &arg, .argc = 1,
        .budget = K32_USER_MAX_BUDGET,
    };
    k_log(hal, "Autostart ");
    k_log(hal, path);
    k_log(hal, "\n");
    int error = launch(&request, result, boot);
    if (boot != volume) release(memory, allocation, volume_pages());
    return error;
}
#endif
