#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Offline QEMU driver and OpenBSD PF acceptance checks."""
import argparse
from contextlib import ExitStack, contextmanager
import hashlib
from ipaddress import IPv4Address
from pathlib import Path
import shlex
import socket
import struct
import subprocess
from tempfile import TemporaryDirectory
import time

from test_station import Guest

CONFIG = Path(__file__).resolve().parent.parent / 'network/openbsd80'
MINIROOT_SHA256 = 'fe268f373dacf249b36306096404aa578e0ceb950d08c19c5a1117806997399a'


@contextmanager
def machine(qemu, directory, drive, links):
    directory.mkdir()
    disk_path = str(drive).replace(',', ',,')
    host, serial = socket.socketpair()
    with host, serial, (directory / 'qemu.log').open('wb') as errors:
        command = [
            qemu, '-accel', 'tcg,thread=single', '-m', '384M', '-snapshot',
            '-drive', f'format=raw,file={disk_path}', '-display', 'none', '-monitor', 'none', '-nic', 'none',
            '-debugcon', f'file:{directory / "debug.log"}', '-qmp', 'stdio',
            '-chardev', f'socket,id=serial,fd={serial.fileno()}', '-serial', 'chardev:serial',
        ]
        descriptors = [serial.fileno()]
        for index, (model, link, mac) in enumerate(links):
            command += ['-netdev', f'socket,id=net{index},fd={link.fileno()}',
                        '-device', f'{model},netdev=net{index},mac={mac}']
            descriptors.append(link.fileno())
        process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=errors, bufsize=0, pass_fds=tuple(descriptors))
        serial.close()
        try:
            guest = Guest(process, host, directory)
            assert 'QMP' in guest.qmp_message()
            guest.qmp('qmp_capabilities')
            yield guest
        finally:
            if process.poll() is None:
                process.terminate()
            try:
                process.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.communicate()


def switch_to_serial(guest):
    screen = guest.directory / 'screen.bin'
    deadline = time.monotonic() + 18
    while True:
        guest.qmp('pmemsave', val=0xb8000, size=4000, filename=str(screen))
        if b'boot>' in screen.read_bytes()[::2]:
            break
        if time.monotonic() >= deadline:
            raise RuntimeError('OpenBSD BIOS loader prompt did not appear')
        time.sleep(.05)
    for key in ('s', 'e', 't', 'spc', 't', 't', 'y', 'spc', 'c', 'o', 'm', '0', 'ret'):
        guest.qmp('human-monitor-command', **{'command-line': f'sendkey {key} 15'})
        time.sleep(.05)
    guest.wait_serial(b'boot> ')
    guest.serial.sendall(b'boot\r')


class Shell:
    def __init__(self, guest):
        self.guest = guest
        self.sequence = 0
        guest.serial.sendall(b'stty -echo\r')
        guest.wait_serial(b'# ')

    def run(self, command, expected=0, timeout=25):
        self.sequence += 1
        marker = f'__STATION_STATUS_{self.sequence}__='
        script = f"{command}\necho __STATION_STATUS_'{self.sequence}__='\"$?\"\n"
        self.guest.serial.sendall(script.replace('\n', '\r').encode('ascii'))
        output = self.guest.wait_serial(marker.encode(), timeout)[:-len(marker)]
        status = int(self.guest.wait_serial(b'\n', 5).rstrip())
        if (expected is None and status == 0) or (expected is not None and status != expected):
            raise RuntimeError(f'{command} returned {status}: {output[-2500:]!r}')
        return output

    def write(self, path, contents):
        self.run(f"cat > {shlex.quote(path)} <<'STATION_FILE'\n{contents.rstrip()}\nSTATION_FILE")


def receive_exact(link, size):
    pieces = []
    while size:
        data = link.recv(size)
        if not data:
            raise RuntimeError('QEMU network link closed')
        pieces.append(data)
        size -= len(data)
    return b''.join(pieces)


