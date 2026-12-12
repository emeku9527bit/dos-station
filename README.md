# DOS Station

DOS Station builds a BIOS CD for Kernel32. The interactive profile runs on a
486 or newer x86 CPU and uses a VBE display with PS/2 keyboard and mouse input. It also
provides the console through COM1. On a 386, the BIOS loader selects a
diagnostic Kernel32 profile.

## Build and boot

Use GNU Make, GNU i386 ELF binutils and GCC, Python 3, xorriso and mtools.
The build detects `i686-elf-gcc`. On an x86 Linux host it can use GNU GCC
with multilib and `CROSS=`. For another toolchain set `CROSS` to its prefix.
The tests require `qemu-system-i386` with SeaBIOS.

```sh
make -j4 iso
make audit
make test
qemu-system-i386 -machine pc -cpu 486 -m 64 -boot order=d \
  -cdrom build/dos-station.iso -serial stdio -nic none
```

By default, DOS Station starts `COMMAND.ELF` from the boot media and shows `CMD>` on
the display and COM1. Use the window keyboard or a serial terminal. The
built-in B: volume keeps changes in RAM. An AHCI disk with a compatible
journaled FAT16 volume provides persistent B: storage to the same shell.

## COMMAND.ELF

Press ↑ to recall one of the last 32 commands in the session. Edit the
recalled line if needed and press Enter to run it. Use `HELP`, `DIR`,
`TYPE`, `WRITE`, `DEL`, `OPEN`, `RUN` and `EXIT`. Quote a DOS pathname if
needed. At the prompt, `WRITE` preserves internal spaces and literal quotes
in the text after the pathname. A write replaces the file in one FAT16
journal transaction.

`OPEN` resolves file associations on the mounted B: volume. `RUN` starts
Native32 applications admitted by ElfTrust. Use `RUN B:\DESKTOP.ELF` for
the graphical Desktop or `RUN B:\FILEMAN.ELF` to list files with Fileman.
`EXIT` returns to the supervisor prompt `B:\>`.

## DESKTOP.ELF

