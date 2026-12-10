# SPDX-License-Identifier: BSD-2-Clause
SDK := sdk/native32
C_MAIN := 1
SDK_TOOLS := tools/build_native32.sh tools/mark_native_elf.py tools/gen_native32_syscalls.py tools/gen_native32_v2.py
SDK_INPUTS := $(SDK_TOOLS) $(SDK)/crt0.S $(SDK)/v2.c $(SDK)/linker.ld \
	$(wildcard $(SDK)/include/bsd/*.h sdk/common/path/*.h sdk/common/ui/*.h libc/include/*.h) \
	abi/syscalls.csv abi/native32-v2.json

$(SDK_BUILD)/bsd32-syscalls.h: abi/syscalls.csv tools/gen_native32_syscalls.py
	@mkdir -p "$(@D)"
	$(PYTHON) tools/gen_native32_syscalls.py "$<" "$@"

$(SDK_BUILD)/bsd32-v2-wire.h: abi/syscalls.csv abi/native32-v2.json tools/gen_native32_v2.py
	@mkdir -p "$(@D)"
	$(PYTHON) tools/gen_native32_v2.py "$<" abi/native32-v2.json "$@"

$(SDK_BUILD)/bsd32-system-version.h: tools/gen_kernel32_version.py
	@mkdir -p "$(@D)"
	$(PYTHON) tools/gen_kernel32_version.py "$@" kernel32-station

$(APP_DIR)/DESKTOP.ELF: apps/desktop/main.c apps/desktop/view.h apps/desktop/menu_font.h apps/native_v2_process.h
$(APP_DIR)/COMMAND.ELF: apps/command/native32.c apps/native_v2_directory.h apps/native_v2_process.h
$(APP_DIR)/FILEMAN.ELF: apps/fileman/main.c apps/native_v2_directory.h
$(APP_DIR)/VIDEO.ELF: apps/video/main.c apps/video/ppm.h apps/video/matroska.h apps/video/decoder/platform.h \
  $(SDK_BUILD)/dav1d.a $(SDK_BUILD)/udiv64.a
$(APP_DIR)/OML.ELF: apps/oml/main.c
$(APP_DIR)/COPYCHK.ELF: C_MAIN := 0
$(APP_DIR)/COPYCHK.ELF: apps/native32-copy-check/main.c apps/native32_crc32.h
$(APPS): $(SDK_INPUTS) apps/native_v2_display.h apps/native_v2_io.h mk/native32.mk
	NATIVE32_ABI=2 NATIVE32_MAIN=$(C_MAIN) CC="$(CC)" LD="$(LD)" PYTHON="$(PYTHON)" \
		sh tools/build_native32.sh "$(filter apps/%.c,$^)" "$@" $(filter %.a,$^)

$(SDK_BUILD)/udiv64.o: $(SDK)/libc/udiv64.c mk/native32.mk
	@mkdir -p "$(@D)"
	$(CC) $(COMMON_CFLAGS) $(SOFT_FLOAT) -c "$<" -o "$@"
$(SDK_BUILD)/udiv64.a: $(SDK_BUILD)/udiv64.o
	$(CROSS)ar rcsD "$@" "$<"

PICO := third_party/picolibc
STRINGS := memcpy memmove memset memcmp strlen strcmp strcpy memchr strchr strrchr strncmp strncpy strspn strcspn strpbrk strstr
INTEGERS := strtol strtoul strtoll strtoull
CHARACTERS := isalnum isalpha iscntrl isdigit isgraph islower isprint ispunct isspace isupper isxdigit tolower toupper
MATH := fabs copysign frexp floor ceil trunc round
X87 := -mhard-float -mfpmath=387 -mno-sse -mno-mmx
LIBC_SRC := $(addprefix $(PICO)/string/,$(addsuffix .c,$(STRINGS))) \
	$(addprefix $(PICO)/libc/stdio/,$(addsuffix .c,$(INTEGERS))) \
	$(addprefix $(PICO)/libc/ctype/,$(addsuffix .c,$(CHARACTERS))) \
	$(PICO)/libc/stdlib/atoi.c $(PICO)/libc/search/bsearch.c sdk/common/search/sort.c \
	sdk/common/strtox/strtof.c sdk/common/strtox/strtod.c $(SDK)/libc/errno.c $(SDK)/libc/udiv64.c
LIBM_SRC := $(addprefix $(PICO)/libm/s_,$(addsuffix .c,$(MATH))) sdk/common/fenv/rounding.c
PIC_BUILD := $(SDK_BUILD)/pic
LIBC_OBJ := $(addprefix $(PIC_BUILD)/,$(LIBC_SRC:.c=.o))
LIBM_OBJ := $(addprefix $(PIC_BUILD)/,$(LIBM_SRC:.c=.o))
PIC_FLAGS := $(COMMON_CFLAGS) -fPIC -Isdk/native32/include -I$(SDK_BUILD)

$(LIBC_OBJ): LIB_FLAGS := $(SOFT_FLOAT) -DBSD_LIBC_SHARED -Isdk/common/strtox/port
$(addprefix $(PIC_BUILD)/$(PICO)/libc/ctype/,$(addsuffix .o,$(CHARACTERS))): LIB_FLAGS := -Isdk/common/ctype/port
$(PIC_BUILD)/$(PICO)/libc/search/bsearch.o: LIB_FLAGS := -Isdk/common/search/port
$(PIC_BUILD)/sdk/native32/libc/udiv64.o: LIB_FLAGS := $(SOFT_FLOAT) -fvisibility=hidden
$(addprefix $(PIC_BUILD)/sdk/common/strtox/,strtof.o strtod.o): LIB_FLAGS := $(X87) -DBSD_LIBC_SHARED
$(LIBM_OBJ): LIB_FLAGS := $(X87) -fvisibility=hidden -Ikernel/platform/x86
$(PIC_BUILD)/sdk/common/fenv/rounding.o: LIB_FLAGS := $(X87) -Ikernel/platform/x86

$(PIC_BUILD)/%.o: %.c $(SDK_BUILD)/bsd32-syscalls.h mk/native32.mk
	@mkdir -p "$(@D)"
	$(CC) $(PIC_FLAGS) $(LIB_FLAGS) -MMD -MP -c "$<" -o "$@"

SO_FLAGS := -m elf_i386 -T $(SDK)/dynamic.ld --hash-style=sysv --no-undefined \
	--no-copy-dt-needed-entries --no-dynamic-linker -z noexecstack -z now -z norelro --strip-all -shared -e 0

$(APP_DIR)/LIBC.SO: $(LIBC_OBJ) $(SDK)/dynamic.ld tools/check_native_so.py
	@mkdir -p "$(@D)"
	$(LD) $(SO_FLAGS) -Bsymbolic-functions -soname LIBC.SO -o "$@" $(filter %.o,$^)
	$(PYTHON) tools/check_native_so.py "$@" --mark --exports $(STRINGS) $(INTEGERS) strtof strtod atoi qsort bsearch $(CHARACTERS) --objects bsd_heap_errno

$(APP_DIR)/LIBM.SO: $(LIBM_OBJ) $(SDK)/dynamic.ld tools/check_native_so.py
	@mkdir -p "$(@D)"
	$(LD) $(SO_FLAGS) -soname LIBM.SO -o "$@" $(filter %.o,$^)
	$(PYTHON) tools/check_native_so.py "$@" --mark --exports $(MATH) fegetround fesetround

-include $(LIBC_OBJ:.o=.d) $(LIBM_OBJ:.o=.d)
