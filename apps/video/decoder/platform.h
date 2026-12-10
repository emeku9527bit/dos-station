/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_VIDEO_DECODER_PLATFORM_H
#define ELF_DOS_VIDEO_DECODER_PLATFORM_H

enum { AV1_STACK_BYTES = 96 * 1024, AV1_HEAP_BYTES = BSD32_V2_MAX_BULK_BYTES };
void video_decoder_heap(void *memory);
int video_decoder_stack(void *top, int (*play)(void *), void *context);

#endif
