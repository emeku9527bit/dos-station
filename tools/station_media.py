#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Assemble and audit the DOS Station BIOS ISO and FAT16 application volume."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
from tempfile import TemporaryDirectory

from kernel32_image import APP_DATA, APP_SECTORS, SECTOR, inspect
from make_kernel32_disk import build_volume
from make_test_disk import image

ROOT = Path(__file__).resolve().parent.parent
APPLICATIONS = ('DESKTOP.ELF', 'COMMAND.ELF', 'FILEMAN.ELF', 'VIDEO.ELF', 'COPYCHK.ELF')
LIBRARIES = ('LIBC.SO', 'LIBM.SO')
NOTICES = {
    'LICENSE.TXT': ROOT / 'LICENSE',
    'PICOLIBC.TXT': ROOT / 'third_party/picolibc/NOTICE',
}
CONFIG = {
    'ASSOC.INI': (ROOT / 'apps/command/associations.ini').read_bytes(),
    'DESKTOP.CFG': b'autostart=start\n',
}
ISO_DATE = '2026010100000000'


def elf32(data, name, kind, *, native=True):
    if (len(data) < 52 or data[:7] != b'\x7fELF\x01\x01\x01' or
            struct.unpack_from('<HHI', data, 16) != (kind, 3, 1)):
        raise ValueError(f'{name}: expected little-endian ELF32/EM_386 of type {kind}')
    if native and (data[7] != 0xb5 or data[8] not in ((1, 2) if kind == 2 else (1,))):
        raise ValueError(f'{name}: invalid native ABI')


def app_inventory(files):
    expected = set(APPLICATIONS + LIBRARIES) | CONFIG.keys() | NOTICES.keys()
    if set(files) != expected:
        raise ValueError(f'unexpected FAT16 inventory: {sorted(set(files) ^ expected)}')
    for name in APPLICATIONS + LIBRARIES:
        elf32(files[name], name, 3 if name in LIBRARIES else 2)
    for name, content in CONFIG.items():
        if files[name] != content:
            raise ValueError(f'{name}: unexpected boot configuration')
    for name, path in NOTICES.items():
        if files[name] != path.read_bytes():
            raise ValueError(f'{name}: missing or altered notice')


def station_files(directory):
    files = {name: (directory / name).read_bytes() for name in APPLICATIONS + LIBRARIES}
    files.update(CONFIG)
    files.update({name: path.read_bytes() for name, path in NOTICES.items()})
    app_inventory(files)
    return files


def volume(directory, output):
    files = station_files(directory)
    disk = image(APP_SECTORS, journal=2, fat_sectors=18, roots=128)
    output.write_bytes(build_volume(files, disk)[0])


def application_volume(boot):
    sectors = inspect(boot)['applications']['prefix_sectors']
    return boot[APP_DATA:APP_DATA + sectors * SECTOR].ljust(APP_SECTORS * SECTOR, b'\0')


def read_application_volume(disk, temporary):
    volume_path = temporary / 'apps.img'
    volume_path.write_bytes(disk)
    files = temporary / 'apps'
    files.mkdir()
    subprocess.run(['mcopy', '-n', '-i', volume_path, '::*', files], check=True,
                   env={**os.environ, 'MTOOLSRC': '/dev/null'})
    return {path.name: path.read_bytes() for path in files.iterdir()}


def create_iso(xorriso, boot, kernel, fallback, output):
    for path in (kernel, fallback):
        elf32(path.read_bytes(), path, 2, native=False)
    with TemporaryDirectory(dir=output.parent) as work:
        temporary = Path(work)
        tree = temporary / 'iso'
        tree.mkdir()
        shutil.copyfile(boot, tree / 'BOOT.IMG')
        for name, source in NOTICES.items():
            shutil.copyfile(source, tree / name)
        staged = temporary / 'station.iso'
        subprocess.run([xorriso, '-as', 'mkisofs', '-quiet', '-V', 'DOS_STATION',
                        '-R', '-uid', '0', '-gid', '0', '-file-mode', '0444', '-dir-mode', '0555',
                        f'--modification-date={ISO_DATE}', '--set_all_file_dates', ISO_DATE,
                        '-b', 'BOOT.IMG', '-c', 'BOOT.CAT', '--boot-catalog-hide',
                        '-o', staged, tree], check=True, env={**os.environ, 'TZ': 'UTC', 'LC_ALL': 'C'})
        audit(xorriso, staged)
        staged.replace(output)


def audit(xorriso, iso):
    with TemporaryDirectory() as work:
        temporary = Path(work)
        tree = temporary / 'iso'
        result = subprocess.run(
            [xorriso, '-abort_on', 'FAILURE', '-indev', iso, '-report_el_torito', 'plain',
             '-osirrox', 'on', '-extract', '/', tree],
            check=True, text=True, capture_output=True)
        boot_images = [line.split() for line in result.stdout.splitlines()
                       if line.startswith('El Torito boot img')]
        if len(boot_images) != 1 or boot_images[0][6:9] != ['BIOS', 'y', 'fd1.4']:
            raise ValueError(f'expected one 1.44 MiB El Torito BIOS image: {boot_images}')
        if {path.name for path in tree.iterdir()} != {'BOOT.IMG', *NOTICES}:
            raise ValueError('unexpected ISO root inventory')
        for name, source in NOTICES.items():
            if (tree / name).read_bytes() != source.read_bytes():
                raise ValueError(f'{name}: missing or altered ISO notice')
        boot = (tree / 'BOOT.IMG').read_bytes()
        files = read_application_volume(application_volume(boot), temporary)
        app_inventory(files)
        for name in sorted(APPLICATIONS + LIBRARIES):
            print(f'{name:12} ELF32 EM_386  {hashlib.sha256(files[name]).hexdigest()}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    subcommands = parser.add_subparsers(dest='command', required=True)
    vol = subcommands.add_parser('volume')
    vol.add_argument('directory', type=Path)
    vol.add_argument('output', type=Path)
    iso = subcommands.add_parser('iso')
    iso.add_argument('xorriso')
    for name in ('boot', 'kernel', 'fallback', 'output'):
        iso.add_argument(name, type=Path)
    check = subcommands.add_parser('audit')
    check.add_argument('xorriso')
    check.add_argument('iso', type=Path)
    args = parser.parse_args()
    try:
        if args.command == 'volume':
            volume(args.directory, args.output)
        elif args.command == 'iso':
            create_iso(args.xorriso, args.boot, args.kernel, args.fallback, args.output)
        else:
            audit(args.xorriso, args.iso)
    except (KeyError, OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()
