#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build a new reproducible application disk. All timestamps and slack are zero."""
import argparse
import re
import struct
from pathlib import Path
from make_test_disk import image, prepare_replace_journal, write_sparse

FAT16_NAME = re.compile(r'[A-Z0-9_$~-]{1,8}\.[A-Z0-9_$~-]{1,3}')


def build_volume(files, disk=None):
    if disk is None:
        disk = image()
    bps, spc, reserved, copies, entries, _, _, spf = struct.unpack_from('<HBHBHHBH', disk, 11)
    cluster_bytes = bps * spc
    root_offset = (reserved + copies * spf) * bps
    data_offset = root_offset + entries * 32
    if len(files) > entries:
        raise ValueError('FAT16 root directory is full')
    starts = {}
    cluster = 2
    for i, (name, data) in enumerate(files.items()):
        if not FAT16_NAME.fullmatch(name):
            raise ValueError(f'Invalid FAT16 filename: {name}')
        root = root_offset + i * 32
        stem, ext = name.split('.')
        disk[root:root+11] = stem.encode().ljust(8) + ext.encode().ljust(3)
        disk[root+11] = 0x20
        count = (len(data) + cluster_bytes - 1) // cluster_bytes
        start = data_offset + (cluster - 2) * cluster_bytes
        if start + count * cluster_bytes > len(disk):
            raise ValueError(f'FAT16 volume is full at {name}')
        struct.pack_into('<HI', disk, root+26, cluster if data else 0, len(data))
        starts[name] = start // bps if data else None
        disk[start:start+len(data)] = data
        for copy in range(copies):
            fat = (reserved + copy * spf) * bps
            for index in range(count):
                current = cluster + index
                link = current + 1 if index + 1 < count else 0xffff
                struct.pack_into('<H', disk, fat + current * 2, link)
        cluster += count
    return disk, starts


def demo_data(seed):
    return bytes((i * 29 + (i >> 3) * 17 + seed) & 255 for i in range(3557))


def files_demo(directory):
    return build_volume({
        'SUM32.ELF': (directory/'sum32.elf').read_bytes(),
        'DATA.BIN': demo_data(7),
        'EMPTY.BIN': b'',
    })[0]


def build(directory):
    args = (directory / 'native32-argv.elf').read_bytes()
    second = (directory / 'second.elf').read_bytes()
    files = {'ARGS': args, 'RUN': args, 'SECOND': second,
             'LEGACY': (directory / 'native32.elf').read_bytes(),
             'SHORT': args[:40], 'BAD': b'unsupported format', 'BIG': bytes(256*1024+1),
             'LIMIT': args.ljust(256*1024, b'\0')}
    return build_volume({name + '.ELF': data for name, data in files.items()})[0]

def replace_args(disk, directory):
    """Replace just the first root file on our generated image, offline."""
    root = 264*512
    assert disk[root:root+11] == b'ARGS    ELF'
    first, old_size = struct.unpack_from('<HI', disk, root+26)
    old = (directory/'native32-argv.elf').read_bytes()
    new = (directory/'second.elf').read_bytes()
    assert first == 2 and len(old) == old_size and 0 < len(new) <= old_size
    start = 296*512
    assert disk[start:start+old_size] == old
    keep = (len(new)+1023)//1024
    clusters = (old_size+1023)//1024
    disk[start:start+clusters*1024] = new.ljust(clusters*1024, b'\0')
    for sector in (8,136):
        for i in range(keep-1, clusters):
            struct.pack_into('<H', disk, sector*512+2*(first+i), 0xffff if i==keep-1 else 0)
    struct.pack_into('<I', disk, root+28, len(new))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--replace-args', action='store_true')
    parser.add_argument('--native32-files', action='store_true')
    parser.add_argument('--journal-v2', action='store_true')
    options = parser.parse_args()
    assert not (options.replace_args and options.native32_files)
    data = files_demo(options.build) if options.native32_files else build(options.build)
    if options.replace_args:
        replace_args(data, options.build)
    if options.journal_v2:
        prepare_replace_journal(data, 2)
    write_sparse(options.output, data, exclusive=True)
