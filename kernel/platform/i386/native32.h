/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_NATIVE32_H
#define K32_NATIVE32_H
#include "vm32.h"
#include <bsd/abi32.h>

#ifdef K32_DISK
#include <bsd/native32_startup.h>
#include <bsd/storage.h>
#include "bsd32-v2-wire.h"
struct k32_v2_open_object {
    uint64_t position;
    uint64_t usb_instance;
    uint32_t size;
    uint8_t console_access, file_access, references;
    bool directory;
#ifdef K32_PROCESSES
    bool child_handle, pointer;
#endif
#ifdef K32_VBE
    bool display, restore_console;
#endif
#ifdef K32_RELEASE_MEDIA
    bool pcm;
#endif
    union {
        struct k_fat_ref file;
        uint64_t directory_generation;
    };
    char name[BSD32_V2_MAX_PATH - 3 + 1];
};
struct k32_v2_handle {
    uint64_t handle;
    struct k32_v2_open_object *object;
    bool inheritable;
};
struct k32_v2_allocation {
    uint32_t address;
    uint32_t pages;
};
struct k32_v2_region {
    uint64_t handle, committed;
    uint32_t address, pages;
};
struct k32_v2_process {
    uint32_t handle_count;
    struct k_fat *volume;
    struct k_fat *(*usb_volume)(uint64_t *instance, bool prepare_read);
    uint64_t cwd_usb_instance;
    bool startup_on_usb;
    struct k32_v2_handle handles[BSD32_V2_MAX_OPEN];
    struct k32_v2_open_object objects[BSD32_V2_MAX_OPEN];
    bool owns_console_input;
#if defined(K32_VBE) && defined(K32_SHELL)
    bool presented_graphics;
#endif
    struct k_image *image;
    const struct k_hal *loader;
    const char *executing_name;
    struct k32_v2_allocation allocations[BSD32_V2_MAX_MEM_BLOCKS];
    struct k32_v2_region regions[BSD32_V2_MAX_OPEN];
#ifdef K32_RELEASE_MEDIA
    struct k32_bulk_memory bulk;
#endif
    uint64_t generation;
    const struct k32_arg *argv;
    size_t argc;
#ifdef K32_PROCESSES
    struct k32_child *child;
    const struct k32_v2_process *parent;
    uint8_t depth;
    uint32_t wait_reply;
    uint32_t input_wait_reply;
    uint64_t input_deadline;
    uint8_t input_sources[2];
#endif
};
#endif

struct k32_native {
    const struct k32_vm *vm;
    const struct k_image *image;
    void (*write)(const char *, size_t);
#ifdef K32_DISK
    struct k32_v2_process *process;
    int (*read_console)(void);
    bool (*reset_console_input)(void);
    void (*diagnostic_write)(const char *, size_t);
#ifdef K32_VBE
    const struct k_framebuffer *framebuffer;
#endif
#if defined(K32_VBE) || defined(K32_PROCESSES)
    uint64_t (*ticks)(void);
#endif
#ifdef K32_PROCESSES
    int (*console_input_state)(void);
    void (*idle)(void);
#endif
#endif
};

/* 0 is a fatal trap, 1 resumes with IRET and 2 resumes the kernel. */
int k32_native_call(const struct k32_native *native, struct k32_user_run *run,
                    struct k32_frame *frame);
#ifdef K32_RELEASE_MEDIA
void k32_native_cleanup(const struct k32_native *native);
#endif
#ifdef K32_PROCESSES
int k32_native_complete_wait(const struct k32_native *native);
int k32_native_complete_input_wait(const struct k32_native *native);
#endif
const struct k32_vm *k32_hal_elf_vm(void);
#endif
