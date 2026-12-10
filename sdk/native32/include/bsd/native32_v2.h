/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_V2_H
#define BSD_NATIVE32_V2_H
#include <bsd/abi32.h>
#include "bsd32-v2-wire.h"

#define BSD32_V2_HEADER(type) {sizeof(type), BSD32_V2_WIRE_VERSION, 0}

static inline int32_t bsd32_v2_call(uint32_t number, const void *request, uint32_t request_bytes,
                                   void *reply, uint32_t reply_bytes)
{
    __asm__ volatile("int %1" : "+a"(number)
                     : "i"(BSD32_GATE), "b"(request), "c"(request_bytes),
                       "d"(reply), "S"(reply_bytes) : "memory", "cc");
    return (int32_t)number;
}

static inline int32_t bsd32_v2_query(uint32_t id, struct bsd32_v2_query_reply *out)
{
    const struct bsd32_v2_query_request in = {BSD32_V2_HEADER(struct bsd32_v2_query_request), id, 0};
    return bsd32_v2_call(BSD32_V2_SYS_ABI_QUERY, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_wait_many(const struct bsd32_v2_wait_item *items, uint32_t count,
                                       uint64_t deadline, struct bsd32_v2_wait_many_reply *out)
{
    const struct bsd32_v2_wait_many_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_wait_many_request), (uintptr_t)items, deadline, count, 0};
    return bsd32_v2_call(BSD32_V2_SYS_WAIT_MANY, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_open(const char *path, uint32_t length, uint32_t flags, uint32_t mode,
                                   struct bsd32_v2_open_reply *out)
{
    const struct bsd32_v2_open_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_open_request), (uintptr_t)path, length, flags, mode};
    return bsd32_v2_call(BSD32_V2_SYS_OPEN, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_read(uint64_t handle, void *buffer, uint32_t length,
                                   struct bsd32_v2_read_reply *out)
{
    const struct bsd32_v2_read_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_read_request), handle, (uintptr_t)buffer, length};
    return bsd32_v2_call(BSD32_V2_SYS_READ, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_seek(uint64_t handle, int64_t offset, uint32_t whence,
                                   struct bsd32_v2_seek_reply *out)
{
    const struct bsd32_v2_seek_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_seek_request), handle, offset, whence, 0};
    return bsd32_v2_call(BSD32_V2_SYS_SEEK, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_read_at(uint64_t handle, void *buffer, uint32_t length, uint64_t offset,
                                      struct bsd32_v2_read_reply *out)
{
    const struct bsd32_v2_read_at_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_read_at_request), handle, (uintptr_t)buffer, length, offset};
    return bsd32_v2_call(BSD32_V2_SYS_READ_AT, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_console_open_access(uint32_t flags, struct bsd32_v2_open_reply *out)
{
    const struct bsd32_v2_console_open_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_console_open_request),
        BSD32_V2_CONSOLE_INDEX, BSD32_V2_CONSOLE_GENERATION, flags, 0};
    return bsd32_v2_call(BSD32_V2_SYS_CONSOLE_OPEN, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_console_open(struct bsd32_v2_open_reply *out)
{
    return bsd32_v2_console_open_access(BSD32_V2_CONSOLE_WRITE, out);
}

static inline int32_t bsd32_v2_write(uint64_t handle, const void *buffer, uint32_t length,
                                    struct bsd32_v2_read_reply *out)
{
    const struct bsd32_v2_write_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_write_request), handle, (uintptr_t)buffer, length};
    return bsd32_v2_call(BSD32_V2_SYS_WRITE, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_write_at(uint64_t handle, const void *buffer, uint32_t length,
                                       uint64_t offset, struct bsd32_v2_read_reply *out)
{
    const struct bsd32_v2_write_at_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_write_at_request), handle, (uintptr_t)buffer, length, offset};
    return bsd32_v2_call(BSD32_V2_SYS_WRITE_AT, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_flush(uint64_t handle)
{
    const struct bsd32_v2_flush_request in = {BSD32_V2_HEADER(struct bsd32_v2_flush_request), handle, 0, 0};
    return bsd32_v2_call(BSD32_V2_SYS_FLUSH, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_resize(uint64_t handle, uint64_t bytes)
{
    const struct bsd32_v2_resize_request in = {BSD32_V2_HEADER(struct bsd32_v2_resize_request), handle, bytes};
    return bsd32_v2_call(BSD32_V2_SYS_RESIZE, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_file_replace(const char *path, uint32_t path_bytes,
                                           const void *data, uint32_t length)
{
    const struct bsd32_v2_file_replace_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_file_replace_request),
        (uintptr_t)path, path_bytes, (uintptr_t)data, length};
    return bsd32_v2_call(BSD32_V2_SYS_FILE_REPLACE, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_unlink(const char *path, uint32_t length)
{
    const struct bsd32_v2_unlink_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_unlink_request), (uintptr_t)path, length};
    return bsd32_v2_call(BSD32_V2_SYS_UNLINK, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_rename(const char *source, uint32_t length,
                                     const char *target, uint32_t target_length, uint32_t flags)
{
    const struct bsd32_v2_rename_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_rename_request), (uintptr_t)source, length,
        (uintptr_t)target, target_length, flags, 0};
    return bsd32_v2_call(BSD32_V2_SYS_RENAME, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_stat(const char *path, uint32_t length, struct bsd32_v2_stat_reply *out)
{
    const struct bsd32_v2_stat_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_stat_request), (uintptr_t)path, length};
    return bsd32_v2_call(BSD32_V2_SYS_STAT, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_handle_stat(uint64_t handle, struct bsd32_v2_stat_reply *out)
{
    const struct bsd32_v2_handle_stat_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_handle_stat_request), handle};
    return bsd32_v2_call(BSD32_V2_SYS_HANDLE_STAT, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_attrs_set(uint64_t handle, uint32_t mask, uint32_t value)
{
    const struct bsd32_v2_attrs_set_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_attrs_set_request), handle, mask, value};
    return bsd32_v2_call(BSD32_V2_SYS_ATTRS_SET, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_times_set(const struct bsd32_v2_times_set_request *in)
{
    return bsd32_v2_call(BSD32_V2_SYS_TIMES_SET, in, sizeof(*in), 0, 0);
}

static inline int32_t bsd32_v2_handle_dup(uint64_t handle, uint32_t flags, struct bsd32_v2_open_reply *out)
{
    const struct bsd32_v2_handle_dup_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_handle_dup_request), handle, flags, 0};
    return bsd32_v2_call(BSD32_V2_SYS_HANDLE_DUP, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_handle_get_flags(uint64_t handle, struct bsd32_v2_handle_flags_reply *out)
{
    const struct bsd32_v2_handle_get_flags_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_handle_get_flags_request), handle};
    return bsd32_v2_call(BSD32_V2_SYS_HANDLE_GET_FLAGS, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_handle_set_flags(uint64_t handle, uint32_t mask, uint32_t value)
{
    const struct bsd32_v2_handle_set_flags_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_handle_set_flags_request), handle, mask, value};
    return bsd32_v2_call(BSD32_V2_SYS_HANDLE_SET_FLAGS, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_dir_open(const char *path, uint64_t bytes, uint32_t flags,
                                         struct bsd32_v2_open_reply *out)
{
    const struct bsd32_v2_dir_open_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_dir_open_request), (uintptr_t)path, bytes, flags, 0};
    return bsd32_v2_call(BSD32_V2_SYS_DIR_OPEN, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_dir_next(uint64_t iterator, void *records, uint64_t capacity, uint32_t stride,
                                         struct bsd32_v2_dir_next_reply *out)
{
    const struct bsd32_v2_dir_next_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_dir_next_request), iterator, (uintptr_t)records,
        capacity, stride, BSD32_V2_WIRE_VERSION};
    return bsd32_v2_call(BSD32_V2_SYS_DIR_NEXT, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_cwd_get(uint32_t drive, char *path, uint64_t capacity,
                                      struct bsd32_v2_cwd_get_reply *out)
{
    const struct bsd32_v2_cwd_get_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_cwd_get_request), drive, 0, (uintptr_t)path, capacity};
    return bsd32_v2_call(BSD32_V2_SYS_CWD_GET, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_cwd_set(const char *path, uint64_t bytes)
{
    const struct bsd32_v2_cwd_set_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_cwd_set_request), (uintptr_t)path, bytes};
    return bsd32_v2_call(BSD32_V2_SYS_CWD_SET, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_drive_get(struct bsd32_v2_drive_get_reply *out)
{
    return bsd32_v2_call(BSD32_V2_SYS_DRIVE_GET, 0, 0, out, sizeof(*out));
}

static inline int32_t bsd32_v2_drive_set(uint32_t drive)
{
    const struct bsd32_v2_drive_set_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_drive_set_request), drive, 0};
    return bsd32_v2_call(BSD32_V2_SYS_DRIVE_SET, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_volume_list(void *records, uint64_t capacity, uint32_t stride,
                                             struct bsd32_v2_volume_list_reply *out)
{
    const struct bsd32_v2_volume_list_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_volume_list_request), (uintptr_t)records,
        capacity, stride, BSD32_V2_WIRE_VERSION};
    return bsd32_v2_call(BSD32_V2_SYS_VOLUME_LIST, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_volume_info(uint64_t index, uint64_t generation, char *label,
                                            uint64_t label_capacity, struct bsd32_v2_volume_info_reply *out)
{
    const struct bsd32_v2_volume_info_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_volume_info_request), index, generation,
        (uintptr_t)label, label_capacity};
    return bsd32_v2_call(BSD32_V2_SYS_VOLUME_INFO, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_volume_flush(uint64_t index, uint64_t generation)
{
    const struct bsd32_v2_volume_flush_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_volume_flush_request), index, generation};
    return bsd32_v2_call(BSD32_V2_SYS_VOLUME_FLUSH, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_system_version(char *build, uint64_t build_capacity,
                                               char *version, uint64_t version_capacity,
                                               struct bsd32_v2_system_version_reply *out)
{
    const struct bsd32_v2_system_version_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_system_version_request), (uintptr_t)build, build_capacity,
        (uintptr_t)version, version_capacity};
    return bsd32_v2_call(BSD32_V2_SYS_SYSTEM_VERSION, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_process_id(struct bsd32_v2_process_id_reply *out)
{
    return bsd32_v2_call(BSD32_V2_SYS_PROCESS_ID, 0, 0, out, sizeof(*out));
}

static inline int32_t bsd32_v2_startup_get(void *buffer, uint64_t capacity,
                                            struct bsd32_v2_startup_get_reply *out)
{
    const struct bsd32_v2_startup_get_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_startup_get_request), (uintptr_t)buffer, capacity};
    return bsd32_v2_call(BSD32_V2_SYS_STARTUP_GET, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_log_write(uint32_t level, const char *text, uint64_t bytes,
                                          struct bsd32_v2_log_write_reply *out)
{
    const struct bsd32_v2_log_write_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_log_write_request), level, 0, (uintptr_t)text, bytes};
    return bsd32_v2_call(BSD32_V2_SYS_LOG_WRITE, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_mem_info(uint64_t address, struct bsd32_v2_mem_info_reply *out)
{
    const struct bsd32_v2_mem_info_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_mem_info_request), address};
    return bsd32_v2_call(BSD32_V2_SYS_MEM_INFO, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_close(uint64_t handle)
{
    const struct bsd32_v2_close_request in = {BSD32_V2_HEADER(struct bsd32_v2_close_request), handle};
    return bsd32_v2_call(BSD32_V2_SYS_CLOSE, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_mem_alloc(uint64_t bytes, struct bsd32_v2_mem_alloc_reply *out)
{
    const struct bsd32_v2_mem_alloc_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_mem_alloc_request), bytes, 0, 0};
    return bsd32_v2_call(BSD32_V2_SYS_MEM_ALLOC, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_mem_alloc_bulk(uint64_t bytes, struct bsd32_v2_mem_alloc_reply *out)
{
    const struct bsd32_v2_mem_alloc_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_mem_alloc_request), bytes, BSD32_V2_MEM_ALLOC_BULK, 0};
    return bsd32_v2_call(BSD32_V2_SYS_MEM_ALLOC, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_mem_free(uint64_t address)
{
    const struct bsd32_v2_mem_free_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_mem_free_request), address};
    return bsd32_v2_call(BSD32_V2_SYS_MEM_FREE, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_vm_reserve(uint64_t hint, uint64_t bytes, uint64_t alignment,
                                         struct bsd32_v2_vm_reserve_reply *out)
{
    const struct bsd32_v2_vm_reserve_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_vm_reserve_request), hint, bytes, alignment, 0, 0};
    return bsd32_v2_call(BSD32_V2_SYS_VM_RESERVE, &in, sizeof(in), out, sizeof(*out));
}

static inline int32_t bsd32_v2_vm_commit(uint64_t region, uint64_t offset, uint64_t bytes, uint32_t protection)
{
    const struct bsd32_v2_vm_commit_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_vm_commit_request), region, offset, bytes, protection, 0};
    return bsd32_v2_call(BSD32_V2_SYS_VM_COMMIT, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_vm_protect(uint64_t region, uint64_t offset, uint64_t bytes, uint32_t protection)
{
    const struct bsd32_v2_vm_commit_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_vm_commit_request), region, offset, bytes, protection, 0};
    return bsd32_v2_call(BSD32_V2_SYS_VM_PROTECT, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_vm_decommit(uint64_t region, uint64_t offset, uint64_t bytes)
{
    const struct bsd32_v2_vm_decommit_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_vm_decommit_request), region, offset, bytes};
    return bsd32_v2_call(BSD32_V2_SYS_VM_DECOMMIT, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_vm_release(uint64_t region)
{
    const struct bsd32_v2_vm_release_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_vm_release_request), region};
    return bsd32_v2_call(BSD32_V2_SYS_VM_RELEASE, &in, sizeof(in), 0, 0);
}

static inline int32_t bsd32_v2_jit_publish(uint64_t region, uint64_t offset, uint64_t bytes)
{
    const struct bsd32_v2_vm_decommit_request in = {
        BSD32_V2_HEADER(struct bsd32_v2_vm_decommit_request), region, offset, bytes};
    return bsd32_v2_call(BSD32_V2_SYS_JIT_PUBLISH, &in, sizeof(in), 0, 0);
}

_Noreturn void bsd32_v2_exit(uint32_t status);
#endif
