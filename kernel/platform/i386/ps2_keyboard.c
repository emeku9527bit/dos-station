/* SPDX-License-Identifier: BSD-2-Clause */
#include "ps2_keyboard.h"
#include <stdint.h>

#include "port_io.h"

enum {
  DATA = 0x60, STATUS = 0x64, COMMAND = 0x64,
  OUTPUT_FULL = 1, INPUT_FULL = 2, AUX_DATA = 0x20, BAD_DATA = 0xc0,
  READ_CONFIG = 0x20, WRITE_CONFIG = 0x60, DISABLE_PORT = 0xad, ENABLE_PORT = 0xae,
  ENABLE_AUX = 0xa8, DISABLE_AUX = 0xa7, WRITE_AUX = 0xd4,
  KEYBOARD_IRQ = 1, MOUSE_IRQ = 2, TRANSLATE = 0x40,
  SET_DEFAULTS = 0xf6,
  DISABLE_SCAN = 0xf5, SELECT_SCAN_SET = 0xf0, ENABLE_SCAN = 0xf4,
  ACK = 0xfa, RESEND = 0xfe,
  SCAN_RELEASE = 0xf0, SCAN_EXTENDED = 0xe0, SCAN_PAUSE = 0xe1,
  LEFT_SHIFT = 1, RIGHT_SHIFT = 2, LEFT_CTRL = 4, RIGHT_CTRL = 8,
  LEFT_ALT = 16, RIGHT_ALT = 32,
  IO_POLLS = 50000, BYTES_PER_READ = 32, QUEUE_SIZE = 16
};

static struct {
  bool ready, released, extended, caps_lock, caps_held;
  unsigned modifiers, pause_bytes;
  uint16_t keys[QUEUE_SIZE];
  unsigned read, count;
} keyboard;

static struct {
  bool ready, probed, lost;
  struct k32_ps2_pointer_packet packet;
  struct k32_ps2_pointer_event events[QUEUE_SIZE];
  unsigned read, count;
} pointer;

static void queue_keyboard(uint8_t status, uint8_t byte);

/* PS/2 scan set 2, US QWERTY. Alphabetic shift and Caps Lock are handled
 * separately so Caps Lock leaves digits and punctuation alone. */
static const char keys[128][2] = {
  [0x0d] = {'\t', '\t'}, [0x0e] = {'\x60', '~'},
  [0x15] = {'q'}, [0x16] = {'1', '!'}, [0x1a] = {'z'}, [0x1b] = {'s'},
  [0x1c] = {'a'}, [0x1d] = {'w'}, [0x1e] = {'2', '@'},
  [0x21] = {'c'}, [0x22] = {'x'}, [0x23] = {'d'}, [0x24] = {'e'},
  [0x25] = {'4', '$'}, [0x26] = {'3', '#'},
  [0x29] = {' ', ' '}, [0x2a] = {'v'}, [0x2b] = {'f'}, [0x2c] = {'t'},
  [0x2d] = {'r'}, [0x2e] = {'5', '%'},
  [0x31] = {'n'}, [0x32] = {'b'}, [0x33] = {'h'}, [0x34] = {'g'},
  [0x35] = {'y'}, [0x36] = {'6', '^'},
  [0x3a] = {'m'}, [0x3b] = {'j'}, [0x3c] = {'u'}, [0x3d] = {'7', '&'},
  [0x3e] = {'8', '*'}, [0x41] = {',', '<'}, [0x42] = {'k'}, [0x43] = {'i'},
  [0x44] = {'o'}, [0x45] = {'0', ')'}, [0x46] = {'9', '('},
  [0x49] = {'.', '>'}, [0x4a] = {'/', '?'}, [0x4b] = {'l'}, [0x4c] = {';', ':'},
  [0x4d] = {'p'}, [0x4e] = {'-', '_'}, [0x52] = {'\'', '"'},
  [0x54] = {'[', '{'}, [0x55] = {'=', '+'},
  [0x5a] = {'\r', '\r'}, [0x5b] = {']', '}'}, [0x5d] = {'\\', '|'},
  [0x66] = {'\b', '\b'}, [0x76] = {'\033', '\033'}, [0x79] = {'+', '+'}, [0x7b] = {'-', '-'},
  [0x7c] = {'*', '*'}
};

