/* SPDX-License-Identifier: BSD-2-Clause */
#include "pit.h"
#include "port_io.h"
#include <bsd/kernel.h>
#ifdef K32_SHELL
#include "shell_serial.h"
#endif
#if K32_XHCI_TEST == 14
#include "../x86/xhci.h"
#endif

enum {
    PIC_MASTER_COMMAND = 0x20, PIC_MASTER_DATA = 0x21,
    PIC_SLAVE_COMMAND = 0xa0, PIC_SLAVE_DATA = 0xa1,
    PIC_MASTER_VECTOR = K32_IRQ0_VECTOR, PIC_SLAVE_VECTOR = 0x28,
    PIC_READ_ISR = 0x0b, PIC_SPECIFIC_EOI_IRQ0 = 0x60,
    PIC_IRQ4 = 1 << 4, PIC_SPECIFIC_EOI_IRQ4 = 0x64,
    PIT_COMMAND = 0x43, PIT_COUNTER0 = 0x40, PIT_RATE_GENERATOR = 0x34,
};

static volatile uint64_t ticks;
static volatile bool armed __attribute__((section(".data.k32_early"))) = false;

static inline void pic_write(uint16_t port, uint8_t byte)
{
    k32_out8(port, byte);
    k32_out8(0x80, 0);
}

int k32_pit_start(uint32_t hz)
{
    uint16_t reload = k32_pit_reload(hz);
    if (!reload) return K_EINVAL;
    unsigned flags;
    __asm__ volatile("pushfl; popl %0" : "=r"(flags) :: "memory");
    if ((flags & 0x200) || armed) return K_EBUSY;

    pic_write(PIC_MASTER_DATA, 0xff);
    pic_write(PIC_SLAVE_DATA, 0xff);
    pic_write(PIC_MASTER_COMMAND, 0x11);
    pic_write(PIC_SLAVE_COMMAND, 0x11);
    pic_write(PIC_MASTER_DATA, PIC_MASTER_VECTOR);
    pic_write(PIC_SLAVE_DATA, PIC_SLAVE_VECTOR);
    pic_write(PIC_MASTER_DATA, 1 << 2);
    pic_write(PIC_SLAVE_DATA, 2);
    pic_write(PIC_MASTER_DATA, 0x01);
    pic_write(PIC_SLAVE_DATA, 0x01);
    pic_write(PIC_SLAVE_DATA, 0xff);
    ticks = 0;
    k32_out8(PIT_COMMAND, PIT_RATE_GENERATOR);
    k32_out8(PIT_COUNTER0, (uint8_t)reload);
    k32_out8(PIT_COUNTER0, (uint8_t)(reload >> 8));
    armed = true;
    pic_write(PIC_MASTER_DATA, 0xfe);
    return K_OK;
}

bool k32_pit_armed(void)
{
    return armed;
}

void k32_pit_stop(void)
{
    __asm__ volatile("cli" ::: "memory");
    pic_write(PIC_MASTER_DATA, 0xff);
    armed = false;
}

#if K32_XHCI_TEST == 14
uintptr_t k32_irq_save(void)
{
    uintptr_t flags;
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) :: "memory");
    return flags;
}

void k32_irq_restore(uintptr_t flags)
{
    if (flags & 0x200) __asm__ volatile("sti" ::: "memory");
}
#endif

uint64_t k32_pit_ticks(void)
{
    unsigned flags;
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) :: "memory");
    uint64_t snapshot = ticks;
    if (flags & 0x200) __asm__ volatile("sti" ::: "memory");
    return snapshot;
}

/* Called with IF clear after checking the next deadline. The instruction
 * after STI runs before a maskable IRQ can be taken, so a pending tick
 * cannot land between enabling interrupts and halting. Return with IF clear. */
void k32_pit_idle(void)
{
    __asm__ volatile("sti; hlt; cli" ::: "memory");
}

static uint8_t pic_master_isr(void)
{
    k32_out8(PIC_MASTER_COMMAND, PIC_READ_ISR);
    return k32_in8(PIC_MASTER_COMMAND);
}

bool k32_pic_irq0_in_service(void)
{
    return (pic_master_isr() & 1) != 0;
}

#ifdef K32_SHELL
/* The shell enables RX after the PIT has initialized the PIC, with IF clear. */
void k32_pic_enable_irq4(void)
{
    if (!armed) __builtin_trap();
    pic_write(PIC_MASTER_DATA, k32_in8(PIC_MASTER_DATA) & ~PIC_IRQ4);
}
#endif

int k32_pic_dispatch(uint32_t vector)
{
#ifdef K32_SHELL
    if (vector == K32_IRQ4_VECTOR) {
        if (!armed || !(pic_master_isr() & PIC_IRQ4)) return 0;
        if (!k32_serial_irq())
            pic_write(PIC_MASTER_DATA, k32_in8(PIC_MASTER_DATA) | PIC_IRQ4);
        k32_out8(PIC_MASTER_COMMAND, PIC_SPECIFIC_EOI_IRQ4);
        return 1;
    }
#endif
    if (vector != PIC_MASTER_VECTOR && vector != PIC_MASTER_VECTOR + 7)
        return 0;
    if (!armed) return 0;

    uint8_t isr = pic_master_isr();
    if (vector == PIC_MASTER_VECTOR + 7)
        return !(isr & 0x80); /* Spurious IRQ7 gets no EOI. */
    if (!(isr & 1)) return 0; /* A software INT cannot supply a timer tick. */
    ++ticks;
#if K32_XHCI_TEST == 14
    x86_xhci_keyboard_tick();
#endif
    k32_out8(PIC_MASTER_COMMAND, PIC_SPECIFIC_EOI_IRQ0);
    return 1;
}
