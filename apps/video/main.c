/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/dos_path.h>
#include "../native_v2_display.h"
#include "ppm.h"

enum { MAX_FRAMES = 100, FRAME_NS = 100000000, INPUT_POLL_NS = 10000000 };
struct movie {
  uint64_t file;
  unsigned char buffer[NATIVE_V2_CONST(MAX_READ)];
  size_t offset, used;
};
struct area { uint32_t x, y, width, height; };
static unsigned char rgb[VIDEO_MAX_WIDTH * VIDEO_MAX_HEIGHT * 3];

static int refill(struct movie *movie)
{
  NATIVE_V2_RECORD(read_reply) io;
  int result = read_bytes(movie->file, movie->buffer, sizeof(movie->buffer), &io);
  if (result) return result;
  if (io.error) return -(int32_t)io.error;
  if (!io.transferred && io.io_flags == NATIVE_V2_CONST(IO_EOF)) return VIDEO_EOF;
  if (!io.transferred || io.transferred > sizeof(movie->buffer) || io.io_flags) return ERR(IO);
  movie->offset = 0;
  movie->used = (size_t)io.transferred;
  return 0;
}

static int next_byte(void *source)
{
  struct movie *movie = source;
  if (movie->offset == movie->used) {
    int result = refill(movie);
    if (result) return result;
  }
  return movie->buffer[movie->offset++];
}

static int read_pixels(struct movie *movie, const struct video_frame *frame)
{
  size_t length = frame->width * frame->height * 3u;
  for (size_t written = 0; written < length;) {
    if (movie->offset == movie->used) {
      int result = refill(movie);
      if (result) return result == VIDEO_EOF ? VIDEO_BAD_PPM : result;
    }
    size_t count = movie->used - movie->offset;
    if (count > length - written) count = length - written;
    for (size_t i = 0; i < count; ++i) rgb[written + i] = movie->buffer[movie->offset + i];
    movie->offset += count;
    written += count;
  }
  return 0;
}

static uint32_t smaller(uint32_t a, uint32_t b)
{
  return a < b ? a : b;
}

static struct area fit(const NATIVE_V2_RECORD(display_info_reply) *display, const struct video_frame *frame)
{
  uint32_t width = smaller(display->width, 640), height = smaller(display->height, 480);
  if (width * frame->height > height * frame->width) width = height * frame->width / frame->height;
  else height = width * frame->height / frame->width;
  if (!width) width = 1;
  if (!height) height = 1;
  return (struct area){(display->width - width) / 2, (display->height - height) / 2, width, height};
}

static int render(uint64_t display, struct area area, const struct video_frame *frame)
{
  uint32_t pixels[DISPLAY_TILE_PIXELS] = {0};
  for (uint32_t x = 0; x < area.width;) {
    uint32_t width = smaller(area.width - x, DISPLAY_TILE_PIXELS);
    for (uint32_t y = 0; y < area.height;) {
      uint32_t height = smaller(area.height - y, DISPLAY_TILE_PIXELS / width);
      if (frame) {
        for (uint32_t row = 0; row < height; ++row) {
          const unsigned char *source = rgb + (y + row) * frame->height / area.height * frame->width * 3;
          for (uint32_t column = 0; column < width; ++column) {
            const unsigned char *color = source + (x + column) * frame->width / area.width * 3;
            pixels[row * width + column] = ((uint32_t)color[0] << 16) | ((uint32_t)color[1] << 8) | color[2];
          }
        }
      }
      int result = present_tile(display, pixels, area.x + x, area.y + y, width, height);
      if (result) return result;
      y += height;
    }
    x += width;
  }
  return 0;
}

static int monotonic(uint64_t *now)
{
  const NATIVE_V2_RECORD(clock_get_request) request = {
    NATIVE_V2_HEADER(clock_get_request), NATIVE_V2_CONST(CLOCK_MONOTONIC), 0,
  };
  NATIVE_V2_RECORD(clock_get_reply) reply;
  int result = native_v2_call(NATIVE_V2_CONST(SYS_CLOCK_GET), &request, sizeof(request), &reply, sizeof(reply));
  if (!result) *now = (uint64_t)reply.seconds * 1000000000 + reply.nanoseconds;
  return result;
}

static int stop_requested(uint64_t console)
{
  unsigned char key;
  NATIVE_V2_RECORD(read_reply) io;
  int result = read_bytes(console, &key, 1, &io);
  if (result) return result;
  if (!io.transferred && io.error == NATIVE_V2_CONST(ERROR_AGAIN) && !io.io_flags) return 0;
  if (io.transferred != 1 || io.error || io.io_flags) return ERR(IO);
  return key == 'q' || key == 'Q' || key == 27;
}

static int wait_frame(uint64_t console)
{
  uint64_t start;
  int result = monotonic(&start);
  if (result) return result;
  uint64_t last_poll = start;
  for (;;) {
    uint64_t now;
    result = monotonic(&now);
    if (result) return result;
    if (now - start >= FRAME_NS) return 0;
    if (now - last_poll >= INPUT_POLL_NS) {
      result = stop_requested(console);
      if (result) return result;
      last_poll = now;
    }
    __asm__ volatile("pause");
  }
}

static int play(struct movie *movie, uint64_t console)
{
  int result = stop_requested(console); /* Open the console wait window before decoding. */
  if (result) return result < 0 ? result : 0;
  struct video_frame frame;
  result = ppm_header(next_byte, movie, &frame);
  if (result == VIDEO_EOF) return VIDEO_BAD_PPM;
  if (result) return result;
  result = read_pixels(movie, &frame);
  if (result) return result;

  NATIVE_V2_RECORD(open_reply) display;
  NATIVE_V2_RECORD(display_info_reply) info;
  result = open_display(&display, &info, 0);
  if (result) return result;
  result = render(display.handle, (struct area){0, 0, info.width, info.height}, NULL);
  struct area area = fit(&info, &frame);
  for (unsigned count = 1; !result; ++count) {
    result = render(display.handle, area, &frame);
    if (result) break;
    result = wait_frame(console);
    if (result > 0) result = VIDEO_EOF;
    if (result) break;
    struct video_frame next;
    result = ppm_header(next_byte, movie, &next);
    if (result) break;
    if (count == MAX_FRAMES) {
      result = ERR(RANGE);
      break;
    }
    if (frame.width != next.width || frame.height != next.height) {
      result = VIDEO_BAD_PPM;
      break;
    }
    result = read_pixels(movie, &frame);
  }
  return close_handle(display.handle, result == VIDEO_EOF ? 0 : result);
}

int main(int argc, char **argv)
{
  char path[BSD_DOS_PATH_CAPACITY];
  size_t length = argc == 2 ? bsd_dos_path(argv[1], path) : 0;
  if (length <= 3) return ERR(INVALID);
  NATIVE_V2_RECORD(open_reply) file, console;
  int result = open_file(path, length, NATIVE_V2_CONST(OPEN_READ), &file);
  if (result) return result;
  result = open_console(NATIVE_V2_CONST(CONSOLE_READ), &console);
  if (!result) {
    struct movie movie = {.file = file.handle};
    result = play(&movie, console.handle);
    result = close_handle(console.handle, result == VIDEO_BAD_PPM ? ERR(BAD_FORMAT) : result);
  }
  return close_handle(file.handle, result);
}
