#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build and inspect the Kernel32 BIOS floppy and its component manifest."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib

SECTOR = 512
IMAGE_BYTES = 2880 * SECTOR
MANIFEST_OFFSET = IMAGE_BYTES - 2 * SECTOR
MAGIC = b'ELFDOS32'
VERSION = 1
HEADER = struct.Struct('<8sHH')
LOAD_SECTORS = (32, 37, 44, 52, 128, 160, 192, 224, 256, 288)
# The partitioned release loader uses these relative LBAs.
FALLBACK_OFFSET = 320 * SECTOR
APP_HEADER = 352 * SECTOR
APP_DATA = APP_HEADER + SECTOR
APP_SECTORS = 4480
APP_PREFIX_LIMIT = 640  # boot/kernel32/boot_apps.inc
APP_RAW_LIMIT = 512
APP_DESCRIPTOR = struct.Struct('<4sII')
COMPRESSED_PREFIX = struct.Struct('<4sII')
COMPRESSED_MAGIC = b'K3Z1'
FALLBACK = ('i386-fallback', 'i386', 'freestanding-raw', FALLBACK_OFFSET)
BOOT_COMPONENTS = (
    ('stage1', 'i8088', 'bios-boot-sector', 0),
    ('stage2', 'i386', 'bios-real-mode', SECTOR),
)


def components(sectors):
    # In the current profile matrix the first paging image uses 44 sectors.
    # Its paging bootstrap requires AC, supervisor write protection and INVLPG.
    kernel_cpu = 'i486' if sectors >= 44 else 'i386'
    return BOOT_COMPONENTS + (('kernel', kernel_cpu, 'freestanding-raw', 9 * SECTOR),)


def record(spec, contents):
    name, cpu, format_name, offset = spec
    return dict(name=name, cpu=cpu, format=format_name, offset=offset,
                size=len(contents), sha256=hashlib.sha256(contents).hexdigest())


def limits(sectors):
    if type(sectors) is not int or sectors not in LOAD_SECTORS:
        raise ValueError('unsupported BIOS kernel window')
    return SECTOR, 8 * SECTOR, sectors * SECTOR


def encode(profile, sectors, parts, apps=None):
    description = dict(profile=profile, bios_kernel_sectors=sectors, components=parts)
    if apps is not None:
        description['applications'] = apps
    return json.dumps(description,
                      ensure_ascii=True, separators=(',', ':'), sort_keys=True).encode('ascii')


def unpack_apps(image):
    magic, prefix, total = APP_DESCRIPTOR.unpack_from(image, APP_HEADER)
    if (magic != b'K3AV' or not 1 <= prefix <= APP_PREFIX_LIMIT or total != APP_SECTORS or
            any(image[APP_HEADER + APP_DESCRIPTOR.size:APP_DATA])):
        raise ValueError('invalid Native32 application descriptor')
    end = APP_DATA + prefix * SECTOR
    if any(image[end:MANIFEST_OFFSET]):
        raise ValueError('nonzero padding after the application prefix')
    data = image[APP_DATA:end]
    if data.startswith(COMPRESSED_MAGIC):
        _, plain_size, stored_size = COMPRESSED_PREFIX.unpack_from(data)
        start = COMPRESSED_PREFIX.size
        if (not plain_size or plain_size % SECTOR or plain_size > total * SECTOR or
                not 0 < stored_size <= len(data) - start or any(data[start + stored_size:])):
            raise ValueError('invalid compressed application prefix')
        inflater = zlib.decompressobj(-15)
        try:
            data = inflater.decompress(data[start:start + stored_size], plain_size + 1)
        except zlib.error as error:
            raise ValueError('invalid compressed application data') from error
        if not inflater.eof or inflater.unused_data or len(data) != plain_size:
            raise ValueError('invalid expanded application size')
    return data.ljust(total * SECTOR, b'\0'), prefix


def inspect_apps(image):
    data, prefix = unpack_apps(image)
    return dict(bytes=len(data), sha256=hashlib.sha256(data).hexdigest(), prefix_sectors=prefix)


