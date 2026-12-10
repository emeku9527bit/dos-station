# SPDX-License-Identifier: BSD-2-Clause
DAV1D := third_party/dav1d
DAV1D_PORT := apps/video/decoder
DAV1D_BUILD := $(SDK_BUILD)/dav1d
DAV1D_OBJECTS := $(patsubst $(DAV1D)/src/%.c,$(DAV1D_BUILD)/%.o,$(wildcard $(DAV1D)/src/*.c))
AV1_HEAP := third_party/picolibc/allocator
AV1_HEAP_OBJECTS := $(addprefix $(DAV1D_BUILD)/heap/,malloc.o calloc.o realloc.o free.o)
AV1_STRINGS := $(addprefix $(DAV1D_BUILD)/string/,memcpy.o memset.o memcmp.o)
# A multilib Linux host compiler still targets the Native32 decoder port.
DAV1D_FLAGS := -I$(DAV1D_PORT)/include $(COMMON_CFLAGS) $(SOFT_FLOAT) -march=i486 -std=gnu11 -fno-strict-aliasing \
  -U__linux__ -U__gnu_linux__ \
  -fno-pie -fno-pic -ffunction-sections -fdata-sections -DNDEBUG \
  -I$(DAV1D) -I$(DAV1D)/include -I$(SDK)/include -I$(SDK_BUILD) \
  -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers

$(filter %_tmpl.o,$(DAV1D_OBJECTS)): private DAV1D_BITDEPTH := -DBITDEPTH=8
# GCC cannot carry the upstream branch guards across these decoder paths.
$(DAV1D_BUILD)/%.o: $(DAV1D)/src/%.c mk/video.mk
	@mkdir -p "$(@D)"
	$(CC) $(DAV1D_FLAGS) $(DAV1D_BITDEPTH) -Wno-maybe-uninitialized -MMD -MP -c "$<" -o "$@"

$(DAV1D_BUILD)/heap/%.o: $(AV1_HEAP)/%.c mk/video.mk
	@mkdir -p "$(@D)"
	$(CC) -I$(AV1_HEAP)/port -I$(DAV1D_PORT) $(DAV1D_FLAGS) -include $(AV1_HEAP)/port/config.h -MMD -MP -c "$<" -o "$@"

$(DAV1D_BUILD)/string/%.o: third_party/picolibc/string/%.c mk/video.mk
	@mkdir -p "$(@D)"
	$(CC) $(COMMON_CFLAGS) $(SOFT_FLOAT) -fno-pie -fno-pic -MMD -MP -c "$<" -o "$@"

$(DAV1D_BUILD)/platform.o: $(DAV1D_PORT)/platform.c $(SDK_BUILD)/bsd32-v2-wire.h $(SDK_BUILD)/bsd32-syscalls.h mk/video.mk
	@mkdir -p "$(@D)"
	$(CC) $(DAV1D_FLAGS) -MMD -MP -c "$<" -o "$@"

$(DAV1D_BUILD)/errno.o: $(SDK)/libc/errno.c $(SDK_BUILD)/bsd32-syscalls.h mk/video.mk
	@mkdir -p "$(@D)"
	$(CC) $(DAV1D_FLAGS) -MMD -MP -c "$<" -o "$@"

$(DAV1D_BUILD)/stack.o: $(DAV1D_PORT)/stack.S mk/video.mk
	@mkdir -p "$(@D)"
	$(CC) -m32 -march=i486 -c "$<" -o "$@"

DAV1D_CODEC_OBJECTS := $(DAV1D_OBJECTS) $(AV1_HEAP_OBJECTS) $(AV1_STRINGS) \
  $(addprefix $(DAV1D_BUILD)/,platform.o errno.o stack.o)

$(SDK_BUILD)/dav1d.a: $(DAV1D_CODEC_OBJECTS) mk/video.mk
	$(CROSS)ar rcsD "$@" $(filter %.o,$^)

-include $(DAV1D_CODEC_OBJECTS:.o=.d)