static bool write_byte(uint16_t port, uint8_t byte) {
  for (unsigned remaining = IO_POLLS; remaining; --remaining) {
    uint8_t status = k32_in8(STATUS);
    if (status == UINT8_MAX)
      break;
    if (!(status & INPUT_FULL)) {
      k32_out8(port, byte);
      return true;
    }
  }
  return false;
}

static int read_reply(bool auxiliary) {
  for (unsigned remaining = IO_POLLS; remaining; --remaining) {
    uint8_t status = k32_in8(STATUS);
    if (status == UINT8_MAX)
      break;
    if (status & OUTPUT_FULL) {
      uint8_t byte = k32_in8(DATA);
      if (!(status & BAD_DATA) && ((status & AUX_DATA) != 0) == auxiliary)
        return byte;
      if (auxiliary && !(status & AUX_DATA)) queue_keyboard(status, byte);
    }
  }
  return -1;
}

static bool device_command(uint8_t byte, bool auxiliary) {
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    if ((auxiliary && !write_byte(COMMAND, WRITE_AUX)) || !write_byte(DATA, byte))
      break;
    int reply = read_reply(auxiliary);
    if (reply == ACK)
      return true;
    if (reply != RESEND)
      break;
  }
  return false;
}

static bool configure_controller(void) {
  if (!write_byte(COMMAND, DISABLE_PORT))
    return false;
  for (unsigned remaining = BYTES_PER_READ; remaining && (k32_in8(STATUS) & OUTPUT_FULL);
       --remaining)
    (void)k32_in8(DATA);
  int config = write_byte(COMMAND, READ_CONFIG) ? read_reply(false) : -1;
  bool configured = config >= 0 && write_byte(COMMAND, WRITE_CONFIG) &&
                    write_byte(DATA, (uint8_t)(config & ~(KEYBOARD_IRQ | MOUSE_IRQ | TRANSLATE)));
  return write_byte(COMMAND, ENABLE_PORT) && configured;
}

bool k32_ps2_keyboard_init(void) {
  keyboard.ready = false;
  keyboard.released = keyboard.extended = keyboard.caps_lock = keyboard.caps_held = false;
  keyboard.modifiers = keyboard.pause_bytes = keyboard.read = keyboard.count = 0;
  if (!configure_controller() || !device_command(DISABLE_SCAN, false))
    return false;
  bool selected = device_command(SELECT_SCAN_SET, false) && device_command(2, false);
  keyboard.ready = device_command(ENABLE_SCAN, false) && selected;
  return keyboard.ready;
}

static unsigned modifier(uint8_t scan, bool extended) {
  if (scan == 0x11) return extended ? RIGHT_ALT : LEFT_ALT;
  if (scan == 0x14) return extended ? RIGHT_CTRL : LEFT_CTRL;
  if (!extended && scan == 0x12) return LEFT_SHIFT;
  if (!extended && scan == 0x59) return RIGHT_SHIFT;
  return 0;
}

static int scan_character(uint8_t scan) {
  if (keyboard.pause_bytes) {
    --keyboard.pause_bytes;
    return -1;
  }
  if (scan == SCAN_PAUSE) {
    keyboard.pause_bytes = 7;
    keyboard.released = keyboard.extended = false;
    return -1;
  }
  if (scan == SCAN_EXTENDED) {
    keyboard.extended = true;
    return -1;
  }
  if (scan == SCAN_RELEASE) {
    keyboard.released = true;
    return -1;
  }

  bool extended = keyboard.extended, released = keyboard.released;
  keyboard.extended = keyboard.released = false;
  unsigned bit = modifier(scan, extended);
  if (bit) {
    if (released) keyboard.modifiers &= ~bit;
    else keyboard.modifiers |= bit;
    return -1;
  }
  if (!extended && scan == 0x58) {
    if (!released && !keyboard.caps_held)
      keyboard.caps_lock = !keyboard.caps_lock;
    keyboard.caps_held = !released;
    return -1;
  }
  if (released || (keyboard.modifiers & (LEFT_ALT | RIGHT_ALT)))
    return -1;
  if (extended) {
    switch (scan) {
    case 0x75: return K32_PS2_KEY_UP;
    case 0x72: return K32_PS2_KEY_DOWN;
    case 0x74: return K32_PS2_KEY_RIGHT;
    case 0x6b: return K32_PS2_KEY_LEFT;
    }
  }
  if (extended && scan != 0x5a && scan != 0x4a)
    return -1;
  if (scan >= sizeof(keys) / sizeof(keys[0]))
    return -1;

  int unshifted = keys[scan][0];
  bool shift = (keyboard.modifiers & (LEFT_SHIFT | RIGHT_SHIFT)) != 0;
  if (unshifted >= 'a' && unshifted <= 'z') {
    if (keyboard.modifiers & (LEFT_CTRL | RIGHT_CTRL))
      return unshifted - 'a' + 1;
    return shift != keyboard.caps_lock ? unshifted - 'a' + 'A' : unshifted;
  }
  int character = keys[scan][shift];
  return character ? character : -1;
}

