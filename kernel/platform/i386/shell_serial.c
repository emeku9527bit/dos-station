/* SPDX-License-Identifier: BSD-2-Clause */
#include "shell_serial.h"
#include "pit.h"
#ifdef K32_SERIAL_HOST_TEST
uint8_t k32_in8(uint16_t port);
void k32_out8(uint16_t port, uint8_t byte);
#else
#include "port_io.h"
#endif

enum {
    COM1_DATA = 0x3f8, COM1_IER, COM1_IIR, COM1_LCR, COM1_MCR, COM1_LSR,
    IER_RX = 1, IER_LINE = 4, IIR_NONE = 1, IIR_REASON = 0x0e,
    IIR_RX = 4, IIR_LINE = 6, IIR_TIMEOUT = 12,
    FCR_FIFO_14 = 0xc1, FCR_RESET_RX = 2, FCR_RESET_TX = 4,
    LSR_RX_READY = 1, LSR_RX_ERROR = 0x1e, LSR_TX_READY = 0x20,
    MCR_DTR_RTS = 3, MCR_OUT2 = 8,
    RX_CAPACITY = 256, RX_STEPS = 64, TX_POLLS = 100000,
};

/* The interrupt gate clears IF. Foreground and Native32 syscall TX also
 * access this state with IF clear. The idle helper's memory clobber separates
 * the empty check from later reads, and STI; HLT closes the wake-up race.
 * No other CPU or handler accesses the queue. */
static struct {
    uint8_t bytes[RX_CAPACITY];
    unsigned head, count;
    bool discard, loss, disabled_notice, enabled;
} rx;

bool k32_serial_init(void)
{
    rx.enabled = false;
    /* 115200 8N1. Configure with OUT2 and IER off, then open the IRQ line. */
    k32_out8(COM1_LCR, 3);
    k32_out8(COM1_IER, 0);
    k32_out8(COM1_MCR, MCR_DTR_RTS);
    k32_out8(COM1_LCR, 0x80);
    k32_out8(COM1_DATA, 1);
    k32_out8(COM1_IER, 0);
    k32_out8(COM1_LCR, 3);
    k32_out8(COM1_IIR, FCR_FIFO_14 | FCR_RESET_RX | FCR_RESET_TX);
    if (k32_in8(COM1_LSR) == 0xff) return false;

    k32_pic_enable_irq4();
    k32_out8(COM1_MCR, MCR_DTR_RTS | MCR_OUT2);
    rx.enabled = true;
    k32_out8(COM1_IER, IER_RX | IER_LINE);
    return true;
}

static void lost_input(void)
{
    /* Queued line endings might precede the gap. Never use them to resync. */
    rx.count = 0;
    rx.loss = rx.discard = true;
}

static void receive(uint8_t byte)
{
    if (rx.count == RX_CAPACITY) lost_input();
    if (rx.discard && byte != '\r' && byte != '\n') return;
    rx.discard = false;
    rx.bytes[(rx.head + rx.count) % RX_CAPACITY] = byte;
    ++rx.count;
}

/* Reading LSR acknowledges line errors even when done while waiting for TX.
 * Drop the hardware FIFO on error. Its bytes may predate the lost character,
 * so only a later clean delimiter can restore framing. */
static uint8_t line_status(void)
{
    uint8_t status = k32_in8(COM1_LSR);
    if (status != 0xff && (status & LSR_RX_ERROR)) {
        lost_input();
        k32_out8(COM1_IIR, FCR_FIFO_14 | FCR_RESET_RX);
        status &= ~LSR_RX_READY;
    }
    return status;
}

bool k32_serial_irq(void)
{
    unsigned steps = RX_STEPS;
    bool progress = false;
    do {
        uint8_t iir = k32_in8(COM1_IIR);
        if (iir == 0xff) break;
        if (iir & IIR_NONE) return true;
        unsigned reason = iir & IIR_REASON;
        if (reason != IIR_RX && reason != IIR_TIMEOUT && reason != IIR_LINE) break;
        do {
            --steps;
            uint8_t status = line_status();
            if (status == 0xff || !(status & LSR_RX_READY)) break;
            receive(k32_in8(COM1_DATA));
            progress = true;
        } while (steps);
    } while (steps);

    if (!steps) {
        uint8_t iir = k32_in8(COM1_IIR);
        if (iir != 0xff && (iir & IIR_NONE)) return true;
        if (progress && iir != 0xff) {
            /* A busy emulator can refill the FIFO as fast as we drain it.
               Generate a fresh edge before the PIC EOI so IRQ0 can arbitrate
               before another bounded batch. */
            k32_out8(COM1_IER, 0);
            k32_out8(COM1_IER, IER_RX | IER_LINE);
            return true;
        }
    }

    /* Mask an unexpected source or one that makes no receive progress. */
    k32_out8(COM1_IER, 0);
    k32_out8(COM1_MCR, MCR_DTR_RTS);
    lost_input();
    rx.enabled = false;
    rx.disabled_notice = true;
    return false;
}

int k32_serial_read(void)
{
    if (rx.disabled_notice) {
        rx.disabled_notice = rx.loss = false;
        return K32_SERIAL_DISABLED;
    }
    if (rx.loss) {
        rx.loss = false;
        return K32_SERIAL_LOSS;
    }
    if (!rx.count) return K32_SERIAL_EMPTY;
    int byte = rx.bytes[rx.head];
    rx.head = (rx.head + 1) % RX_CAPACITY;
    --rx.count;
    return byte;
}

int k32_serial_read_foreground(void)
{
    return rx.enabled ? k32_serial_read() : K32_SERIAL_DISABLED;
}

#ifdef K32_PROCESSES
int k32_serial_input_state(void)
{
    if (!rx.enabled) return K32_SERIAL_DISABLED;
    return rx.count || rx.loss ? 0 : K32_SERIAL_EMPTY;
}
#endif

bool k32_serial_reset_input(void)
{
    rx.head = rx.count = 0;
    rx.discard = rx.loss = false;
    if (!rx.enabled) return false;
    k32_out8(COM1_IIR, FCR_FIFO_14 | FCR_RESET_RX);
    return true;
}

static bool put(uint8_t byte)
{
    for (unsigned i = 0; i < TX_POLLS; ++i) {
        uint8_t status = line_status();
        if (status == 0xff) break;
        if (status & LSR_TX_READY) {
            k32_out8(COM1_DATA, byte);
            return true;
        }
    }
    return false;
}

void k32_serial_write(const char *bytes, size_t length)
{
    static bool after_cr;
    for (size_t i = 0; i < length; ++i) {
        if (bytes[i] == '\n' && !after_cr) {
            if (!put('\r')) return;
            after_cr = true;
        }
        if (!put((uint8_t)bytes[i])) return;
        after_cr = bytes[i] == '\r';
    }
}
