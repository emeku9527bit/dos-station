/* SPDX-License-Identifier: BSD-2-Clause */
#include "native32.h"
#include <string.h>
#ifdef K32_PROCESSES
#include "launch.h"
#include "ps2_keyboard.h"
#endif
#ifdef K32_RELEASE_MEDIA
#include "ac97.h"
#endif

_Static_assert(BSD32_EFAULT == K_EFAULT && BSD32_EINVAL == K_EINVAL &&
               BSD32_ERANGE == K_ERANGE && BSD32_ENOSYS == K_ENOSYS, "SDK errors");
_Static_assert(BSD32_WRITE_MAX == K_PAGE_SIZE, "at most two fragments");

struct fragment { unsigned char *alias; size_t size; };
struct user_buffer { struct fragment fragments[3]; size_t count; };

static int check_buffer(const struct k32_native *native, struct user_buffer *buffer,
                        uint32_t address, size_t length, bool writable)
{
    if (!address || length > UINT32_MAX - address) return K_EFAULT;
    buffer->count = 0;
    while (length) {
        if (buffer->count == sizeof(buffer->fragments) / sizeof(buffer->fragments[0])) return K_ERANGE;
        size_t offset = address & (K_PAGE_SIZE - 1), size = K_PAGE_SIZE - offset;
        if (size > length) size = length;
        unsigned char *alias;
        uint32_t page = address - offset;
        int result;
#ifdef K32_RELEASE_MEDIA
        if (page >= K32_USER_TOP && native->process)
            result = k32_vm_bulk_alias(native->vm, &native->process->bulk, page, &alias);
        else
#endif
            result = k32_vm_elf_alias(native->vm, native->image, page, writable, &alias);
        if (result) return result;
        buffer->fragments[buffer->count++] = (struct fragment){alias + offset, size};
        address += size;
        length -= size;
    }
    return K_OK;
}

/* The entry gate holds IF clear. One CPU owns the image and the syscall
 * returns before foreground can unload it, so these aliases stay valid. */
static int copy_to_user(const struct k32_native *native, uint32_t address,
                        const unsigned char *source, size_t size)
{
    struct user_buffer buffer;
    int result = check_buffer(native, &buffer, address, size, true);
    if (result) return result;
    for (size_t i = 0; i < buffer.count; ++i) {
        struct fragment piece = buffer.fragments[i];
        memcpy(piece.alias, source, piece.size);
        source += piece.size;
    }
    return K_OK;
}

static void emit_console(const struct k32_native *native, const struct user_buffer *buffer)
{
    for (size_t i = 0; i < buffer->count; ++i) {
        struct fragment piece = buffer->fragments[i];
        for (size_t offset = 0; offset < piece.size;) {
            char bytes[128];
            size_t amount = piece.size - offset;
            if (amount > sizeof(bytes)) amount = sizeof(bytes);
            memcpy(bytes, piece.alias + offset, amount);
            native->write(bytes, amount);
            offset += amount;
        }
    }
}

#ifdef K32_DISK
#include <bsd/vm_window.h>
#include "bsd32-system-version.h"
#include "shell_serial.h"
#ifdef K32_SHELL
#include "console.h"
#endif

struct service { uint32_t id, request, reply, max_buffer; };
#define SERVICE(name, request, reply, max_buffer) {BSD32_V2_SYS_##name, request, reply, max_buffer},
static const struct service v2_services[] = {
    BSD32_V2_SERVICES(SERVICE)
#ifdef K32_PAE
    BSD32_V2_CODE_PUBLISH_SERVICES(SERVICE)
#endif
#ifdef K32_VBE
    BSD32_V2_DISPLAY_SERVICES(SERVICE)
#endif
#ifdef K32_RELEASE_MEDIA
    BSD32_V2_PCM_SERVICES(SERVICE)
#endif
#ifdef K32_PROCESSES
    BSD32_V2_PROCESS_SERVICES(SERVICE)
    BSD32_V2_CONSOLE_WAIT_SERVICES(SERVICE)
    BSD32_V2_POINTER_SERVICES(SERVICE)
#endif
#if defined(K32_VBE) || defined(K32_PROCESSES)
    BSD32_V2_CLOCK_SERVICES(SERVICE)
#endif
};
#undef SERVICE

static const struct service *v2_service(uint32_t id)
{
    for (size_t i = 0; i < sizeof(v2_services) / sizeof(v2_services[0]); ++i)
        if (v2_services[i].id == id) return &v2_services[i];
    return NULL;
}

static bool overlap(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size)
{
    return a_size && b_size && a < b + b_size && b < a + a_size;
}

static void gather(const struct user_buffer *buffer, void *destination)
{
    unsigned char *out = destination;
    for (size_t i = 0; i < buffer->count; ++i) {
        struct fragment piece = buffer->fragments[i];
        memcpy(out, piece.alias, piece.size);
        out += piece.size;
    }
}

static void scatter(const struct user_buffer *buffer, const void *source, size_t size)
{
    const unsigned char *in = source;
    for (size_t i = 0; size && i < buffer->count; ++i) {
        struct fragment piece = buffer->fragments[i];
        size_t n = size < piece.size ? size : piece.size;
        memcpy(piece.alias, in, n);
        in += n;
        size -= n;
    }
}

#define WIRE_HEADER(type) {sizeof(type), BSD32_V2_WIRE_VERSION, 0}

#if defined(K32_VBE) || defined(K32_PROCESSES)
#define K32_NS_PER_TICK (1000000000u / K_TIMER_HZ)
_Static_assert(K_TIMER_HZ > 1 && K_TIMER_HZ <= UINT16_MAX && 1000000000u % K_TIMER_HZ == 0,
               "whole nanoseconds per tick and 32-bit division");
#endif

_Static_assert(BSD32_V2_MAX_READ <= K_PAGE_SIZE && BSD32_V2_MAX_WRITE <= K_PAGE_SIZE &&
               BSD32_V2_MAX_DIR_BYTES == K_PAGE_SIZE && BSD32_V2_MAX_VOLUME_BYTES == K_PAGE_SIZE,
               "at most two data fragments");
enum { ROOT_DRIVE = 'B', USB_DRIVE = 'C', VOLUME_GENERATION = 1 };
static const char root_path[] = {ROOT_DRIVE, ':', '\\'};
_Static_assert(BSD32_V2_MAX_STARTUP_BYTES <= 2 * K_PAGE_SIZE, "startup spans at most three fragments");
_Static_assert(BSD32_V2_MAX_LOG_BYTES == K_NATIVE_LOG_MAX && BSD32_V2_MAX_LOG_BYTES <= BSD32_V2_MAX_READ,
               "shared Native log limit");
_Static_assert(sizeof(struct bsd32_v2_startup_block) + BSD32_ARG_MAX * sizeof(struct bsd32_v2_startup_string) +
               BSD32_ARG_BYTES_MAX + sizeof(root_path) + 7 <= BSD32_V2_MAX_STARTUP_BYTES,
               "startup record capacity");
/* Internal results that have no equivalent in the shared storage API. */
enum {
    V2_BAD_HANDLE = -1000, V2_LIMIT = -1001, V2_BAD_VERSION = -1002,
    V2_OVERFLOW = -1003, V2_WRONG_TYPE = -1004, V2_NOT_SEEKABLE = -1005,
    V2_NOT_SUPPORTED = -1006, V2_NOT_DIR = -1007, V2_BAD_FORMAT = -1008, V2_AGAIN = -1009,
    V2_POLICY = -1010
};

static int v2_error(int status)
{
    switch (status) {
    case K_OK: return 0;
    case K_EINVAL: return BSD32_V2_ERROR_INVALID;
    case K_EFAULT: return BSD32_V2_ERROR_BAD_ADDRESS;
    case V2_BAD_HANDLE: return BSD32_V2_ERROR_BAD_HANDLE;
    case V2_WRONG_TYPE: return BSD32_V2_ERROR_WRONG_TYPE;
    case V2_NOT_SEEKABLE: return BSD32_V2_ERROR_NOT_SEEKABLE;
    case V2_OVERFLOW: return BSD32_V2_ERROR_OVERFLOW;
    case V2_NOT_SUPPORTED: return BSD32_V2_ERROR_NOT_SUPPORTED;
    case V2_NOT_DIR: return BSD32_V2_ERROR_NOT_DIR;
    case V2_BAD_FORMAT: return BSD32_V2_ERROR_BAD_FORMAT;
    case V2_AGAIN: return BSD32_V2_ERROR_AGAIN;
    case V2_POLICY: case K_EACCES: return BSD32_V2_ERROR_POLICY;
    case K_ENOSPC: return BSD32_V2_ERROR_NO_SPACE;
    case K_ESTALE: return BSD32_V2_ERROR_STALE;
    case K_EUNCERTAIN: return BSD32_V2_ERROR_UNCERTAIN;
    case K_ENOENT: return BSD32_V2_ERROR_NOENT;
    case K_EEXIST: return BSD32_V2_ERROR_EXISTS;
    case K_ENOMEM: return BSD32_V2_ERROR_NO_MEMORY;
    case V2_LIMIT: return BSD32_V2_ERROR_LIMIT;
    case K_ERANGE: return BSD32_V2_ERROR_RANGE;
    case K_EIO: return BSD32_V2_ERROR_IO;
    case K_EROFS: return BSD32_V2_ERROR_READ_ONLY;
    case K_ENODEV: return BSD32_V2_ERROR_NO_DEVICE;
    case K_EBUSY: return BSD32_V2_ERROR_BUSY;
    case K_ETIMEDOUT: return BSD32_V2_ERROR_TIMEOUT;
    case K_ENOSYS: return BSD32_V2_ERROR_NO_SYSCALL;
    case V2_BAD_VERSION: return BSD32_V2_ERROR_BAD_VERSION;
    default: __builtin_trap();
    }
}

static uint64_t last_handle;
static unsigned char read_buffer[BSD32_V2_MAX_READ];
static unsigned char file_stage[K_FAT_REPLACE_MAX];
static unsigned char startup_stage[BSD32_V2_MAX_STARTUP_BYTES];
#ifdef K32_RELEASE_MEDIA
static struct k32_v2_process *pcm_owner;

static void close_pcm(struct k32_v2_process *process)
{
    if (pcm_owner == process) {
        k32_ac97_close();
        pcm_owner = NULL;
    }
}
#endif

static struct k32_v2_handle *handle_slot(struct k32_v2_process *process, uint64_t handle)
{
    for (size_t i = 0; i < BSD32_V2_MAX_OPEN; ++i)
        if (process->handles[i].handle == handle) return &process->handles[i];
    return NULL;
}

static struct k32_v2_open_object *open_object(struct k32_v2_process *process, uint64_t handle)
{
    struct k32_v2_handle *slot = handle ? handle_slot(process, handle) : NULL;
    return slot ? slot->object : NULL;
}

static struct k32_v2_open_object *free_object(struct k32_v2_process *process)
{
    for (size_t i = 0; i < BSD32_V2_MAX_OPEN; ++i)
        if (!process->objects[i].references) return &process->objects[i];
    return NULL;
}

static void install_handle(struct k32_v2_process *process, struct k32_v2_handle *slot,
                            struct k32_v2_open_object *object)
{
    *slot = (struct k32_v2_handle){.handle = ++last_handle, .object = object};
    ++object->references;
    ++process->handle_count;
}

static void publish_open(struct k32_v2_process *process, struct k32_v2_handle *slot,
                         struct k32_v2_open_object *object, const struct user_buffer *reply)
{
    install_handle(process, slot, object);
    const struct bsd32_v2_open_reply out = {WIRE_HEADER(struct bsd32_v2_open_reply), slot->handle};
    scatter(reply, &out, sizeof(out));
}

static bool file_conflict(const struct k32_v2_process *process, const char *name, bool writing)
{
    for (size_t i = 0; i < BSD32_V2_MAX_OPEN; ++i) {
        const struct k32_v2_open_object *object = &process->objects[i];
        if (object->references && object->file_access && !object->usb_instance &&
            (writing || (object->file_access & BSD32_V2_OPEN_WRITE)) &&
            !memcmp(object->name, name, sizeof(object->name))) return true;
    }
    return false;
}

static bool journal_writable(const struct k_fat *volume)
{
    return volume->journal_version == 2 && !volume->block->read_only;
}

static uint32_t volume_flags(const struct k_fat *volume)
{
    return journal_writable(volume) ? BSD32_V2_VOLUME_DURABLE_REPLACE : BSD32_V2_VOLUME_READ_ONLY;
}

static int volume_status(const struct k_fat *volume)
{
    if (!volume->mounted) return K_EIO;
    return volume->busy ? K_EBUSY : K_OK;
}

static struct k_fat *live_usb_volume(const struct k32_v2_process *process, uint64_t *instance,
                                     bool reading)
{
    uint64_t expected = *instance;
    if (!process->usb_volume) return NULL;
    struct k_fat *volume = process->usb_volume(instance, reading);
    if (!volume || !volume->mounted || !volume->block->read_only ||
        !*instance || (expected && expected != *instance)) return NULL;
    return volume;
}

static struct k_fat *path_volume(const struct k32_v2_process *process, char drive, uint64_t *instance)
{
    return drive == USB_DRIVE ? live_usb_volume(process, instance, false) : process->volume;
}

