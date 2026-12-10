/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_VIDEO_MATROSKA_H
#define ELF_DOS_VIDEO_MATROSKA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* EBML (RFC 8794) and Matroska (RFC 9559), with AV1 and optional PCM. */
enum {
  AV1_MAX_WIDTH = 640, AV1_MAX_HEIGHT = 480,
  MKV_END = 1, MKV_BAD = -300, MKV_UNSUPPORTED = -301,
  MKV_MAGIC = 0x1a45dfa3, MKV_DOCTYPE = 0x4282, MKV_SEGMENT = 0x18538067,
  MKV_INFO = 0x1549a966, MKV_TIMESTAMP_SCALE = 0x2ad7b1,
  MKV_TRACKS = 0x1654ae6b, MKV_ENTRY = 0xae, MKV_NUMBER = 0xd7, MKV_TYPE = 0x83,
  MKV_ENABLED = 0xb9, MKV_CODEC = 0x86, MKV_PRIVATE = 0x63a2,
  MKV_DEFAULT_DURATION = 0x23e383, MKV_ENCODINGS = 0x6d80,
  MKV_TRACK_SCALE = 0x23314f, MKV_CODEC_DELAY = 0x56aa,
  MKV_VIDEO = 0xe0, MKV_WIDTH = 0xb0, MKV_HEIGHT = 0xba, MKV_INTERLACED = 0x9a,
  MKV_AUDIO = 0xe1, MKV_RATE = 0xb5, MKV_CHANNELS = 0x9f, MKV_BITS = 0x6264,
  MKV_OUTPUT_RATE = 0x78b5,
  MKV_CLUSTER = 0x1f43b675, MKV_TIMESTAMP = 0xe7, MKV_SIMPLE_BLOCK = 0xa3,
  MKV_GROUP = 0xa0, MKV_BLOCK = 0xa1, MKV_DURATION = 0x9b,
};

typedef int (*mkv_read_at)(void *, uint32_t offset, void *, size_t length);

struct mkv {
  mkv_read_at read;
  void *source;
  uint32_t size, pos, segment_end, cluster_end, scale;
  uint32_t width, height, cluster_time, private_offset, private_size;
  uint64_t track, audio_track, default_duration;
  uint8_t channels;
  bool in_cluster, unknown_cluster, have_time, has_audio;
};

struct mkv_packet {
  uint32_t offset, size;
  int64_t time;
  uint64_t duration;
};

struct mkv_element {
  uint32_t id, end;
  bool unknown;
};

static int mkv_read(struct mkv *mkv, uint32_t end, void *data, size_t size)
{
  if (mkv->pos > end || size > end - mkv->pos) return MKV_BAD;
  int result = mkv->read(mkv->source, mkv->pos, data, size);
  if (!result) mkv->pos += (uint32_t)size;
  return result;
}

static int mkv_vint(struct mkv *mkv, uint32_t end, bool id, uint64_t *value, bool *all_ones)
{
  uint8_t first;
  int result = mkv_read(mkv, end, &first, 1);
  if (result) return result;
  if (!first) return MKV_BAD;
  uint8_t mask = 0x80;
  unsigned width = 1;
  while (!(first & mask)) { mask >>= 1; ++width; }
  if (id && width > 4) return MKV_BAD;

  uint8_t tail[7];
  if (width > 1) {
    result = mkv_read(mkv, end, tail, width - 1);
    if (result) return result;
  }
  uint64_t bits = first & (mask - 1);
  for (unsigned i = 0; i + 1 < width; ++i) bits = (bits << 8) | tail[i];
  *all_ones = bits == (UINT64_C(1) << (7 * width)) - 1;
  if (id && *all_ones) return MKV_BAD;
  *value = id ? bits | (UINT64_C(1) << (7 * width)) : bits;
  return 0;
}

static int mkv_element(struct mkv *mkv, uint32_t end, struct mkv_element *element)
{
  if (mkv->pos == end) return MKV_END;
  uint64_t id, size;
  bool unknown;
  int result = mkv_vint(mkv, end, true, &id, &unknown);
  if (!result) result = mkv_vint(mkv, end, false, &size, &unknown);
  if (result) return result;
  if (!unknown && size > end - mkv->pos) return MKV_BAD;
  *element = (struct mkv_element){(uint32_t)id, unknown ? end : mkv->pos + (uint32_t)size, unknown};
  return 0;
}

