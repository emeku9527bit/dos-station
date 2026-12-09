# SPDX-License-Identifier: BSD-2-Clause
"""Check that the DOS Station ISO audit ties the catalog to the boot image."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from station_media import ISO_BLOCK_BYTES, audit_boot_catalog


ENTRY = 'El Torito boot img :   1  BIOS  y  fd1.4  0x0000  0x00      1          1'
PATH = 'El Torito img path :   1  /BOOT.IMG'


class BootCatalogTest(unittest.TestCase):
    def setUp(self):
        workspace = TemporaryDirectory()
        self.addCleanup(workspace.cleanup)
        self.iso = Path(workspace.name) / 'catalog-extent.bin'
        self.boot = b'boot image'
        self.iso.write_bytes(b'\x00' * ISO_BLOCK_BYTES + self.boot)

    def test_audited_boot_image(self):
        audit_boot_catalog(f'{ENTRY}\n{PATH}', self.iso, self.boot)

    def test_one_bootable_bios_floppy_entry(self):
        for entries in ('', f'{ENTRY}\n{ENTRY}', ENTRY.replace('BIOS  y', 'BIOS  n')):
            with self.subTest(entries=entries):
                with self.assertRaisesRegex(ValueError, 'one 1.44 MiB El Torito BIOS image'):
                    audit_boot_catalog(f'{entries}\n{PATH}', self.iso, self.boot)

    def test_path_belongs_to_the_catalog_entry(self):
        for path in ('', PATH.replace('/BOOT.IMG', '/OTHER.IMG'), PATH.replace('1', '2')):
            with self.subTest(path=path):
                with self.assertRaisesRegex(ValueError, 'must reference /BOOT.IMG'):
                    audit_boot_catalog(f'{ENTRY}\n{path}', self.iso, self.boot)

    def test_boot_extent_matches_extracted_image(self):
        with self.assertRaisesRegex(ValueError, 'differs from /BOOT.IMG'):
            audit_boot_catalog(f'{ENTRY}\n{PATH}', self.iso, b'other data')


if __name__ == '__main__':
    unittest.main()