static int resolve_volume_id(const struct k32_v2_process *process, uint64_t index, uint64_t generation,
                             struct k_fat **volume)
{
    if (index == ROOT_DRIVE) {
        *volume = process->volume;
        if (!*volume) return K_ENODEV;
        return generation == VOLUME_GENERATION ? K_OK : K_ESTALE;
    }
    if (index != USB_DRIVE) return K_ENODEV;
    uint64_t instance = 0;
    *volume = live_usb_volume(process, &instance, false);
    if (!*volume) return K_ENODEV;
    return generation == instance ? K_OK : K_ESTALE;
}

static int object_volume(const struct k32_v2_process *process, const struct k32_v2_open_object *object,
                         bool reading, struct k_fat **volume)
{
    *volume = process->volume;
    if (object->usb_instance) {
        uint64_t instance = object->usb_instance;
        *volume = live_usb_volume(process, &instance, reading);
        if (!*volume) return K_ENODEV;
    }
    return K_OK;
}

static char upper_name_byte(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

static int parse_drive(uint32_t drive, char *letter)
{
    if (drive > 127u) return K_EINVAL;
    *letter = upper_name_byte((char)drive);
    if (*letter < 'A' || *letter > 'Z') return K_EINVAL;
    return *letter == ROOT_DRIVE || *letter == USB_DRIVE ? K_OK : K_ENODEV;
}

static int copy_path(const struct k32_native *native, const struct k32_frame *f,
                     uint64_t address, uint64_t length, char path[BSD32_V2_MAX_PATH + 1],
                     bool allow_usb)
{
    if (length < 3 || length > BSD32_V2_MAX_PATH) return K_EINVAL;
    if (address > UINT32_MAX) return K_EFAULT;
    struct user_buffer input;
    int error = check_buffer(native, &input, (uint32_t)address, (size_t)length, false);
    if (error) return error;
    if (overlap((uint32_t)address, (uint32_t)length, f->ebx, f->ecx) ||
        overlap((uint32_t)address, (uint32_t)length, f->edx, f->esi)) return K_EINVAL;
    memset(path, 0, BSD32_V2_MAX_PATH + 1);
    gather(&input, path);
    for (size_t i = 0; i < length; ++i)
        if (!path[i]) return K_EINVAL;
    if (path[1] != ':' || path[2] != '\\') return K_EINVAL;
    path[0] = upper_name_byte(path[0]);
    if (path[0] != ROOT_DRIVE && !(allow_usb && path[0] == USB_DRIVE)) return K_ENODEV;
    for (char *c = path + 3; *c; ++c) *c = upper_name_byte(*c);
    return K_OK;
}

static int copy_file_path(const struct k32_native *native, const struct k32_frame *f,
                          uint64_t address, uint64_t length, char path[BSD32_V2_MAX_PATH + 1],
                          bool allow_usb)
{
    if (length == 3) return K_EINVAL;
    return copy_path(native, f, address, length, path, allow_usb);
}

static int open_file(const struct k32_native *native, const struct k32_frame *f,
                     const struct bsd32_v2_open_request *in, const struct user_buffer *reply)
{
    const uint32_t modifying = BSD32_V2_OPEN_WRITE | BSD32_V2_OPEN_CREATE |
        BSD32_V2_OPEN_TRUNCATE | BSD32_V2_OPEN_APPEND;
    if (!(in->open_flags & (BSD32_V2_OPEN_READ | BSD32_V2_OPEN_WRITE)) ||
        (in->open_flags & ~(BSD32_V2_OPEN_READ | modifying)) ||
        (in->mode && !(in->open_flags & BSD32_V2_OPEN_CREATE)) || (in->mode & ~0x27u))
        return K_EINVAL;
    char path[BSD32_V2_MAX_PATH + 1];
    int error = copy_file_path(native, f, in->path, in->path_bytes, path, true);
    if (error) return error;
    struct k32_v2_process *process = native->process;
    const uint32_t access = in->open_flags &
        (BSD32_V2_OPEN_READ | BSD32_V2_OPEN_WRITE | BSD32_V2_OPEN_APPEND);
    const bool writing = (access & BSD32_V2_OPEN_WRITE) != 0;
    const bool create = (in->open_flags & BSD32_V2_OPEN_CREATE) != 0;
    const bool truncate = (in->open_flags & BSD32_V2_OPEN_TRUNCATE) != 0;
    uint64_t instance = 0;
    struct k_fat *volume = path_volume(process, path[0], &instance);
    if (!volume) return K_ENODEV;
    if (in->open_flags & modifying) {
        if (!journal_writable(volume)) return K_EROFS;
        if ((truncate || (access & BSD32_V2_OPEN_APPEND)) && !writing) return K_EINVAL;
    }

    struct k32_v2_handle *slot = handle_slot(process, 0);
    struct k32_v2_open_object *object = free_object(process);
    if (!slot || !object || last_handle == UINT64_MAX) return V2_LIMIT;
    char *name = path + 3;
    if (!instance && file_conflict(process, name, writing)) return K_EBUSY;
    uint32_t size;
    struct k_fat_ref reference;
    error = k_fat_stat_open_ref(volume, name, &size, writing, &reference);
    if (error == K_ENOENT && create) {
        if (writing && (in->mode & 1u)) return K_EROFS;
        error = k_fat_create_prepared(volume, name, (uint8_t)in->mode, &reference);
        size = 0;
    }
    if (error) return error;
    if (writing && size > sizeof(file_stage)) return K_ERANGE;
    if (truncate && size) {
        error = k_fat_replace(volume, name, NULL, 0);
        if (error) return error;
        size = 0;
    }
    *object = (struct k32_v2_open_object){
        .usb_instance = instance, .size = size, .file_access = (uint8_t)access, .file = reference};
    memcpy(object->name, name, sizeof(object->name));
    publish_open(process, slot, object, reply);
    return K_OK;
}

static int resolve_root(const struct k32_native *native, const struct k32_frame *f,
                         uint64_t address, uint64_t length, struct k_fat **volume, uint64_t *instance)
{
    char path[BSD32_V2_MAX_PATH + 1];
    int error = copy_path(native, f, address, length, path, true);
    if (error) return error;
    *instance = 0;
    *volume = path_volume(native->process, path[0], instance);
    if (!*volume) return K_ENODEV;
    if (!path[3]) return volume_status(*volume);
    uint32_t bytes;
    error = k_fat_stat(*volume, path + 3, &bytes);
    return error ? error : V2_NOT_DIR;
}

static int open_directory(const struct k32_native *native, const struct k32_frame *f,
                           const struct bsd32_v2_dir_open_request *in, const struct user_buffer *reply)
{
    if (in->dir_flags || in->reserved) return K_EINVAL;
    struct k_fat *volume;
    uint64_t instance;
    int error = resolve_root(native, f, in->path, in->path_bytes, &volume, &instance);
    if (error) return error;
    struct k32_v2_process *process = native->process;
    struct k32_v2_handle *slot = handle_slot(process, 0);
    struct k32_v2_open_object *object = free_object(process);
    if (!slot || !object || last_handle == UINT64_MAX) return V2_LIMIT;
    *object = (struct k32_v2_open_object){.directory = true, .usb_instance = instance,
        .directory_generation = volume->directory_generation};
    publish_open(process, slot, object, reply);
    return K_OK;
}

static bool same_running_name(const char *name, const char *running)
{
    if (!running) return false;
    while (*name == upper_name_byte(*running)) {
        if (!*name) return true;
        ++name;
        ++running;
    }
    return false;
}

static bool file_name_busy(const struct k32_v2_process *process, const char *name)
{
    return same_running_name(name, process->executing_name) || file_conflict(process, name, true);
}

static int unlink_file(const struct k32_native *native, const struct k32_frame *f,
                       const struct bsd32_v2_unlink_request *in)
{
    char path[BSD32_V2_MAX_PATH + 1];
    int error = copy_file_path(native, f, in->path, in->path_bytes, path, false);
    if (error) return error;
    struct k32_v2_process *process = native->process;
    if (!process->volume) return K_ENODEV;
    if (!journal_writable(process->volume)) return K_EROFS;
    const char *name = path + 3;
    if (file_name_busy(process, name)) return K_EBUSY;
    return k_fat_unlink_prepared(process->volume, name);
}

static int rename_file(const struct k32_native *native, const struct k32_frame *f,
                       const struct bsd32_v2_rename_request *in)
{
    if (in->rename_flags || in->reserved) return K_EINVAL;
    char source[BSD32_V2_MAX_PATH + 1], target[BSD32_V2_MAX_PATH + 1];
    int error = copy_file_path(native, f, in->source, in->source_bytes, source, false);
    if (error) return error;
    error = copy_file_path(native, f, in->target, in->target_bytes, target, false);
    if (error) return error;
    struct k32_v2_process *process = native->process;
    if (!process->volume) return K_ENODEV;
    if (!journal_writable(process->volume)) return K_EROFS;
    if (file_name_busy(process, source + 3) || file_name_busy(process, target + 3)) return K_EBUSY;
    return k_fat_rename_prepared(process->volume, source + 3, target + 3);
}

static void publish_stat(const struct k_fat_info *info, uint64_t instance, const struct user_buffer *reply)
{
    const struct bsd32_v2_stat_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_stat_reply),
        .object_index = info->index + 1, .object_generation = info->generation,
        .volume_index = instance ? USB_DRIVE : ROOT_DRIVE,
        .volume_generation = instance ? instance : VOLUME_GENERATION,
        .type = BSD32_V2_FILE_TYPE_REGULAR, .attributes = info->attributes,
        .size = info->size, .allocated = info->allocated,
        .created_seconds = info->created.seconds, .created_nanoseconds = info->created.nanoseconds,
        .created_valid = info->created.valid,
        .modified_seconds = info->modified.seconds, .modified_nanoseconds = info->modified.nanoseconds,
        .modified_valid = info->modified.valid,
        .accessed_seconds = info->accessed.seconds, .accessed_nanoseconds = info->accessed.nanoseconds,
        .accessed_valid = info->accessed.valid,
        .time_resolution_ns = UINT64_C(2000000000), .stat_flags = BSD32_V2_FILE_STAT_LOCAL_TIME,
    };
    scatter(reply, &out, sizeof(out));
}

static int stat_file(const struct k32_native *native, const struct k32_frame *f,
                     const struct bsd32_v2_stat_request *in, const struct user_buffer *reply)
{
    char path[BSD32_V2_MAX_PATH + 1];
    int error = copy_file_path(native, f, in->path, in->path_bytes, path, true);
    if (error) return error;
    struct k32_v2_process *process = native->process;
    uint64_t instance = 0;
    struct k_fat *volume = path_volume(process, path[0], &instance);
    if (!volume) return K_ENODEV;
    struct k_fat_info info;
    error = k_fat_stat_info(volume, path + 3, &info);
    if (error) return error;
    publish_stat(&info, instance, reply);
    return K_OK;
}

static int stat_handle(struct k32_v2_process *process, uint64_t handle, const struct user_buffer *reply)
{
    const struct k32_v2_open_object *object = open_object(process, handle);
    if (!object) return V2_BAD_HANDLE;
    if (!object->file_access) return V2_WRONG_TYPE;
    struct k_fat *volume;
    int error = object_volume(process, object, false, &volume);
    if (error) return error;
    struct k_fat_info info;
    error = k_fat_stat_ref(volume, &object->file, &info);
    if (error) return error;
    publish_stat(&info, object->usb_instance, reply);
    return K_OK;
}

static int set_attributes(struct k32_v2_process *process, const struct bsd32_v2_attrs_set_request *in)
{
    const struct k32_v2_open_object *object = open_object(process, in->handle);
    if (!object) return V2_BAD_HANDLE;
    if (!object->file_access) return V2_WRONG_TYPE;
    struct k_fat *volume;
    int error = object_volume(process, object, false, &volume);
    return error ? error : k_fat_attrs_set_prepared(volume, &object->file, in->mask, in->value);
}

static int set_times(struct k32_v2_process *process, const struct bsd32_v2_times_set_request *in)
{
    const struct k32_v2_open_object *object = open_object(process, in->handle);
    if (!object) return V2_BAD_HANDLE;
    if (!object->file_access) return V2_WRONG_TYPE;
    if (in->reserved || in->valid_mask & ~7u ||
        in->created_valid != !!(in->valid_mask & BSD32_V2_FILE_TIME_CREATED) ||
        in->modified_valid != !!(in->valid_mask & BSD32_V2_FILE_TIME_MODIFIED) ||
        in->accessed_valid != !!(in->valid_mask & BSD32_V2_FILE_TIME_ACCESSED))
        return K_EINVAL;
    const struct k_fat_time times[] = {
        {in->created_seconds, in->created_nanoseconds, in->created_valid},
        {in->modified_seconds, in->modified_nanoseconds, in->modified_valid},
        {in->accessed_seconds, in->accessed_nanoseconds, in->accessed_valid},
    };
    struct k_fat *volume;
    int error = object_volume(process, object, false, &volume);
    return error ? error : k_fat_times_set_prepared(volume, &object->file, times);
}

static int close_handle(struct k32_v2_process *process, uint64_t handle)
{
    struct k32_v2_handle *slot = handle ? handle_slot(process, handle) : NULL;
    if (!slot) return V2_BAD_HANDLE;
    --slot->object->references;
#ifdef K32_RELEASE_MEDIA
    if (slot->object->pcm && !slot->object->references) close_pcm(process);
#endif
#ifdef K32_PROCESSES
    if (slot->object->child_handle && !slot->object->references) {
        k32_child_release(process->child);
        process->child = NULL;
    }
#endif
#if defined(K32_VBE) && defined(K32_SHELL)
    if (slot->object->restore_console && !slot->object->references && process->presented_graphics) {
        process->presented_graphics = false;
        k32_console_show_text();
    }
#endif
    *slot = (struct k32_v2_handle){0};
    --process->handle_count;
    return K_OK;
}

