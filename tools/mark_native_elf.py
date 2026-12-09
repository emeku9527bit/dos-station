#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
import argparse
from pathlib import Path
import struct


ELF32, ELF64 = 1, 2
ET_REL, ET_EXEC, ET_DYN = 1, 2, 3
PT_DYNAMIC = 2
DT_ELFDOS_SYSCALL_ABI = 0x6000b501
# Class, object type, ABI revision, and whether to compact an empty BSS LOAD.
DEFAULT_PROFILE = (ELF64, ET_EXEC, 1, False)
PROFILES = {
    '--elf32': (ELF32, ET_EXEC, 1, False),
    '--elf32-compact-bss': (ELF32, ET_EXEC, 1, True),
    '--native32-v2': (ELF32, ET_EXEC, 2, True),
    '--v2': (ELF64, ET_EXEC, 2, False),
    '--elf32-shared': (ELF32, ET_DYN, 1, False),
    '--shared': (ELF64, ET_DYN, 1, False),
    '--relocatable': (ELF64, ET_REL, 1, False),
}


def program_headers(data, elf_class):
    if elf_class == ELF32:
        table, = struct.unpack_from('<I', data, 28)
        stride, count = struct.unpack_from('<HH', data, 42)
        header, size = struct.Struct('<8I'), 52
    else:
        table, = struct.unpack_from('<Q', data, 32)
        stride, count = struct.unpack_from('<HH', data, 54)
        header, size = struct.Struct('<II6Q'), 64
    if stride != header.size or not count or not size <= table <= len(data) - count * stride:
        raise ValueError(f'invalid ELF{32 * elf_class} program header table')
    return header, range(table, table + count * stride, stride)


def compact_bss(data):
    # GNU ld can place the zero-byte BSS LOAD at a page boundary past EOF.
    # The loader requires even an empty file range to be in bounds.
    header, offsets = program_headers(data, ELF32)
    for at in offsets:
        kind, offset, address, _, file_size, _, _, alignment = header.unpack_from(data, at)
        if kind == 1 and not file_size and offset > len(data):
            if address % 4096 or address % max(1, alignment):
                raise ValueError('unaligned empty ELF32 LOAD')
            struct.pack_into('<I', data, at + 4, 0)


def mark_syscall_abi(data, elf_class, syscall_abi):
    header, offsets = program_headers(data, elf_class)
    dynamic = [header.unpack_from(data, at) for at in offsets
               if struct.unpack_from('<I', data, at)[0] == PT_DYNAMIC]
    if len(dynamic) != 1:
        raise ValueError('expected one PT_DYNAMIC')
    if elf_class == ELF32:
        _, offset, _, _, size, memory_size, _, _ = dynamic[0]
        entry = struct.Struct('<II')
    else:
        _, _, offset, _, _, size, memory_size, _ = dynamic[0]
        entry = struct.Struct('<QQ')
    if (size != memory_size or not 0 < size <= 64 * entry.size or size % entry.size or
            not offsets.stop <= offset <= len(data) - size):
        raise ValueError('invalid PT_DYNAMIC file range')

    end = offset + size
    declared = False
    for at in range(offset, end, entry.size):
        tag, value = entry.unpack_from(data, at)
        if tag == DT_ELFDOS_SYSCALL_ABI:
            if declared or value != syscall_abi:
                raise ValueError('conflicting DT_ELFDOS_SYSCALL_ABI')
            declared = True
        if tag == 0:
            if any(data[at:end]):
                raise ValueError('expected zero padding at the end of PT_DYNAMIC')
            if not declared:
                if end - at < 2 * entry.size:
                    raise ValueError('no spare dynamic entry before DT_NULL')
                entry.pack_into(data, at, DT_ELFDOS_SYSCALL_ABI, syscall_abi)
            return
    raise ValueError('unterminated PT_DYNAMIC')


def mark(path, elf_class, object_type, abi, compact, syscall_abi=None):
    data = bytearray(path.read_bytes())
    bits = 32 if elf_class == ELF32 else 64
    header_size = 52 if elf_class == ELF32 else 64
    if len(data) < header_size or data[:7] != b'\x7fELF' + bytes((elf_class, 1, 1)):
        raise ValueError(f'invalid ELF{bits} header')
    machine = 3 if elf_class == ELF32 else 62
    if struct.unpack_from('<HHI', data, 16) != (object_type, machine, 1):
        raise ValueError(f'invalid ELF{bits} object type, machine or version')
    if compact:
        compact_bss(data)
    if syscall_abi is not None:
        if object_type != ET_DYN:
            raise ValueError('--syscall-abi requires a shared library profile')
        mark_syscall_abi(data, elf_class, syscall_abi)
    data[7:9] = bytes((0xb5, abi))
    path.write_bytes(data)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description='Mark the elf-dos ELF file ABI.')
    parser.add_argument('file', type=Path)
    parser.add_argument('--syscall-abi', type=int, choices=(1, 2),
                        help='declare the ABI required by a shared library issuing native system calls')
    profiles = parser.add_mutually_exclusive_group()
    for flag, profile in PROFILES.items():
        profiles.add_argument(flag, action='store_const', const=profile, dest='profile')
    parser.set_defaults(profile=DEFAULT_PROFILE)
    args = parser.parse_args()
    try:
        mark(args.file, *args.profile, syscall_abi=args.syscall_abi)
    except (OSError, ValueError) as error:
        raise SystemExit(f'{args.file}: {error}') from error
