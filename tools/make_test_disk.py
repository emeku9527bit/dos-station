#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Create a NEW disposable FAT16 superfloppy. Refuses to overwrite any path."""
import argparse
from pathlib import Path
import struct
import zlib


WIDE_RESERVED = 38


def write_sparse(destination, disk, *, exclusive=False):
    """Write a raw image to a path or an open binary file, skipping zero blocks."""
    if hasattr(destination, 'write'):
        _write_sparse(destination, disk)
        return
    with Path(destination).open('xb' if exclusive else 'wb') as stream:
        _write_sparse(stream, disk)


def _write_sparse(stream, disk):
    zero = bytes(4096)
    for offset in range(0, len(disk), len(zero)):
        block = disk[offset:offset + len(zero)]
        if block != zero[:len(block)]:
            stream.seek(offset)
            stream.write(block)
    stream.truncate(len(disk))


def prepare_replace_journal(disk, version=1):
    if version not in range(1, 11):
        raise ValueError("unsupported FAT16 replace journal version")
    tag = b'A' if version == 10 else str(version).encode('ascii')
    minimum = WIDE_RESERVED if version >= 6 else 7 if version >= 4 else 3
    assert struct.unpack_from('<H', disk, 14)[0] >= minimum and disk[16] == 2
    disk[3:11] = b'BSDJRNL' + tag
    record = bytearray(512)
    struct.pack_into('<8sHHI', record, 0, b'BSDFAJ' + tag + b'\0', version, 0, zlib.crc32(disk[:512]))
    struct.pack_into('<I', record, 508, zlib.crc32(record[:508]))
    disk[1024:1536] = record


def image(total=None, journal=False, spc=None):
    if spc is None:
        spc = {2: 1, 3: 4, 4: 1, 5: 32, 6: 1, 8: 4, 9: 8, 10: 16}.get(journal, 2)
    reserved, fats, fat_sectors, roots = (WIDE_RESERVED if (journal or 0) >= 6 else 8), 2, 128, 512
    if total is None:
        minimum = 4085 * spc + reserved + fats * fat_sectors + roots // 16
        default_total = 16384 if spc == 1 else 32768 if journal == 7 else 65536
        if journal == 9 and spc >= 8:
            default_total = 131072
        if journal == 10:
            # Provide room for an old chain, a fresh chain and small fixtures.
            occupied = 2 * 4096 * spc + reserved + fats * fat_sectors + roots // 16
            default_total = max(default_total, (occupied + 4095) & ~4095)
        total = max(default_total, (minimum + 4095) & ~4095)
    assert spc in (1, 2, 4, 8, 16, 32, 64)
    assert 4085 <= (total-reserved-fats*fat_sectors-roots//16)//spc <= fat_sectors * 256 - 2
    b=bytearray(total*512)
    b[:3]=bytes([0xeb,0x3c,0x90]);b[3:11]=b'BSDTEST '
    struct.pack_into('<HBHBHHBHHHII',b,11,512,spc,reserved,fats,roots,total if total<65536 else 0,0xf8,fat_sectors,32,64,0,total if total>=65536 else 0)
    b[36]=0x80;b[38]=0x29;struct.pack_into('<I',b,39,0x42534413)
    b[43:54]=b'NO NAME    ';b[54:62]=b'FAT16   ';b[510:512]=b'\x55\xaa'
    b[512:533]=b'BSD-DOS TEST DISK v1\n'
    for copy in range(fats):
        struct.pack_into('<HH',b,(reserved+copy*fat_sectors)*512,0xfff8,0xffff)
    if journal:
        prepare_replace_journal(b, int(journal))
    return b
if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    profiles = parser.add_mutually_exclusive_group()
    profiles.add_argument('--journal', dest='journal', action='store_const', const=1)
    profiles.add_argument('--journal-v2', dest='journal', action='store_const', const=2)
    profiles.add_argument('--journal-v3', dest='journal', action='store_const', const=3)
    profiles.add_argument('--journal-v4', dest='journal', action='store_const', const=4)
    profiles.add_argument('--journal-v5', dest='journal', action='store_const', const=5)
    profiles.add_argument('--journal-v6', dest='journal', action='store_const', const=6)
    profiles.add_argument('--journal-v7', dest='journal', action='store_const', const=7)
    profiles.add_argument('--journal-v8', dest='journal', action='store_const', const=8)
    profiles.add_argument('--journal-v9', dest='journal', action='store_const', const=9)
    profiles.add_argument('--journal-v10', dest='journal', action='store_const', const=10)
    parser.add_argument('--spc', type=int, choices=(1, 2, 4, 8, 16, 32, 64))
    args = parser.parse_args()
    write_sparse(args.output, image(journal=args.journal, spc=args.spc), exclusive=True)
