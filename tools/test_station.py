#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise the BIOS ISO, serial shell, and framebuffer on both QEMU CPUs."""
import argparse
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import select
import socket
import struct
import subprocess
from tempfile import TemporaryDirectory
import time

from make_kernel32_disk import build_volume
from make_test_disk import image
from station_media import TRUST_FILE, station_files, trust_list

CPUS = ('486', 'qemu32')
PROMPT = b'B:\\> '
COMMAND_PROMPT = b'CMD> '
JOGO = Path(__file__).resolve().parent.parent / 'tests/fixtures/jogo/JOGO.EXE'
AV1_CLIP = JOGO.parent.parent / 'video/av1.mkv'
AV1_PCM_CLIP = AV1_CLIP.with_name('av1pcm.mkv')
JOGO_SHA256 = '16685c384118920fc94a3e278cb4bff7aff4a0393d007f14bd1e466ffc941340'


class Guest:
    def __init__(self, process, serial, directory):
        self.process = process
        self.serial = serial
        self.directory = directory
        self.pending = b''
        self.qmp_pending = b''

    def wait_serial(self, expected, timeout=25):
        deadline = time.monotonic() + timeout
        while expected not in self.pending:
            ready, _, _ = select.select([self.serial], [], [], max(0, deadline - time.monotonic()))
            received = self.serial.recv(4096) if ready else b''
            if not received:
                debug = (self.directory / 'debug.log').read_bytes()[-2500:]
                raise RuntimeError(f'waiting for {expected!r}: serial={self.pending[-2500:]!r}, debug={debug!r}')
            self.pending += received
        stop = self.pending.index(expected) + len(expected)
        output, self.pending = self.pending[:stop], self.pending[stop:]
        return output

    def command(self, command, prompt=PROMPT):
        self.serial.sendall(command.encode('ascii') + b'\r')
        return self.wait_serial(prompt)

    def key(self, code):
        self.qmp('send-key', keys=[{'type': 'qcode', 'data': code}], **{'hold-time': 30})

    def move_pointer(self, dx, dy):
        self.qmp('input-send-event', events=[
            {'type': 'rel', 'data': {'axis': axis, 'value': value}}
            for axis, value in [('x', dx), ('y', dy)] if value
        ])

    def click(self):
        for down in (True, False):
            self.qmp('input-send-event',
                     events=[{'type': 'btn', 'data': {'button': 'left', 'down': down}}])

    def qmp_message(self):
        stdout = self.process.stdout
        deadline = time.monotonic() + 10
        while b'\n' not in self.qmp_pending:
            ready, _, _ = select.select([stdout], [], [], max(0, deadline - time.monotonic()))
            received = stdout.read(4096) if ready else b''
            if not received:
                raise RuntimeError('QEMU QMP response timed out')
            self.qmp_pending += received
        line, self.qmp_pending = self.qmp_pending.split(b'\n', 1)
        return json.loads(line)

    def qmp(self, execute, **arguments):
        self.process.stdin.write(json.dumps({'execute': execute, 'arguments': arguments}).encode() + b'\n')
        while True:
            result = self.qmp_message()
            if 'error' in result:
                raise RuntimeError(result['error'])
            if 'return' in result:
                return result['return']