static void queue_keyboard(uint8_t status, uint8_t byte)
{
  if (!keyboard.ready) return;
  if ((status & BAD_DATA) || !byte || byte == UINT8_MAX) {
    keyboard.released = keyboard.extended = keyboard.caps_held = false;
    keyboard.modifiers = keyboard.pause_bytes = 0;
    return;
  }
  int key = scan_character(byte);
  if (key >= 0 && keyboard.count < QUEUE_SIZE) {
    unsigned tail = (keyboard.read + keyboard.count) % QUEUE_SIZE;
    keyboard.keys[tail] = (uint16_t)key;
    ++keyboard.count;
  }
}

static void queue_pointer(uint8_t status, uint8_t byte)
{
  if (!pointer.ready) return;
  if (status & BAD_DATA) {
    pointer.packet.count = 0;
    pointer.lost = true;
    return;
  }
  struct k32_ps2_pointer_event event;
  bool lost;
  if (!k32_ps2_pointer_byte(&pointer.packet, byte, &event, &lost)) return;
  if (pointer.count == QUEUE_SIZE) {
    pointer.count = 0;
    lost = true;
  }
  unsigned tail = (pointer.read + pointer.count) % QUEUE_SIZE;
  pointer.events[tail] = event;
  ++pointer.count;
  pointer.lost |= lost;
}

static void poll_controller(bool auxiliary)
{
  for (unsigned remaining = BYTES_PER_READ; remaining; --remaining) {
    uint8_t status = k32_in8(STATUS);
    if (status == UINT8_MAX || !(status & OUTPUT_FULL)) break;
    if (status & AUX_DATA) queue_pointer(status, k32_in8(DATA));
    else {
      if (keyboard.count == QUEUE_SIZE) break;
      queue_keyboard(status, k32_in8(DATA));
    }
    if (auxiliary ? pointer.count : keyboard.count) break;
  }
}

int k32_ps2_keyboard_read(void)
{
  if (!keyboard.ready) return -1;
  if (!keyboard.count) poll_controller(false);
  if (!keyboard.count) return -1;
  int key = keyboard.keys[keyboard.read];
  keyboard.read = (keyboard.read + 1) % QUEUE_SIZE;
  --keyboard.count;
  return key;
}

bool k32_ps2_pointer_open(void)
{
  if (!keyboard.ready) return false;
  if (!pointer.probed) {
    pointer.probed = true;
    pointer.ready = write_byte(COMMAND, ENABLE_AUX) && device_command(SET_DEFAULTS, true) &&
                    device_command(ENABLE_SCAN, true);
    if (!pointer.ready) (void)write_byte(COMMAND, DISABLE_AUX);
  }
  if (!pointer.ready) return false;
  pointer.lost = false;
  pointer.packet.count = pointer.read = pointer.count = 0;
  return true;
}

bool k32_ps2_pointer_pending(void)
{
  if (!pointer.ready) return false;
  if (!pointer.count) poll_controller(true);
  return pointer.count != 0;
}

bool k32_ps2_pointer_read(struct k32_ps2_pointer_event *event, bool *lost)
{
  if (!k32_ps2_pointer_pending()) return false;
  *event = pointer.events[pointer.read];
  *lost = pointer.lost;
  pointer.lost = false;
  pointer.read = (pointer.read + 1) % QUEUE_SIZE;
  --pointer.count;
  return true;
}
