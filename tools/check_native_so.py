#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Validate an elf-dos standalone shared library."""
import argparse
from pathlib import Path
import re
import struct

if __package__:
    from .mark_native_elf import DT_ELFDOS_SYSCALL_ABI, mark_syscall_abi
else:
    from mark_native_elf import DT_ELFDOS_SYSCALL_ABI, mark_syscall_abi

EXPORTS = {'memcpy', 'memmove', 'memset', 'memcmp', 'strlen', 'strcmp', 'strcpy'}
DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_SYMENT, DT_SONAME = 4, 5, 6, 10, 11, 14
DT_BIND_NOW, DT_FLAGS, DT_FLAGS_1 = 24, 30, 0x6ffffffb
REQUIRED_TAGS = {DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_SYMENT, DT_SONAME}
STANDALONE_TAGS = REQUIRED_TAGS | {DT_BIND_NOW, DT_FLAGS, DT_FLAGS_1}
MAX_SYMBOLS = 128
REL_TAGS = (17, 18, 19, 0x6ffffffa)


def file_offset(loads, address, length, required, forbidden):
    for flags, offset, virtual, size, _ in loads:
        displacement = address - virtual
        if flags & required == required and not flags & forbidden and 0 <= displacement <= size - length:
            return offset + displacement
    raise ValueError('dynamic metadata is outside its file-backed LOAD segment')


def string_at(pool, index, description):
    end = pool.find(b'\0', index) if 0 < index < len(pool) else -1
    if end <= index:
        raise ValueError(f'invalid {description} string')
    return pool[index:end]


def dynamic_exports(data, loads, tags, pool):
    symbol = struct.Struct('<IIIBBH')
    if tags[DT_SYMENT] != symbol.size:
        raise ValueError('invalid DT_SYMENT')
    hash_address = tags[DT_HASH]
    hash_offset = file_offset(loads, hash_address, 8, 4, 2)
    buckets, count = struct.unpack_from('<II', data, hash_offset)
    if not 1 <= buckets <= MAX_SYMBOLS or not 1 <= count <= MAX_SYMBOLS:
        raise ValueError('invalid DT_HASH symbol count')
    hash_size = 8 + 4 * (buckets + count)
    if file_offset(loads, hash_address, hash_size, 4, 2) != hash_offset:
        raise ValueError('inconsistent DT_HASH file range')
    if any(index >= count for (index,) in struct.iter_unpack('<I', data[hash_offset + 8:hash_offset + hash_size])):
        raise ValueError('invalid DT_HASH index')

    symtab = file_offset(loads, tags[DT_SYMTAB], count * symbol.size, 4, 2)
    if any(data[symtab:symtab + symbol.size]):
        raise ValueError('invalid null dynamic symbol')
    functions, objects = set(), set()
    for i in range(1, count):
        name, value, size, info, visibility, section = symbol.unpack_from(data, symtab + i * symbol.size)
        if info not in (0x11, 0x12) or visibility or not 1 <= section < 0xff00 or not size:
            raise ValueError('expected a defined, default-visible global symbol with nonzero size')
        name = bytes(string_at(pool, name, 'dynamic symbol'))
        if info == 0x12:
            file_offset(loads, value, size, 1, 2)
            functions.add(name)
        else:
            if not any(flags == 6 and 0 <= value - virtual <= memory - size
                       for flags, _, virtual, _, memory in loads):
                raise ValueError('exported object is outside writable LOAD memory')
            objects.add(name)
    return functions, objects