def arp_probe(link, target, target_mac):
    source = IPv4Address(target).packed[:-1] + b'\x01'
    target_ip = IPv4Address(target).packed
    host_mac = bytes.fromhex('525400deffff')
    guest_mac = bytes.fromhex(target_mac.replace(':', ''))
    arp = struct.pack('>HHBBH', 1, 0x800, 6, 4, 1)
    request = b'\xff' * 6 + host_mac + b'\x08\x06' + arp + host_mac + source + bytes(6) + target_ip
    link.sendall(struct.pack('>I', len(request)) + request)
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        link.settimeout(max(.01, deadline - time.monotonic()))
        frame = receive_exact(link, struct.unpack('>I', receive_exact(link, 4))[0])
        if (frame[:14] == host_mac + guest_mac + b'\x08\x06' and
                frame[20:42] == b'\x00\x02' + guest_mac + target_ip + host_mac + source):
            return
    raise RuntimeError(f'no ARP reply from {target}')


def drivers(qemu, miniroot, directory):
    if hashlib.sha256(miniroot.read_bytes()).hexdigest() != MINIROOT_SHA256:
        raise ValueError('expected the OpenBSD 8.0 amd64 miniroot from its signed release manifest')
    with ExitStack() as stack:
        links = [[stack.enter_context(sock) for sock in socket.socketpair()] for _ in range(2)]
        models = [('e1000', 'em0', '192.0.2.2', '52:54:00:de:00:01'),
                  ('virtio-net-pci', 'vio0', '198.51.100.2', '52:54:00:de:00:02')]
        attached = [(model, pair[0], mac) for (model, _, _, mac), pair in zip(models, links)]
        guest = stack.enter_context(machine(qemu, directory / 'drivers', miniroot, attached))
        switch_to_serial(guest)
        boot = guest.wait_serial(b'(S)hell')
        assert b'OpenBSD 8.0 (RAMDISK_CD)' in boot
        assert b'em0 at pci0' in boot and b'vio0 at virtio0' in boot
        guest.serial.sendall(b's\r')
        guest.wait_serial(b'# ')
        shell = Shell(guest)
        for (_, interface, address, mac), pair in zip(models, links):
            shell.run(f'ifconfig {interface} inet {address}/24 up')
            arp_probe(pair[1], address, mac)
            print(f'OpenBSD 8.0 {interface}: PCI attachment, ARP RX and TX')


def login(guest, password):
    guest.wait_serial(b'login: ', timeout=95)
    guest.serial.sendall(b'root\r')
    guest.wait_serial(b'Password:')
    guest.serial.sendall(password.encode('ascii') + b'\r')
    guest.wait_serial(b'# ')
    shell = Shell(guest)
    assert b'8.0' in shell.run('uname -r').split()
    return shell


