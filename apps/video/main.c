/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/dos_path.h>
#include "../native_v2_display.h"
#include "ppm.h"
#include "matroska.h"
#include "decoder/platform.h"
#include "../../third_party/dav1d/include/dav1d/dav1d.h"

enum { MAX_FRAMES = 100, FRAME_NS = 100000000, INPUT_POLL_NS = 10000000 };
struct movie {
  uint64_t file;
  unsigned char buffer[NATIVE_V2_CONST(MAX_READ)];
  size_t offset, used;
};
struct area { uint32_t x, y, width, height; };
_Static_assert(DAV1D_ERR(ENOMEM) < 0, "dav1d expects negative errors");
static unsigned char ppm_pixels[VIDEO_MAX_WIDTH * VIDEO_MAX_HEIGHT * 3];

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
    for (size_t i = 0; i < count; ++i) ppm_pixels[written + i] = movie->buffer[movie->offset + i];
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

static uint32_t channel(int value)
{
  return (uint32_t)(value < 0 ? 0 : value > 255 ? 255 : value);
}

static uint32_t av1_pixel(const Dav1dPicture *picture, uint32_t x, uint32_t y)
{
  const Dav1dSequenceHeader *sequence = picture->seq_hdr;
  const uint8_t *luma = picture->data[0];
  int level = luma[y * picture->stride[0] + x];
  int base = sequence->color_range ? level * 256 : (level - 16) * 298;
  if (picture->p.layout == DAV1D_PIXEL_LAYOUT_I400) {
    uint32_t gray = channel((base + 128) >> 8);
    return gray * 0x010101u;
  }
  const uint8_t *cb = picture->data[1], *cr = picture->data[2];
  uint32_t chroma_x = picture->p.layout == DAV1D_PIXEL_LAYOUT_I444 ? x : x / 2;
  uint32_t chroma_y = picture->p.layout == DAV1D_PIXEL_LAYOUT_I420 ? y / 2 : y;
  ptrdiff_t uv = chroma_y * picture->stride[1] + chroma_x;
  if (sequence->mtrx == DAV1D_MC_IDENTITY)
    return ((uint32_t)cr[uv] << 16) | ((uint32_t)level << 8) | cb[uv];
  int u = cb[uv] - 128, v = cr[uv] - 128;
  bool bt709 = sequence->mtrx == DAV1D_MC_BT709;
  int r = bt709 ? 459 : 409, b = bt709 ? 541 : 516;
  int gu = bt709 ? 55 : 100, gv = bt709 ? 136 : 208;
  if (sequence->color_range) {
    r = bt709 ? 403 : 359; b = bt709 ? 475 : 454;
    gu = bt709 ? 48 : 88; gv = bt709 ? 120 : 183;
  }
  return (channel((base + r * v + 128) >> 8) << 16) |
         (channel((base - gu * u - gv * v + 128) >> 8) << 8) |
          channel((base + b * u + 128) >> 8);
}