static int mkv_uint(struct mkv *mkv, uint32_t end, uint64_t *out)
{
  uint8_t data[8];
  size_t size = end - mkv->pos;
  if (size > sizeof(data)) return MKV_BAD;
  int result = size ? mkv_read(mkv, end, data, size) : 0;
  if (result) return result;
  uint64_t value = 0;
  for (size_t i = 0; i < size; ++i) value = (value << 8) | data[i];
  *out = value;
  return 0;
}

static bool mkv_equals(const uint8_t *bytes, size_t length, const char *word)
{
  while (length && *word == *bytes) { --length; ++bytes; ++word; }
  return !length && !*word;
}

static int mkv_header(struct mkv *mkv, uint32_t end)
{
  bool matroska = false;
  while (mkv->pos < end) {
    struct mkv_element field;
    int result = mkv_element(mkv, end, &field);
    if (result || field.unknown) return result ? result : MKV_BAD;
    if (field.id == MKV_DOCTYPE) {
      uint8_t name[8];
      if (field.end - mkv->pos != sizeof(name)) return MKV_UNSUPPORTED;
      result = mkv_read(mkv, field.end, name, sizeof(name));
      if (result) return result;
      matroska = mkv_equals(name, sizeof(name), "matroska");
    }
    mkv->pos = field.end;
  }
  return matroska ? 0 : MKV_UNSUPPORTED;
}

static int mkv_info(struct mkv *mkv, uint32_t end)
{
  while (mkv->pos < end) {
    struct mkv_element field;
    int result = mkv_element(mkv, end, &field);
    if (result || field.unknown) return result ? result : MKV_BAD;
    if (field.id == MKV_TIMESTAMP_SCALE) {
      uint64_t scale;
      result = mkv_uint(mkv, field.end, &scale);
      if (result) return result;
      if (!scale || scale > 1000000000u) return MKV_UNSUPPORTED;
      mkv->scale = (uint32_t)scale;
    }
    mkv->pos = field.end;
  }
  return 0;
}

struct mkv_track {
  uint64_t type, number, enabled, duration, width, height, interlaced;
  uint64_t channels, bits;
  uint32_t private_offset, private_size;
  bool av1, pcm, rate_48k, incompatible;
};

static int mkv_video(struct mkv *mkv, uint32_t end, struct mkv_track *track)
{
  while (mkv->pos < end) {
    struct mkv_element field;
    int result = mkv_element(mkv, end, &field);
    if (result || field.unknown) return result ? result : MKV_BAD;
    switch (field.id) {
    case MKV_WIDTH: result = mkv_uint(mkv, field.end, &track->width); break;
    case MKV_HEIGHT: result = mkv_uint(mkv, field.end, &track->height); break;
    case MKV_INTERLACED: result = mkv_uint(mkv, field.end, &track->interlaced); break;
    }
    if (result) return result;
    mkv->pos = field.end;
  }
  return 0;
}

static int mkv_codec(struct mkv *mkv, uint32_t end, struct mkv_track *track)
{
  uint8_t name[sizeof("A_PCM/INT/LIT") - 1];
  size_t length = end - mkv->pos;
  if (length > sizeof(name)) return 0;
  int result = mkv_read(mkv, end, name, length);
  if (!result) {
    track->av1 = mkv_equals(name, length, "V_AV1");
    track->pcm = mkv_equals(name, length, "A_PCM/INT/LIT");
  }
  return result;
}

static int mkv_audio(struct mkv *mkv, uint32_t end, struct mkv_track *track)
{
  while (mkv->pos < end) {
    struct mkv_element field;
    int result = mkv_element(mkv, end, &field);
    if (result || field.unknown) return result ? result : MKV_BAD;
    if (field.id == MKV_CHANNELS) result = mkv_uint(mkv, field.end, &track->channels);
    if (field.id == MKV_BITS) result = mkv_uint(mkv, field.end, &track->bits);
    if (field.id == MKV_RATE || field.id == MKV_OUTPUT_RATE) {
      /* Matroska stores the frequency as a big-endian IEEE float. */
      size_t bytes = field.end - mkv->pos;
      uint64_t value;
      result = mkv_uint(mkv, field.end, &value);
      if (!result) {
        bool rate = (bytes == 4 && value == UINT32_C(0x473b8000)) ||
                    (bytes == 8 && value == UINT64_C(0x40e7700000000000));
        if (field.id == MKV_RATE) track->rate_48k = rate;
        else if (!rate) track->incompatible = true;
      }
    }
    if (result) return result;
    mkv->pos = field.end;
  }
  return 0;
}

