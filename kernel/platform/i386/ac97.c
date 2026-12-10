/* SPDX-License-Identifier: BSD-2-Clause */
#include "ac97.h"
#include "port_io.h"
#include "../x86/ahci.h"
#include <string.h>

enum {
    PCI_AC97 = 0x24158086, PCI_ADDRESS = 0xcf8, PCI_DATA = 0xcfc,
    PCI_COMMAND = 4, PCI_MIXER_BAR = 0x10, PCI_DMA_BAR = 0x14, PCI_ENABLE = 5,
    PCM_LIST = 0x10, PCM_CURRENT = 0x14, PCM_LAST = 0x15, PCM_CONTROL = 0x1b,
    GLOBAL_CONTROL = 0x2c, GLOBAL_STATUS = 0x30, CODEC_READY = 0x100, COLD_RELEASE = 2,
    RUN = 1, RESET = 2, HALTED = 1, FIFO_ERROR = 16,
    MASTER_VOLUME = 0x02, PCM_VOLUME = 0x18, MIXER_POWER = 0x26, EXTENDED_CONTROL = 0x2a,
    DESCRIPTORS = 32, BUFFERS = 16, WAIT_LIMIT = 10000,
};

struct descriptor { uint32_t address, samples; };
static struct {
    struct descriptor *list;
    uint32_t pci, physical;
    uint16_t mixer, dma;
    uint8_t next, pending;
    bool started, failed;
} audio;

static uint32_t pci_read(uint32_t address, unsigned register_offset)
{
    bsd_out32(PCI_ADDRESS, address | register_offset);
    return bsd_in32(PCI_DATA);
}

static void pci_command(uint32_t address, uint16_t value)
{
    bsd_out32(PCI_ADDRESS, address | PCI_COMMAND);
    k32_out16(PCI_DATA, value);
}

void k32_ac97_init(struct k_pmm *pmm, const struct k_hal *hal)
{
    /* The ICH audio function is on the primary PCI bus. */
    uint32_t pci = UINT32_C(0x80000000);
    while (pci < UINT32_C(0x80010000) && pci_read(pci, 0) != PCI_AC97)
        pci += 0x100;
    if (pci == UINT32_C(0x80010000)) return;
    uint32_t mixer = pci_read(pci, PCI_MIXER_BAR);
    uint32_t dma = pci_read(pci, PCI_DMA_BAR);
    if (!(mixer & 1) || !(dma & 1) || mixer <= 0xff || mixer > 0xff01 ||
        dma <= 0xff || dma > 0xffc1) return;
    uint64_t physical;
    if (k_pages_alloc_below(pmm, 1 + BUFFERS, UINT64_C(1) << 32, &physical)) return;
    audio.list = hal->phys_to_virt(physical);
    if (!audio.list) __builtin_trap();
    audio.pci = pci;
    audio.physical = (uint32_t)physical;
    audio.mixer = (uint16_t)(mixer & ~3u);
    audio.dma = (uint16_t)(dma & ~3u);
}

static void disable_dma(void)
{
    pci_command(audio.pci, (uint16_t)pci_read(audio.pci, PCI_COMMAND) & ~4u);
    (void)pci_read(audio.pci, PCI_COMMAND);
    audio.failed = true;
}

/* The DMA pages are reserved for the lifetime of the kernel, including a
   device that fails to acknowledge stop. No DMA targets user memory. */
void k32_ac97_close(void)
{
    k32_out8(audio.dma + PCM_CONTROL, 0);
    for (unsigned i = 0; i < WAIT_LIMIT; ++i) {
        if ((bsd_in32(audio.dma + PCM_CURRENT) >> 16) & HALTED)
            return;
    }
    disable_dma();
}

int k32_ac97_open(void)
{
    if (!audio.list) return K_ENODEV;
    if (audio.failed) return K_EIO;
    pci_command(audio.pci, (uint16_t)pci_read(audio.pci, PCI_COMMAND) | PCI_ENABLE);
    bsd_out32(audio.dma + GLOBAL_CONTROL, COLD_RELEASE);
    unsigned retry = WAIT_LIMIT;
    while (!(bsd_in32(audio.dma + GLOBAL_STATUS) & CODEC_READY)) {
        if (!--retry) {
            disable_dma();
            return K_ETIMEDOUT;
        }
    }
    k32_out8(audio.dma + PCM_CONTROL, RESET);
    retry = WAIT_LIMIT;
    while (k32_in8(audio.dma + PCM_CONTROL) & RESET) {
        if (!--retry) {
            disable_dma();
            return K_ETIMEDOUT;
        }
    }
    k32_out16(audio.mixer + MIXER_POWER, 0);
    k32_out16(audio.mixer + EXTENDED_CONTROL, 0); /* Stereo at the base 48 kHz rate. */
    k32_out16(audio.mixer + MASTER_VOLUME, 0);
    k32_out16(audio.mixer + PCM_VOLUME, 0x0808);
    memset(audio.list, 0, DESCRIPTORS * sizeof(*audio.list));
    x86_dma_fence();
    bsd_out32(audio.dma + PCM_LIST, audio.physical);
    audio.next = audio.pending = 0;
    audio.started = false;
    return K_OK;
}

static int reap(void)
{
    if (!audio.started) return K_OK;
    uint32_t snapshot = bsd_in32(audio.dma + PCM_CURRENT);
    uint16_t status = (uint16_t)(snapshot >> 16);
    if (status & FIFO_ERROR) return K_EIO;
    if (status & HALTED) {
        audio.pending = 0;
        return K_OK;
    }
    unsigned current = snapshot & (DESCRIPTORS - 1);
    unsigned head = (audio.next - audio.pending) & (DESCRIPTORS - 1);
    unsigned done = (current - head) & (DESCRIPTORS - 1);
    if (done >= audio.pending) return K_EIO;
    audio.pending -= (uint8_t)done;
    return K_OK;
}

int k32_ac97_write(const void *data, size_t bytes)
{
    if (!bytes || bytes > K_PAGE_SIZE || bytes % 4) return K_EINVAL;
    int status = reap();
    if (status) return status;
    if (audio.pending == BUFFERS) return K_EBUSY;
    const unsigned offset = (1 + (audio.next & (BUFFERS - 1))) * K_PAGE_SIZE;
    memcpy((unsigned char *)audio.list + offset, data, bytes);
    audio.list[audio.next] = (struct descriptor){audio.physical + offset, bytes / 2};
    x86_dma_fence();
    k32_out8(audio.dma + PCM_LAST, audio.next);
    if (!audio.started) {
        k32_out8(audio.dma + PCM_CONTROL, RUN);
        audio.started = true;
    }
    audio.next = (audio.next + 1) & (DESCRIPTORS - 1);
    ++audio.pending;
    return K_OK;
}

int k32_ac97_drain(void)
{
    int status = reap();
    return status ? status : (audio.pending ? K_EBUSY : K_OK);
}