static int render(uint64_t display, struct area area, const struct video_frame *frame,
                  const Dav1dPicture *picture)
{
  uint32_t pixels[DISPLAY_TILE_PIXELS] = {0};
  uint32_t av1_row[AV1_MAX_WIDTH], cached_y = UINT32_MAX;
  for (uint32_t x = 0; x < area.width;) {
    uint32_t width = smaller(area.width - x, DISPLAY_TILE_PIXELS);
    for (uint32_t y = 0; y < area.height;) {
      uint32_t height = smaller(area.height - y, DISPLAY_TILE_PIXELS / width);
      if (frame) {
        for (uint32_t row = 0; row < height; ++row) {
          uint32_t source_y = area.height == frame->height ? y + row :
                              (y + row) * frame->height / area.height;
          if (picture && source_y != cached_y) {
            for (uint32_t sx = 0; sx < frame->width; ++sx)
              av1_row[sx] = av1_pixel(picture, sx, source_y);
            cached_y = source_y;
          }
          uint32_t *tile = pixels + row * width;
          if (picture) {
            if (area.width == frame->width) {
              for (uint32_t column = 0; column < width; ++column) tile[column] = av1_row[x + column];
            } else {
              for (uint32_t column = 0; column < width; ++column)
                tile[column] = av1_row[(x + column) * frame->width / area.width];
            }
          } else {
            const unsigned char *source = ppm_pixels + source_y * frame->width * 3;
            for (uint32_t column = 0; column < width; ++column) {
              const unsigned char *color = source + (x + column) * frame->width / area.width * 3;
              tile[column] = ((uint32_t)color[0] << 16) | ((uint32_t)color[1] << 8) | color[2];
            }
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

static int play_ppm(struct movie *movie, uint64_t console)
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
  result = render(display.handle, (struct area){0, 0, info.width, info.height}, NULL, NULL);
  struct area area = fit(&info, &frame);
  for (unsigned count = 1; !result; ++count) {
    result = render(display.handle, area, &frame, NULL);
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

/* The EBML reader and decoder share a positioned 4 KiB cache. */
static int movie_read_at(void *source, uint32_t offset, void *destination, size_t length)
{
  struct movie *movie = source;
  unsigned char *output = destination;
  while (length) {
    if (offset < movie->offset || offset - movie->offset >= movie->used) {
      const NATIVE_V2_RECORD(read_at_request) request = {
        NATIVE_V2_HEADER(read_at_request), movie->file, (uintptr_t)movie->buffer,
        sizeof(movie->buffer), offset,
      };
      NATIVE_V2_RECORD(read_reply) io;
      int result = native_v2_call(NATIVE_V2_CONST(SYS_READ_AT), &request, sizeof(request), &io, sizeof(io));
      if (result) return result;
      if (io.error) return -(int32_t)io.error;
      if (!io.transferred || io.transferred > sizeof(movie->buffer) || io.io_flags) return ERR(IO);
      movie->offset = offset;
      movie->used = (size_t)io.transferred;
    }
    size_t start = offset - movie->offset, count = movie->used - start;
    if (count > length) count = length;
    for (size_t i = 0; i < count; ++i) output[i] = movie->buffer[start + i];
    offset += (uint32_t)count;
    output += count;
    length -= count;
  }
  return 0;
}

static int wait_until(uint64_t console, uint64_t deadline)
{
  const NATIVE_V2_RECORD(wait_item) item = {
    NATIVE_V2_HEADER(wait_item), console, NATIVE_V2_CONST(WAIT_READABLE), 0,
  };
  const NATIVE_V2_RECORD(wait_many_request) wait = {
    NATIVE_V2_HEADER(wait_many_request), (uintptr_t)&item, deadline, 1, 0,
  };
  /* Keep Q/Esc responsive during quiet stretches without charging the
   * foreground process budget while the frame is held on the display. */
  for (;;) {
    NATIVE_V2_RECORD(wait_many_reply) ready;
    int result = native_v2_call(NATIVE_V2_CONST(SYS_WAIT_MANY), &wait, sizeof(wait), &ready, sizeof(ready));
    if (result == ERR(TIMEOUT)) return 0;
    if (result) return result;
    result = stop_requested(console);
    if (result) return result;
  }
}

struct pcm_stream {
  struct mkv reader;
  struct mkv_packet packet;
  uint64_t handle, frames;
  uint32_t offset;
  bool eof;
};

static int pcm_next(struct pcm_stream *pcm)
{
  int result;
  do {
    result = mkv_next(&pcm->reader, &pcm->packet);
    if (result == MKV_END) {
      pcm->eof = true;
      return 0;
    }
    if (result) return result;
  } while (pcm->packet.time < 0);
  pcm->offset = 0;
  return pcm->packet.size % (2u * pcm->reader.channels) ? MKV_BAD : 0;
}

static int pcm_open(struct pcm_stream *pcm, const struct mkv *mkv, uint64_t console)
{
  if (!mkv->audio_track) {
    const char message[] = "VIDEO: Audio requires 48 kHz 16-bit PCM.\n";
    return mkv->has_audio ? write_bytes(console, message, sizeof(message) - 1) : 0;
  }
  const NATIVE_V2_RECORD(pcm_open_request) request = {
    NATIVE_V2_HEADER(pcm_open_request), NATIVE_V2_CONST(PCM_RATE), NATIVE_V2_CONST(PCM_CHANNELS),
  };
  NATIVE_V2_RECORD(open_reply) out;
  int result = native_v2_call(NATIVE_V2_CONST(SYS_PCM_OPEN), &request, sizeof(request), &out, sizeof(out));
  if (result == ERR(NO_DEVICE) || result == ERR(NO_SYSCALL)) {
    const char message[] = "VIDEO: AC'97 audio output unavailable.\n";
    return write_bytes(console, message, sizeof(message) - 1);
  }
  if (result) return result;
  pcm->handle = out.handle;
  pcm->reader = *mkv;
  pcm->reader.track = mkv->audio_track;
  return pcm_next(pcm);
}

static uint64_t pcm_frames(uint64_t nanoseconds)
{
  const uint32_t second = 1000000000;
  return nanoseconds / second * NATIVE_V2_CONST(PCM_RATE) +
         nanoseconds % second * NATIVE_V2_CONST(PCM_RATE) / second;
}

static int pcm_queue(struct pcm_stream *pcm, int64_t first)
{
  const uint32_t source_stride = 2u * pcm->reader.channels;
  const uint64_t tolerance = pcm_frames(pcm->reader.scale) + 1;
  enum { FRAMES = NATIVE_V2_CONST(MAX_WRITE) / 4 };
  uint16_t samples[2 * FRAMES];
  while (pcm->handle && !pcm->eof) {
    if (pcm->offset == pcm->packet.size) {
      int result = pcm_next(pcm);
      if (result || pcm->eof) return result;
    }
    uint64_t position = pcm_frames(pcm->packet.time >= first ? (uint64_t)(pcm->packet.time - first) : 0);
    position += pcm->offset / source_stride;
    uint32_t left = (pcm->packet.size - pcm->offset) / source_stride;
    if (position + tolerance < pcm->frames) {
      /* Keep the existing timeline when two packets overlap. */
      uint64_t overlap = pcm->frames - position;
      uint32_t skip = overlap < left ? (uint32_t)overlap : left;
      pcm->offset += skip * source_stride;
      continue;
    }

    uint32_t count;
    bool silence = position > pcm->frames + tolerance;
    if (silence) {
      uint64_t gap = position - pcm->frames;
      count = gap < FRAMES ? (uint32_t)gap : FRAMES;
      for (uint32_t i = 0; i < 2 * count; ++i) samples[i] = 0;
    } else {
      count = smaller(left, FRAMES);
      int result = pcm->reader.read(pcm->reader.source, pcm->packet.offset + pcm->offset,
                                    samples, count * source_stride);
      if (result) return result;
      if (source_stride == 2) {
        for (uint32_t i = count; i; --i)
          samples[2 * i - 1] = samples[2 * i - 2] = samples[i - 1];
      }
    }
    int result = write_bytes(pcm->handle, (const char *)samples, count * 4u);
    if (result == ERR(AGAIN)) return 0;
    if (result) return result;
    if (!silence) pcm->offset += count * source_stride;
    pcm->frames += count;
  }
  return 0;
}

static int wait_video(struct pcm_stream *pcm, uint64_t console, int64_t first, uint64_t deadline)
{
  if (!pcm->handle) return wait_until(console, deadline);
  for (;;) {
    int result = pcm_queue(pcm, first);
    uint64_t now;
    if (!result) result = monotonic(&now);
    if (result || now >= deadline) return result;
    uint64_t next = deadline - now > INPUT_POLL_NS ? now + INPUT_POLL_NS : deadline;
    result = wait_until(console, next);
    if (result) return result;
  }
}

static int pcm_finish(struct pcm_stream *pcm, uint64_t console, int64_t first)
{
  const NATIVE_V2_RECORD(flush_request) request = {
    NATIVE_V2_HEADER(flush_request), pcm->handle, 0, 0,
  };
  uint64_t previous_frames = UINT64_MAX, last_progress = 0;
  while (pcm->handle) {
    int result = pcm_queue(pcm, first);
    if (!result && pcm->eof) {
      result = native_v2_call(NATIVE_V2_CONST(SYS_FLUSH), &request, sizeof(request), NULL, 0);
      if (result != ERR(AGAIN)) return result;
      result = 0;
    }
    uint64_t now;
    if (!result) result = monotonic(&now);
    if (result) return result;
    if (previous_frames != pcm->frames) {
      previous_frames = pcm->frames;
      last_progress = now;
    } else if (now - last_progress >= 2000000000u) {
      return ERR(TIMEOUT);
    }
    result = wait_until(console, now + INPUT_POLL_NS);
    if (result) return result;
  }
  return 0;
}

static int decoder_error(int error)
{
  if (error == DAV1D_ERR(ENOMEM)) return ERR(NO_MEMORY);
  if (error == DAV1D_ERR(ENOPROTOOPT)) return MKV_UNSUPPORTED;
  return MKV_BAD;
}

static int read_av1_packet(struct mkv *mkv, const struct mkv_packet *packet, Dav1dData *data)
{
  if (packet->size > 256 * 1024) return MKV_UNSUPPORTED;
  uint8_t *bytes = dav1d_data_create(data, packet->size);
  if (!bytes) return ERR(NO_MEMORY);
  int result = mkv->read(mkv->source, packet->offset, bytes, packet->size);
  data->m.timestamp = packet->time;
  data->m.duration = packet->duration <= INT64_MAX ? (int64_t)packet->duration : 0;
  return result;
}

static int load_av1_config(struct mkv *mkv, Dav1dData *data)
{
  if (!mkv->private_size) return 0;
  if (mkv->private_size < 4) return MKV_BAD;
  uint8_t header[4];
  int result = mkv->read(mkv->source, mkv->private_offset, header, sizeof(header));
  if (result) return result;
  if (header[0] != 0x81 || (header[2] & 0x60)) return MKV_UNSUPPORTED;
  if (mkv->private_size == sizeof(header)) return 0;
  const struct mkv_packet config = {
    .offset = mkv->private_offset + sizeof(header), .size = mkv->private_size - sizeof(header),
  };
  return read_av1_packet(mkv, &config, data);
}

struct av1_playback {
  struct movie *movie;
  uint64_t console;
  uint32_t file_size;
};

static int show_av1(uint64_t screen, const NATIVE_V2_RECORD(display_info_reply) *info,
                    uint64_t console, struct pcm_stream *pcm, const Dav1dPicture *picture, uint64_t *start,
                    int64_t *first, uint64_t *last_end)
{
  if (picture->p.bpc != 8 || picture->p.w < 1 || picture->p.w > AV1_MAX_WIDTH ||
      picture->p.h < 1 || picture->p.h > AV1_MAX_HEIGHT) return MKV_UNSUPPORTED;
  if (*first < 0) {
    *first = picture->m.timestamp;
    if (pcm->handle && !pcm->eof && pcm->packet.time < *first) *first = pcm->packet.time;
    int result = monotonic(start);
    if (result) return result;
  }
  uint64_t delay = picture->m.timestamp >= *first ? (uint64_t)(picture->m.timestamp - *first) : 0;
  uint64_t duration = picture->m.duration > 0 ? (uint64_t)picture->m.duration : 100000000u;
  if (delay > UINT64_MAX - *start || duration > UINT64_MAX - (*start + delay)) return MKV_BAD;
  uint64_t deadline = *start + delay;
  *last_end = deadline + duration;
  int result = wait_video(pcm, console, *first, deadline);
  if (result) return result;
  if (pcm->handle) {
    /* A late picture has already been decoded for references. Skip its blit. */
    uint64_t now;
    result = monotonic(&now);
    if (result || now >= *last_end) return result;
  }
  struct video_frame frame = {(uint32_t)picture->p.w, (uint32_t)picture->p.h};
  return render(screen, fit(info, &frame), &frame, picture);
}

static int av1_frames(struct mkv *mkv, Dav1dContext *decoder, uint64_t console)
{
  NATIVE_V2_RECORD(open_reply) display;
  NATIVE_V2_RECORD(display_info_reply) info;
  int result = open_display(&display, &info, 0);
  if (result) return result;

  Dav1dData data = {0};
  struct pcm_stream pcm = {0};
  result = stop_requested(console);
  if (!result) result = pcm_open(&pcm, mkv, console);
  if (!result) result = load_av1_config(mkv, &data);
  int64_t first = -1;
  uint64_t start = 0, last_end = 0;
  bool eof = false;
  while (!result) {
    if (!data.sz && !eof) {
      struct mkv_packet packet;
      result = mkv_next(mkv, &packet);
      if (result == MKV_END) { eof = true; result = 0; }
      else if (!result) result = read_av1_packet(mkv, &packet, &data);
      if (result) break;
    }
    if (data.sz) {
      int sent = dav1d_send_data(decoder, &data);
      if (sent < 0 && sent != DAV1D_ERR(EAGAIN)) { result = decoder_error(sent); break; }
    }

    Dav1dPicture picture = {0};
    int decoded = dav1d_get_picture(decoder, &picture);
    if (decoded == DAV1D_ERR(EAGAIN)) {
      if (eof && !data.sz) break;
      continue;
    }
    if (decoded < 0) { result = decoder_error(decoded); break; }
    if (picture.m.timestamp >= 0) {
      if (first < 0)
        result = render(display.handle, (struct area){0, 0, info.width, info.height}, NULL, NULL);
      if (!result) result = show_av1(display.handle, &info, console, &pcm, &picture, &start, &first, &last_end);
    }
    dav1d_picture_unref(&picture);
  }
  if (!result) result = first >= 0 ? wait_video(&pcm, console, first, last_end) : MKV_BAD;
  if (!result) result = pcm_finish(&pcm, console, first);
  if (pcm.handle) result = close_handle(pcm.handle, result);
  dav1d_data_unref(&data);
  return close_handle(display.handle, result > 0 ? 0 : result);
}

static int play_av1(void *opaque)
{
  struct av1_playback *play = opaque;
  struct mkv mkv = {.read = movie_read_at, .source = play->movie, .size = play->file_size};
  int result = mkv_open(&mkv);
  if (result) return result == MKV_END ? MKV_BAD : result;

  NATIVE_V2_RECORD(mem_alloc_reply) heap;
  result = bsd32_v2_mem_alloc_bulk(AV1_HEAP_BYTES, &heap);
  if (result) return result;
  video_decoder_heap((void *)(uintptr_t)heap.address);

  Dav1dSettings settings;
  dav1d_default_settings(&settings);
  settings.n_threads = 1;
  settings.max_frame_delay = 1;
  settings.apply_grain = 0;
  settings.all_layers = 0;
  settings.frame_size_limit = AV1_MAX_WIDTH * AV1_MAX_HEIGHT;
  Dav1dContext *decoder = NULL;
  result = dav1d_open(&decoder, &settings);
  if (result < 0) {
    result = decoder_error(result);
  } else {
    result = av1_frames(&mkv, decoder, play->console);
    dav1d_close(&decoder);
  }
  int released = bsd32_v2_mem_free(heap.address);
  return result ? result : released;
}

static int play_mkv(struct movie *movie, uint64_t console)
{
  const NATIVE_V2_RECORD(handle_stat_request) request = {NATIVE_V2_HEADER(handle_stat_request), movie->file};
  NATIVE_V2_RECORD(stat_reply) stat;
  int result = native_v2_call(NATIVE_V2_CONST(SYS_HANDLE_STAT), &request, sizeof(request), &stat, sizeof(stat));
  if (result) return result;
  if (stat.size > UINT32_MAX) return MKV_UNSUPPORTED;

  NATIVE_V2_RECORD(mem_alloc_reply) stack;
  result = bsd32_v2_mem_alloc(AV1_STACK_BYTES, &stack);
  if (result) return result;
  struct av1_playback play = {movie, console, (uint32_t)stat.size};
  result = video_decoder_stack((void *)((uintptr_t)stack.address + AV1_STACK_BYTES), play_av1, &play);
  int released = bsd32_v2_mem_free(stack.address);
  return result ? result : released;
}

int main(int argc, char **argv)
{
  char path[BSD_DOS_PATH_CAPACITY];
  size_t length = argc == 2 ? bsd_dos_path(argv[1], path) : 0;
  if (length <= 3) return ERR(INVALID);
  NATIVE_V2_RECORD(open_reply) file, console;
  int result = open_file(path, length, NATIVE_V2_CONST(OPEN_READ), &file);
  if (result) return result;
  result = open_console(NATIVE_V2_CONST(CONSOLE_READ) | NATIVE_V2_CONST(CONSOLE_WRITE), &console);
  if (!result) {
    struct movie movie = {.file = file.handle};
    result = refill(&movie);
    if (!result && movie.buffer[0] == 0x1a) {
      result = play_mkv(&movie, console.handle);
      if (result == ERR(NO_MEMORY)) {
        const char message[] = "VIDEO: AV1 exceeded the available decoder memory.\n";
        write_bytes(console.handle, message, sizeof(message) - 1);
      }
    } else if (!result) {
      result = play_ppm(&movie, console.handle);
    }
    if (result == MKV_UNSUPPORTED) {
      const char message[] = "VIDEO: MKV requires 8-bit AV1 at up to 640x480.\n";
      write_bytes(console.handle, message, sizeof(message) - 1);
      result = ERR(NOT_SUPPORTED);
    }
    if (result == MKV_BAD || result == VIDEO_BAD_PPM || result == VIDEO_EOF)
      result = ERR(BAD_FORMAT);
    result = close_handle(console.handle, result);
  }
  return close_handle(file.handle, result);
}
