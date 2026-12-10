/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/kernel.h>

bool k_framebuffer_layout_valid(const struct k_framebuffer *f)
{
  if (f->bpp != 32 ||
      !f->width || f->width > UINT32_MAX || !f->height || f->height > UINT32_MAX ||
      !f->pitch || f->pitch > SIZE_MAX || f->bytes > SIZE_MAX ||
      f->pitch % 4 || f->width > f->pitch / 4 ||
      f->height > (size_t)f->bytes / (size_t)f->pitch ||
      f->red_shift > 24 || f->green_shift > 24 || f->blue_shift > 24)
    return false;

  const uint32_t red = UINT32_C(0xff) << f->red_shift;
  const uint32_t green = UINT32_C(0xff) << f->green_shift;
  const uint32_t blue = UINT32_C(0xff) << f->blue_shift;
  return !(red & green) && !(red & blue) && !(green & blue);
}

static bool valid_mode(const struct k_framebuffer *f)
{
  return f->pixels && (uintptr_t)f->pixels % 4 == 0 &&
         f->bytes <= UINTPTR_MAX - (uintptr_t)f->pixels && k_framebuffer_layout_valid(f);
}

bool k_framebuffer_bind(struct k_boot_info *boot, struct k_framebuffer mode, uint64_t physical)
{
  if (boot->range_count > K_MAX_RANGES || physical % 4) return false;
  for (uint32_t i = 0; i < boot->range_count; ++i) {
    const struct k_memory_range *r = &boot->ranges[i];
    if (r->type != K_MEM_FRAMEBUFFER || r->length > UINT64_MAX - r->base ||
        physical < r->base || physical - r->base >= r->length)
      continue;
    mode.bytes = r->length - (physical - r->base);
    if (!valid_mode(&mode)) return false;
    boot->framebuffer = mode;
    return true;
  }
  return false;
}

int k_framebuffer_mark(const struct k_framebuffer *f)
{
  if (!f || !valid_mode(f)) return K_EINVAL;
  const uint32_t color = UINT32_C(0xff) << f->green_shift;
  const size_t rows = f->height < 32 ? (size_t)f->height : 32;
  for (size_t y = 0; y < rows; ++y) {
    volatile uint32_t *row = (void *)((unsigned char *)f->pixels + y * f->pitch);
    for (size_t x = 0; x < f->width; ++x) row[x] = color;
  }
  return K_OK;
}

bool k_framebuffer_rect_valid(const struct k_framebuffer *f, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height, uint32_t source_pitch,
                              uint64_t source_bytes, uint32_t limit)
{
  if (!width || !height || x >= f->width || y >= f->height ||
      width > f->width - x || height > f->height - y ||
      source_pitch % 4 || width > source_pitch / 4 || source_pitch > limit)
    return false;
  const uint64_t length = (uint64_t)(height - 1) * source_pitch + (uint64_t)width * 4;
  return length == source_bytes && length <= limit;
}

void k_framebuffer_blit(const struct k_framebuffer *f, uint32_t x, uint32_t y,
                        uint32_t width, uint32_t height, const unsigned char *pixels,
                        size_t source_pitch)
{
  unsigned char *destination = (unsigned char *)f->pixels + y * f->pitch + (size_t)x * 4;
  const bool xrgb = __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ &&
                    f->red_shift == 16 && f->green_shift == 8 && f->blue_shift == 0;
  for (size_t row = 0; row < height; ++row) {
    volatile uint32_t *out = (void *)(destination + row * f->pitch);
    const unsigned char *in = pixels + row * source_pitch;
    if (xrgb) {
      for (size_t column = 0; column < width; ++column, in += 4) {
        uint32_t pixel;
        __builtin_memcpy(&pixel, in, sizeof(pixel));
        out[column] = pixel & 0x00ffffffu;
      }
    } else {
      for (size_t column = 0; column < width; ++column, in += 4)
        out[column] = ((uint32_t)in[2] << f->red_shift) |
                      ((uint32_t)in[1] << f->green_shift) |
                      ((uint32_t)in[0] << f->blue_shift);
    }
  }
}
