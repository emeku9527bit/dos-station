#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise the BIOS ISO, serial shell, and framebuffer on both QEMU CPUs."""
import argparse
from contextlib import contextmanager
import json
from pathlib import Path
import select
import socket
import subprocess
from tempfile import TemporaryDirectory
import time

CPUS = ('486', 'qemu32')
PROMPT = b'B:\\> '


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


def check_desktop(guest):
    console = guest.wait_serial(PROMPT)
    assert b'Autostart B:\\DESKTOP.ELF' in console, console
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('qemu')
    parser.add_argument('iso', type=Path)
    args = parser.parse_args()
    for cpu in CPUS:
        with TemporaryDirectory(prefix=f'dos-station-{cpu}-') as work:
            with boot(args.qemu, args.iso, cpu, Path(work)) as guest:
                check_desktop(guest)
            print(f'{cpu}: SeaBIOS CD boot, Desktop exit and framebuffer, serial DIR')


if __name__ == '__main__':
    main()
