/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_VIDEO_PPM_H
#define ELF_DOS_VIDEO_PPM_H
#include <stdint.h>

enum { VIDEO_MAX_WIDTH = 320, VIDEO_MAX_HEIGHT = 240, VIDEO_HEADER_MAX_BYTES = 4096,
       VIDEO_EOF = -256, VIDEO_BAD_PPM = -257 };
struct video_frame { uint32_t width, height; };
typedef int (*video_get_byte)(void *source);

struct ppm_reader {
  video_get_byte get;
  void *source;
  unsigned remaining;
};

static int ppm_read(struct ppm_reader *reader)
{
  if (!reader->remaining) return VIDEO_BAD_PPM;
  --reader->remaining;
  int byte = reader->get(reader->source);
  return byte == VIDEO_EOF ? VIDEO_BAD_PPM : byte;
}

static int ppm_space(int byte)
{
  return byte == ' ' || (byte >= '\t' && byte <= '\r');
}

static int ppm_comment(struct ppm_reader *reader)
{
  int byte;
  do {
    byte = ppm_read(reader);
  } while (byte >= 0 && byte != '\r' && byte != '\n');
  return byte;
}

static int ppm_number(struct ppm_reader *reader, int *separator, uint32_t maximum,
                      uint32_t *result)
{
  int byte = *separator;
  if (byte < 0) return byte;
  if (!ppm_space(byte) && byte != '#') return VIDEO_BAD_PPM;
  do {
    byte = byte == '#' ? ppm_comment(reader) : ppm_read(reader);
  } while (ppm_space(byte) || byte == '#');

  uint32_t value = 0;
  while (byte >= '0' && byte <= '9') {
    value = value * 10 + (uint32_t)(byte - '0');
    if (value > maximum) return VIDEO_BAD_PPM;
    byte = ppm_read(reader);
  }
  if (byte < 0) return byte;
  if (!value) return VIDEO_BAD_PPM;
  *separator = byte;
  *result = value;
  return 0;
}

static int ppm_header(video_get_byte get, void *source, struct video_frame *frame)
{
  int byte = get(source);
  if (byte < 0) return byte;
  if (byte != 'P') return VIDEO_BAD_PPM;
  struct ppm_reader reader = {get, source, VIDEO_HEADER_MAX_BYTES - 1};
  byte = ppm_read(&reader);
  if (byte < 0) return byte;
  if (byte != '6') return VIDEO_BAD_PPM;
  byte = ppm_read(&reader);
  int result = ppm_number(&reader, &byte, VIDEO_MAX_WIDTH, &frame->width);
  if (!result) result = ppm_number(&reader, &byte, VIDEO_MAX_HEIGHT, &frame->height);
  uint32_t maxval;
  if (!result) result = ppm_number(&reader, &byte, 255, &maxval);
  if (result) return result;
  if (maxval != 255) return VIDEO_BAD_PPM;
  if (byte == '#') byte = ppm_comment(&reader);
  if (byte < 0) return byte;
  /* The raster begins after one delimiter. Its first byte may be whitespace or '#'. */
  return ppm_space(byte) ? 0 : VIDEO_BAD_PPM;
}
#endif
