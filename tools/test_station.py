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
JOGO = Path(__file__).resolve().parent.parent / 'tests/fixtures/jogo/JOGO.EXE'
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

    def command(self, command):
        self.serial.sendall(command.encode('ascii') + b'\r')
        return self.wait_serial(PROMPT)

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
def boot(qemu, iso, cpu, directory, disk=None):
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


def check_fileman_autostart(guest):
    console = guest.wait_serial(PROMPT)
    assert not guest.qmp('human-monitor-command', **{'command-line': 'info network'}).strip()
    _, autostart, output = console.partition(b'Autostart B:\\FILEMAN.ELF')
    listing, success, _ = output.partition(b'EXIT status=0 ')
    assert autostart and success, console
    assert {b'COMMAND.ELF', b'DESKTOP.ELF', b'FILEMAN.ELF'} <= set(listing.splitlines()), console


def check_desktop(guest):
    console = guest.command(r'RUN B:\DESKTOP.ELF')
    assert b'EXIT status=0' in console, console
    frame = guest.directory / 'desktop.ppm'
    guest.qmp('screendump', filename=str(frame))
    magic, size, maximum, pixels = frame.read_bytes().split(b'\n', 3)
    width, height = (int(n) for n in size.split())
    assert magic == b'P6' and maximum == b'255' and width >= 640 and height >= 400
    assert len(pixels) == width * height * 3

    def pixel(x, y):
        offset = 3 * ((y * height // 400) * width + x * width // 640)
        return pixels[offset:offset + 3]

    assert pixel(70, 45) == bytes.fromhex('112730')
    assert pixel(334, 136) == bytes.fromhex('71e2cc')
    assert b'DESKTOP.ELF' in guest.command('DIR')


def check_command(guest):
    prompt = b'CMD> '
    guest.serial.sendall(b'RUN B:\\COMMAND.ELF\r')
    assert b'COMMAND.ELF READY' in guest.wait_serial(prompt)

    def command(line, *markers):
        guest.serial.sendall(line.encode('ascii') + b'\r')
        output = guest.wait_serial(prompt)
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

    output = guest.command('exit')
    assert b'COMMAND.ELF EXIT OK' in output and b'EXIT status=0' in output, output
    assert b'EXIT status=0' in guest.command(r'RUN B:\COMMAND.ELF WRITE B:\PAIR.TXT "one two"')
    output = guest.command(r'RUN B:\COMMAND.ELF TYPE B:\PAIR.TXT')
    assert b'\r\none two\r\n' in output and b'EXIT status=0' in output, output
    assert b'EXIT status=-5' in guest.command(r'RUN B:\COMMAND.ELF OPEN B:\MISSING.TXT')


def check_trust(qemu, iso, cpu, directory):
    files = station_files(iso.parent / 'apps')
    files['TEST.ELF'] = files['DESKTOP.ELF']
    files['CMDALT.ELF'] = files['COMMAND.ELF']
    original = files['VIDEO.ELF']
    files['VIDEO.ELF'] = original[:-1] + bytes([original[-1] ^ 1])
    # Editing the on-disk description cannot amend the compiled allowlist.
    files[TRUST_FILE] = trust_list(files)
    disk = directory / 'trust.img'
    disk.write_bytes(build_volume(files, image(journal=2))[0])
    digest = hashlib.sha256(files['TEST.ELF']).hexdigest()
    with boot(qemu, iso, cpu, directory, disk) as guest:
        guest.wait_serial(PROMPT)
        listing = guest.command('ELFTRUST')
        assert b'ElfTrustmode=manual' in listing
        assert hashlib.sha256(original).hexdigest().encode() in listing
        assert b'B:\\TEST.ELF' not in listing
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
    print(f'{cpu}: manual ELF trust, explicit SHA-256 approval, changed shipped file refused')


def mz_fixture(payload, *, minimum=16, overlay=0):
    header = 32
    size = header + len(payload)
    return struct.pack('<14H', 0x5a4d, size % 512, (size + 511) // 512, 0, header // 16,
                       minimum, 0xffff, 0, 0x100, 0, 0, 0, 28, overlay).ljust(header, b'\0') + payload


def check_games(qemu, iso, cpu, directory):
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
    disk = directory / 'game.img'
    disk.write_bytes(build_volume(files, image(journal=2))[0])
    with boot(qemu, iso, cpu, directory, disk) as guest:
        guest.wait_serial(PROMPT)
        for name in invalid:
            output = guest.command(fr'OPEN B:\{name}')
            assert b'OML: unsupported or malformed DOS executable' in output, output
            assert b'EXIT status=-25' in output, output
        assert b'OML: unsupported DOS operation or guest fault' in guest.command(r'OPEN B:\HALT.EXE')
        assert b'EXIT status=7' in guest.command(r'DOS B:\CHECK.COM')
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('qemu')
    parser.add_argument('iso', type=Path)
    args = parser.parse_args()
    for cpu in CPUS:
        with TemporaryDirectory(prefix=f'dos-station-{cpu}-') as work:
            with boot(args.qemu, args.iso, cpu, Path(work)) as guest:
                check_fileman_autostart(guest)
                check_desktop(guest)
                check_command(guest)
            print(f'{cpu}: SeaBIOS CD boot, Fileman autostart and directory, manual Desktop framebuffer')
            print(f'{cpu}: COMMAND.ELF built-ins, quoted paths, WRITE replacement, child runs and exit')
            check_trust(args.qemu, args.iso, cpu, Path(work))
            check_games(args.qemu, args.iso, cpu, Path(work))


if __name__ == '__main__':
    main()
