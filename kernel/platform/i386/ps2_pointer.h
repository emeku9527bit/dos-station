/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_K32_PS2_POINTER_H
#define BSD_K32_PS2_POINTER_H

#include <stdbool.h>
#include <stdint.h>

struct k32_ps2_pointer_event {
  int16_t dx, dy;
  uint8_t buttons;
};

struct k32_ps2_pointer_packet {
  uint8_t bytes[3], count;
};

/* The standard packet carries two signed nine-bit offsets. PS/2 counts
 * upward on Y, whereas the framebuffer origin is at the top left. */
static inline bool k32_ps2_pointer_byte(struct k32_ps2_pointer_packet *packet, uint8_t byte,
                                        struct k32_ps2_pointer_event *event, bool *lost)
{
  if (!packet->count && !(byte & 8)) return false;
  packet->bytes[packet->count++] = byte;
  if (packet->count < sizeof(packet->bytes)) return false;
  packet->count = 0;

  uint8_t header = packet->bytes[0];
  *lost = (header & 0xc0) != 0;
  *event = (struct k32_ps2_pointer_event){
    .dx = header & 0x40 ? 0 : packet->bytes[1] - (header & 0x10 ? 256 : 0),
    .dy = header & 0x80 ? 0 : (header & 0x20 ? 256 : 0) - packet->bytes[2],
    .buttons = header & 7,
  };
  return true;
}
#endif
