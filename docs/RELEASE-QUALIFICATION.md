# DOS Station release qualification

The 2026-12-09 checkpoint covers the Kernel32 BIOS CD. The source imported into
DOS Station was reviewed at `6c8fecc61a7e03f0d628aeaa1e379e79f72847dc`.

| Acceptance check | Requirement | Status |
| --- | --- | --- |
| Identify the source snapshot and verify the selected Picolibc files and shipped notices | SRC-003, SRC-007, SRC-008 | Verified |
| Produce the same CD in two clean builds with the same tools | TEST-002, TEST-005 | Verified |
| Require the El Torito entry to reference the audited `BOOT.IMG` | BOOT-007, TEST-002 | Verified |
| Boot the diagnostic profile on an emulated or physical 386 | BOOT-005, TEST-003 | Open |

## Source and licenses

Of the 199 DOS Station files at the reviewed commit, 179 have identical Git blobs
at the same paths in BSD-DOS, 17 were adapted, and three are specific to DOS
Station. The comparison used `git ls-tree -rz` and the pinned BSD-DOS
revision. [BSD-DOS source snapshot](https://github.com/emeku9527bit/BSD-DOS/tree/9d8550cd58e4ff4c314d097e4115f14db131d0a7)

All 47 files in `third_party/picolibc` match the BSD-DOS snapshot. The archived
Picolibc 1.8.12 ZIP used for the original import was available on `VERBATIM_SD`
as `development/clek-dos-iom-large-ci/import/picolibc-main.zip`. Its SHA-256 is
`a5d558b6723af200487526aea822190813b5365e673f8efeee4cec1970992f44`.
The ZIP CRC check passed, and all 43 original files match both the BSD-DOS
selection hashes and the archive bytes. The three build headers and `NOTICE`
come from BSD-DOS. [Picolibc upstream](https://github.com/picolibc/picolibc) ·
[Pinned selection and file-level terms](https://github.com/emeku9527bit/BSD-DOS/blob/9d8550cd58e4ff4c314d097e4115f14db131d0a7/import/selection.json) ·
[License audit](https://github.com/emeku9527bit/BSD-DOS/blob/9d8550cd58e4ff4c314d097e4115f14db131d0a7/docs/PICOLIBC-LICENSE-AUDIT.md)

The DOS Station build uses its checked-in selection. The original archive and
its upstream build scripts are outside the release inputs. The audited ISO and
its FAT16 volume contain the project license and the original Picolibc notices.
The `LIBC.SO` and `LIBM.SO` link checks found no imports or relocations.

## Clean build evidence

Two separate source checkouts and empty output directories were used with the
same toolchain on macOS arm64. The tools were GNU Make 4.4.1, i686-elf GCC
16.2.0, GNU binutils 2.47.20260726, Python 3.15.2, xorriso 1.5.8.pl02 and
mtools 4.0.50.

`gmake -s -j4 BUILD=<output-directory> iso audit` succeeded in both checkouts.
`cmp` confirmed identical files for the ISO, the BIOS image, the FAT16
application volume and both kernel ELFs. `i686-elf-readelf -h` identified both
kernels as ELF32 EM_386 executables. These results apply to the toolchain above.

| Artifact | SHA-256 |
| --- | --- |
| `dos-station.iso` (1,865,728 bytes) | `f2cd632273fc21fe73e59f3883859c334e602106a0cfbb25f17483226f6ab968` |
| `kernel32-station/e820.img` (1,474,560 bytes) | `f0bb99cb53f5e10271c915100e100acc6b4204a5d9c850c24e8e1d91d2126262` |
| `kernel32-station/boot-apps32.img` | `c76cc960d386697694931c8d64e0897bb0ccde8ccc1b377e71120d1b61fa11b0` |

The FAT16 audit found five Native32 applications and two Native32 shared
libraries, plus the configuration and notices required by the release policy.
The inventory includes `DESKTOP.ELF` and `DESKTOP.CFG` with `autostart=start`.
The two clean-build results cover compilation and media inspection.

## El Torito validation

`tools/station_media.py` requires a single bootable BIOS floppy entry with a
catalog path of `/BOOT.IMG`. It compares the raw extent at the catalog LBA
with the file extracted for the Kernel32 manifest and FAT16 audit. This check
runs during image creation and in `make audit`.

`gmake -s -j4 BUILD=<output-directory> test` passed on the candidate with the
Native32 trust stage from `77d3726`. The four host tests exercised the catalog
checks for the correct extent, the boot entry, the path and inconsistent data.
QEMU 11.1.3 with SeaBIOS booted the CD on `486` and `qemu32`. It verified the
Desktop exit status and framebuffer, the serial shell and explicit SHA-256
approval, including refusal after a shipped executable changed.