def inspect(image):
    if len(image) != IMAGE_BYTES or image[510:512] != b'\x55\xaa':
        raise ValueError('invalid BIOS image size or boot signature')
    trailer = image[MANIFEST_OFFSET:]
    magic, version, size = HEADER.unpack_from(trailer)
    end = HEADER.size + size
    if magic != MAGIC or version != VERSION or not size or end > len(trailer) or any(trailer[end:]):
        raise ValueError('invalid manifest header or padding')
    payload = trailer[HEADER.size:end]
    description = json.loads(payload)
    if not isinstance(description, dict) or not isinstance(description.get('profile'), str):
        raise ValueError('invalid manifest profile')
    profile, sectors, parts = (description.get(key) for key in ('profile', 'bios_kernel_sectors', 'components'))
    windows = limits(sectors)
    specs = components(sectors)
    apps = description.get('applications')
    if apps is not None:
        specs = (*specs, FALLBACK)
        windows = (*windows, APP_HEADER - FALLBACK_OFFSET)
        if apps != inspect_apps(image):
            raise ValueError('Native32 application prefix differs from its manifest')
    if not profile or not isinstance(parts, list) or len(parts) != len(specs):
        raise ValueError('invalid manifest component list')
    for spec, entry, limit in zip(specs, parts, windows):
        if not isinstance(entry, dict) or type(entry.get('size')) is not int:
            raise ValueError('invalid component size')
        name, _, _, offset = spec
        size = entry['size']
        if not 0 < size <= limit or (name == 'stage1' and size != SECTOR):
            raise ValueError(f'{name} exceeds its reserved disk range')
        if entry != record(spec, image[offset:offset + size]) or any(image[offset + size:offset + limit]):
            raise ValueError(f'{name} does not match the manifest')
    if any(image[9 * SECTOR + sectors * SECTOR:FALLBACK_OFFSET if apps else MANIFEST_OFFSET]):
        raise ValueError('nonzero unallocated disk range')
    if encode(profile, sectors, parts, apps) != payload:
        raise ValueError('noncanonical component manifest')
    return dict(version=version, manifest_offset=MANIFEST_OFFSET, **description)


def build(directory, sectors, applications=None, fallback=None, output=None):
    image = bytearray(IMAGE_BYTES)
    parts = []
    windows = limits(sectors)
    for spec, limit in zip(components(sectors), windows):
        name, _, _, offset = spec
        data = (directory / f'{name}.bin').read_bytes()
        if not 0 < len(data) <= limit:
            raise ValueError(f'{name} exceeds its reserved disk range')
        image[offset:offset + len(data)] = data
        parts.append(record(spec, data))
    apps = None
    if applications is not None:
        data = applications.read_bytes()
        size = len(data.rstrip(b'\0'))
        prefix = (size + SECTOR - 1) // SECTOR
        kernel = fallback.read_bytes()
        if len(data) != APP_SECTORS * SECTOR or not 0 < len(kernel) <= APP_HEADER - FALLBACK_OFFSET:
            raise ValueError('invalid release kernel or application volume size')
        stored = data[:prefix * SECTOR]
        if prefix > APP_RAW_LIMIT:
            deflater = zlib.compressobj(9, zlib.DEFLATED, -15)
            compressed = deflater.compress(stored) + deflater.flush()
            if COMPRESSED_PREFIX.size + len(compressed) < len(stored):
                stored = COMPRESSED_PREFIX.pack(COMPRESSED_MAGIC, len(stored), len(compressed)) + compressed
                prefix = (len(stored) + SECTOR - 1) // SECTOR
        if not 1 <= prefix <= APP_PREFIX_LIMIT:
            raise ValueError('application payload exceeds its reserved BIOS range')
        image[FALLBACK_OFFSET:FALLBACK_OFFSET + len(kernel)] = kernel
        parts.append(record(FALLBACK, kernel))
        APP_DESCRIPTOR.pack_into(image, APP_HEADER, b'K3AV', prefix, APP_SECTORS)
        image[APP_DATA:APP_DATA + len(stored)] = stored
        apps = inspect_apps(image)
    payload = encode(directory.name, sectors, parts, apps)
    if len(payload) > IMAGE_BYTES - MANIFEST_OFFSET - HEADER.size:
        raise ValueError('manifest exceeds its reserved disk range')
    HEADER.pack_into(image, MANIFEST_OFFSET, MAGIC, VERSION, len(payload))
    start = MANIFEST_OFFSET + HEADER.size
    image[start:start + len(payload)] = payload
    inspect(image)
    output = output or directory / 'e820.img'
    if output.exists() and output.read_bytes() == image:
        return
    temporary = output.with_suffix(output.suffix + '.tmp')
    temporary.write_bytes(image)
    temporary.replace(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    subcommands = parser.add_subparsers(dest='command', required=True)
    writer = subcommands.add_parser('build')
    writer.add_argument('directory', type=Path)
    writer.add_argument('sectors', type=int)
    writer.add_argument('--applications', type=Path)
    writer.add_argument('--fallback', type=Path)
    writer.add_argument('--output', type=Path)
    reader = subcommands.add_parser('inspect')
    reader.add_argument('image', type=Path)
    args = parser.parse_args()
    try:
        if args.command == 'build':
            if bool(args.applications) != bool(args.fallback):
                parser.error('the application volume and fallback kernel are required together')
            build(args.directory, args.sectors, args.applications, args.fallback, args.output)
        else:
            print(json.dumps(inspect(args.image.read_bytes()), indent=2))
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()