static int mkv_track(struct mkv *mkv, uint32_t end)
{
  struct mkv_track track = {.enabled = 1, .channels = 1};
  while (mkv->pos < end) {
    struct mkv_element field;
    int result = mkv_element(mkv, end, &field);
    if (result || field.unknown) return result ? result : MKV_BAD;
    switch (field.id) {
    case MKV_NUMBER: result = mkv_uint(mkv, field.end, &track.number); break;
    case MKV_TYPE: result = mkv_uint(mkv, field.end, &track.type); break;
    case MKV_ENABLED: result = mkv_uint(mkv, field.end, &track.enabled); break;
    case MKV_DEFAULT_DURATION: result = mkv_uint(mkv, field.end, &track.duration); break;
    case MKV_CODEC: result = mkv_codec(mkv, field.end, &track); break;
    case MKV_PRIVATE:
      track.private_offset = mkv->pos;
      track.private_size = field.end - mkv->pos;
      break;
    case MKV_VIDEO: result = mkv_video(mkv, field.end, &track); break;
    case MKV_AUDIO: result = mkv_audio(mkv, field.end, &track); break;
    case MKV_ENCODINGS:
    case MKV_TRACK_SCALE:
    case MKV_CODEC_DELAY: track.incompatible = true; break;
    }
    if (result) return result;
    mkv->pos = field.end;
  }
  if (!mkv->track && track.enabled && track.number && track.type == 1 && !track.incompatible &&
      track.av1 && track.interlaced != 1 &&
      track.width && track.width <= AV1_MAX_WIDTH && track.height && track.height <= AV1_MAX_HEIGHT) {
    mkv->track = track.number;
    mkv->width = (uint32_t)track.width;
    mkv->height = (uint32_t)track.height;
    mkv->private_offset = track.private_offset;
    mkv->private_size = track.private_size;
    mkv->default_duration = track.duration ? track.duration : 100000000u;
  }
  if (track.enabled && track.type == 2) {
    mkv->has_audio = true;
    if (!mkv->audio_track && track.number && !track.incompatible && !track.private_size &&
        track.pcm && track.rate_48k && track.bits == 16 &&
        (track.channels == 1 || track.channels == 2)) {
      mkv->audio_track = track.number;
      mkv->channels = (uint8_t)track.channels;
    }
  }
  return 0;
}

static int mkv_tracks(struct mkv *mkv, uint32_t end)
{
  while (mkv->pos < end) {
    struct mkv_element field;
    int result = mkv_element(mkv, end, &field);
    if (result || field.unknown) return result ? result : MKV_BAD;
    if (field.id == MKV_ENTRY) {
      result = mkv_track(mkv, field.end);
      if (result) return result;
    }
    mkv->pos = field.end;
  }
  return 0;
}

static int mkv_open(struct mkv *mkv)
{
  struct mkv_element field;
  int result = mkv_element(mkv, mkv->size, &field);
  if (result) return result;
  if (field.id != MKV_MAGIC || field.unknown) return MKV_BAD;
  result = mkv_header(mkv, field.end);
  if (result) return result;
  do {
    result = mkv_element(mkv, mkv->size, &field);
    if (result) return result;
    if (field.id == MKV_SEGMENT) break;
    if (field.unknown || field.id != 0xec) return MKV_BAD;
    mkv->pos = field.end;
  } while (true);

  mkv->segment_end = field.end;
  mkv->scale = 1000000;
  while (mkv->pos < mkv->segment_end) {
    uint32_t start = mkv->pos;
    result = mkv_element(mkv, mkv->segment_end, &field);
    if (result) return result;
    if (field.id == MKV_CLUSTER) {
      mkv->pos = start;
      if (mkv->track && mkv->track == mkv->audio_track) return MKV_BAD;
      return mkv->track ? 0 : MKV_UNSUPPORTED;
    }
    if (field.unknown) return MKV_BAD;
    if (field.id == MKV_INFO) result = mkv_info(mkv, field.end);
    if (field.id == MKV_TRACKS) result = mkv_tracks(mkv, field.end);
    if (result) return result;
    mkv->pos = field.end;
  }
  return MKV_BAD;
}