static int duplicate_handle(struct k32_v2_process *process, const struct bsd32_v2_handle_dup_request *in,
                            const struct user_buffer *reply)
{
    if (in->dup_flags || in->reserved) return K_EINVAL;
    struct k32_v2_open_object *object = open_object(process, in->handle);
    if (!object) return V2_BAD_HANDLE;
    struct k32_v2_handle *slot = handle_slot(process, 0);
    if (!slot || last_handle == UINT64_MAX) return V2_LIMIT;
    publish_open(process, slot, object, reply);
    return K_OK;
}

static uint32_t descriptor_flags(const struct k32_v2_handle *slot)
{
    return ((slot->object->console_access & BSD32_V2_CONSOLE_READ) ? BSD32_V2_HANDLE_NONBLOCK : 0) |
           (slot->inheritable ? BSD32_V2_HANDLE_INHERITABLE : 0);
}

static int get_handle_flags(struct k32_v2_process *process, uint64_t handle,
                            const struct user_buffer *reply)
{
    const struct k32_v2_handle *slot = handle ? handle_slot(process, handle) : NULL;
    if (!slot) return V2_BAD_HANDLE;
    const struct bsd32_v2_handle_flags_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_handle_flags_reply),
        .handle_flags = descriptor_flags(slot),
    };
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int set_handle_flags(struct k32_v2_process *process, const struct bsd32_v2_handle_set_flags_request *in)
{
    struct k32_v2_handle *slot = in->handle ? handle_slot(process, in->handle) : NULL;
    if (!slot) return V2_BAD_HANDLE;
    if (in->value & ~in->mask) return K_EINVAL;
    if (in->mask & ~(BSD32_V2_HANDLE_NONBLOCK | BSD32_V2_HANDLE_INHERITABLE))
        return V2_NOT_SUPPORTED;
    const uint32_t previous = descriptor_flags(slot);
    const uint32_t flags = (previous & ~in->mask) | in->value;
    if ((flags ^ previous) & BSD32_V2_HANDLE_NONBLOCK) return V2_NOT_SUPPORTED;
    slot->inheritable = (flags & BSD32_V2_HANDLE_INHERITABLE) != 0;
    return K_OK;
}

/* File and console transfers validate the whole user span before publishing
 * bytes or changing state. The caller has already validated both records. */
static int transfer_buffer(const struct k32_native *native, const struct k32_frame *f,
                           struct user_buffer *data, uint64_t buffer, uint32_t length, bool writable)
{
    if (buffer > UINT32_MAX) return K_EFAULT;
    int error = check_buffer(native, data, (uint32_t)buffer, length, writable);
    if (error) return error;
    if (overlap((uint32_t)buffer, length, f->ebx, f->ecx) ||
        overlap((uint32_t)buffer, length, f->edx, f->esi)) return K_EINVAL;
    return K_OK;
}

static int replace_file(const struct k32_native *native, const struct k32_frame *f,
                        const struct bsd32_v2_file_replace_request *in)
{
    if (in->length > sizeof(file_stage)) return K_ERANGE;
    if (!in->length && in->buffer) return K_EINVAL;
    char path[BSD32_V2_MAX_PATH + 1];
    int error = copy_file_path(native, f, in->path, in->path_bytes, path, false);
    if (error) return error;
    struct k32_v2_process *process = native->process;
    if (!process->volume) return K_ENODEV;
    if (!journal_writable(process->volume)) return K_EROFS;
    const char *name = path + 3;
    if (file_name_busy(process, name)) return K_EBUSY;
#ifdef K32_PROCESSES
    for (const struct k32_v2_process *parent = process->parent; parent; parent = parent->parent)
        if (parent->volume == process->volume && file_name_busy(parent, name)) return K_EBUSY;
#endif
    if (!in->length) return k_fat_replace(process->volume, name, NULL, 0);

    struct user_buffer input;
    error = transfer_buffer(native, f, &input, in->buffer, (uint32_t)in->length, false);
    if (error) return error;
    gather(&input, file_stage);
    return k_fat_replace(process->volume, name, file_stage, (size_t)in->length);
}

#ifdef K32_PROCESSES
static int copy_spawn_args(const struct k32_native *native, const struct k32_frame *f,
                           const struct bsd32_v2_spawn_request *in, const struct k32_v2_open_object *file,
                           struct k32_child *child)
{
    if (!in->argc) {
        const char prefix[] = {file->usb_instance ? USB_DRIVE : ROOT_DRIVE, ':', '\\'};
        memcpy(child->strings, prefix, sizeof(prefix));
        size_t bytes = sizeof(prefix);
        const char *name = file->name;
        while (*name) child->strings[bytes++] = (unsigned char)*name++;
        child->args[0] = (struct k32_arg){child->strings, bytes};
        child->argc = 1;
        return K_OK;
    }
    struct bsd32_v2_spawn_string args[BSD32_ARG_MAX];
    struct user_buffer buffer;
    int error = transfer_buffer(native, f, &buffer, in->argv, (uint32_t)in->argc * sizeof(args[0]), false);
    if (error) return error;
    gather(&buffer, args);
    size_t used = 0;
    for (size_t i = 0; i < in->argc; ++i) {
        const struct bsd32_v2_spawn_string *arg = &args[i];
        if (arg->header.size != sizeof(*arg) || arg->header.flags) return K_EINVAL;
        if (arg->header.version != BSD32_V2_WIRE_VERSION) return V2_BAD_VERSION;
        if (arg->bytes >= sizeof(child->strings) - used) return V2_LIMIT;
        unsigned char *dest = child->strings + used;
        if (arg->bytes) {
            error = transfer_buffer(native, f, &buffer, arg->address, (uint32_t)arg->bytes, false);
            if (error) return error;
            gather(&buffer, dest);
            for (size_t j = 0; j < arg->bytes; ++j)
                if (dest[j] < 32 || dest[j] > 126) return K_EINVAL;
        }
        child->args[i] = (struct k32_arg){dest, (size_t)arg->bytes};
        used += (size_t)arg->bytes + 1;
    }
    child->argc = (size_t)in->argc;
    return K_OK;
}

static int spawn_process(const struct k32_native *native, const struct k32_frame *f,
                         const struct bsd32_v2_spawn_request *in, const struct user_buffer *reply)
{
    struct k32_v2_process *process = native->process;
#ifdef K32_DOS16
    bool mz = in->format == BSD32_V2_FORMAT_DOS_MZ;
#else
    const bool mz = false;
#endif
    /* COMMAND -> Desktop -> one foreground application. The supervisor
     * keeps the suspended frames on its bounded kernel stack. */
    if (process->depth >= 2 || (!mz && in->format != BSD32_V2_FORMAT_ELF) ||
        in->abi_profile != (mz ? 0 : BSD32_V2_MAJOR) ||
        in->mode || in->flags || in->memory_max || in->runtime_ns || in->handles_max ||
        in->env || in->envc || in->cwd || in->cwd_bytes || in->inherit || in->inherit_count)
        return V2_NOT_SUPPORTED;
    if ((!in->argc) != (!in->argv)) return K_EINVAL;
    if (process->child || in->argc > BSD32_ARG_MAX || last_handle == UINT64_MAX) return V2_LIMIT;
    const struct k32_v2_open_object *file = open_object(process, in->image);
    if (!file) return V2_BAD_HANDLE;
    if (file->file_access != BSD32_V2_OPEN_READ) return V2_WRONG_TYPE;
    struct k32_v2_open_object *object = free_object(process);
    struct k32_v2_handle *slot = handle_slot(process, 0);
    if (!object || !slot) return V2_LIMIT;
    struct k_fat *fat;
    int error = object_volume(process, file, false, &fat);
    if (error) return error;
    struct k_fat_info info;
    error = k_fat_stat_ref(fat, &file->file, &info);
    if (error) return error;

    struct k32_child *child;
    error = k32_child_create(&child);
    if (error) return error;
    error = copy_spawn_args(native, f, in, file, child);
    if (!error) {
#ifdef K32_DOS16
        if (mz) error = k32_child_load_mz(child, fat, file);
        else
#endif
            error = k32_child_load(child, fat, file);
        if (error == K_EINVAL || (mz && (error == K_ENOSYS || error == K_ERANGE)))
            error = V2_BAD_FORMAT;
    }
    if (error) {
        k32_child_release(child);
        return error;
    }
    process->child = child;
    child->process.parent = process;
    child->process.depth = process->depth + 1;
    *object = (struct k32_v2_open_object){.child_handle = true};
    install_handle(process, slot, object);
    const struct bsd32_v2_spawn_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_spawn_reply), .handle = slot->handle,
        .process_index = 1u + child->process.depth, .process_generation = child->process.generation,
    };
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static void publish_exit(const struct k32_child *child, const struct user_buffer *reply)
{
    uint32_t kind;
    switch (child->result.reason) {
    case K32_USER_EXITED: kind = BSD32_V2_EXIT_NORMAL; break;
    case K32_USER_FAULTED: kind = BSD32_V2_EXIT_FAULT; break;
    case K32_USER_TIMED_OUT: kind = BSD32_V2_EXIT_TIMEOUT; break;
    default: __builtin_trap();
    }
    const struct bsd32_v2_process_wait_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_process_wait_reply),
        .kind = kind, .status = (int32_t)child->result.status,
    };
    scatter(reply, &out, sizeof(out));
}

static int wait_process(struct k32_v2_process *process, const struct k32_frame *f,
                         const struct bsd32_v2_join_request *in, const struct user_buffer *reply)
{
    const struct k32_v2_open_object *object = open_object(process, in->handle);
    if (!object) return V2_BAD_HANDLE;
    if (!object->child_handle) return V2_WRONG_TYPE;
    if (!process->child) return K32_VM_CORRUPT;
    if (process->child->result.reason != K32_USER_IDLE) {
        publish_exit(process->child, reply);
        return K_OK;
    }
    if (!in->deadline) return V2_AGAIN;
    if (in->deadline != UINT64_MAX) return V2_NOT_SUPPORTED;
    process->wait_reply = f->edx;
    return K_OK;
}

int k32_native_complete_wait(const struct k32_native *native)
{
    struct k32_v2_process *process = native->process;
    struct user_buffer reply;
    uint32_t address = process->wait_reply;
    process->wait_reply = 0;
    int error = check_buffer(native, &reply, address, sizeof(struct bsd32_v2_process_wait_reply), true);
    if (error == K32_VM_CORRUPT) __builtin_trap();
    if (!error) publish_exit(process->child, &reply);
    return -v2_error(error);
}

enum input_source { WAIT_CONSOLE = 1, WAIT_POINTER };

static int input_wait_state(const struct k32_native *native, const uint8_t sources[2],
                            uint64_t deadline, uint32_t *index)
{
    bool available = false;
    for (uint32_t i = 0; i < 2 && sources[i]; ++i) {
        int input = sources[i] == WAIT_CONSOLE ? native->console_input_state() :
                    k32_ps2_pointer_pending() ? 0 : K32_SERIAL_EMPTY;
        if (!input) {
            *index = i;
            return K_OK;
        }
        if (input != K32_SERIAL_DISABLED) available = true;
    }
    if (!available) return K_ENODEV;
    if (deadline && deadline != UINT64_MAX) {
        uint64_t ticks = native->ticks();
        if (ticks > UINT64_MAX / K32_NS_PER_TICK || ticks * K32_NS_PER_TICK >= deadline)
            return K_ETIMEDOUT;
    }
    return V2_AGAIN;
}

static void publish_input_ready(const struct user_buffer *reply, uint32_t index)
{
    const struct bsd32_v2_wait_many_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_wait_many_reply),
        .index = index, .events = BSD32_V2_WAIT_READABLE,
    };
    scatter(reply, &out, sizeof(out));
}

static int wait_input(const struct k32_native *native, const struct k32_frame *f,
                      const struct bsd32_v2_wait_many_request *in, const struct user_buffer *reply)
{
    struct k32_v2_process *process = native->process;
    if (!native->console_input_state || !native->ticks || !native->idle) return V2_NOT_SUPPORTED;
    if (!in->count || in->reserved) return K_EINVAL;
    struct bsd32_v2_wait_item items[2];
    if (in->count > sizeof(items) / sizeof(*items)) return V2_LIMIT;
    struct user_buffer records;
    int error = transfer_buffer(native, f, &records, in->items, in->count * sizeof(*items), false);
    if (error) return error;
    gather(&records, items);
    uint8_t sources[2] = {0};
    for (size_t i = 0; i < in->count; ++i) {
        const struct bsd32_v2_wait_item *item = &items[i];
        if (item->header.size != sizeof(*item) || item->header.flags || item->reserved ||
            item->events != BSD32_V2_WAIT_READABLE) return K_EINVAL;
        if (item->header.version != BSD32_V2_WIRE_VERSION) return V2_BAD_VERSION;
        const struct k32_v2_open_object *object = open_object(process, item->handle);
        if (!object) return V2_BAD_HANDLE;
        if (object->pointer) sources[i] = WAIT_POINTER;
        else if (object->console_access & BSD32_V2_CONSOLE_READ) sources[i] = WAIT_CONSOLE;
        else return V2_WRONG_TYPE;
    }
    if (sources[0] == sources[1]) return K_EINVAL;

    uint32_t index;
    error = input_wait_state(native, sources, in->deadline, &index);
    if (!error) publish_input_ready(reply, index);
    if (error != V2_AGAIN || !in->deadline) return error;
    memcpy(process->input_sources, sources, sizeof(sources));
    process->input_deadline = in->deadline;
    process->input_wait_reply = f->edx;
    return K_OK;
}