@contextmanager
def boot(qemu, iso, cpu, directory, disk=None, audio_capture=None):
    host, child = socket.socketpair()
    try:
        command = [qemu, '-machine', 'pc', '-cpu', cpu, '-m', '64', '-boot', 'order=d',
                   '-cdrom', str(iso.resolve()), '-display', 'none', '-monitor', 'none', '-nic', 'none',
                   '-debugcon', f'file:{directory / "debug.log"}', '-no-reboot',
                   '-chardev', f'socket,id=serial,fd={child.fileno()}', '-serial', 'chardev:serial',
                   '-qmp', 'stdio']
        if disk:
            command += ['-device', 'ich9-ahci,id=sata',
                        '-drive', f'if=none,id=data,format=raw,file={disk}',
                        '-device', 'ide-hd,drive=data,bus=sata.0']
        if audio_capture:
            command += ['-audiodev', f'wav,id=pcm,path={audio_capture},out.frequency=48000,out.channels=2',
                        '-device', 'AC97,audiodev=pcm']
        with (directory / 'qemu.log').open('wb') as errors:
            proc = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=errors, bufsize=0, pass_fds=(child.fileno(),))
            child.close()
            try:
                guest = Guest(proc, host, directory)
                if 'QMP' not in guest.qmp_message():
                    raise RuntimeError('QEMU did not offer QMP')
                guest.qmp('qmp_capabilities')
                yield guest
            finally:
                if proc.poll() is None:
                    proc.terminate()
                try:
                    proc.communicate(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.communicate()
    finally:
        host.close()
        child.close()


def check_startup(guest):
    console = guest.wait_serial(COMMAND_PROMPT)
    assert not guest.qmp('human-monitor-command', **{'command-line': 'info network'}).strip()
    assert b'Autostart B:\\COMMAND.ELF\r\nCOMMAND.ELF READY\r\n' in console, console


def exit_command(guest):
    output = guest.command('EXIT')
    assert b'COMMAND.ELF EXIT OK' in output and b'EXIT status=0' in output, output


def screen(guest, name):
    frame = guest.directory / name
    guest.qmp('screendump', filename=str(frame))
    magic, size, maximum, pixels = frame.read_bytes().split(b'\n', 3)
    width, height = (int(n) for n in size.split())
    assert magic == b'P6' and maximum == b'255' and len(pixels) == width * height * 3
    return width, height, pixels


def check_screen_text(guest, name, text):
    # Check actual glyphs on the VGA framebuffer, independently of the serial echo.
    glyphs = {
        'C': (14, 17, 16, 16, 16, 17, 14), 'M': (17, 27, 21, 21, 17, 17, 17),
        'D': (28, 18, 17, 17, 17, 18, 28), '>': (8, 4, 2, 1, 2, 4, 8),
        'H': (17, 17, 17, 31, 17, 17, 17), 'E': (31, 16, 16, 30, 16, 16, 31),
        'L': (16, 16, 16, 16, 16, 16, 31), 'P': (30, 17, 17, 30, 16, 16, 16),
    }
    width, height, pixels = screen(guest, name)
    assert (width, height) == (640, 480)
    for row in range(0, height, 16):
        matches = True
        for y in range(7):
            offset = 3 * ((row + 1 + y * 2) * width)
            expected = b''.join(
                b'\xff\xff\xff' if glyphs[letter][y] & (32 >> x) else b'\0\0\0'
                for letter in text for x in range(8))
            if pixels[offset:offset + len(expected)] != expected:
                matches = False
                break
        if matches:
            return
    raise AssertionError(f'{text!r} not visible in {name}')


def check_history(guest):
    check_screen_text(guest, 'startup.ppm', 'CMD>')
    assert b'HELP  DIR' in guest.command('HELP', COMMAND_PROMPT)
    check_screen_text(guest, 'help.ppm', 'HELP')
    guest.command('', COMMAND_PROMPT)
    assert b'autostart=never' in guest.command('TYPE DESKTOP.CFG', COMMAND_PROMPT)

    guest.key('up')
    assert guest.wait_serial(b'TYPE DESKTOP.CFG') == b'TYPE DESKTOP.CFG'
    guest.serial.sendall(b'\x1b')
    time.sleep(.03)
    guest.serial.sendall(b'OA')
    assert guest.wait_serial(b'HELP') == b'\b \b' * len('TYPE DESKTOP.CFG') + b'HELP'
    guest.key('backspace')
    assert guest.wait_serial(b'\b \b') == b'\b \b'
    guest.key('p')
    assert guest.wait_serial(b'p') == b'p'
    guest.key('ret')
    assert b'HELP  DIR' in guest.wait_serial(COMMAND_PROMPT)

    guest.serial.sendall(b'\x1b[A')
    assert guest.wait_serial(b'HELp') == b'HELp'
    guest.key('ret')
    assert b'HELP  DIR' in guest.wait_serial(COMMAND_PROMPT)


def wait_pixel(guest, name, x, y, rgb):
    deadline = time.monotonic() + 6
    expected = bytes.fromhex(rgb)
    while True:
        width, height, pixels = screen(guest, name)
        assert (width, height) == (640, 480)
        offset = (y * width + x) * 3
        if pixels[offset:offset + 3] == expected:
            return pixels
        if time.monotonic() >= deadline:
            raise AssertionError(f'{name}: pixel ({x}, {y}) {pixels[offset:offset + 3].hex()} != {rgb}')
        time.sleep(0.03)


def move_cursor(guest, before, after):
    x, y = before
    target_x, target_y = after
    while (x, y) != after:
        dx = max(-100, min(100, target_x - x))
        dy = max(-100, min(100, target_y - y))
        guest.move_pointer(dx, dy)
        x, y = x + dx, y + dy
        wait_pixel(guest, 'desktop-cursor.ppm', x + 1, y + 4, 'ffffff')


def check_desktop(guest):
    guest.serial.sendall(b'RUN B:\\DESKTOP.ELF\r')
    guest.wait_serial(b'DESKTOP.ELF READY\r\n')
    wait_pixel(guest, 'desktop.ppm', 10, 66, '3946a0')
    wait_pixel(guest, 'desktop.ppm', 56, 108, 'f6cb65')

    guest.key('right')
    wait_pixel(guest, 'desktop-focus.ppm', 332, 70, 'a8f1e1')
    guest.key('ret')
    wait_pixel(guest, 'desktop-programs.ppm', 85, 102, '242f78')
    guest.key('down')
    wait_pixel(guest, 'desktop-command-row.ppm', 85, 129, '242f78')
    guest.key('ret')
    guest.wait_serial(b'COMMAND.ELF READY\r\nCMD> ')
    check_screen_text(guest, 'desktop-child-console.ppm', 'CMD>')
    guest.serial.sendall(b'EXIT\r')
    guest.wait_serial(b'COMMAND.ELF EXIT OK\r\n')
    wait_pixel(guest, 'desktop-command-return.ppm', 85, 129, '242f78')
    guest.key('down')
    wait_pixel(guest, 'desktop-fileman-row.ppm', 85, 156, '242f78')
    guest.key('ret')
    output = guest.wait_serial(b'ELFTRUST.LST\r\n')
    assert b'FILEMAN.ELF\r\n' in output, output
    wait_pixel(guest, 'desktop-return.ppm', 85, 156, '242f78')
    guest.key('esc')
    wait_pixel(guest, 'desktop-home.ppm', 85, 156, '3946a0')

    guest.key('left')
    guest.key('down')
    wait_pixel(guest, 'desktop-text-focus.ppm', 30, 175, 'a8f1e1')
    guest.key('ret')
    wait_pixel(guest, 'desktop-text-files.ppm', 85, 102, '242f78')
    guest.key('ret')
    # The first byte in ASSOC.INI is '['. Its upper-left stroke is at x=90.
    wait_pixel(guest, 'desktop-preview.ppm', 90, 102, '10192f')
    guest.key('esc')
    wait_pixel(guest, 'desktop-back-to-files.ppm', 85, 102, '242f78')
    guest.key('esc')
    wait_pixel(guest, 'desktop-back-home.ppm', 85, 156, '3946a0')
    wait_pixel(guest, 'desktop-pointer.ppm', 321, 244, 'ffffff')
    move_cursor(guest, (320, 240), (370, 21))
    wait_pixel(guest, 'desktop-pointer-erased.ppm', 321, 244, '3946a0')
    guest.click()
    wait_pixel(guest, 'desktop-pointer-run.ppm', 85, 102, '242f78')
    move_cursor(guest, (370, 21), (548, 69))
    guest.click()
    wait_pixel(guest, 'desktop-pointer-back.ppm', 85, 156, '3946a0')
    move_cursor(guest, (548, 69), (570, 21))
    guest.click()
    assert b'RUN status=0' in guest.wait_serial(COMMAND_PROMPT)
    check_screen_text(guest, 'restored-console.ppm', 'CMD>')
    assert b'DESKTOP.ELF' in guest.command('DIR', COMMAND_PROMPT)


def check_command(guest):
    def command(line, *markers):
        output = guest.command(line, COMMAND_PROMPT)
        for marker in markers:
            assert marker in output, (line, marker, output)
        return output

    command('help', b'HELP  DIR  TYPE NAME.EXT  DEL NAME.EXT  EXIT', b'WRITE NAME.EXT TEXT')
    body = b'Keep   "these" quotes'
    command(r'write B:/./MATCH.TXT Keep   "these" quotes', b'Written\r\n')
    command(r'type "B:\MATCH.TXT"', b'\r\n' + body + b'\r\n')
    command('dir', b'\r\nMATCH.TXT\r\n')
    command('open "b:/MATCH.TXT"', body, b'RUN status=0')
    command('run FILEMAN.ELF b:match.txt', body, b'RUN status=0')
    command('write MATCH.TXT shorter', b'Written\r\n')
    command('type MATCH.TXT', b'\r\nshorter\r\n')
    command('write MATCH.TXT ' + 'x' * 120, b'Line too long')
    command('type MATCH.TXT', b'\r\nshorter\r\n')
    command('del MATCH.TXT', b'Deleted\r\n')
    command('type MATCH.TXT', b'File not found')
    assert b'\r\nMATCH.TXT\r\n' not in command('dir')
    command('open FILE.BIN', b'No file association')
    command('open MATCH.TXT EXTRA', b'Usage: OPEN')
    command('run MISSING.ELF', b'RUN load error=-2')
    command('run FILEMAN.ELF "missing quote', b'Invalid RUN arguments')
    command('dir extra', b'Unexpected argument')
    command('unknown', b'Unknown command')

    exit_command(guest)
    assert b'EXIT status=0' in guest.command(r'RUN B:\COMMAND.ELF WRITE B:\PAIR.TXT "one two"')
    output = guest.command(r'RUN B:\COMMAND.ELF TYPE B:\PAIR.TXT')
    assert b'\r\none two\r\n' in output and b'EXIT status=0' in output, output
    assert b'EXIT status=-5' in guest.command(r'RUN B:\COMMAND.ELF OPEN B:\MISSING.TXT')


def check_dos_com(guest):
    assert b'\r\nHELLO.COM ' in guest.command('DIR')
    for tail in (' one', ' two   "three four"$', ''):
        output = guest.command(r'DOS B:\HELLO.COM' + tail)
        assert b'\r\nHello from DOS' + tail.encode('ascii') + b'\r\n' in output, output
        assert b'EXIT status=7 ' in output, output

    command = b'RUN B:\\DESKTOP.ELF'
    guest.serial.sendall(command + b'\r')
    check_supervisor_desktop(guest, command + b'\r\n')


def check_supervisor_desktop(guest, launch_message):
    output = guest.wait_serial(b'DESKTOP.ELF READY\r\n')
    assert launch_message in output, output
    wait_pixel(guest, 'supervisor-desktop.ppm', 10, 66, '3946a0')
    guest.serial.sendall(b'\x1b')
    output = guest.wait_serial(PROMPT)
    assert b'EXIT status=0 ' in output, output


def check_trust(qemu, iso, cpu, directory):
    files = station_files(iso.parent / 'apps')
    files['TEST.ELF'] = files['FILEMAN.ELF']
    files['CMDALT.ELF'] = files['COMMAND.ELF']
    for i in range(20):
        files[f'APP{i:02}.ELF'] = files['FILEMAN.ELF']
    files['USER.SO'] = files['LIBC.SO']
    files['SMALL.ELF'] = b'original'
    files['EMPTY.ELF'] = b''
    original = files['VIDEO.ELF']
    files['VIDEO.ELF'] = original[:-1] + bytes([original[-1] ^ 1])
    # Editing the on-disk description cannot amend the compiled allowlist.
    files[TRUST_FILE] = trust_list(files)
    disk = directory / 'trust.img'
    disk.write_bytes(build_volume(files, image(journal=2))[0])
    digest = hashlib.sha256(files['TEST.ELF']).hexdigest()
    with boot(qemu, iso, cpu, directory, disk) as guest:
        check_startup(guest)
        exit_command(guest)
        listing = guest.command('ELFTRUST')
        assert b'ElfTrustmode=manual' in listing
        assert hashlib.sha256(original).hexdigest().encode() in listing
        assert b'B:\\TEST.ELF' not in listing
        for name in ('COMMAND', 'COPYCHK', 'DESKTOP', 'FILEMAN', 'OML', 'VIDEO'):
            assert fr'B:\{name}.ELF'.encode() in listing, listing
        assert b'B:\\TEST.ELF' in files[TRUST_FILE]
        assert b'Elftrust rejected' in guest.command(r'RUN B:\TEST.ELF')
        assert b'Elftrust rejected' in guest.command(r'RUN B:\VIDEO.ELF')
        assert digest.encode() in guest.command(r'ELFTRUST HASH b:\test.elf')
        bad_digest = '0' * 64
        assert b'ELFTRUST error=-13' in guest.command(fr'ELFTRUST ADD B:\TEST.ELF {bad_digest}')
        assert b'ELFTRUST added' in guest.command(fr'ELFTRUST ADD B:\TEST.ELF {digest}')
        assert b'B:\\TEST.ELF' in guest.command('ELFTRUST')
        assert b'EXIT status=0' in guest.command(r'RUN /BUDGET:256 B:\TEST.ELF')
        command_digest = hashlib.sha256(files['COMMAND.ELF']).hexdigest()
        assert b'ELFTRUST added' in guest.command(fr'ELFTRUST ADD B:\CMDALT.ELF {command_digest}')
        guest.serial.sendall(b'RUN B:\\COMMAND.ELF\r')
        guest.wait_serial(b'CMD> ')
        guest.serial.sendall(b'RUN B:\\CMDALT.ELF WRITE B:\\COMMAND.ELF blocked\r')
        output = guest.wait_serial(b'CMD> ')
        assert b'RUN status=-19' in output, output
        guest.command('EXIT')
        assert command_digest.encode() in guest.command(r'ELFTRUST HASH B:\COMMAND.ELF')

        refused = guest.command('ELFTRUST ADD *.ELF')
        assert b'B:\\EMPTY.ELF\r\nELFTRUST error=-22' in refused, refused
        assert b'B:\\APP00.ELF' not in guest.command('ELFTRUST')
        assert b'EXIT status=0' in guest.command(r'RUN B:\COMMAND.ELF DEL B:\EMPTY.ELF')
        approved = guest.command(r'ELFTRUST ADD b:\*.elf')
        assert b'ELFTRUST added 29 ELF files for this boot' in approved, approved
        assert b'ELFTRUST added 29 ELF files for this boot' in guest.command('ELFTRUST ADD *.ELF')

        listing = guest.command('ELFTRUST')
        assert b'ElfTrustmode=manual' in listing
        for name, data in files.items():
            if name.endswith('.ELF') and name != 'EMPTY.ELF':
                entry = f'{hashlib.sha256(data).hexdigest()}  B:\\{name}\r\n'.encode()
                assert listing.count(entry) == 1, entry
        assert b'B:\\USER.SO' not in listing
        assert b'EXIT status=0' in guest.command(r'RUN /BUDGET:256 B:\APP19.ELF')

        assert b'EXIT status=0' in guest.command(r'RUN B:\COMMAND.ELF WRITE B:\SMALL.ELF changed')
        assert b'Elftrust rejected' in guest.command(r'RUN B:\SMALL.ELF')
        assert b'EXIT status=0' in guest.command(r'RUN B:\COMMAND.ELF WRITE B:\LATER.ELF added')
        assert b'Elftrust rejected' in guest.command(r'RUN B:\LATER.ELF')
    print(f'{cpu}: manual ELF trust, exact single and bulk SHA-256 approvals, rollback and mutation rejection')


def mz_fixture(payload, *, minimum=16, overlay=0):
    header = 32
    size = header + len(payload)
    return struct.pack('<14H', 0x5a4d, size % 512, (size + 511) // 512, 0, header // 16,
                       minimum, 0xffff, 0, 0x100, 0, 0, 0, 28, overlay).ljust(header, b'\0') + payload


def check_dos_disk(qemu, iso, cpu, directory, dos_exec, dos_console=None):
    game = JOGO.read_bytes()
    assert hashlib.sha256(game).hexdigest() == JOGO_SHA256
    files = station_files(iso.parent / 'apps')
    files['JOGO.EXE'] = game
    invalid = {}
    for signature in (b'PE\0\0', b'NE', b'LE', b'LX'):
        fake = bytearray(game)
        offset = len(game) - 4
        struct.pack_into('<I', fake, 0x3c, offset)
        fake[offset:offset + len(signature)] = signature
        invalid[signature[:2].decode() + '.EXE'] = bytes(fake)
    invalid.update({
        'SHORT.EXE': game[:-1],
        'OVL.EXE': mz_fixture(b'\xb8\x00\x4c\xcd\x21', overlay=1),
        'BIGMEM.EXE': mz_fixture(b'\xb8\x00\x4c\xcd\x21', minimum=0x4000),
    })
    files.update(invalid)
    files['HALT.EXE'] = mz_fixture(b'\xf4')
    files['CHECK.COM'] = b'\xb8\x07\x4c\xcd\x21'
    if dos_exec:
        files['STDEXEC.COM'] = files['STDCHILD.COM'] = dos_exec.read_bytes()
        files['STDCHAIN.BIN'] = b'ABCDE'
    if dos_console:
        files['CONBREAK.COM'] = dos_console.read_bytes()
    disk = directory / 'game.img'
    disk.write_bytes(build_volume(files, image(journal=2))[0])
    with boot(qemu, iso, cpu, directory, disk) as guest:
        check_startup(guest)
        exit_command(guest)
        for name in invalid:
            output = guest.command(fr'OPEN B:\{name}')
            assert b'OML: unsupported or malformed DOS executable' in output, output
            assert b'EXIT status=-25' in output, output
        assert b'OML: unsupported DOS operation or guest fault' in guest.command(r'OPEN B:\HALT.EXE')
        assert b'EXIT status=7' in guest.command(r'DOS B:\CHECK.COM')
        if dos_exec:
            for _ in range(2):
                output = guest.command(r'DOS B:\STDEXEC.COM')
                assert b'EXIT status=113 ' in output, output
            print(f'{cpu}: VM86 PSP resize and two COM children sharing redirected stdin, repeated')
        if dos_console:
            guest.serial.sendall(b'DOS B:\\CONBREAK.COM\r')
            guest.wait_serial(b'BREAK READY\r\n')
            # Keep the program waiting beyond the normal COM execution budget.
            time.sleep(1)
            guest.serial.sendall(b'A\x03B\r')
            output = guest.wait_serial(PROMPT)
            assert b'AB\r\n' in output and b'EXIT status=113 ' in output, output
            print(f'{cpu}: VM86 CON waits for input and preserves the edited line through INT 23h')
        start = r'OPEN B:\JOGO.EXE' if cpu == '486' else r'RUN B:\OML.ELF B:\JOGO.EXE'
        guest.serial.sendall(start.encode('ascii') + b'\r')
        assert b'JOGO DA VELHA - 8086' in guest.wait_serial(b'Opcao: ')
        guest.serial.sendall(b'1')
        for row, column in (b'11', b'21', b'12', b'22', b'13'):
            guest.wait_serial(b'Digite a linha (1-3): ')
            guest.serial.sendall(bytes([row]))
            guest.wait_serial(b'Digite a coluna (1-3): ')
            guest.serial.sendall(bytes([column]))
        assert b'JOGADOR X VENCEU!' in guest.wait_serial(b'Jogar novamente? (S/N): ')
        guest.serial.sendall(b'N')
        end = guest.wait_serial(PROMPT)
        assert b'Obrigado por jogar!' in end and b'EXIT status=78' in end, end
        assert b'JOGO.EXE' in guest.command('DIR')
    print(f'{cpu}: OML played Jogo da Velha through exit; PE, NE, LE, LX and unsupported MZ refused')


def check_desktop_data_disk(qemu, iso, cpu, directory):
    files = station_files(iso.parent / 'apps')
    files['DESKTOP.CFG'] = b'autostart=later\n'
    files['COLOR.PPM'] = (b'P6\n1 1\n255\n' + bytes.fromhex('e34070')) * 32
    clip = AV1_CLIP.read_bytes()
    assert clip.count(b'V_AV1') == 1
    files['SAMPLE.MKV'] = clip
    files['TRUNC.MKV'] = clip[:len(clip) // 2]
    files['VP9.MKV'] = clip.replace(b'V_AV1', b'V_VP9')
    disk = directory / 'desktop-data.img'
    disk.write_bytes(build_volume(files, image(journal=2))[0])
    with boot(qemu, iso, cpu, directory, disk) as guest:
        check_startup(guest)
        guest.serial.sendall(b'OPEN SAMPLE.MKV\r')
        for name, rgb in [('red', 'e02021'), ('green', '20c051'), ('blue', '203fdf')]:
            wait_pixel(guest, f'av1-{name}.ppm', 320, 240, rgb)
        assert b'RUN status=0' in guest.wait_serial(COMMAND_PROMPT)
        assert b'RUN status=-25' in guest.command('OPEN TRUNC.MKV', COMMAND_PROMPT)
        unsupported = guest.command('OPEN VP9.MKV', COMMAND_PROMPT)
        assert b'requires 8-bit AV1' in unsupported and b'RUN status=-23' in unsupported, unsupported

        guest.serial.sendall(b'RUN VIDEO.ELF SAMPLE.MKV\r')
        wait_pixel(guest, 'av1-run.ppm', 320, 240, 'e02021')
        guest.key('q')
        assert b'RUN status=0' in guest.wait_serial(COMMAND_PROMPT)

        guest.serial.sendall(b'RUN B:\\DESKTOP.ELF\r')
        guest.wait_serial(b'Enter\r\n')
        wait_pixel(guest, 'desktop-autostart.ppm', 85, 123, '242f78')
        guest.key('2')
        wait_pixel(guest, 'desktop-autostart-start.ppm', 85, 198, '242f78')
        guest.key('ret')
        guest.wait_serial(b'DESKTOP.ELF READY\r\n')
        move_cursor(guest, (320, 240), (365, 205))
        guest.click()
        wait_pixel(guest, 'desktop-pictures.ppm', 85, 102, '242f78')
        guest.key('ret')
        wait_pixel(guest, 'desktop-video.ppm', 400, 200, 'e34070')
        guest.key('q')
        wait_pixel(guest, 'desktop-video-return.ppm', 85, 102, '242f78')
        guest.key('down')
        wait_pixel(guest, 'desktop-av1-selection.ppm', 85, 129, '242f78')
        guest.key('ret')
        wait_pixel(guest, 'desktop-av1.ppm', 320, 240, 'e02021')
        guest.key('esc')
        wait_pixel(guest, 'desktop-av1-return.ppm', 85, 129, '242f78')
        guest.key('esc')
        wait_pixel(guest, 'desktop-video-back.ppm', 85, 156, '3946a0')
        guest.key('esc')
        assert b'RUN status=0' in guest.wait_serial(COMMAND_PROMPT)
        assert b'autostart=start' in guest.command('TYPE DESKTOP.CFG', COMMAND_PROMPT)
    with boot(qemu, iso, cpu, directory, disk) as guest:
        check_supervisor_desktop(guest, b'Autostart B:\\DESKTOP.ELF\r\n')
    print(f'{cpu}: AV1 playback, unsupported and truncated MKV, Q/Esc, Desktop restoration after MKV and PPM')
    print(f'{cpu}: Desktop autostart from the saved FAT16 choice')


def check_av1_pcm(qemu, iso, cpu, directory):
    files = station_files(iso.parent / 'apps')
    files['AV1PCM.MKV'] = AV1_PCM_CLIP.read_bytes()
    disk, capture = directory / 'pcm-data.img', directory / 'playback.wav'
    disk.write_bytes(build_volume(files, image(journal=2))[0])
    with boot(qemu, iso, cpu, directory, disk, audio_capture=capture) as guest:
        check_startup(guest)
        guest.serial.sendall(b'OPEN AV1PCM.MKV\r')
        for name, rgb in [('red', 'e02021'), ('green', '20c051'), ('blue', '203fdf')]:
            wait_pixel(guest, f'vga-{name}.ppm', 600, 433, rgb)
        output = guest.wait_serial(COMMAND_PROMPT)
        assert output.endswith(b'RUN status=0\r\n' + COMMAND_PROMPT), output
        guest.serial.sendall(b'RUN VIDEO.ELF AV1PCM.MKV\r')
        wait_pixel(guest, 'vga-restart.ppm', 600, 433, 'e02021')
        guest.key('q')
        output = guest.wait_serial(COMMAND_PROMPT)
        assert output.endswith(b'RUN status=0\r\n' + COMMAND_PROMPT), output
        assert b'AV1PCM.MKV' in guest.command('DIR', COMMAND_PROMPT)
        guest.qmp('quit')
        assert guest.process.wait(timeout=5) == 0

    # Some QEMU WAV backends leave the two length fields zero on shutdown.
    wav = capture.read_bytes()
    riff, riff_bytes, wave, fmt, fmt_bytes, encoding, channels, rate, speed, stride, bits, data, data_bytes = (
        struct.unpack_from('<4sI4s4sIHHIIHH4sI', wav))
    assert (riff, wave, fmt, data) == (b'RIFF', b'WAVE', b'fmt ', b'data')
    assert (fmt_bytes, encoding, channels, rate, speed, stride, bits) == (16, 1, 2, 48000, 192000, 4, 16)
    assert riff_bytes in (0, len(wav) - 8) and data_bytes in (0, len(wav) - 44)
    samples = list(struct.iter_unpack('<hh', wav[44:]))
    # The clip includes a two-second mono tone. The AC'97 stream carries it on both channels.
    active = [(left, right) for left, right in samples if abs(left) > 500]
    assert len(active) >= 85000, (len(active), len(samples))
    assert all(left == right for left, right in active)
    first = next(i for i, (left, _) in enumerate(samples) if abs(left) > 500)
    second = [left for left, _ in samples[first:first + rate]]
    crossings = sum(a <= 0 < b for a, b in zip(second, second[1:]))
    assert 390 <= crossings <= 460, crossings
    print(f'{cpu}: 640x480 AV1 frame progression, 48 kHz PCM capture and playback restart/stop')


def check_startup_data_disk(qemu, iso, cpu, directory):
    disk = directory / 'startup-data.img'
    disk.write_bytes(build_volume({'MEDIA.TXT': b'External B:\n'}, image(journal=2))[0])
    with boot(qemu, iso, cpu, directory, disk) as guest:
        check_startup(guest)
        assert b'External B:\r\n' in guest.command('TYPE MEDIA.TXT', COMMAND_PROMPT)
        exit_command(guest)
        assert b'ELFTRUST error=-2' in guest.command('ELFTRUST ADD *.ELF')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('qemu')
    parser.add_argument('iso', type=Path)
    parser.add_argument('--check-com', action='store_true', help='check HELLO.COM from the ISO volume')
    parser.add_argument('--dos-exec', type=Path, help='check the VM86 EXEC and stdin fixture on the data disk')
    parser.add_argument('--dos-console', type=Path, help='check VM86 CON editing and the INT 23h callback')
    args = parser.parse_args()
    for cpu in CPUS:
        with TemporaryDirectory(prefix=f'dos-station-{cpu}-') as work:
            with boot(args.qemu, args.iso, cpu, Path(work)) as guest:
                check_startup(guest)
                check_history(guest)
                check_desktop(guest)
                check_command(guest)
                if args.check_com:
                    check_dos_com(guest)
            print(f'{cpu}: COMMAND.ELF boot to the display and COM1, history through PS/2 and COM1')
            print(f'{cpu}: Desktop navigation by PS/2 mouse and keyboard, text preview and foreground process return')
            print(f'{cpu}: COMMAND.ELF built-ins, quoted paths, WRITE replacement, child runs and exit')
            if args.check_com:
                print(f'{cpu}: HELLO.COM from ISO via COM1, exact PSP tails, exit 7, restart and Native32 Desktop')
            check_desktop_data_disk(args.qemu, args.iso, cpu, Path(work))
            check_av1_pcm(args.qemu, args.iso, cpu, Path(work))
            check_startup_data_disk(args.qemu, args.iso, cpu, Path(work))
            check_trust(args.qemu, args.iso, cpu, Path(work))
            check_dos_disk(args.qemu, args.iso, cpu, Path(work), args.dos_exec, args.dos_console)


if __name__ == '__main__':
    main()
