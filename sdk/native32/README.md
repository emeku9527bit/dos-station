# Experimental Kernel32 native SDK

The SDK targets little-endian EM_386 ELF32 ET_EXEC with elf-dos
OSABI 0xB5 and ELF ABI version 1. The current `crt0.S` implements the
separately versioned Native32 startup contract v1: it reads argc/argv from
the checked startup block at the initial user ESP, requires 16-byte stack
alignment and the Kernel32 entry register/segment state, clears DF, and calls
`int bsd32_main(int argc, char **argv)` with the i386 C stack convention.
Its returned int becomes the native process exit status through
`process_exit`. Limits and exact stack layout are in
[`docs/NATIVE32-ABI.md`](../../docs/NATIVE32-ABI.md).

Old applications linked with their own no-argument startup remain usable
with zero arguments; they do not inspect or infer startup-v1 from stack
contents. The legacy acceptance app is deliberately built with
`BSD32_LEGACY_STARTUP` to retain that regression.

C applications include <bsd/native32.h>. The GNU C wrappers use EAX for
the generated service ID, EBX/ECX/EDX for arguments and EAX for the
signed result. The buffer wrappers include compiler memory barriers.
process_exit uses the SDK assembly entry in crt0.S and is noreturn.
See the [experimental contract](../../docs/NATIVE32-ABI.md).

The BIOS acceptance Make target builds this fixture in the repository.
There is a separate ELF with its own linker map and symbol audit.

```sh
make K32_E820=1 K32_PIT=1 K32_PMM=1 K32_PAGING=1 K32_USER=1 K32_ELF32=1 \
  build/kernel32-elf32/native32.elf
```

Build the argument-checking example with the same profile:

```sh
make K32_E820=1 K32_PIT=1 K32_PMM=1 K32_PAGING=1 K32_USER=1 K32_ELF32=1 \
  build/kernel32-elf32/native32-argv.elf
```

The CPL3 acceptance runner loads this exact ELF repeatedly with different
kernel-owned argument ranges, including empty/UTF-8 strings, the 16-argument
4096-byte boundary, a page-crossing pointer table, a rejected embedded NUL,
a user fault and an IRQ0 timeout. The application prints the received bytes
through Native32 `write`; the kernel verifies its byte-for-byte output
against the caller's ranges before cleanup. This is a test application, not
a shell or command-line parser.

The generated bsd32-syscalls.h comes from abi/syscalls.csv. Use the
repository generator to place it beside your other build outputs, then
include that directory and sdk/native32/include in the compiler search
path. The fixture linker script shows the fixed addresses and separate
RX and RW segments. The build marks the ELF and normalizes the unused
offset of its BSS-only segment with tools/mark_native_elf.py.

## Experimental v2 and SUM32

Include `<bsd/native32_v2.h>`, compile `crt0.S` with `BSD32_V2`, and
link `sdk/native32/v2.c`. The kernel and SDK use the same generated
`bsd32-v2-wire.h`. Mark the resulting ELF with
`tools/mark_native_elf.py --native32-v2`. The default shell RUN builds
the startup v1 argc/argv stack for this entry point.

```sh
make K32_DISK=1 K32_SHELL=1 kernel32-native32-files
```

Boot `build/kernel32-shell/e820.img` with
`build/kernel32-shell/native32-files.img` attached as the AHCI disk.

```dos
RUN B:\SUM32.ELF B:\DATA.BIN
STATUS
```

