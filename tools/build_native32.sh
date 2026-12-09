#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
set -eu

if [ "$#" -lt 2 ]; then
    echo 'Usage: [NATIVE32_MAIN=1] [NATIVE32_HEAP_LIB=libheap-v2.a] sh tools/build_native32.sh SOURCE.c OUTPUT.elf [LIBRARY.SO|LIBRARY.a ...]' >&2
    exit 2
fi
source=$1
output=$2
shift 2
dynamic=0
case "$source" in
    -*) echo "Source path must not start with a dash: $source" >&2; exit 2 ;;
esac
case "$output" in
    /*) ;;
    *) output=$PWD/$output ;;
esac
for library do
    case "$library" in
        -*) echo "Library path must not start with a dash: $library" >&2; exit 2 ;;
    esac
    if [ ! -f "$library" ]; then
        echo "Library file missing: $library" >&2
        exit 2
    fi
    case "$library" in
        *.a) ;;
        *) dynamic=1; set -- "$@" -rpath-link "$(dirname "$library")" ;;
    esac
done

abi=${NATIVE32_ABI:-1}
case "$abi" in
    1) define=; marker=--elf32-compact-bss ;;
    2) define=-DBSD32_V2; marker=--native32-v2 ;;
    *) echo 'NATIVE32_ABI must be 1 or 2' >&2; exit 2 ;;
esac
case "${NATIVE32_MAIN:-0}" in
    0) entry_define= ;;
    1) entry_define=-DBSD32_C_MAIN ;;
    *) echo 'NATIVE32_MAIN must be 0 or 1' >&2; exit 2 ;;
esac
heap_archive=${NATIVE32_HEAP_LIB:-}
if [ -n "$heap_archive" ]; then
    case "$heap_archive" in
        -*) echo 'NATIVE32_HEAP_LIB path must not start with a dash' >&2; exit 2 ;;
    esac
    if [ "$abi" -ne 2 ] || [ "$dynamic" -ne 0 ] || [ ! -f "$heap_archive" ]; then
        echo 'NATIVE32_HEAP_LIB requires an existing archive and a static Native32 v2 executable' >&2
        exit 2
    fi
    set -- "$@" "$heap_archive"
fi

case "${NATIVE32_FPU:-0}" in
    0) float_flags=-msoft-float ;;
    1) float_flags='-mhard-float -mfpmath=387' ;;
    *) echo 'NATIVE32_FPU must be 0 or 1' >&2; exit 2 ;;
esac

root=$(CDPATH= cd "$(dirname "$0")/.." && pwd)
outdir=$(dirname "$output")
mkdir -p "$outdir"
work=$(mktemp -d "$outdir/.native32.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
sdk=$root/sdk/native32
python=${PYTHON:-python3}
"$python" "$root/tools/gen_native32_syscalls.py" "$root/abi/syscalls.csv" "$work/bsd32-syscalls.h"
if [ "$abi" -eq 2 ]; then
    "$python" "$root/tools/gen_native32_v2.py" "$root/abi/syscalls.csv" \
        "$root/abi/native32-v2.json" "$work/bsd32-v2-wire.h"
fi

if [ "$dynamic" -ne 0 ]; then
    # Generate GOT references for external data on toolchains that use COPY with -fPIE.
    model=-fPIC
else
    model='-fno-pie -fno-pic'
fi
compile_c() {
    if [ -n "$heap_archive" ]; then
        set -- -I"$root/sdk/common/heap/include" "$@"
    fi
    "${CC:-cc}" -std=c11 -ffreestanding -fno-builtin -fno-stack-protector \
        -fno-asynchronous-unwind-tables -fcf-protection=none -m32 -march=i386 -mtune=i386 \
        -mno-sse -mno-mmx $float_flags $model $define -Os -Wall -Wextra -Werror \
        -I"$work" -I"$sdk/include" -I"$root/libc/include" -c "$@"
}
compile_c "$source" -o "$work/main.o"
"${CC:-cc}" -m32 -march=i386 $define $entry_define -I"$work" -I"$sdk/include" -c "$sdk/crt0.S" -o "$work/crt0.o"
if [ "$abi" -eq 2 ]; then
    compile_c "$sdk/v2.c" -o "$work/v2.o"
    set -- "$work/v2.o" "$@"
fi

if [ "$dynamic" -ne 0 ]; then
    "${LD:-ld}" -m elf_i386 --defsym=native_exec_base=0xe0240000 -T "$sdk/dynamic.ld" \
        --hash-style=sysv --no-undefined --no-copy-dt-needed-entries --no-dynamic-linker \
        -z noexecstack -z now -z norelro --strip-all -e _start -o "$work/app.elf" \
        "$work/crt0.o" "$work/main.o" "$@"
else
    "${LD:-ld}" -m elf_i386 -Bstatic -T "$sdk/linker.ld" -z noexecstack -o "$work/app.elf" \
        "$work/crt0.o" "$work/main.o" "$@"
fi
"$python" "$root/tools/mark_native_elf.py" "$work/app.elf" "$marker"
# Commit the marked file inside the same filesystem after a successful link.
"$python" -c 'import os, sys; os.replace(sys.argv[1], sys.argv[2])' "$work/app.elf" "$output"