static int mkv_block(struct mkv *mkv, uint32_t end, struct mkv_packet *packet)
{
  uint64_t track;
  bool ignored;
  int result = mkv_vint(mkv, end, false, &track, &ignored);
  if (result) return result;
  if (!track) return MKV_BAD;
  if (track != mkv->track) return 0;

  uint8_t header[3];
  result = mkv_read(mkv, end, header, sizeof(header));
  if (result) return result;
  if (header[2] & 6) {
    if (track != mkv->audio_track || (header[2] & 6) != 4) return MKV_UNSUPPORTED;
    /* Fixed-laced PCM frames are contiguous sample data. */
    uint8_t count;
    result = mkv_read(mkv, end, &count, 1);
    if (result) return result;
    if ((end - mkv->pos) % ((count + 1u) * 2u * mkv->channels)) return MKV_BAD;
  }
  if (!mkv->have_time || mkv->pos == end) return MKV_BAD;
  int32_t relative = header[0] * 256 + header[1];
  if (relative >= 32768) relative -= 65536;
  int64_t timestamp = (int64_t)mkv->cluster_time + relative;
  if (timestamp > UINT32_MAX) return MKV_UNSUPPORTED;
  *packet = (struct mkv_packet){
    .offset = mkv->pos, .size = end - mkv->pos,
    /* Decode invisible and preroll frames so their references remain usable. */
    .time = timestamp < 0 || (header[2] & 8) ? -1 : timestamp * mkv->scale,
    .duration = mkv->default_duration,
  };
  return 0;
}

static int mkv_group(struct mkv *mkv, uint32_t end, struct mkv_packet *packet)
{
  uint64_t duration = 0;
  bool seen_block = false;
  while (mkv->pos < end) {
    struct mkv_element field;
    int result = mkv_element(mkv, end, &field);
    if (result || field.unknown) return result ? result : MKV_BAD;
    if (field.id == MKV_BLOCK) {
      if (seen_block) return MKV_BAD;
      seen_block = true;
      result = mkv_block(mkv, field.end, packet);
    }
    if (field.id == MKV_DURATION) result = mkv_uint(mkv, field.end, &duration);
    if (result) return result;
    mkv->pos = field.end;
  }
  if (!seen_block) return MKV_BAD;
  if (packet->size && duration) {
    if (duration > UINT32_MAX) return MKV_UNSUPPORTED;
    packet->duration = duration * mkv->scale;
  }
  return 0;
}

static bool mkv_segment_child(uint32_t id)
{
  switch (id) {
  case MKV_CLUSTER: case MKV_INFO: case MKV_TRACKS:
  case 0x114d9b74: /* SeekHead */
  case 0x1c53bb6b: /* Cues */
  case 0x1941a469: /* Attachments */
  case 0x1043a770: /* Chapters */
  case 0x1254c367: /* Tags */
    return true;
  }
  return false;
}

static int mkv_next(struct mkv *mkv, struct mkv_packet *packet)
{
  *packet = (struct mkv_packet){0};
  while (mkv->pos < mkv->segment_end) {
    if (mkv->in_cluster && mkv->pos == mkv->cluster_end) mkv->in_cluster = false;
    uint32_t end = mkv->in_cluster ? mkv->cluster_end : mkv->segment_end;
    struct mkv_element field;
    int result = mkv_element(mkv, end, &field);
    if (result) return result;
    if (mkv->in_cluster && mkv->unknown_cluster && mkv_segment_child(field.id))
      mkv->in_cluster = false;

    if (!mkv->in_cluster && field.id == MKV_CLUSTER) {
      mkv->in_cluster = true;
      mkv->unknown_cluster = field.unknown;
      mkv->cluster_end = field.end;
      mkv->have_time = false;
      continue;
    }
    if (field.unknown) return MKV_BAD;
    if (mkv->in_cluster) {
      if (field.id == MKV_TIMESTAMP) {
        uint64_t timestamp;
        result = mkv_uint(mkv, field.end, &timestamp);
        if (result) return result;
        if (timestamp > UINT32_MAX || mkv->have_time) return MKV_BAD;
        mkv->cluster_time = (uint32_t)timestamp;
        mkv->have_time = true;
      }
      if (field.id == MKV_SIMPLE_BLOCK) result = mkv_block(mkv, field.end, packet);
      if (field.id == MKV_GROUP) result = mkv_group(mkv, field.end, packet);
      if (result) return result;
    }
    mkv->pos = field.end;
    if (packet->size) return 0;
  }
  return MKV_END;
}

#endif