int k32_native_complete_input_wait(const struct k32_native *native)
{
    struct k32_v2_process *process = native->process;
    uint64_t deadline = process->input_deadline;
    uint32_t address = process->input_wait_reply;
    process->input_deadline = 0;
    process->input_wait_reply = 0;
    int error;
    uint32_t index;
    /* The foreground frame is on the supervisor stack. Each idle wake
     * returns with IF clear, so readiness cannot race an input read. */
    while ((error = input_wait_state(native, process->input_sources, deadline, &index)) == V2_AGAIN)
        native->idle();
    if (!error) {
        struct user_buffer reply;
        error = check_buffer(native, &reply, address, sizeof(struct bsd32_v2_wait_many_reply), true);
        if (error == K32_VM_CORRUPT) __builtin_trap();
        if (!error) publish_input_ready(&reply, index);
    }
    return -v2_error(error);
}
#endif

static uint64_t process_index(const struct k32_v2_process *process)
{
#ifdef K32_PROCESSES
    return 1u + process->depth;
#else
    (void)process;
    return 1;
#endif
}

static int system_version(const struct k32_native *native, const struct k32_frame *f,
                          const struct bsd32_v2_system_version_request *in, const struct user_buffer *reply)
{
    static const char build[] = K32_SYSTEM_BUILD, version[] = K32_SYSTEM_VERSION;
    _Static_assert(sizeof(build) + sizeof(version) - 2 <= BSD32_V2_MAX_SYSTEM_VERSION_BYTES, "version output limit");
    const struct bsd32_v2_system_version_reply out = {
        WIRE_HEADER(struct bsd32_v2_system_version_reply), sizeof(build) - 1, sizeof(version) - 1};
    uint32_t build_bytes = in->build_capacity >= out.build_required ? (uint32_t)out.build_required : 0;
    uint32_t version_bytes = in->version_capacity >= out.version_required ? (uint32_t)out.version_required : 0;
    struct user_buffer build_data = {0}, version_data = {0};
    int error = K_OK;
    if (build_bytes) error = transfer_buffer(native, f, &build_data, in->build, build_bytes, true);
    if (!error && version_bytes)
        error = transfer_buffer(native, f, &version_data, in->version, version_bytes, true);
    if (error) return error;
    if (overlap((uint32_t)in->build, build_bytes, (uint32_t)in->version, version_bytes)) return K_EINVAL;
    scatter(&build_data, build, build_bytes);
    scatter(&version_data, version, version_bytes);
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int get_startup(const struct k32_native *native, const struct k32_frame *f,
                       const struct bsd32_v2_startup_get_request *in, const struct user_buffer *reply)
{
    const struct k32_v2_process *process = native->process;
    const size_t argc = process->argc;
    struct bsd32_v2_startup_block block = {
        .abi_major = BSD32_V2_MAJOR, .drive = process->startup_on_usb ? USB_DRIVE : ROOT_DRIVE,
        .process_index = process_index(process), .process_generation = process->generation,
        .argc = argc, .argv_offset = argc ? sizeof(block) : 0,
        .cwd_bytes = sizeof(root_path),
    };
    size_t cursor = sizeof(block) + argc * sizeof(struct bsd32_v2_startup_string);
    for (size_t i = 0; i < argc; ++i) cursor += process->argv[i].length;
    block.cwd_offset = cursor;
    const size_t bytes = (cursor + sizeof(root_path) + 7u) & ~(size_t)7u;
    block.header = (struct bsd32_v2_header){bytes, BSD32_V2_WIRE_VERSION, 0};
    if (in->capacity >= bytes) {
        struct user_buffer output;
        int error = transfer_buffer(native, f, &output, in->buffer, (uint32_t)bytes, true);
        if (error) return error;
        memset(startup_stage, 0, bytes);
        memcpy(startup_stage, &block, sizeof(block));
        cursor = sizeof(block) + argc * sizeof(struct bsd32_v2_startup_string);
        for (size_t i = 0; i < argc; ++i) {
            const struct k32_arg *arg = &process->argv[i];
            const struct bsd32_v2_startup_string item = {
                WIRE_HEADER(struct bsd32_v2_startup_string), cursor, arg->length};
            memcpy(startup_stage + sizeof(block) + i * sizeof(item), &item, sizeof(item));
            if (arg->length) memcpy(startup_stage + cursor, arg->bytes, arg->length);
            cursor += arg->length;
        }
        memcpy(startup_stage + cursor, root_path, sizeof(root_path));
        startup_stage[cursor] = (unsigned char)block.drive;
        scatter(&output, startup_stage, bytes);
    }
    const struct bsd32_v2_startup_get_reply out = {
        WIRE_HEADER(struct bsd32_v2_startup_get_reply), bytes};
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static bool prepare_log_text(unsigned char *bytes, size_t size)
{
    for (size_t i = 0; i < size;) {
        uint32_t codepoint = bytes[i++];
        if (!codepoint) return false;
        if (codepoint < 0x80) {
            if (codepoint < 0x20 || codepoint == 0x7f) bytes[i - 1] = '?';
            continue;
        }
        if (codepoint < 0xc2 || codepoint > 0xf4) return false;
        unsigned following = codepoint < 0xe0 ? 1 : codepoint < 0xf0 ? 2 : 3;
        static const uint32_t minimum[] = {0, 0x80, 0x800, 0x10000};
        codepoint &= 0x7fu >> (following + 1);
        if (following > size - i) return false;
        for (unsigned j = 0; j < following; ++j) {
            unsigned byte = bytes[i++];
            if ((byte & 0xc0u) != 0x80u) return false;
            codepoint = (codepoint << 6) | (byte & 0x3fu);
        }
        if (codepoint < minimum[following] || codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff)) return false;
    }
    return true;
}

static int log_write(const struct k32_native *native, const struct k32_frame *f,
                     const struct bsd32_v2_log_write_request *in, const struct user_buffer *reply)
{
    static const char *const tags[] = {
        [BSD32_V2_LOG_DEBUG] = "[Native32 DEBUG] ", [BSD32_V2_LOG_INFO] = "[Native32 INFO] ",
        [BSD32_V2_LOG_WARN] = "[Native32 WARN] ", [BSD32_V2_LOG_ERROR] = "[Native32 ERROR] ",
    };
    if (in->reserved || in->level >= sizeof(tags) / sizeof(tags[0])) return K_EINVAL;
    if (in->text_bytes > BSD32_V2_MAX_LOG_BYTES) return K_ERANGE;
    if (!native->diagnostic_write) return V2_NOT_SUPPORTED;
    if (in->text_bytes) {
        struct user_buffer text;
        int error = transfer_buffer(native, f, &text, in->text, (uint32_t)in->text_bytes, false);
        if (error) return error;
        gather(&text, read_buffer);
        if (!prepare_log_text(read_buffer, (size_t)in->text_bytes)) return K_EINVAL;
        const char *tag = tags[in->level];
        native->diagnostic_write(tag, strlen(tag));
        native->diagnostic_write((const char *)read_buffer, (size_t)in->text_bytes);
        native->diagnostic_write("\n", 1);
    }
    const struct bsd32_v2_log_write_reply out = {
        WIRE_HEADER(struct bsd32_v2_log_write_reply), in->text_bytes};
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int record_buffer(const struct k32_native *native, const struct k32_frame *f,
                         struct user_buffer *data, uint64_t address, uint64_t capacity, uint32_t stride)
{
    if (stride & 7u || address & 7u) return K_EINVAL;
    if (capacity > K_PAGE_SIZE / stride) return K_ERANGE;
    return transfer_buffer(native, f, data, address, (uint32_t)capacity * stride, true);
}

#ifdef K32_PROCESSES
static int open_pointer(struct k32_v2_process *process, const struct bsd32_v2_input_open_request *in,
                        const struct user_buffer *reply)
{
    if (in->device_class != BSD32_V2_INPUT_POINTER || in->flags) return V2_NOT_SUPPORTED;
    for (size_t i = 0; i < BSD32_V2_MAX_OPEN; ++i)
        if (process->objects[i].references && process->objects[i].pointer) return K_EBUSY;
    struct k32_v2_open_object *object = free_object(process);
    struct k32_v2_handle *slot = handle_slot(process, 0);
    if (!object || !slot || last_handle == UINT64_MAX) return V2_LIMIT;
    if (!k32_ps2_pointer_open()) return K_ENODEV;

    *object = (struct k32_v2_open_object){.pointer = true};
    publish_open(process, slot, object, reply);
    return K_OK;
}

static int read_pointer(const struct k32_native *native, const struct k32_frame *f,
                        const struct bsd32_v2_input_read_request *in, const struct user_buffer *reply)
{
    const struct k32_v2_open_object *object = open_object(native->process, in->handle);
    if (!object) return V2_BAD_HANDLE;
    if (!object->pointer) return V2_WRONG_TYPE;
    if (in->record_version != BSD32_V2_WIRE_VERSION) return V2_BAD_VERSION;
    if (in->deadline) return V2_NOT_SUPPORTED;
    if (!in->capacity || in->stride != sizeof(struct bsd32_v2_pointer_event)) return K_EINVAL;
    if (in->capacity > BSD32_V2_INPUT_MAX_EVENTS) return V2_LIMIT;
    struct user_buffer data;
    int error = record_buffer(native, f, &data, in->records, in->capacity, in->stride);
    if (error) return error;

    struct bsd32_v2_pointer_event events[BSD32_V2_INPUT_MAX_EVENTS];
    struct bsd32_v2_input_read_reply out = {.header = WIRE_HEADER(struct bsd32_v2_input_read_reply)};
    for (size_t i = 0; i < in->capacity; ++i) {
        struct k32_ps2_pointer_event event;
        bool lost;
        if (!k32_ps2_pointer_read(&event, &lost)) break;
        events[i] = (struct bsd32_v2_pointer_event){
            .header = WIRE_HEADER(struct bsd32_v2_pointer_event),
            .delta_x = event.dx, .delta_y = event.dy, .buttons = event.buttons,
        };
        ++out.count;
        out.overflow |= lost;
    }
    if (!out.count) return V2_AGAIN;
    scatter(&data, events, (size_t)out.count * sizeof(*events));
    scatter(reply, &out, sizeof(out));
    return K_OK;
}
#endif

static int next_directory(const struct k32_native *native, const struct k32_frame *f,
                           const struct bsd32_v2_dir_next_request *in, const struct user_buffer *reply)
{
    struct k32_v2_process *process = native->process;
    struct k32_v2_open_object *object = open_object(process, in->handle);
    if (!object) return V2_BAD_HANDLE;
    if (!object->directory) return V2_WRONG_TYPE;
    if (in->record_version != BSD32_V2_WIRE_VERSION) return V2_BAD_VERSION;
    const uint32_t stride = in->stride;
    uint32_t capacity = 0;
    struct user_buffer data = {0};
    if (in->capacity && stride >= sizeof(struct bsd32_v2_dir_entry)) {
        int error = record_buffer(native, f, &data, in->records, in->capacity, stride);
        if (error) return error;
        capacity = (uint32_t)in->capacity;
    }

    struct k_fat *volume;
    int error = object_volume(process, object, false, &volume);
    if (error) return error;
    struct bsd32_v2_dir_next_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_dir_next_reply),
        .generation = object->directory_generation,
        .required_stride = sizeof(struct bsd32_v2_dir_entry),
    };
    uint32_t cursor = (uint32_t)object->position, next = cursor;
    uint32_t count = 0;
    while (true) {
        struct k_fat_dirent entry;
        error = k_fat_dir_next(volume, out.generation, 0, &next, K_FAT_DIR_NATIVE, &entry);
        if (error == K_ENOENT) {out.end = 1; break;}
        if (error) return error;
        if (count == capacity) break;
        struct bsd32_v2_dir_entry wire = {
            .header = WIRE_HEADER(struct bsd32_v2_dir_entry),
            .object_index = entry.reference.slot + 1u,
            .object_generation = (uint64_t)entry.reference.generation + 1u,
            .type = BSD32_V2_FILE_TYPE_REGULAR, .attributes = entry.attributes,
            .size = entry.size, .name_offset = offsetof(struct bsd32_v2_dir_entry, name),
            .name_bytes = entry.name_bytes,
        };
        memcpy(wire.name, entry.name, entry.name_bytes);
        unsigned char *destination = read_buffer + count++ * stride;
        memcpy(destination, &wire, sizeof(wire));
        memset(destination + sizeof(wire), 0, stride - sizeof(wire));
        cursor = next;
    }
    object->position = out.end && capacity ? next : cursor;
    out.count = count;
    scatter(&data, read_buffer, count * stride);
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int get_cwd(const struct k32_native *native, const struct k32_frame *f,
                   const struct bsd32_v2_cwd_get_request *in, const struct user_buffer *reply)
{
    if (in->reserved) return K_EINVAL;
    struct k32_v2_process *process = native->process;
    uint64_t instance = in->drive ? 0 : process->cwd_usb_instance;
    char drive = instance ? USB_DRIVE : ROOT_DRIVE;
    int error = in->drive ? parse_drive(in->drive, &drive) : K_OK;
    if (error) return error;
    struct k_fat *volume = path_volume(process, drive, &instance);
    if (!volume) return K_ENODEV;
    error = volume_status(volume);
    if (error) return error;
    const struct bsd32_v2_cwd_get_reply out = {WIRE_HEADER(struct bsd32_v2_cwd_get_reply), sizeof(root_path)};
    if (in->path_capacity >= out.required) {
        struct user_buffer path;
        error = transfer_buffer(native, f, &path, in->path, (uint32_t)out.required, true);
        if (error) return error;
        const char absolute[] = {drive, ':', '\\'};
        scatter(&path, absolute, out.required);
    }
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int set_cwd(const struct k32_native *native, const struct k32_frame *f,
                   const struct bsd32_v2_cwd_set_request *in)
{
    struct k_fat *volume;
    uint64_t instance;
    int error = resolve_root(native, f, in->path, in->path_bytes, &volume, &instance);
    if (!error) native->process->cwd_usb_instance = instance;
    return error;
}

static int set_drive(struct k32_v2_process *process, const struct bsd32_v2_drive_set_request *in)
{
    if (in->reserved) return K_EINVAL;
    char drive;
    int error = parse_drive(in->drive, &drive);
    if (error) return error;
    uint64_t instance = 0;
    struct k_fat *volume = path_volume(process, drive, &instance);
    if (!volume) return K_ENODEV;
    error = volume_status(volume);
    if (!error) process->cwd_usb_instance = instance;
    return error;
}

static int list_volumes(const struct k32_native *native, const struct k32_frame *f,
                        const struct bsd32_v2_volume_list_request *in, const struct user_buffer *reply)
{
    if (in->record_version != BSD32_V2_WIRE_VERSION) return V2_BAD_VERSION;
    struct user_buffer data = {0};
    uint64_t capacity = 0;
    if (in->capacity && in->stride >= sizeof(struct bsd32_v2_volume_entry)) {
        int error = record_buffer(native, f, &data, in->records, in->capacity, in->stride);
        if (error) return error;
        capacity = in->capacity;
    }
    const struct k32_v2_process *process = native->process;
    uint64_t instance = 0;
    const struct k_fat *usb = live_usb_volume(process, &instance, false);
    const bool has_sata = process->volume != NULL;
    struct bsd32_v2_volume_list_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_volume_list_reply), .required = has_sata + (usb != NULL),
    };
    while (out.count < capacity && out.count < out.required) {
        const bool use_usb = !has_sata || out.count != 0;
        const struct k_fat *volume = use_usb ? usb : process->volume;
        const char drive = use_usb ? USB_DRIVE : ROOT_DRIVE;
        const uint64_t generation = use_usb ? instance : VOLUME_GENERATION;
        const struct bsd32_v2_volume_entry entry = {
            .header = WIRE_HEADER(struct bsd32_v2_volume_entry),
            .volume_index = drive, .volume_generation = generation,
            .drive = drive, .fs_kind = BSD32_V2_FS_FAT16, .generation = generation,
            .state = volume->mounted ? BSD32_V2_VOLUME_MOUNTED : BSD32_V2_VOLUME_QUARANTINED,
            .volume_flags = volume_flags(volume),
        };
        unsigned char *destination = read_buffer + (size_t)out.count++ * in->stride;
        memcpy(destination, &entry, sizeof(entry));
        memset(destination + sizeof(entry), 0, in->stride - sizeof(entry));
    }
    scatter(&data, read_buffer, (size_t)out.count * in->stride);
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int get_volume_info(const struct k32_native *native, const struct k32_frame *f,
                            const struct bsd32_v2_volume_info_request *in, const struct user_buffer *reply)
{
    struct k_fat *volume;
    int error = resolve_volume_id(native->process, in->volume_index, in->volume_generation, &volume);
    if (error) return error;
    struct k_fat_volume_info info;
    error = k_fat_volume_info(volume, &info);
    if (error) return error;
    if (info.label_bytes && in->label_capacity >= info.label_bytes) {
        struct user_buffer label;
        error = transfer_buffer(native, f, &label, in->label, info.label_bytes, true);
        if (error) return error;
        scatter(&label, info.label, info.label_bytes);
    }
    const struct bsd32_v2_volume_info_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_volume_info_reply),
        .volume_index = in->volume_index, .volume_generation = in->volume_generation,
        .block_size = 512, .total_bytes = info.total_bytes, .free_bytes = info.free_bytes,
        .max_file_size = info.data_bytes, .max_name_bytes = BSD32_V2_MAX_PATH - 3,
        .time_resolution_ns = UINT64_C(2000000000), .fs_kind = BSD32_V2_FS_FAT16,
        .feature_bits = volume_flags(volume), .max_replace_bytes = journal_writable(volume) ? K_FAT_REPLACE_MAX : 0,
        .label_required = info.label_bytes,
    };
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static void read_console(const struct k32_native *native, const struct user_buffer *output,
                         size_t length, struct bsd32_v2_read_reply *out)
{
    size_t received = 0;
    while (received < length) {
        int byte = native->read_console();
        if (byte == K32_SERIAL_EMPTY) break;
        if (byte == K32_SERIAL_DISABLED) {
            out->error = BSD32_V2_ERROR_NO_DEVICE;
            break;
        }
        if (byte < 0 || byte > UINT8_MAX) {
            out->error = BSD32_V2_ERROR_IO;
            break;
        }
        read_buffer[received++] = (unsigned char)byte;
    }
#if defined(K32_VBE) && defined(K32_SHELL)
    if (received && !native->process->presented_graphics) k32_console_show_text();
#endif
    if (!received && !out->error) out->error = BSD32_V2_ERROR_AGAIN;
    scatter(output, read_buffer, received);
    out->transferred = received;
}