def firewall(qemu, disk, password, directory):
    with ExitStack() as stack:
        pairs = [[stack.enter_context(sock) for sock in socket.socketpair()] for _ in range(3)]
        bridge = [('e1000', pairs[0][0], '52:54:00:de:01:01'),
                  ('virtio-net-pci', pairs[1][0], '52:54:00:de:01:02'),
                  ('virtio-net-pci', pairs[2][0], '52:54:00:de:01:03')]
        models = [('outside', 'e1000', 'em0', '192.0.2'),
                  ('protected', 'virtio-net-pci', 'vio0', '198.51.100'),
                  ('honeypot', 'virtio-net-pci', 'vio0', '203.0.113')]
        gateway = stack.enter_context(machine(qemu, directory / 'gateway', disk, bridge))
        control = login(gateway, password)
        control.run('hostname gateway && sysctl net.inet.ip.forwarding=0 net.inet6.ip6.forwarding=0')
        for (_, _, _, network), router_interface in zip(models, ('em0', 'vio0', 'vio1')):
            control.run(f'ifconfig {router_interface} inet {network}.1/24 up')
        control.write('/tmp/station.pf', (CONFIG / 'gateway.pf').read_text())
        control.run('pfctl -nf /tmp/station.pf && pfctl -f /tmp/station.pf')
        control.run("pfctl -si | grep -q '^Status: Enabled' || pfctl -e")

        guests = []
        for index, ((role, model, _, _), pair) in enumerate(zip(models, pairs)):
            mac = f'52:54:00:de:02:{index + 1:02x}'
            guests.append(stack.enter_context(machine(qemu, directory / role, disk, [(model, pair[1], mac)])))
        peers = []
        for (role, _, interface, network), guest in zip(models, guests):
            peer = login(guest, password)
            peer.run(f'hostname {role} && sysctl net.inet.ip.forwarding=0 net.inet6.ip6.forwarding=0')
            peer.run(f'ifconfig {interface} inet {network}.2/24 up && route -n add default {network}.1')
            peers.append(peer)
        outside, protected, honeypot = peers
        for peer, address, services in [(outside, '192.0.2.2', (8080, 8081)),
                                        (protected, '198.51.100.2', (8090,))]:
            peer.write('/tmp/station.inetd', ''.join(
                f'{address}:{port} stream tcp4 nowait nobody /bin/echo echo station-listener\n' for port in services))
            peer.run('inetd /tmp/station.inetd')
        honeypot.write('/tmp/station.pf', (CONFIG / 'honeypot.pf').read_text())
        honeypot.write('/tmp/station.inetd', (CONFIG / 'honeypot.inetd').read_text())
        honeypot.write('/tmp/dos-station-honeypot', (CONFIG / 'honeypot.sh').read_text())
        honeypot.run('chmod 755 /tmp/dos-station-honeypot; pfctl -nf /tmp/station.pf && pfctl -f /tmp/station.pf')
        honeypot.run("pfctl -si | grep -q '^Status: Enabled' || pfctl -e")
        honeypot.run('inetd /tmp/station.inetd')
        protected.run('nc -z -w 2 198.51.100.2 8090')
        outside.run('nc -z -w 2 192.0.2.2 8081')
        honeypot.run("netstat -an -f inet | grep '203.0.113.2.2323.*LISTEN'")
        outside.run('nc -z -w 2 192.0.2.1 2323', expected=None)

        control.run('sysctl net.inet.ip.forwarding=1')
        try:
            assert b'DOS Station decoy' in outside.run('nc -vN -w 3 192.0.2.1 2323 </dev/null')
        except (AssertionError, RuntimeError):
            print(control.run('pfctl -vvsr; pfctl -ss; route -n show').decode(errors='replace'))
            print(honeypot.run('pfctl -vvsr; pfctl -ss; route -n show').decode(errors='replace'))
            raise
        assert b'station-listener' in protected.run('nc -N -w 3 192.0.2.2 8080 </dev/null')
        outside.run('nc -z -w 2 198.51.100.2 8090', expected=None)
        outside.run('nc -z -w 2 203.0.113.2 2323', expected=None)
        outside.run('nc -z -w 2 192.0.2.1 2324', expected=None)
        protected.run('nc -z -w 2 192.0.2.2 8081', expected=None)
        honeypot.run('nc -z -w 2 198.51.100.2 8090', expected=None)
        honeypot.run('nc -z -w 2 192.0.2.2 8080', expected=None)
        honeypot.run("grep -q 'dos-station-honeypot.*connection accepted' /var/log/daemon")
        honeypot.run('pfctl -d')
        honeypot.run('nc -z -w 2 198.51.100.2 8090', expected=None)
        honeypot.run('nc -z -w 2 192.0.2.2 8080', expected=None)
        honeypot.run('pfctl -e')
        gateway.qmp('stop')
        outside.run('nc -z -w 2 192.0.2.1 2323', expected=None)
        protected.run('nc -z -w 2 192.0.2.2 8080', expected=None)
        gateway.qmp('cont')
        assert b'DOS Station decoy' in outside.run('nc -N -w 3 192.0.2.1 2323 </dev/null')
        print('OpenBSD 8.0: PF redirect and stateful reply, default deny, isolated honeypot, fail-closed stop and restart')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', default='qemu-system-x86_64')
    parser.add_argument('--miniroot', type=Path, required=True)
    parser.add_argument('--installed', type=Path)
    parser.add_argument('--password-file', type=Path)
    args = parser.parse_args()
    if bool(args.installed) != bool(args.password_file):
        parser.error('--installed and --password-file must be specified together')
    with TemporaryDirectory(prefix='dos-station-network-') as work:
        root = Path(work)
        drivers(args.qemu, args.miniroot.resolve(), root)
        if args.installed:
            password = args.password_file.read_text().rstrip('\n')
            if not password or not password.isascii() or not password.isprintable():
                parser.error('the lab password must contain printable ASCII')
            firewall(args.qemu, args.installed.resolve(), password, root)


if __name__ == '__main__':
    main()
