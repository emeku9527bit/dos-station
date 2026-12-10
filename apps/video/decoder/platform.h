/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_VIDEO_DECODER_PLATFORM_H
#define ELF_DOS_VIDEO_DECODER_PLATFORM_H

enum { AV1_STACK_BYTES = 96 * 1024, AV1_HEAP_BYTES = 664 * 1024 };
/* The PPM raster and the AV1 arena live in mutually exclusive playback paths. */
extern unsigned char video_workspace[AV1_HEAP_BYTES];
int video_decoder_stack(void *top, int (*play)(void *), void *context);

#endif