Run `RUN B:\DESKTOP.ELF` at `CMD>`. The toolbar, application icons and
graphical file picker take their layout cues from Costa. [Costa GUI](https://github.com/jacobpalm/costa)

Build with `make -j4 iso DESKTOP_AUTOSTART=start` to open Desktop on boot.
With an AHCI data disk, the `DESKTOP.CFG` on that disk supplies the autostart
setting. Press Esc on Desktop's home screen to return to the console.

Click an icon or a file with a PS/2 mouse, or select it with the arrow keys
or Tab and press Enter. Esc goes back or returns to the console. In a file list,
Left and Right move by one page. The keyboard controls also work through COM1.

Files shows the FAT16 root of B:. Run program, Text viewer and Pictures
filter that list. Open an ELF to start it in the foreground under ElfTrust,
a text file to preview its first page, or a PPM or MKV file to open it in Video.
After a program exits, the desktop restores the previous view.

## VIDEO.ELF

Video plays MKV with 8-bit AV1 up to 640×480 and a 48 kHz signed 16-bit
little-endian PCM track in mono or stereo. Audio goes to AC’97. Video
also opens binary PPM images and sequences.

The following commands make a compatible clip and put it on a FAT16
data disk. Scaling preserves the source proportions and pads to 640×480.

```sh
ffmpeg -i input.mkv \
  -vf 'scale=640:480:force_original_aspect_ratio=decrease,pad=640:480:(ow-iw)/2:(oh-ih)/2' \
  -c:v libaom-av1 -pix_fmt yuv420p -cpu-used 8 \
  -c:a pcm_s16le -ar 48000 -ac 2 CLIP.MKV
python3 tools/station_media.py disk build/apps build/video.img CLIP.MKV
qemu-system-i386 -machine pc -cpu 486 -m 64 -boot order=d \
  -cdrom build/dos-station.iso -serial stdio -nic none \
  -device ich9-ahci,id=sata -drive if=none,id=data,format=raw,file=build/video.img \
  -device ide-hd,drive=data,bus=sata.0 \
  -audiodev coreaudio,id=pcm -device AC97,audiodev=pcm
```

`coreaudio` is the QEMU backend for macOS. Select the playback backend
available on your host. [QEMU audio options](https://www.qemu.org/docs/master/system/qemu-manpage.html)

At `CMD>`, enter `OPEN CLIP.MKV` or `RUN VIDEO.ELF CLIP.MKV`. At
`B:\>`, use `OPEN B:\CLIP.MKV`. The Desktop lists MKV files under
Pictures. Q or Esc stops playback.

## ELF trust

`ElfTrustmode=manual` is the default. At `B:\>`, `ELFTRUST` displays the
approved root paths and SHA-256 digests. The bundled applications and libraries come
with digests compiled into the kernel. The ISO's `ELFTRUST.LST` records those
same digests for inspection.

To authorize another Native32 binary for the current boot, compare
`ELFTRUST HASH B:\NAME.ELF` with a digest from its source, then run
`ELFTRUST ADD B:\NAME.ELF <sha256>`. Apply the same procedure to any
required `.SO` files. The loader checks each snapshot before mapping it.
Changes to the filename or bytes require a matching approval.

To approve the current set of executables in the root of B:, run
`ELFTRUST ADD *.ELF` at the supervisor prompt `B:\>`. The command records
each matching name and SHA-256 for the current boot. It updates the list
after hashing the whole batch. Run `ELFTRUST` to see the resulting entries.

## 16-bit DOS programs

To include a flat DOS `.COM` program in the CD's B: root, pass its host
path as `DOS_COM`. Use 1 to 8 ASCII letters, digits, or `_`, `-`, `$`, `~`
before the `.COM` extension. The file can be 1 to 64,768 bytes.

```sh
make -j4 iso DOS_COM=/absolute/path/GAME.COM DESKTOP_AUTOSTART=start
qemu-system-i386 -machine pc -cpu 486 -m 64 -boot order=d \
  -cdrom build/dos-station.iso -serial stdio -nic none
```

Press Esc at Desktop's home screen to reach `B:\>` on COM1. If you start at
`CMD>`, type `EXIT` first. At `B:\>`, enter the following command.

```text
DOS B:\GAME.COM one "two words"
```

The VM86 loader passes up to 126 bytes of command tail, including the
leading separator, to the DOS PSP. On exit the console prints `EXIT status=`
with the program's exit code and returns to `B:\>`. Use `RUN B:\DESKTOP.ELF`
to open Desktop again. Pass the same build settings to `make audit` to
audit the customized ISO. `make test` also boots a fixture ISO on QEMU
`486` and `qemu32`, runs `HELLO.COM` from its built-in B: volume, and
checks redirected input shared across DOS EXEC children and edited CON
input across an INT 23h callback.

The monitor provides DOS conventional-memory calls, one synchronous COM EXEC
child at a time, JFTs with up to 128 handle slots per PSP, and DOS file handles
and FCBs on B:. DOS programs can query CP437 tables and live DOS file and
drive records. CON supports buffered line editing and raw or cooked handle input.
For absolute sector I/O through INT 25h and INT 26h, use
`DOS /FLOPPY:B:\DISK.IMA B:\GAME.COM` with a raw 180 KiB diskette image
on B:. The command mounts a private copy as A: for the program and its
EXEC child. Sector writes stay in memory for that launch.

## DOS MZ games

Use `EXIT` to reach `B:\>`, then run `OPEN B:\GAME.EXE` or
`RUN B:\OML.ELF B:\GAME.EXE`. OML runs real-mode MZ programs in the Kernel32 VM86 monitor. The
profile provides a private conventional-memory block up to 128 KiB per MZ
process, DOS file calls and serial text I/O, including the text BIOS calls
used by the qualified game. Protected-mode executables and overlays are
rejected. See [the game catalog](games/README.md) for a qualified build and
legal source links.

```sh
python3 tools/station_media.py disk build/apps build/games.img tests/fixtures/jogo/JOGO.EXE
qemu-system-i386 -machine pc -cpu 486 -m 64 -boot order=d \
  -cdrom build/dos-station.iso -serial stdio -nic none \
  -device ich9-ahci,id=sata -drive if=none,id=data,format=raw,file=build/games.img \
  -device ide-hd,drive=data,bus=sata.0
```

At `B:\>`, run `OPEN B:\JOGO.EXE`, then use the number keys and the displayed
prompts. The executable comes from the separate data disk. The CD has the
launcher and catalog.

## Source and media

The initial import is `06efcc9`. Its root was missing the build entry point
and several Kernel32 dependencies. Those inputs come from the local BSD-DOS
snapshot `9d8550cd58e4ff4c314d097e4115f14db131d0a7`, which matched 102 of
103 imported blobs. This adds a Native32 build of the Desktop source from
that snapshot. The requested preview commit `ead39eca` was unavailable.

The BIOS image embeds the FAT16 application volume and includes a manifest
of the boot components. `make audit` extracts the ISO and volume, checks the
BIOS entry and validates every shipped executable and shared library as
little-endian ELF32 for EM_386. The source license, Picolibc notices and CP437
font notice ship on the ISO.

The [release acceptance report](docs/ACCEPTANCE.md) records the ISO digest
and the checks on both QEMU CPUs. The [network lab](network/README.md)
documents the separate OpenBSD driver and firewall tests.
