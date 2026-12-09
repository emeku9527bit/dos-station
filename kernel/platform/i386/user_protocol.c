/* SPDX-License-Identifier: BSD-2-Clause */
#include "user32.h"
#include "pit.h"

uint64_t k32_tss_descriptor(uint32_t base)
{
    return (sizeof(struct k32_tss) - 1) | ((uint64_t)(base & 0xffffffu) << 16) |
           (UINT64_C(0x89) << 40) | ((uint64_t)(base >> 24) << 56);
}

bool k32_is_user_frame(const struct k32_frame *frame)
{
    /* A virtual-8086 CS value is a segment, not a protected-mode selector. */
    return !(frame->eflags & K32_EFLAGS_VM) && (frame->cs & 0xffff) == K32_USER_CS;
}

void k32_user_return_flags(struct k32_frame *frame, bool irq)
{
    /* Preserve arithmetic flags and DF. Return with IF set and IOPL zero.
     * Drop NT/VM/TF/RF/AC and other control flags from this test protocol. */
    /* A timer can interrupt a CPL3 CPUID probe between POPFD and PUSHFD. */
    uint32_t preserved = 0xcd5u | (irq ? K32_EFLAGS_ID : 0);
    frame->eflags = (frame->eflags & preserved) | K32_USER_ENTRY_FLAGS;
}

int k32_user_gate_call(struct k32_frame *frame, uint32_t irqs, uint32_t *exit_status)
{
    switch (frame->eax) {
    case K32_USER_PING:
        frame->eax = frame->ebx ^ K32_USER_COOKIE;
        frame->edx = irqs;
        return 1;
    case K32_USER_EXIT:
        *exit_status = frame->ebx;
        return 2;
    default:
        frame->eax = (uint32_t)K_ENOSYS;
        return 1;
    }
}


int k32_user_begin(struct k32_user_run *run, uint32_t budget)
{
    if (!budget || budget > K32_USER_MAX_BUDGET) return K_EINVAL;
    if (run->reason != K32_USER_IDLE) return K_EBUSY;
    *run = (struct k32_user_run){.budget = budget, .reason = K32_USER_RUNNING};
    return K_OK;
}

int k32_user_event(struct k32_user_run *run, struct k32_frame *frame, bool irq, uint32_t spin_irqs)
{
    if (run->reason != K32_USER_RUNNING) return 0;
    if (irq) {
        /* A running launch has delivered < budget <= K32_USER_MAX_BUDGET. */
        if (frame->vector != K32_IRQ0_VECTOR || ++run->delivered < run->budget) return 1;
        run->status = (uint32_t)K_ETIMEDOUT;
        run->reason = K32_USER_TIMED_OUT;
    } else if (frame->vector == K32_USER_GATE) {
        if (k32_user_gate_call(frame, spin_irqs, &run->status) != 2) return 1;
        run->reason = K32_USER_EXITED;
    } else if (frame->vector == 0 || frame->vector == 13 || frame->vector == 14
#ifdef K32_DISK
               || frame->vector == 1 || (frame->vector >= 3 && frame->vector <= 7)
               || frame->vector == 11 || frame->vector == 12 || frame->vector == 16
               || frame->vector == 17 || frame->vector == 19
#endif
               ) {
        run->status = (uint32_t)K_EFAULT;
        run->reason = K32_USER_FAULTED;
    } else {
        return 0;
    }
    return 2;
}
