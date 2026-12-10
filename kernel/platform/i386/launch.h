/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_LAUNCH_H
#define K32_LAUNCH_H
#include <bsd/elf_launch.h>
#include <bsd/native32_startup.h>
#include <bsd/storage.h>
#include "native32.h"
#include "elftrust.h"

/* Native32 VIDEO includes the portable AV1 decoder. Both the image page
 * budget and the DOS COM/MZ-specific limits are enforced separately. */
#define K32_FILE_LIMIT (512u * 1024u)
enum k32_startup_mode { K32_LEGACY, K32_STARTUP_V1 };
struct k32_launch_request {
    const char *path;
    enum k32_startup_mode mode;
    const struct k32_arg *args;
    size_t argc;
    uint32_t budget;
};
struct k32_launch_result {
    enum k32_user_reason reason;
    uint32_t status, vector, error, eip, cr2, cs, delivered;
    struct k_elf_link_error link;
};
/* One foreground caller on one CPU with IF clear and the PIT armed.
   Returns a preparation error or zero with a completed result. */
int k32_launch(const struct k32_launch_request *,struct k32_launch_result *);
#ifdef K32_RELEASE_MEDIA
int k32_launch_boot(const struct k32_launch_request *, struct k_block *,
                    struct k32_launch_result *);
#endif
int k32_elftrust_add_all(char drive, size_t *count, char failed[BSD_DOS_PATH_CAPACITY]);
int k32_elftrust_digest(const char *path, uint8_t digest[K_SHA256_BYTES]);
#ifdef K32_DOS16
int k32_stage_com(struct k_pmm *, const struct k_hal *, struct k_fat *, const char *name,
                  struct k_elf_file *);
void k32_release_com(struct k_pmm *, const struct k_elf_file *);
int k32_launch_com(const char *path, const char *tail, size_t tail_size, struct k32_launch_result *);
#endif
/* Initialize the launcher and mount B:. A missing disk reports K_ENODEV. */
int k32_volume_init(struct k_pmm *,const struct k_hal *,struct k_block *);
int k32_volume_replace(struct k_block *);
/* Install once during boot with IF clear, ahead of arming the PIT. */
bool k32_user_install_gdt(void);
bool k32_user_active(void);
int k32_run_loaded(const struct k32_native *,uint32_t,uint32_t,struct k32_launch_result *);
#ifdef K32_PROCESSES
#ifdef K32_DOS16
#include "dos_mz.h"
#endif
struct k32_child {
    struct k32_elf_space space;
    struct k_image image;
    struct k32_v2_process process;
    struct k32_launch_result result;
    struct k32_arg args[BSD32_ARG_MAX];
    unsigned char strings[BSD32_ARG_BYTES_MAX];
    char name[13];
    uint64_t physical;
    uint32_t stack;
    size_t argc;
#ifdef K32_DOS16
    struct k_elf_file dos_file;
    struct k32_mz_image dos_image;
#endif
};
int k32_child_create(struct k32_child **out);
int k32_child_load(struct k32_child *child, struct k_fat *fat, const struct k32_v2_open_object *file);
#ifdef K32_DOS16
int k32_child_load_mz(struct k32_child *child, struct k_fat *fat, const struct k32_v2_open_object *file);
#endif
void k32_child_run(struct k32_child *child);
void k32_child_release(struct k32_child *child);
#endif
int k32_disk_acceptance(struct k_pmm *,const struct k_hal *);
void k32_write_bytes(const char *,size_t);
#ifdef K32_SHELL
int k32_volume_list(uint32_t,char[13],uint32_t *);
int k32_volume_read(const char *name,void *bytes,size_t capacity,size_t *used);
_Noreturn void k32_shell(struct k_pmm *,const struct k_hal *);
#endif
#endif