SUM32 takes its filename from argv[1]. STATUS displays the returned
CRC-32 as a signed integer. The example image also has EMPTY.BIN for
the zero-length case. See the [v2 ABI](../../docs/NATIVE32-ABI.md#native32-v2).

## Copy with verified readback

`make K32_DISK=1 K32_SHELL=1 native32-copy-check` builds `COPYCHK.ELF`.
Place the program and source on the prepared journaled FAT16 B: volume.
For a new destination of up to 4,096 bytes, use

```dos
RUN B:\COPYCHK.ELF B:\DATA.BIN B:\COPY.BIN /VERIFY
```

`/VERIFY` reopens the committed `B:\COPYCHK.TMP`, checks its length and
IEEE CRC-32 against the source, then publishes the destination with
journaled rename. Omit `/VERIFY` to publish after the write and close.
The command rejects an existing destination or temporary file. An I/O
failure aborts publication and attempts to remove the temporary file.
If the volume is quarantined, inspect `COPYCHK.TMP` after recovery
before removing it or retrying. A rename I/O error after commit can
leave an uncertain result until recovery. [Verification](../../docs/adr/ADR-KERNEL32-FAT16-LAUNCH.md#copy-with-post-write-verification)

## Shared libraries on B:

The executable links at `0xe0240000` using the SDK dynamic linker script.
The loader assigns each ET_DYN library a private base and binds its PLT and
GOT imports before CPL3. A library compiled with `-fPIC` can use initialized
private pointers to its own code and data through `R_386_RELATIVE`.
Use an uppercase 8.3 SONAME ending in `.SO` and copy the library under
that name to the B: root. `build/system/lib/32/libc.so` supplies the twelve
audited Picolibc string functions, the integer conversion subset from
`<bsd/stdlib.h>` and its `errno` from `<bsd/errno.h>`. The app and the
conversion functions use the same error word for the launch.
[`dynamic.ld`](dynamic.ld) · [Build options](../../mk/kernel32_e820.mk)
· [File admission, relocations and ABI](../../docs/adr/ADR-005-NATIVE-SHARED-LIBRARIES.md)

```sh
make K32_DISK=1 K32_SHELL=1 kernel32-disk-image kernel32-dynamic-apps
python3 tools/test_kernel32_dynamic.py build/kernel32-shell \
  build/system/lib/32/libc.so build/kernel32-dynamic
```

The test boots `build/kernel32-shell/e820.img` with the fixture disk
`build/kernel32-dynamic/direct.img`. To repeat the function check at
the COM1 prompt, use `RUN B:\LIBCTEST.ELF n` or `RUN B:\LIBCV2.ELF n`.
Use `RUN B:\SEARCH.ELF s` for the five search and bounded string functions.

## Binary64 math through x87

`make libm32` builds `build/system/lib/32/libm.so`. Install it on the B:
root as `LIBM.SO` and link against it with the dynamic executable options.
Compile math callers with `-mhard-float -mfpmath=387 -mno-sse -mno-mmx`.
Use `<math.h>` from `libc/include` for `fabs`, `copysign`, `frexp`,
`floor`, `ceil` and `trunc`. Their arguments are on the stack and
their binary64 results are returned in ST(0).
It needs a CPU with reported x87 support. With masked x87 exceptions,
the binary64 return quiets a signaling NaN.
[Floating-point behavior and reproduction](../../docs/adr/ADR-NATIVE32-LIBM.md)

## Standalone C build helper

Pass one C translation unit, the output path and any direct library
files (`.a` or `.SO`) to the helper. Paths are relative to the caller's working directory.
Set `CC` and `LD` to GNU tools targeting i386 ELF when the host tools
target another architecture. The helper generates the SDK headers from
the registry, links the matching startup, and marks the final ELF.
`NATIVE32_ABI` defaults to 1; set it to 2 for the packet ABI.
`NATIVE32_MAIN=1` selects the standard C entry `int main(int argc, char **argv)`
with either ABI. The default entry symbol is `bsd32_main`.
`NATIVE32_FPU=1` selects the x87 C ABI. Copy `.SO` dependencies to B:
under their SONAMEs. Link-time dependency directories stay out of the
ELF. The SDK linkers reject TLS and initializer sections.

```sh
NATIVE32_MAIN=1 sh tools/build_native32.sh app.c build/APP.ELF
NATIVE32_ABI=2 sh tools/build_native32.sh apps/native32-sum/main.c build/SUM32.ELF

make K32_DISK=1 K32_SHELL=1 kernel32-dynamic-apps
NATIVE32_ABI=2 sh tools/build_native32.sh tests/native32/picolibc_probe.c \
  build/STRTEST.ELF build/system/lib/32/libc.so
```

2026-11-22, base `490dd8c1`, ABI-002–005 and DEV-YJIT-001–003.
The SDK linked seven applications from a separate working directory
with spaces in source, output and library paths. Six QEMU BIOS boots
checked 42 primary launches and six repeats. The cases include code-only
programs, initialized data, fresh BSS, both syscall ABIs, transitive
libraries and x87 with its no-FPU fallback. Seven failed builds preserved
the previous output. Two builds reproduced the initialized-data app.
Ruby 4.0.9 checked both YJIT modes against the emitted load segments,
dynamic tags, i386 jump slots and guest dispositions. The checks took
0.003 s with YJIT and 0.002 s without it.
[Acceptance commands](../../.github/workflows/build.yml)


## Per-image Picolibc heap

`make native32-v2-heap` builds `build/sdk/native32/libheap-v2.a`.
With the archive selected through `NATIVE32_HEAP_LIB`, the C helper
makes `<stdlib.h>` and `<errno.h>` available for a static ABI v2 image.
The allocator provides `malloc`, `calloc`, `realloc` and `free`.
Each image starts with its own zeroed allocator state and `errno`.

```sh
make native32-v2-heap
NATIVE32_ABI=2 NATIVE32_HEAP_LIB=build/sdk/native32/libheap-v2.a \
  sh tools/build_native32.sh app.c build/APP.ELF
```

The first allocation obtains a private block. The arena expands in
32 KiB increments up to 256 KiB including allocator overhead, subject
to contiguous address space and the v2 limit of eight allocations.
An unsuccessful extension preserves the current heap. `free` makes
space available for reuse inside the image. RUN reclaims the mappings
on exit, fault or timeout.
[Memory service semantics](../../docs/NATIVE32-ABI.md#private-pages) ·
[Verification](../../docs/adr/ADR-NATIVE32-V2.md#picolibc-private-allocator)

## Integer conversion

`make picolibc-strtox32` builds `build/sdk/native32/libpico-strtox.a`.
Include `<bsd/stdlib.h>` and `<bsd/errno.h>` for `strtol`, `strtoul`,
`strtoll`, `strtoull` and `atoi`. The audited parser accepts ASCII
digits and whitespace. On i386 `long` is 32 bits and `long long` is
64 bits. Use the four `strto*` calls for range checks. `atoi` is for
values representable as `int`. The conversion archive and optional
heap share a process-local `errno`.

```sh
make picolibc-strtox32
sh tools/build_native32.sh app.c build/APP.ELF build/sdk/native32/libpico-strtox.a
```

[Verification](../../docs/adr/ADR-KERNEL32-ELF32-DYNAMIC.md#picolibc-integer-conversion)

## Floating-point string conversion

`<bsd/stdlib.h>` declares binary32 `strtof` and binary64 `strtod`.
Use `NATIVE32_FPU=1` for the x87 return ABI and link LIBC.SO or
`libpico-strtox.a`. Both functions use the x87 rounding direction.
Code using integer libc functions
can run on CPUs without an FPU.
[Input grammar, rounding and errno](../../docs/adr/ADR-005-NATIVE-SHARED-LIBRARIES.md#binary32-string-conversion)

## Standard console output

`make picolibc-stdio32` builds `build/sdk/native32/libpico-stdio-v2.a`.
Include `<bsd/stdio.h>` and select ABI v2 when linking. The archive
provides `stdout`, `putc`, `fputc`, `fputs`, `putchar`, `puts`,
`fwrite`, `ferror` and `clearerr`. The stream opens its console handle
on first output. Use `bsd_stdio_v2_stdout_close()` to release a handle
early. A later output call opens a handle again. `fwrite` reports
complete elements, and a failed transfer sets the stream error flag.

```sh
make picolibc-stdio32
NATIVE32_ABI=2 sh tools/build_native32.sh app.c build/APP.ELF build/sdk/native32/libpico-stdio-v2.a
```

[Verification](../../docs/adr/ADR-NATIVE32-V2.md#picolibc-console-output)

### Nonblocking console input

The same v2 archive provides `stdin`, `getc`, `fgetc`, `fread` and
`feof`. When there is no byte waiting, the read sets `errno` to
`EAGAIN` and sets `ferror(stdin)`. Call `clearerr(stdin)` before
retrying. `feof(stdin)` stays clear. A partial `fread` element leaves
the bytes it obtained in the destination and counts only complete
elements in its return value. `bsd_stdio_v2_stdin_close()` releases
the console handle. A later read can open a new one after any sticky
error has been cleared.
[Verification](../../docs/adr/ADR-NATIVE32-V2.md#picolibc-nonblocking-console-input)

### Read-only file streams

The v2 archive opens FAT16 root files with `fopen(path, "r")` or
`fopen(path, "rb")`. Use `fseek` to change the logical cursor
including any unread buffered bytes. `ftell` returns `-1` when the
position cannot fit i386's signed 32-bit `long`. A successful seek
clears EOF and preserves the error indicator. If a later sector
fails during a read, the buffer supplies the preceding valid bytes
before setting the error indicator. Close with `fclose`.
[Verification](../../docs/adr/ADR-NATIVE32-V2.md#picolibc-buffered-file-reads)

### Integer formatting

The v2 stdio archive includes `printf`, `vprintf`, `fprintf`, `vfprintf`,
`snprintf` and `vsnprintf`. It supports decimal, octal and hexadecimal
integers, characters, strings and `%%`. The integer lengths `hh`, `h`,
`l`, `ll` and `z` use the target C widths. The engine accepts field
width and precision up to 4,096 and reports a maximum result of 65,535
bytes. Rejected formats return `EOF` before emitting bytes. Examples
include floating-point, positional, wide-character, pointer and `%n`
formats. The engine runs on an i386 configuration with soft float.
[Verification](../../docs/adr/ADR-NATIVE32-V2.md#picolibc-integer-formatting)

### Journaled file updates

On the prepared BSDJRNL2 writable B: profile, open an existing regular
file with `r+`, `r+b` or `rb+`. One update stream can be open at a time.
Its logical position includes staged bytes. A read, seek, `fflush` or
`fclose` submits pending bytes as one bounded journaled update. The
file and staged range fit within 4,096 bytes. Call `fflush(NULL)` to
publish the active span without selecting a stream.

Check the result of the operation that submits the span. A failed or
uncertain update makes the stream unusable until closed. `clearerr`
clears the visible indicator. Closing a failed stream reports `EOF`.
When a program ends before submitting the data, the kernel releases
the handle and the staged bytes are discarded.
[Verification](../../docs/adr/ADR-NATIVE32-V2.md#picolibc-buffered-journaled-updates)

## ASCII ctype

Build the optional archive with `make picolibc-ctype32` and link
`build/sdk/native32/libpico-ctype.a` with either static SDK ABI.
`<bsd/ctype.h>` declares `isalnum`, `isalpha`, `isdigit`,
`islower`, `isspace`, `isupper`, `isxdigit` and `tolower`
for the ASCII C locale. The standard input domain is EOF or an
unsigned byte converted to int.
Dynamic applications using either SDK ABI link
`build/system/lib/32/libc.so` and place the library at `B:\LIBC.SO`.
[Qualification](../../docs/PICOLIBC-LICENSE-AUDIT.md#native-ascii-ctype)

## Binary search and sorting

`<bsd/stdlib.h>` declares `bsearch` and `qsort`. Dynamic applications
link `build/system/lib/32/libc.so` and use `B:\\LIBC.SO`. Both SDK ABIs
also support the static `build/sdk/native32/libpico-sort.a` produced by
`make picolibc-sort32`. A zero-width
array or an extent above `PTRDIFF_MAX` does not invoke the
comparator. The sort is in place and unstable.
[Shared library qualification](../../docs/test-results/native-shared-sort-2026-11-30.md)
· [Source audit](../../docs/PICOLIBC-LICENSE-AUDIT.md#native-binary-search-and-sorting)

## Floating-point rounding

Link `build/system/lib/32/libm.so` or the static SDK archive
`build/sdk/native32/libpico-fenv.a`. Build them with `make libm32`
or `make picolibc-fenv32`. `<bsd/fenv.h>`
declares `fegetround`, `fesetround` and the four rounding
modes. The functions use the enabled user x87 and SSE2 contexts.
They return `-1` when x87 is absent. An x87 and SSE2 mismatch
also returns `-1` from `fegetround`.
[Qualification](../../docs/adr/ADR-NATIVE32-LIBM.md#sdk-rounding-controls)
