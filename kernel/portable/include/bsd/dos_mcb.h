/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_DOS_MCB_H
#define BSD_DOS_MCB_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bounded private arena model for one DOS PSP. Guest MCB bytes are a
 * checked projection; the caller owns isolation, mapping and lifetime. */
enum { BSD_DOS_MCB_MAX = 64, BSD_DOS_MCB_BAD_FUNCTION = 1,
       BSD_DOS_MCB_DESTROYED = 7, BSD_DOS_MCB_NO_MEMORY = 8,
       BSD_DOS_MCB_INVALID = 9 };
struct bsd_dos_mcb_block {
    uint16_t segment, paragraphs;
    bool owned;
};
struct bsd_dos_mcb_arena {
    uint16_t psp, limit, count;
    struct bsd_dos_mcb_block blocks[BSD_DOS_MCB_MAX];
};

/* limit is the exclusive paragraph after the original PSP block. */
bool bsd_dos_mcb_init(struct bsd_dos_mcb_arena *arena, uint16_t psp, uint16_t limit);
bool bsd_dos_mcb_valid(const struct bsd_dos_mcb_arena *arena);
int bsd_dos_mcb_allocate(struct bsd_dos_mcb_arena *arena, uint16_t paragraphs,
                         uint16_t strategy, uint16_t *segment, uint16_t *largest);
int bsd_dos_mcb_free(struct bsd_dos_mcb_arena *arena, uint16_t segment);
/* Failed growth can consume adjacent free paragraphs; changed reports that
 * side effect even when the returned error is BSD_DOS_MCB_NO_MEMORY. */
int bsd_dos_mcb_resize(struct bsd_dos_mcb_arena *arena, uint16_t segment,
                       uint16_t paragraphs, uint16_t *largest, bool *changed);
/* first_header is the separate paragraph immediately before PSP:0000;
 * bytes covers [psp,limit). Only the five standard header fields are
 * checked; publication initializes complete headers and PSP:0002. The
 * first header and the byte region must be live and disjoint. */
bool bsd_dos_mcb_check(const struct bsd_dos_mcb_arena *arena,
                       const unsigned char first_header[16],
                       const unsigned char *bytes, size_t size);
bool bsd_dos_mcb_publish(const struct bsd_dos_mcb_arena *arena,
                         unsigned char first_header[16],
                         unsigned char *bytes, size_t size);
#endif