static int read_handle(const struct k32_native *native, const struct k32_frame *f,
                       uint64_t handle, uint64_t buffer, uint64_t length, const uint64_t *at,
                       const struct user_buffer *reply)
{
    struct k32_v2_process *process = native->process;
    struct k32_v2_open_object *object = open_object(process, handle);
    if (!object) return V2_BAD_HANDLE;
    if (object->console_access) {
        if (at) return V2_NOT_SEEKABLE;
        if (!(object->console_access & BSD32_V2_CONSOLE_READ)) return V2_WRONG_TYPE;
    } else if (!(object->file_access & BSD32_V2_OPEN_READ)) return V2_WRONG_TYPE;
    if (length > BSD32_V2_MAX_READ) return K_ERANGE;
    if (buffer > UINT32_MAX) return K_EFAULT;
    struct bsd32_v2_read_reply out = {.header = WIRE_HEADER(struct bsd32_v2_read_reply)};
    struct user_buffer data;
    if (length) {
        int error = transfer_buffer(native, f, &data, buffer, (uint32_t)length, true);
        if (error) return error;
        if (object->console_access) {
            read_console(native, &data, (size_t)length, &out);
            scatter(reply, &out, sizeof(out));
            return K_OK;
        }
    }
    struct k_fat *volume;
    uint64_t position = at ? *at : object->position;
    int error = object_volume(process, object, length && position < object->size, &volume);
    if (error) return error;
    if (length) {
        error = volume_status(volume);
        if (error) return error;
        if (position >= object->size) {
            out.io_flags = BSD32_V2_IO_EOF;
        } else {
            uint32_t offset = (uint32_t)position; /* Strictly within the FAT16 file. */
            size_t used = 0;
            error = k_fat_read(volume, object->name, offset, read_buffer, (size_t)length, &used);
            if (used > length || used > object->size - offset || error > 0) __builtin_trap();
            scatter(&data, read_buffer, used);
            if (!at) object->position += used;
            out.transferred = used;
            out.error = v2_error(error);
        }
    }
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int seek_file(struct k32_v2_process *process, const struct bsd32_v2_seek_request *in,
                     const struct user_buffer *reply)
{
    if (in->reserved || in->whence > BSD32_V2_SEEK_END) return K_EINVAL;
    struct k32_v2_open_object *object = open_object(process, in->handle);
    if (!object) return V2_BAD_HANDLE;
    if (!object->file_access) return V2_NOT_SEEKABLE;
    struct k_fat *volume;
    int error = object_volume(process, object, false, &volume);
    if (!error) error = volume_status(volume);
    if (error) return error;
    uint64_t base = 0;
    if (in->whence == BSD32_V2_SEEK_CURRENT) base = object->position;
    else if (in->whence == BSD32_V2_SEEK_END) base = object->size;

    uint64_t position;
    if (in->offset < 0) {
        /* Unsigned subtraction represents the magnitude of INT64_MIN, too. */
        uint64_t magnitude = 0 - (uint64_t)in->offset;
        if (magnitude > base) return K_ERANGE;
        position = base - magnitude;
    } else {
        uint64_t increment = (uint64_t)in->offset;
        if (increment > UINT64_MAX - base) return V2_OVERFLOW;
        position = base + increment;
    }

    object->position = position;
    const struct bsd32_v2_seek_reply out = {WIRE_HEADER(struct bsd32_v2_seek_reply), position};
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int open_console(const struct k32_native *native, const struct bsd32_v2_console_open_request *in,
                        const struct user_buffer *reply)
{
    const uint32_t access = in->open_flags;
    if (in->reserved || !access || (access & ~(BSD32_V2_CONSOLE_READ | BSD32_V2_CONSOLE_WRITE)))
        return K_EINVAL;
    const bool reading = (access & BSD32_V2_CONSOLE_READ) != 0;
    if (in->index != BSD32_V2_CONSOLE_INDEX || in->generation != BSD32_V2_CONSOLE_GENERATION ||
        ((access & BSD32_V2_CONSOLE_WRITE) && !native->write) ||
        (reading && (!native->read_console || !native->reset_console_input))) return K_ENODEV;
    struct k32_v2_process *process = native->process;
    struct k32_v2_handle *slot = handle_slot(process, 0);
    struct k32_v2_open_object *object = free_object(process);
    if (!slot || !object || last_handle == UINT64_MAX) return V2_LIMIT;
    if (reading && !process->owns_console_input) {
        if (!native->reset_console_input()) return K_ENODEV;
        process->owns_console_input = true;
    }
    *object = (struct k32_v2_open_object){.console_access = (uint8_t)access};
    publish_open(process, slot, object, reply);
    return K_OK;
}

#ifdef K32_VBE
_Static_assert(BSD32_V2_DISPLAY_MAX_PRESENT_BYTES <= sizeof(read_buffer), "display staging capacity");

static int list_displays(const struct k32_native *native, const struct user_buffer *reply)
{
    struct bsd32_v2_display_list_reply out = {.header = WIRE_HEADER(struct bsd32_v2_display_list_reply)};
    if (native->framebuffer) {
        out.count = 1;
        out.index = BSD32_V2_DISPLAY_INDEX;
        out.generation = BSD32_V2_DISPLAY_GENERATION;
    }
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int open_display(const struct k32_native *native, const struct bsd32_v2_display_open_request *in,
                        const struct user_buffer *reply)
{
#ifdef K32_SHELL
    if ((in->open_flags & ~BSD32_V2_DISPLAY_RESTORE_CONSOLE) || in->reserved) return K_EINVAL;
#else
    if (in->open_flags || in->reserved) return K_EINVAL;
#endif
    if (!native->framebuffer || in->index != BSD32_V2_DISPLAY_INDEX) return K_ENODEV;
    if (in->generation != BSD32_V2_DISPLAY_GENERATION) return K_ESTALE;
    struct k32_v2_process *process = native->process;
    struct k32_v2_handle *slot = handle_slot(process, 0);
    struct k32_v2_open_object *object = free_object(process);
    if (!slot || !object || last_handle == UINT64_MAX) return V2_LIMIT;
    *object = (struct k32_v2_open_object){
        .display = true, .restore_console = (in->open_flags & BSD32_V2_DISPLAY_RESTORE_CONSOLE) != 0,
    };
    publish_open(process, slot, object, reply);
    return K_OK;
}

static int display_handle(const struct k32_native *native, uint64_t handle)
{
    const struct k32_v2_open_object *object = open_object(native->process, handle);
    if (!object) return V2_BAD_HANDLE;
    if (!object->display) return V2_WRONG_TYPE;
    return native->framebuffer ? K_OK : K_ENODEV;
}

static int get_display_info(const struct k32_native *native, const struct bsd32_v2_display_info_request *in,
                            const struct user_buffer *reply)
{
    int error = display_handle(native, in->handle);
    if (error) return error;
    const struct k_framebuffer *fb = native->framebuffer;
    const struct bsd32_v2_display_info_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_display_info_reply),
        .index = BSD32_V2_DISPLAY_INDEX, .generation = BSD32_V2_DISPLAY_GENERATION,
        .width = (uint32_t)fb->width, .height = (uint32_t)fb->height,
        .pitch = fb->pitch, .format = BSD32_V2_DISPLAY_FORMAT_XRGB8888,
    };
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int present_display(const struct k32_native *native, const struct k32_frame *f,
                           const struct bsd32_v2_display_present_request *in)
{
    if (in->reserved) return K_EINVAL;
    int error = display_handle(native, in->handle);
    if (error) return error;
    const struct k_framebuffer *fb = native->framebuffer;
    if (!k_framebuffer_rect_valid(fb, in->x, in->y, in->width, in->height, in->source_pitch,
                                  in->length, BSD32_V2_DISPLAY_MAX_PRESENT_BYTES)) return K_ERANGE;
    struct user_buffer source;
    error = transfer_buffer(native, f, &source, in->buffer, (uint32_t)in->length, false);
    if (error) return error;
    gather(&source, read_buffer);
#ifdef K32_SHELL
    native->process->presented_graphics = true;
    k32_console_show_graphics();
#endif
    k_framebuffer_blit(fb, in->x, in->y, in->width, in->height, read_buffer, in->source_pitch);
    return K_OK;
}

#endif

#if defined(K32_VBE) || defined(K32_PROCESSES)
static int get_clock(const struct k32_native *native, const struct bsd32_v2_clock_get_request *in,
                     const struct user_buffer *reply)
{
    if (in->reserved) return K_EINVAL;
    if (in->clock_id != BSD32_V2_CLOCK_MONOTONIC || !native->ticks) return V2_NOT_SUPPORTED;
    const uint64_t ticks = native->ticks();
    uint64_t seconds = 0;
    uint32_t remainder = 0;
    /* Long division in base 65536 keeps the i386 kernel independent of libgcc. */
    for (unsigned bits = 64; bits;) {
        bits -= 16;
        uint32_t part = (remainder << 16) | (uint16_t)(ticks >> bits);
        seconds = (seconds << 16) | (part / K_TIMER_HZ);
        remainder = part % K_TIMER_HZ;
    }
    const struct bsd32_v2_clock_get_reply out = {
        .header = WIRE_HEADER(struct bsd32_v2_clock_get_reply), .seconds = (int64_t)seconds,
        .nanoseconds = remainder * K32_NS_PER_TICK,
    };
    scatter(reply, &out, sizeof(out));
    return K_OK;
}
#endif

static int stage_prefix(struct k_fat *volume, const struct k32_v2_open_object *object, size_t length)
{
    size_t used = 0;
    int error = k_fat_read(volume, object->name, 0, file_stage, length, &used);
    return error ? error : (used == length ? K_OK : K_EIO);
}

static int write_file(struct k_fat *volume, struct k32_v2_open_object *object,
                      const struct user_buffer *data, size_t length, const uint64_t *at,
                      struct bsd32_v2_read_reply *out)
{
    int error = volume_status(volume);
    if (error) return error;
    if (!journal_writable(volume)) return K_EROFS;
    if (!length) return K_OK;
    uint64_t offset = object->position;
    if (at) offset = *at;
    else if (object->file_access & BSD32_V2_OPEN_APPEND) offset = object->size;
    if (offset > object->size || offset > sizeof(file_stage) ||
        length > sizeof(file_stage) - offset) return K_ERANGE;

    const size_t position = (size_t)offset;
    const size_t end = position + length;
    size_t size = object->size;
    if (size && (position || end < size)) error = stage_prefix(volume, object, size);
    if (!error) {
        gather(data, file_stage + position);
        if (size < end) size = end;
        error = k_fat_replace(volume, object->name, file_stage, size);
    }
    if (error) {
        out->error = v2_error(error);
        if (error == K_EUNCERTAIN) out->io_flags = BSD32_V2_IO_EFFECT_UNCERTAIN;
        return K_OK;
    }
    object->size = (uint32_t)size;
    if (!at) object->position = end;
    out->transferred = length;
    return K_OK;
}

static int write_handle(const struct k32_native *native, const struct k32_frame *f,
                        uint64_t handle, uint64_t buffer, uint64_t capacity, const uint64_t *at,
                        const struct user_buffer *reply)
{
    struct k32_v2_process *process = native->process;
    struct k32_v2_open_object *object = open_object(process, handle);
    if (!object) return V2_BAD_HANDLE;
    if (object->console_access) {
        if (at) return V2_NOT_SEEKABLE;
        if (!(object->console_access & BSD32_V2_CONSOLE_WRITE)) return V2_WRONG_TYPE;
#ifdef K32_RELEASE_MEDIA
    } else if (object->pcm) {
        if (at) return V2_NOT_SEEKABLE;
#endif
    } else {
        if (!object->file_access) return V2_WRONG_TYPE;
        if (!(object->file_access & BSD32_V2_OPEN_WRITE)) return K_EROFS;
    }
    if (capacity > BSD32_V2_MAX_WRITE) return K_ERANGE;
    const size_t length = (size_t)capacity;
    struct user_buffer data = {0};
    if (length) {
        int error = transfer_buffer(native, f, &data, buffer, (uint32_t)length, false);
        if (error) return error;
    }
    struct bsd32_v2_read_reply out = {.header = WIRE_HEADER(struct bsd32_v2_read_reply)};
    if (object->console_access) {
        emit_console(native, &data);
        out.transferred = length;
#ifdef K32_RELEASE_MEDIA
    } else if (object->pcm) {
        if (length) {
            gather(&data, read_buffer);
            int error = k32_ac97_write(read_buffer, length);
            if (error) return error == K_EBUSY ? V2_AGAIN : error;
        }
        out.transferred = length;
#endif
    } else {
        int error = write_file(process->volume, object, &data, length, at, &out);
        if (error) return error;
    }
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int flush_volume(struct k_fat *volume)
{
    if (!volume->mounted) return K_EIO;
    if (!volume->block->flush) return V2_NOT_SUPPORTED;
    return k_fat_flush(volume);
}

static int flush_file(struct k32_v2_process *process, const struct bsd32_v2_flush_request *in)
{
    if (in->flush_flags || in->reserved) return K_EINVAL;
    const struct k32_v2_open_object *object = open_object(process, in->handle);
    if (!object) return V2_BAD_HANDLE;
#ifdef K32_RELEASE_MEDIA
    if (object->pcm) {
        int error = k32_ac97_drain();
        return error == K_EBUSY ? V2_AGAIN : error;
    }
#endif
    if (!object->file_access) return V2_WRONG_TYPE;
    struct k_fat *volume;
    int error = object_volume(process, object, false, &volume);
    return error ? error : flush_volume(volume);
}

static int resize_file(struct k32_v2_process *process, const struct bsd32_v2_resize_request *in)
{
    struct k32_v2_open_object *object = open_object(process, in->handle);
    if (!object) return V2_BAD_HANDLE;
    if (!object->file_access) return V2_WRONG_TYPE;
    if (!(object->file_access & BSD32_V2_OPEN_WRITE)) return K_EROFS;
    if (in->bytes > sizeof(file_stage)) return K_ERANGE;
    struct k_fat *volume = process->volume;
    int error = volume_status(volume);
    if (error) return error;
    if (!journal_writable(volume)) return K_EROFS;
    const size_t length = (size_t)in->bytes;
    if (length == object->size) return K_OK;

    size_t keep = length < object->size ? length : object->size;
    if (keep) {
        error = stage_prefix(volume, object, keep);
        if (error) return error;
    }
    memset(file_stage + keep, 0, length - keep);
    error = k_fat_replace(volume, object->name, length ? file_stage : NULL, length);
    if (!error) object->size = (uint32_t)length;
    return error;
}

enum { MEM_PAGES = BSD32_V2_MAX_MEM_BYTES / K_PAGE_SIZE };
#define MEM_BASE (K32_ELF_GUARD - BSD32_V2_MAX_MEM_BYTES)
_Static_assert(MEM_BASE >= K32_ELF_BASE, "private memory lies in the ELF window");
_Static_assert(MEM_PAGES <= 64 && BSD32_V2_MAX_MEM_BYTES % K_PAGE_SIZE == 0, "heap bitmap");

static uint64_t occupied_memory(const struct k32_v2_process *process)
{
    const struct k_image *image = process->image;
    uint64_t used = 0;
    for (size_t i = 0; i < image->page_count; ++i) {
        uint64_t va = image->pages[i].virtual_address;
        if (va >= MEM_BASE && va < K32_ELF_GUARD)
            used |= k_vm_page_mask((va - MEM_BASE) / K_PAGE_SIZE, 1);
    }
    for (size_t i = 0; i < BSD32_V2_MAX_OPEN; ++i) {
        const struct k32_v2_region *region = &process->regions[i];
        if (region->handle) used |= k_vm_page_mask((region->address - MEM_BASE) / K_PAGE_SIZE, region->pages);
    }
    return used;
}

static int memory_size(uint64_t bytes, size_t *pages)
{
    if (!bytes) return K_EINVAL;
    if (bytes > UINT64_MAX - (K_PAGE_SIZE - 1)) return V2_OVERFLOW;
    if (bytes > BSD32_V2_MAX_MEM_BYTES) return V2_LIMIT;
    *pages = ((uint32_t)bytes + K_PAGE_SIZE - 1) / K_PAGE_SIZE;
    return K_OK;
}

static int memory_backend(const struct k32_native *native)
{
    const struct k32_v2_process *process = native->process;
    const struct k_image *image = process->image;
    if (!image || !process->loader) return K_ENOSYS;
    if (image != native->image || !native->vm->pmm || image->page_count > K_IMAGE_MAX_PAGES ||
        native->vm->elf_pages != image->page_count) return K32_VM_CORRUPT;
    return K_OK;
}

#ifdef K32_RELEASE_MEDIA
_Static_assert(BSD32_V2_MAX_BULK_BYTES == K32_BULK_PAGES * K_PAGE_SIZE, "bulk ABI limit");

static int open_pcm(struct k32_v2_process *process, const struct bsd32_v2_pcm_open_request *in,
                     const struct user_buffer *reply)
{
    if (in->rate != BSD32_V2_PCM_RATE || in->channels != BSD32_V2_PCM_CHANNELS)
        return V2_NOT_SUPPORTED;
    if (pcm_owner) return K_EBUSY;
    struct k32_v2_handle *slot = handle_slot(process, 0);
    struct k32_v2_open_object *object = free_object(process);
    if (!slot || !object || last_handle == UINT64_MAX) return V2_LIMIT;
    int error = k32_ac97_open();
    if (error) return error;
    pcm_owner = process;
    *object = (struct k32_v2_open_object){.pcm = true};
    publish_open(process, slot, object, reply);
    return K_OK;
}

static int allocate_bulk(const struct k32_native *native, uint64_t bytes, const struct user_buffer *reply)
{
    if (!bytes) return K_EINVAL;
    if (bytes > BSD32_V2_MAX_BULK_BYTES) return V2_LIMIT;
    struct k32_bulk_memory *bulk = &native->process->bulk;
    if (bulk->pages) return V2_LIMIT;
    int error = memory_backend(native);
    if (!error)
        error = k32_vm_bulk_alloc(native->vm, bulk, ((uint32_t)bytes + K_PAGE_SIZE - 1) / K_PAGE_SIZE);
    if (error) return error;
    const struct bsd32_v2_mem_alloc_reply out = {
        WIRE_HEADER(struct bsd32_v2_mem_alloc_reply), K32_USER_TOP, bulk->pages * K_PAGE_SIZE};
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

void k32_native_cleanup(const struct k32_native *native)
{
    close_pcm(native->process);
    if (k32_vm_bulk_free(native->vm, &native->process->bulk)) __builtin_trap();
}
#endif

static int allocate_memory(const struct k32_native *native, const struct bsd32_v2_mem_alloc_request *in,
                           const struct user_buffer *reply)
{
    if (in->reserved) return K_EINVAL;
#ifdef K32_RELEASE_MEDIA
    if (in->memory_flags == BSD32_V2_MEM_ALLOC_BULK) return allocate_bulk(native, in->bytes, reply);
#endif
    if (in->memory_flags) return K_EINVAL;
    size_t pages;
    int error = memory_size(in->bytes, &pages);
    if (!error) error = memory_backend(native);
    if (error) return error;

    struct k32_v2_process *process = native->process;
    struct k_image *image = process->image;
    size_t slot = 0;
    while (slot < BSD32_V2_MAX_MEM_BLOCKS && process->allocations[slot].pages) ++slot;
    if (slot == BSD32_V2_MAX_MEM_BLOCKS) return V2_LIMIT;

    uint32_t address = (uint32_t)k_vm_find_range(occupied_memory(process), MEM_BASE, MEM_PAGES, pages, K_PAGE_SIZE);
    if (!address) return K_ENOMEM;
    error = k_image_map_zero(image, native->vm->pmm, process->loader, address, pages, K_VM_WRITE);
    if (image->cleanup_error) return K32_VM_CORRUPT;
    if (error) return error;

    process->allocations[slot] = (struct k32_v2_allocation){address, (uint32_t)pages};
    const struct bsd32_v2_mem_alloc_reply out = {
        WIRE_HEADER(struct bsd32_v2_mem_alloc_reply), address, pages * K_PAGE_SIZE};
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int free_memory(const struct k32_native *native, const struct k32_frame *f,
                       uint64_t address)
{
    struct k32_v2_process *process = native->process;
    struct k_image *image = process->image;
    if (!image || !process->loader) return K_ENOSYS;
    if (image != native->image) return K32_VM_CORRUPT;
#ifdef K32_RELEASE_MEDIA
    if (address == K32_USER_TOP && process->bulk.pages) {
        if (overlap(f->ebx, f->ecx, K32_USER_TOP, process->bulk.pages * K_PAGE_SIZE))
            return K_EBUSY;
        return k32_vm_bulk_free(native->vm, &process->bulk);
    }
#endif
    for (size_t i = 0; i < BSD32_V2_MAX_MEM_BLOCKS; ++i) {
        struct k32_v2_allocation *block = &process->allocations[i];
        if (!block->pages || block->address != address) continue;
        if (overlap(f->ebx, f->ecx, block->address, block->pages * K_PAGE_SIZE))
            return K_EBUSY;
        for (uint32_t j = 0; j < block->pages; ++j) {
            unsigned char *alias;
            if (k32_vm_elf_alias(native->vm, image, block->address + j * K_PAGE_SIZE, true, &alias))
                return K32_VM_CORRUPT;
        }
        if (k_image_release_range(image, native->vm->pmm, process->loader, address, block->pages))
            return K32_VM_CORRUPT;
        *block = (struct k32_v2_allocation){0};
        return K_OK;
    }
    return K_EINVAL;
}

static int reserve_virtual(const struct k32_native *native, const struct bsd32_v2_vm_reserve_request *in,
                           const struct user_buffer *reply)
{
    uint64_t alignment = in->alignment ? in->alignment : K_PAGE_SIZE;
    if (in->reserve_flags || in->reserved || alignment < K_PAGE_SIZE || (alignment & (alignment - 1)))
        return K_EINVAL;
    size_t pages;
    int error = memory_size(in->bytes, &pages);
    if (!error) error = memory_backend(native);
    if (error) return error;
    uint64_t hint = in->hint;
    if (hint && (hint < MEM_BASE || hint >= K32_ELF_GUARD || (hint & (alignment - 1))))
        return K_EINVAL;

    struct k32_v2_process *process = native->process;
    size_t slot = 0;
    while (slot < BSD32_V2_MAX_OPEN && process->regions[slot].handle) ++slot;
    if (slot == BSD32_V2_MAX_OPEN || last_handle == UINT64_MAX) return V2_LIMIT;
    uint64_t taken = occupied_memory(process);
    uint32_t address = 0;
    if (hint) {
        size_t first = (hint - MEM_BASE) / K_PAGE_SIZE;
        if (pages <= MEM_PAGES - first && !(taken & k_vm_page_mask(first, pages))) address = (uint32_t)hint;
    }
    if (!address) address = (uint32_t)k_vm_find_range(taken, MEM_BASE, MEM_PAGES, pages, alignment);
    if (!address) return K_ENOMEM;
    const uint64_t handle = ++last_handle;
    process->regions[slot] = (struct k32_v2_region){.handle = handle, .address = address, .pages = (uint32_t)pages};
    const struct bsd32_v2_vm_reserve_reply out = {
        WIRE_HEADER(struct bsd32_v2_vm_reserve_reply), handle, address, pages * K_PAGE_SIZE};
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int find_region(const struct k32_native *native, uint64_t handle, struct k32_v2_region **out)
{
    int error = memory_backend(native);
    if (error) return error;
    if (!handle) return V2_BAD_HANDLE;
    struct k32_v2_process *process = native->process;
    for (size_t i = 0; i < BSD32_V2_MAX_OPEN; ++i) {
        if (process->regions[i].handle != handle) continue;
        *out = &process->regions[i];
        return K_OK;
    }
    return open_object(process, handle) ? V2_WRONG_TYPE : V2_BAD_HANDLE;
}

struct region_span {
    struct k32_v2_region *region;
    uint32_t address, pages;
    uint64_t mask;
};

static int virtual_span(const struct k32_native *native, uint64_t handle,
                        uint64_t offset, uint64_t bytes, struct region_span *span)
{
    struct k32_v2_region *region;
    int error = find_region(native, handle, &region);
    if (error) return error;
    uint32_t size = region->pages * K_PAGE_SIZE;
    if (!bytes || (offset | bytes) % K_PAGE_SIZE || offset >= size || bytes > size - offset)
        return K_EINVAL;
    uint32_t pages = (uint32_t)bytes / K_PAGE_SIZE;
    *span = (struct region_span){region, region->address + (uint32_t)offset, pages,
                                k_vm_page_mask((size_t)offset / K_PAGE_SIZE, pages)};
    return K_OK;
}

static int update_virtual(const struct k32_native *native, const struct bsd32_v2_vm_commit_request *in,
                          bool protect)
{
    enum { read = BSD32_V2_MEM_PROT_READ, write = BSD32_V2_MEM_PROT_WRITE,
           execute = BSD32_V2_MEM_PROT_EXEC };
    if (in->reserved) return K_EINVAL;
    uint32_t flags;
    switch (in->protection) {
    case read:
        flags = 0;
        break;
    case read | write:
        flags = K_VM_WRITE;
        break;
    case read | execute:
        if (!K32_PTE_NX || !protect) return V2_NOT_SUPPORTED;
        flags = K_VM_EXEC;
        break;
    default:
        return K_EINVAL;
    }
    struct region_span span;
    int error = virtual_span(native, in->region, in->offset, in->bytes, &span);
    if (error) return error;
    struct k32_v2_process *process = native->process;
    if (protect) {
        if ((span.region->committed & span.mask) != span.mask) return K_EINVAL;
        error = k32_vm_change_access(native->vm, process->image, span.address, span.pages, flags, false);
#ifdef K32_PAE
        if (!error && flags == K_VM_EXEC) k32_hal_sync_code();
#endif
        return error == K32_VM_POLICY ? V2_POLICY : error;
    }
    if (span.region->committed & span.mask) return K_EBUSY;
    error = k_image_map_zero(process->image, native->vm->pmm, process->loader, span.address,
                            span.pages, flags);
    if (process->image->cleanup_error) return K32_VM_CORRUPT;
    if (!error) span.region->committed |= span.mask;
    return error;
}

#ifdef K32_PAE
static int publish_virtual(const struct k32_native *native, const struct k32_frame *f,
                           const struct bsd32_v2_vm_decommit_request *in)
{
    struct region_span span;
    int error = virtual_span(native, in->region, in->offset, in->bytes, &span);
    if (error) return error;
    if (!native->process->loader->code_alias_write) return V2_NOT_SUPPORTED;
    if ((span.region->committed & span.mask) != span.mask) return V2_POLICY;
    if (overlap(f->ebx, f->ecx, span.address, span.pages * K_PAGE_SIZE)) return K_EBUSY;
    error = k32_vm_change_access(native->vm, native->process->image, span.address,
                                span.pages, K_VM_EXEC, true);
    if (!error) k32_hal_sync_code();
    return error == K32_VM_POLICY ? V2_POLICY : error;
}
#endif

static int decommit_span(const struct k32_native *native, const struct k32_frame *f,
                         const struct region_span *span)
{
    struct k32_v2_region *region = span->region;
    uint64_t selected = region->committed & span->mask;
    if (!selected) return K_OK;
    if (overlap(f->ebx, f->ecx, span->address, span->pages * K_PAGE_SIZE)) return K_EBUSY;
    struct k32_v2_process *process = native->process;
    for (size_t i = 0; i < region->pages; ++i) {
        if (!(selected & k_vm_page_mask(i, 1))) continue;
        unsigned char *alias;
        if (k32_vm_elf_alias(native->vm, process->image, region->address + i * K_PAGE_SIZE, false, &alias))
            return K32_VM_CORRUPT;
    }
    for (size_t i = 0; i < region->pages; ++i) {
        if (!(selected & k_vm_page_mask(i, 1))) continue;
        if (k_image_release_range(process->image, native->vm->pmm, process->loader,
                                  region->address + i * K_PAGE_SIZE, 1))
            return K32_VM_CORRUPT;
    }
    region->committed &= ~span->mask;
    return K_OK;
}

static int decommit_virtual(const struct k32_native *native, const struct k32_frame *f,
                            const struct bsd32_v2_vm_decommit_request *in)
{
    struct region_span span;
    int error = virtual_span(native, in->region, in->offset, in->bytes, &span);
    return error ? error : decommit_span(native, f, &span);
}

static int release_virtual(const struct k32_native *native, const struct k32_frame *f, uint64_t handle)
{
    struct k32_v2_region *region;
    int error = find_region(native, handle, &region);
    if (error) return error;
    const struct region_span span = {region, region->address, region->pages, k_vm_page_mask(0, region->pages)};
    error = decommit_span(native, f, &span);
    if (!error) *region = (struct k32_v2_region){0};
    return error;
}

static int memory_region(const struct k32_v2_process *process, uint64_t address,
                         struct bsd32_v2_mem_info_reply *info)
{
#ifdef K32_RELEASE_MEDIA
    if (address >= K32_USER_TOP && address - K32_USER_TOP < process->bulk.pages * K_PAGE_SIZE) {
        info->base = K32_USER_TOP;
        info->size = info->committed = process->bulk.pages * K_PAGE_SIZE;
        info->kind = BSD32_V2_MEM_KIND_ALLOCATION;
        info->protection = BSD32_V2_MEM_PROT_READ | BSD32_V2_MEM_PROT_WRITE;
        return K_OK;
    }
#endif
    if (address < K32_ELF_BASE || address >= K32_USER_TOP) return K_EFAULT;
    for (size_t i = 0; i < BSD32_V2_MAX_MEM_BLOCKS; ++i) {
        const struct k32_v2_allocation *block = &process->allocations[i];
        uint32_t size = block->pages * K_PAGE_SIZE;
        if (address < block->address || address - block->address >= size) continue;
        info->base = block->address;
        info->size = info->committed = size;
        info->kind = BSD32_V2_MEM_KIND_ALLOCATION;
        info->protection = BSD32_V2_MEM_PROT_READ | BSD32_V2_MEM_PROT_WRITE;
        return K_OK;
    }
    uint64_t base = address & ~(uint64_t)(K_PAGE_SIZE - 1);
    uint32_t protection = 0;
    bool sealed = false;
    for (size_t i = 0; i < process->image->page_count; ++i) {
        const struct k_image_page *page = &process->image->pages[i];
        if (page->virtual_address != base) continue;
        if (!(page->flags & K_VM_USER)) return K32_VM_CORRUPT;
        protection = BSD32_V2_MEM_PROT_READ;
        if (page->flags & K_VM_WRITE) protection |= BSD32_V2_MEM_PROT_WRITE;
        if (page->flags & K_VM_EXEC) protection |= BSD32_V2_MEM_PROT_EXEC;
        sealed = page->flags & K_IMAGE_SEALED_CODE;
        break;
    }
    for (size_t i = 0; i < BSD32_V2_MAX_OPEN; ++i) {
        const struct k32_v2_region *region = &process->regions[i];
        uint32_t size = region->pages * K_PAGE_SIZE;
        if (!region->handle || address < region->address || address - region->address >= size) continue;
        bool present = region->committed & k_vm_page_mask((base - region->address) / K_PAGE_SIZE, 1);
        if (present != (protection != 0) || ((protection & BSD32_V2_MEM_PROT_EXEC) && !sealed))
            return K32_VM_CORRUPT;
        size_t pages = 0;
        for (uint64_t mask = region->committed; mask; mask &= mask - 1) ++pages;
        info->base = region->address;
        info->size = size;
        info->committed = pages * K_PAGE_SIZE;
        info->kind = BSD32_V2_MEM_KIND_REGION;
        info->protection = protection;
        return K_OK;
    }
    if (!protection) return K_ENOENT;
    info->base = base;
    info->size = info->committed = K_PAGE_SIZE;
    info->kind = base > K32_ELF_GUARD ? BSD32_V2_MEM_KIND_STACK : BSD32_V2_MEM_KIND_IMAGE;
    info->protection = protection;
    return K_OK;
}

static int get_memory_info(const struct k32_native *native, uint64_t address,
                            const struct user_buffer *reply)
{
    const struct k32_v2_process *process = native->process;
    const struct k_image *image = process->image;
    if (!image) return V2_NOT_SUPPORTED;
    if (image != native->image || image->page_count > K_IMAGE_MAX_PAGES ||
        native->vm->elf_pages != image->page_count) return K32_VM_CORRUPT;
    struct bsd32_v2_mem_info_reply out = {.header = WIRE_HEADER(struct bsd32_v2_mem_info_reply)};
    if (address) {
        int error = memory_region(process, address, &out);
        if (error) return error;
    } else {
        out.base = K32_ELF_BASE;
        out.size = K32_USER_TOP - K32_ELF_BASE;
        out.committed = image->page_count * K_PAGE_SIZE;
#ifdef K32_RELEASE_MEDIA
        if (process->bulk.pages) {
            out.size += BSD32_V2_MAX_BULK_BYTES;
            out.committed += process->bulk.pages * K_PAGE_SIZE;
        }
#endif
        out.kind = BSD32_V2_MEM_KIND_SUMMARY;
    }
    scatter(reply, &out, sizeof(out));
    return K_OK;
}

static int v2_dispatch(const struct k32_native *native, struct k32_user_run *run,
                       const struct k32_frame *f)
{
    const struct service *service = v2_service(f->eax);
    if (!service) return K_ENOSYS;
    if (f->ecx != service->request || f->esi != service->reply ||
        (!f->ecx && f->ebx) || (!f->esi && f->edx)) return K_EINVAL;
    struct user_buffer reply;
    int error;
    union {
        struct bsd32_v2_query_request query;
        struct bsd32_v2_system_version_request system_version;
        struct bsd32_v2_log_write_request log_write;
        struct bsd32_v2_exit_request exit;
        struct bsd32_v2_startup_get_request startup_get;
        struct bsd32_v2_open_request open;
        struct bsd32_v2_close_request close;
        struct bsd32_v2_read_request read;
        struct bsd32_v2_read_at_request read_at;
        struct bsd32_v2_seek_request seek;
        struct bsd32_v2_console_open_request console_open;
        struct bsd32_v2_write_request write;
        struct bsd32_v2_write_at_request write_at;
        struct bsd32_v2_flush_request flush;
        struct bsd32_v2_resize_request resize;
        struct bsd32_v2_unlink_request unlink;
        struct bsd32_v2_file_replace_request file_replace;
        struct bsd32_v2_rename_request rename;
        struct bsd32_v2_stat_request stat;
        struct bsd32_v2_handle_stat_request handle_stat;
        struct bsd32_v2_attrs_set_request attrs_set;
        struct bsd32_v2_times_set_request times_set;
        struct bsd32_v2_handle_dup_request handle_dup;
        struct bsd32_v2_handle_get_flags_request handle_get_flags;
        struct bsd32_v2_handle_set_flags_request handle_set_flags;
        struct bsd32_v2_dir_open_request dir_open;
        struct bsd32_v2_dir_next_request dir_next;
        struct bsd32_v2_cwd_get_request cwd_get;
        struct bsd32_v2_cwd_set_request cwd_set;
        struct bsd32_v2_drive_set_request drive_set;
        struct bsd32_v2_volume_list_request volume_list;
        struct bsd32_v2_volume_info_request volume_info;
        struct bsd32_v2_volume_flush_request volume_flush;
        struct bsd32_v2_mem_alloc_request mem_alloc;
        struct bsd32_v2_mem_free_request mem_free;
        struct bsd32_v2_mem_info_request mem_info;
        struct bsd32_v2_vm_reserve_request vm_reserve;
        struct bsd32_v2_vm_commit_request vm_commit;
        struct bsd32_v2_vm_decommit_request vm_decommit;
        struct bsd32_v2_vm_release_request vm_release;
#ifdef K32_RELEASE_MEDIA
        struct bsd32_v2_pcm_open_request pcm_open;
#endif
#ifdef K32_PROCESSES
        struct bsd32_v2_spawn_request spawn;
        struct bsd32_v2_join_request wait;
        struct bsd32_v2_wait_many_request wait_many;
        struct bsd32_v2_input_open_request input_open;
        struct bsd32_v2_input_read_request input_read;
#endif
#ifdef K32_VBE
        struct bsd32_v2_display_open_request display_open;
        struct bsd32_v2_display_info_request display_info;
        struct bsd32_v2_display_present_request display_present;
#endif
#if defined(K32_VBE) || defined(K32_PROCESSES)
        struct bsd32_v2_clock_get_request clock_get;
#endif
    } request;
    if (f->ecx) {
        struct user_buffer input;
        error = check_buffer(native, &input, f->ebx, f->ecx, false);
        if (error) return error;
        gather(&input, &request);
        const struct bsd32_v2_header *h = &request.query.header;
        if (h->size != f->ecx || h->flags) return K_EINVAL;
        if (h->version != BSD32_V2_WIRE_VERSION) return V2_BAD_VERSION;
    }
    if (f->esi) {
        error = check_buffer(native, &reply, f->edx, f->esi, true);
        if (error) return error;
        if (overlap(f->ebx, f->ecx, f->edx, f->esi)) return K_EINVAL;
    }
    switch (f->eax) {
    case BSD32_V2_SYS_ABI_VERSION: {
        const struct bsd32_v2_version_reply out = {
            WIRE_HEADER(struct bsd32_v2_version_reply), BSD32_V2_MAJOR, BSD32_V2_MINOR};
        scatter(&reply, &out, sizeof(out));
        return K_OK;
    }
    case BSD32_V2_SYS_SYSTEM_VERSION:
        return system_version(native, f, &request.system_version, &reply);
    case BSD32_V2_SYS_LOG_WRITE:
        return log_write(native, f, &request.log_write, &reply);
    case BSD32_V2_SYS_ABI_QUERY: {
        if (request.query.reserved) return K_EINVAL;
        const struct service *selected = v2_service(request.query.id);
        const struct bsd32_v2_query_reply out = {
            .header = WIRE_HEADER(struct bsd32_v2_query_reply),
            .supported = selected || !request.query.id,
            .record_version = selected || !request.query.id ? BSD32_V2_WIRE_VERSION : 0,
            .request_bytes = selected ? selected->request : 0,
            .reply_bytes = selected ? selected->reply : 0,
            .max_buffer = selected ? selected->max_buffer : (!request.query.id ? BSD32_V2_MAX_READ : 0),
            .max_open_handles = selected || !request.query.id ? BSD32_V2_MAX_OPEN : 0,
        };
        scatter(&reply, &out, sizeof(out));
        return K_OK;
    }
    case BSD32_V2_SYS_OPEN:
        return open_file(native, f, &request.open, &reply);
    case BSD32_V2_SYS_CLOSE:
        return close_handle(native->process, request.close.handle);
    case BSD32_V2_SYS_READ:
        return read_handle(native, f, request.read.handle, request.read.buffer, request.read.length,
                           NULL, &reply);
    case BSD32_V2_SYS_READ_AT:
        return read_handle(native, f, request.read_at.handle, request.read_at.buffer,
                           request.read_at.length, &request.read_at.offset, &reply);
    case BSD32_V2_SYS_SEEK:
        return seek_file(native->process, &request.seek, &reply);
    case BSD32_V2_SYS_CONSOLE_OPEN:
        return open_console(native, &request.console_open, &reply);
#ifdef K32_RELEASE_MEDIA
    case BSD32_V2_SYS_PCM_OPEN:
        return open_pcm(native->process, &request.pcm_open, &reply);
#endif
#ifdef K32_VBE
    case BSD32_V2_SYS_DISPLAY_LIST:
        return list_displays(native, &reply);
    case BSD32_V2_SYS_DISPLAY_OPEN:
        return open_display(native, &request.display_open, &reply);
    case BSD32_V2_SYS_DISPLAY_INFO:
        return get_display_info(native, &request.display_info, &reply);
    case BSD32_V2_SYS_DISPLAY_PRESENT:
        return present_display(native, f, &request.display_present);
#endif
#if defined(K32_VBE) || defined(K32_PROCESSES)
    case BSD32_V2_SYS_CLOCK_GET:
        return get_clock(native, &request.clock_get, &reply);
#endif
    case BSD32_V2_SYS_WRITE:
        return write_handle(native, f, request.write.handle, request.write.buffer, request.write.length,
                            NULL, &reply);
    case BSD32_V2_SYS_WRITE_AT:
        return write_handle(native, f, request.write_at.handle, request.write_at.buffer,
                            request.write_at.length, &request.write_at.offset, &reply);
    case BSD32_V2_SYS_FLUSH:
        return flush_file(native->process, &request.flush);
    case BSD32_V2_SYS_RESIZE:
        return resize_file(native->process, &request.resize);
    case BSD32_V2_SYS_UNLINK:
        return unlink_file(native, f, &request.unlink);
    case BSD32_V2_SYS_FILE_REPLACE:
        return replace_file(native, f, &request.file_replace);
    case BSD32_V2_SYS_RENAME:
        return rename_file(native, f, &request.rename);
    case BSD32_V2_SYS_STAT:
        return stat_file(native, f, &request.stat, &reply);
    case BSD32_V2_SYS_HANDLE_STAT:
        return stat_handle(native->process, request.handle_stat.handle, &reply);
    case BSD32_V2_SYS_ATTRS_SET:
        return set_attributes(native->process, &request.attrs_set);
    case BSD32_V2_SYS_TIMES_SET:
        return set_times(native->process, &request.times_set);
    case BSD32_V2_SYS_HANDLE_DUP:
        return duplicate_handle(native->process, &request.handle_dup, &reply);
    case BSD32_V2_SYS_HANDLE_GET_FLAGS:
        return get_handle_flags(native->process, request.handle_get_flags.handle, &reply);
    case BSD32_V2_SYS_HANDLE_SET_FLAGS:
        return set_handle_flags(native->process, &request.handle_set_flags);
    case BSD32_V2_SYS_DIR_OPEN:
        return open_directory(native, f, &request.dir_open, &reply);
    case BSD32_V2_SYS_DIR_NEXT:
        return next_directory(native, f, &request.dir_next, &reply);
    case BSD32_V2_SYS_CWD_GET:
        return get_cwd(native, f, &request.cwd_get, &reply);
    case BSD32_V2_SYS_CWD_SET:
        return set_cwd(native, f, &request.cwd_set);
    case BSD32_V2_SYS_DRIVE_GET: {
        const struct bsd32_v2_drive_get_reply out = {
            .header = WIRE_HEADER(struct bsd32_v2_drive_get_reply),
            .drive = native->process->cwd_usb_instance ? USB_DRIVE : ROOT_DRIVE,
        };
        scatter(&reply, &out, sizeof(out));
        return K_OK;
    }
    case BSD32_V2_SYS_DRIVE_SET:
        return set_drive(native->process, &request.drive_set);
    case BSD32_V2_SYS_VOLUME_LIST:
        return list_volumes(native, f, &request.volume_list, &reply);
    case BSD32_V2_SYS_VOLUME_INFO:
        return get_volume_info(native, f, &request.volume_info, &reply);
    case BSD32_V2_SYS_VOLUME_FLUSH: {
        struct k_fat *volume;
        error = resolve_volume_id(native->process, request.volume_flush.volume_index,
                                  request.volume_flush.volume_generation, &volume);
        return error ? error : flush_volume(volume);
    }
    case BSD32_V2_SYS_MEM_ALLOC:
        return allocate_memory(native, &request.mem_alloc, &reply);
    case BSD32_V2_SYS_MEM_FREE:
        return free_memory(native, f, request.mem_free.address);
    case BSD32_V2_SYS_MEM_INFO:
        return get_memory_info(native, request.mem_info.address, &reply);
    case BSD32_V2_SYS_VM_RESERVE:
        return reserve_virtual(native, &request.vm_reserve, &reply);
    case BSD32_V2_SYS_VM_COMMIT:
    case BSD32_V2_SYS_VM_PROTECT:
        return update_virtual(native, &request.vm_commit, f->eax == BSD32_V2_SYS_VM_PROTECT);
    case BSD32_V2_SYS_VM_DECOMMIT:
        return decommit_virtual(native, f, &request.vm_decommit);
    case BSD32_V2_SYS_VM_RELEASE:
        return release_virtual(native, f, request.vm_release.region);
#ifdef K32_PAE
    case BSD32_V2_SYS_JIT_PUBLISH:
        return publish_virtual(native, f, &request.vm_decommit);
#endif
#ifdef K32_PROCESSES
    case BSD32_V2_SYS_PROCESS_SPAWN:
        return spawn_process(native, f, &request.spawn, &reply);
    case BSD32_V2_SYS_PROCESS_WAIT:
        return wait_process(native->process, f, &request.wait, &reply);
    case BSD32_V2_SYS_WAIT_MANY:
        return wait_input(native, f, &request.wait_many, &reply);
    case BSD32_V2_SYS_INPUT_OPEN:
        return open_pointer(native->process, &request.input_open, &reply);
    case BSD32_V2_SYS_INPUT_READ:
        return read_pointer(native, f, &request.input_read, &reply);
#endif
    case BSD32_V2_SYS_PROCESS_EXIT:
        if (request.exit.reserved) return K_EINVAL;
        run->status = request.exit.status;
        run->reason = K32_USER_EXITED;
        return K_OK;
    case BSD32_V2_SYS_PROCESS_ID: {
        const struct bsd32_v2_process_id_reply out = {
            WIRE_HEADER(struct bsd32_v2_process_id_reply), process_index(native->process), native->process->generation};
        scatter(&reply, &out, sizeof(out));
        return K_OK;
    }
    case BSD32_V2_SYS_STARTUP_GET:
        return get_startup(native, f, &request.startup_get, &reply);
    default:
        __builtin_trap();
    }
}
#endif

int k32_native_call(const struct k32_native *native, struct k32_user_run *run, struct k32_frame *frame)
{
    if (!native->image || run->reason != K32_USER_RUNNING ||
        frame->vector != BSD32_GATE || !k32_is_user_frame(frame)) return 0;

#ifdef K32_DISK
    if (native->image->syscall_abi == BSD32_V2_MAJOR) {
        if (!native->process) return 0;
        int result = v2_dispatch(native, run, frame);
        if (result == K32_VM_CORRUPT) return 0;
        frame->eax = (uint32_t)-v2_error(result);
#ifdef K32_PROCESSES
        if (!result && (native->process->wait_reply || native->process->input_wait_reply)) return 2;
#endif
        return run->reason == K32_USER_EXITED ? 2 : 1;
    }
#endif
    int result = K_OK;
    switch (frame->eax) {
    case BSD32_SYS_ABI_VERSION: {
        const unsigned char version[4] = {BSD32_VERSION, 0, 0, 0};
        result = copy_to_user(native, frame->ebx, version, sizeof(version));
        break;
    }
    case BSD32_SYS_WRITE:
        if (frame->ebx != BSD32_CONSOLE) result = K_EINVAL;
        else if (frame->edx > BSD32_WRITE_MAX) result = K_ERANGE;
        else if (frame->edx) {
            struct user_buffer data;
            result = check_buffer(native, &data, frame->ecx, frame->edx, false);
            if (!result) {
                emit_console(native, &data);
                frame->eax = frame->edx;
                return 1;
            }
        }
        break;
    case BSD32_SYS_PROCESS_EXIT:
        run->status = frame->ebx;
        run->reason = K32_USER_EXITED;
        return 2;
    default:
        result = K_ENOSYS;
    }
    if (result == K32_VM_CORRUPT) return 0;
    frame->eax = (uint32_t)result;
    return 1;
}