def validate_relative(data, loads, tags):
    table, size, stride, count = REL_TAGS
    if not {table, size, stride, count} & tags.keys():
        return
    if not {table, size, stride} <= tags.keys():
        raise ValueError('incomplete relative relocation table')
    record = struct.Struct('<II')
    length = tags[size]
    if tags[stride] != record.size or not 0 < length <= 64 * record.size or length % record.size:
        raise ValueError('invalid relative relocation table size')
    if tags.get(count, length // record.size) != length // record.size:
        raise ValueError('invalid relative relocation count')
    start = file_offset(loads, tags[table], length, 4, 2)
    width = 4
    destinations = set()
    for address, info in record.iter_unpack(data[start:start + length]):
        if info != 8:
            raise ValueError('expected symbol-free RELATIVE relocation')
        if address % width or address in destinations or not any(
            flags == 6 and 0 <= address - virtual <= memory - width
            for flags, _, virtual, _, memory in loads
        ):
            raise ValueError('invalid relative relocation destination')
        destinations.add(address)


def validate_standalone(data, expected_soname, expected_exports=None, expected_objects=None, *,
                        relative=False, syscall_abi=None):
    """Check the standalone subset, including explicitly permitted metadata."""
    header_size = 52
    if len(data) < header_size or data[:9] != b'\x7fELF\x01\x01\x01\xb5\x01':
        raise ValueError('expected little-endian native ELF32 library ABI 1')
    if struct.unpack_from('<HHI', data, 16) != (3, 3, 1):
        raise ValueError('expected EM_386 ET_DYN')
    if struct.unpack_from('<I', data, 24)[0]:
        raise ValueError('shared library entry must be zero')
    start = struct.unpack_from('<I', data, 28)[0]
    stride, count = struct.unpack_from('<HH', data, 42)
    header = struct.Struct('<8I')
    if stride != header.size or not 1 <= count <= 16 or not header_size <= start <= len(data) - count * stride:
        raise ValueError('invalid program header table')

    loads, dynamic = [], None
    for i in range(count):
        kind, offset, virtual, _, size, memory, flags, _ = header.unpack_from(data, start + i * stride)
        if kind == 3:
            raise ValueError('PT_INTERP is outside the native standalone subset')
        if kind not in (1, 2):
            continue
        if offset + size > len(data) or size > memory:
            raise ValueError('program header file range is invalid')
        if kind == 1:
            if flags & 3 == 3:
                raise ValueError('writable executable segment')
            loads.append((flags, offset, virtual, size, memory))
        else:
            if dynamic is not None:
                raise ValueError('duplicate PT_DYNAMIC')
            dynamic = offset, virtual, size

    if dynamic is None:
        raise ValueError('missing PT_DYNAMIC')
    offset, virtual, size = dynamic
    entry = struct.Struct('<II')
    if not 0 < size <= 64 * entry.size or size % entry.size or file_offset(loads, virtual, size, 6, 1) != offset:
        raise ValueError('invalid PT_DYNAMIC')
    allowed = STANDALONE_TAGS
    if relative:
        allowed = allowed | set(REL_TAGS)
    if syscall_abi is not None:
        allowed = allowed | {DT_ELFDOS_SYSCALL_ABI}
    tags = {}
    for tag, value in entry.iter_unpack(data[offset:offset + size]):
        if tag == 0 and value == 0:
            break
        if tag not in allowed:
            raise ValueError(f'unsupported standalone dynamic tag {tag:#x}')
        if tag in tags:
            raise ValueError(f'duplicate dynamic tag {tag:#x}')
        tags[tag] = value
    else:
        raise ValueError('unterminated PT_DYNAMIC')
    if tags.get(DT_BIND_NOW, 0) or tags.get(DT_FLAGS, 0) & ~8 or tags.get(DT_FLAGS_1, 0) & ~1:
        raise ValueError('unsupported dynamic flags')
    if tags.get(DT_ELFDOS_SYSCALL_ABI) != syscall_abi:
        raise ValueError('unexpected required syscall ABI')
    if relative:
        validate_relative(data, loads, tags)

    if not REQUIRED_TAGS <= tags.keys() or not 1 <= tags[DT_STRSZ] <= 4096:
        raise ValueError('incomplete dynamic symbol or string metadata')
    strtab = file_offset(loads, tags[DT_STRTAB], tags[DT_STRSZ], 4, 2)
    pool = data[strtab:strtab + tags[DT_STRSZ]]
    if pool[0]:
        raise ValueError('invalid dynamic string table')
    soname = string_at(pool, tags[DT_SONAME], 'DT_SONAME')
    if not re.fullmatch(rb'[A-Z0-9_$~-]{1,8}\.SO', soname) or soname != expected_soname.encode('ascii'):
        raise ValueError(f'DT_SONAME {soname!r} does not match {expected_soname}')
    functions, objects = dynamic_exports(data, loads, tags, pool)
    for kind, actual, expected in (('function', functions, expected_exports), ('object', objects, expected_objects)):
        if expected is not None and actual != {name.encode('ascii') for name in expected}:
            raise ValueError(f'unexpected {kind} exports {sorted(actual)}')
    return expected_soname


def check(path, mark=False, expected_exports=EXPORTS, soname=None, expected_objects=(), *,
          relative=False, syscall_abi=None):
    p = Path(path)
    b = bytearray(p.read_bytes())
    if mark:
        if syscall_abi is not None:
            if len(b) < 52 or b[:7] != b'\x7fELF\x01\x01\x01':
                raise ValueError('invalid ELF image for syscall ABI declaration')
            mark_syscall_abi(b, syscall_abi)
        b[7:9] = bytes((0xB5, 1))  # existing experimental BSD-DOS ABI; not IANA assigned
    soname = validate_standalone(b, soname or p.name.upper(), expected_exports, expected_objects,
                                 relative=relative, syscall_abi=syscall_abi)
    if mark:
        p.write_bytes(b)
    relocations = 'relative relocations only' if relative else 'no relocations'
    requirement = f', syscall ABI {syscall_abi}' if syscall_abi is not None else ''
    print(f'{p}: native ELF32 {soname}, {len(expected_exports)} function and '
          f'{len(expected_objects)} data exports, no imports, {relocations}, W^X{requirement}')

if __name__ == '__main__':
    ap=argparse.ArgumentParser()
    ap.add_argument('file')
    ap.add_argument('--mark',action='store_true')
    ap.add_argument('--exports',nargs='+',default=EXPORTS)
    ap.add_argument('--objects',nargs='+',default=())
    ap.add_argument('--soname',help='expected runtime name when it differs from the uppercase filename')
    ap.add_argument('--relative', action='store_true', help='allow symbol-free RELATIVE relocations')
    ap.add_argument('--syscall-abi', type=int, choices=(1, 2), help='require the declared native syscall ABI')
    a=ap.parse_args()
    try:
        check(a.file, a.mark, set(a.exports), a.soname, set(a.objects),
              relative=a.relative, syscall_abi=a.syscall_abi)
    except (ValueError, struct.error) as error:
        ap.error(str(error))
