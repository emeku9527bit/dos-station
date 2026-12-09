/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef K32_USER32_H
#define K32_USER32_H
#define K32_USER_CS 0x1b
#define K32_USER_DS 0x23
#define K32_USER_TR 0x28
#define K32_USER_GATE 0x81
#define K32_USER_CLOSED_GATE 0x82
#define K32_USER_ENTRY_FLAGS 0x202
#define K32_EFLAGS_ID (1u << 21)
#define K32_USER_CODE 0xe03fc000
#define K32_USER_DATA 0xe03fd000
#define K32_USER_GUARD 0xe03fe000
#define K32_USER_STACK 0xe03ff000
#define K32_USER_TOP 0xe0400000
#define K32_ELF_BASE 0xe0200000
#define K32_ELF_GUARD 0xe03fb000
#define K32_USER_PING 1
#define K32_USER_EXIT 2
#define K32_USER_RESULT 0x29
#define K32_USER_COOKIE 0x487a29f1
#define K32_USER_ARG 0x1234abcd
#ifndef __ASSEMBLER__
#include "exception_frame.h"
#include <bsd/kernel.h>

struct k32_tss {
    uint32_t link, esp0, ss0, reserved[22];
    uint16_t trap, iomap;
};
struct k32_user_frame {
    struct k32_frame core;
    uint32_t esp, ss;
};
_Static_assert(sizeof(struct k32_tss) == 104 && offsetof(struct k32_tss, esp0) == 4 &&
               offsetof(struct k32_tss, ss0) == 8 && offsetof(struct k32_tss, iomap) == 102,
               "32-bit TSS offsets");
_Static_assert(offsetof(struct k32_user_frame, esp) == 68 &&
               offsetof(struct k32_user_frame, ss) == 72 &&
               sizeof(struct k32_user_frame) == 76, "outer-privilege frame");

#define K32_USER_MAX_BUDGET 1024u
enum k32_user_reason {
    K32_USER_IDLE, K32_USER_RUNNING, K32_USER_EXITED, K32_USER_FAULTED, K32_USER_TIMED_OUT
};

struct k32_user_run {
    uint32_t budget, delivered, status;
    enum k32_user_reason reason;
};

struct k32_user_pages { uint64_t first; };
uint64_t k32_tss_descriptor(uint32_t base);
bool k32_is_user_frame(const struct k32_frame *frame);
void k32_user_return_flags(struct k32_frame *frame, bool irq);
/* Dispatch results for ASM: 0 = fatal, 1 = IRET, 2 = kernel continuation. */
int k32_user_gate_call(struct k32_frame *frame, uint32_t irqs, uint32_t *exit_status);
int k32_user_begin(struct k32_user_run *run, uint32_t budget);
/* Called only for a validated CPL3 frame. PIC dispatch acknowledges IRQs first. */
int k32_user_event(struct k32_user_run *run, struct k32_frame *frame, bool irq, uint32_t spin_irqs);
int k32_user_trap(struct k32_frame *frame, uint32_t cr2, bool irq);
int k32_user_acceptance(struct k_pmm *pmm, const struct k_hal *hal);
#endif
#endif
