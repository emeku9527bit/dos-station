/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_DOS16_H
#define K32_DOS16_H
#include "user32.h"

#define K32_DOS_TAIL_MAX 126u
#define K32_DOS_COM_MAX 0xfd00u
#define K32_DOS_FLOPPY_BYTES (180u * 1024u)

struct k32_launch_result;
struct k32_mz_image;
struct k_fat;
struct k32_com_request {
    const unsigned char *bytes;
    size_t size;
    const char *tail;
    size_t tail_size;
    uint32_t budget;
    const struct k32_mz_image *mz;
#ifdef K32_DOS16
    struct k_fat *volume;
    unsigned char *floppy;
#endif
};

int k32_dos16_trap(struct k32_frame *, uint32_t);
int k32_dos16_run(struct k_pmm *, const struct k_hal *, uintptr_t stack_top,
                  const struct k32_com_request *, struct k32_launch_result *);
#ifdef K32_VM86_TEST
int k32_vm86_probe(struct k_pmm *, const struct k_hal *, uintptr_t stack_top);
#endif
#ifdef K32_DOS16
void k32_dos16_probe_bios_devices(void);
int k32_run_com(struct k_pmm *, const struct k_hal *, const struct k32_com_request *,
                struct k32_launch_result *);
#endif
#endif
