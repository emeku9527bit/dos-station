#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
import argparse
from pathlib import Path
import struct


ET_EXEC, ET_DYN = 2, 3
PT_DYNAMIC = 2
DT_ELFDOS_SYSCALL_ABI = 0x6000b501
# Object type, ABI revision, and whether to compact an empty BSS LOAD.
DEFAULT_PROFILE = (ET_EXEC, 1, False)
PROFILES = {
    '--elf32': (ET_EXEC, 1, False),
    '--elf32-compact-bss': (ET_EXEC, 1, True),
    '--native32-v2': (ET_EXEC, 2, True),
    '--elf32-shared': (ET_DYN, 1, False),
}


def program_headers(data):
    table, = struct.unpack_from('<I', data, 28)
    stride, count = struct.unpack_from('<HH', data, 42)
    header = struct.Struct('<8I')
    if stride != header.size or not count or not 52 <= table <= len(data) - count * stride:
        raise ValueError('invalid ELF32 program header table')
    return header, range(table, table + count * stride, stride)


def compact_bss(data):
    # GNU ld can place the zero-byte BSS LOAD at a page boundary past EOF.
    # The loader requires even an empty file range to be in bounds.
    header, offsets = program_headers(data)
    for at in offsets:
        kind, offset, address, _, file_size, _, _, alignment = header.unpack_from(data, at)
        if kind == 1 and not file_size and offset > len(data):
            if address % 4096 or address % max(1, alignment):
                raise ValueError('unaligned empty ELF32 LOAD')
            struct.pack_into('<I', data, at + 4, 0)


def mark_syscall_abi(data, syscall_abi):
    header, offsets = program_headers(data)
    dynamic = [header.unpack_from(data, at) for at in offsets
               if struct.unpack_from('<I', data, at)[0] == PT_DYNAMIC]
    if len(dynamic) != 1:
        raise ValueError('expected one PT_DYNAMIC')
    _, offset, _, _, size, memory_size, _, _ = dynamic[0]
    entry = struct.Struct('<II')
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


def mark(path, object_type, abi, compact, syscall_abi=None):
    data = bytearray(path.read_bytes())
    if len(data) < 52 or data[:7] != b'\x7fELF\x01\x01\x01':
        raise ValueError('invalid ELF32 header')
    if struct.unpack_from('<HHI', data, 16) != (object_type, 3, 1):
        raise ValueError('invalid ELF32 object type, machine or version')
    if compact:
        compact_bss(data)
    if syscall_abi is not None:
        if object_type != ET_DYN:
            raise ValueError('--syscall-abi requires a shared library profile')
        mark_syscall_abi(data, syscall_abi)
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
