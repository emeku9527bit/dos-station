/* SPDX-License-Identifier: BSD-2-Clause */
#include "exception_frame.h"
#ifdef K32_USER
#include "user32.h"
#endif
#ifdef K32_VM86
#include "dos16.h"
#endif
#ifdef K32_PIT
#include "pit.h"
#endif

size_t k32_format_exception(char *out, size_t capacity, const struct k32_frame *frame)
{
    static const char labels[][8] = {
        "vector=", "error=", "eip=", "cs=", "eflags=", "eax=", "ebx=",
        "ecx=", "edx=", "esi=", "edi=", "ebp=", "esp="
    };
    const uint32_t values[] = {
        frame->vector, frame->error, frame->eip, frame->cs & 0xffff,
        frame->eflags, frame->eax, frame->ebx, frame->ecx, frame->edx,
        frame->esi, frame->edi, frame->ebp, frame->stub_esp + (K32_FRAME_SIZE - K32_VECTOR)
    };
    /* Include room for the largest label, 8 hex digits and a separator. */
    if (capacity < sizeof(values) / sizeof(values[0]) * 17)
        return 0;
    char *cursor = out;
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        for (const char *label = labels[i]; *label; ++label)
            *cursor++ = *label;
        for (unsigned shift = 32; shift; shift -= 4)
            *cursor++ = "0123456789abcdef"[(values[i] >> (shift - 4)) & 15];
        *cursor++ = i + 1 == sizeof(values) / sizeof(values[0]) ? '\n' : ' ';
    }
    return (size_t)(cursor - out);
}

#ifdef K32_E820
extern void k32_write_bytes(const char *, size_t);
#if K32_EXCEPTION_TEST == 1
extern const unsigned char k32_bp_plain[], k32_bp_df[];
#endif
int k32_exception_dispatch(struct k32_frame *frame
#ifdef K32_PAGING
                           , uint32_t fault_address
#endif
                           )
{
#ifdef K32_VM86
    if (frame->eflags & K32_EFLAGS_VM) {
        int action = k32_dos16_trap(frame, fault_address);
        if (action) return action;
    }
#endif
#ifdef K32_PIT
    if (!(frame->eflags & K32_EFLAGS_VM)) {
#ifdef K32_USER
        if ((frame->cs & 3) == 3) {
            bool irq = k32_pic_dispatch(frame->vector);
            int action = k32_user_trap(frame, fault_address, irq);
            if (action) return action;
        } else
#endif
        if (k32_pic_dispatch(frame->vector)) return 1;
    }
#endif
#ifdef K32_PAGING
    if (frame->vector == 14) {
        char field[] = "K32 PF cr2=00000000\n";
        for (unsigned i = 0; i < 8; ++i)
            field[11 + i] = "0123456789abcdef"[(fault_address >> (28 - i * 4)) & 15];
        k32_write_bytes(field, sizeof(field) - 1);
    }
#endif
    unsigned flags;
    __asm__ volatile("pushfl; popl %0" : "=r"(flags));
    int resume = 0;
#if K32_EXCEPTION_TEST == 1
    resume = !(frame->eflags & K32_EFLAGS_VM) && frame->vector == 3 && frame->error == 0 &&
        (frame->cs & 0xffff) == K32_CODE_SELECTOR && !(flags & 0x400) &&
        ((frame->eip == (uintptr_t)k32_bp_plain && (frame->eflags & 0x641) == 0x41) ||
         (frame->eip == (uintptr_t)k32_bp_df && (frame->eflags & 0x641) == 0x441));
#endif
    static const char trapped[] = "K32 INT3 ";
    static const char fatal[] = "K32 FATAL ";
    char record[224];
    k32_write_bytes(resume ? trapped : fatal, resume ? sizeof(trapped)-1 : sizeof(fatal)-1);
    size_t length = k32_format_exception(record, sizeof(record), frame);
    k32_write_bytes(record, length);
    return resume;
}
#endif
