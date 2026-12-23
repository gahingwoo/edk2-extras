#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The structures of docs/USB-DISK-AUTO.md, as a reference.

  usb-disk-auto.py request --storage emmc --write [--whole-disk] [--timeout-maskrom] [--person]
                           [--timeout 120] [--token HEX] OUT
  usb-disk-auto.py command restart|maskrom --token HEX OUT
  usb-disk-auto.py stamp --board tspi4m IMAGE    put the card into a firmware image
  usb-disk-auto.py show FILE [--offset 0x7800]   decode a structure; checks a card against FILE
  usb-disk-auto.py vectors                       the test vectors of the document
"""
import argparse
import os
import struct
import sys
import zlib

BLOCK, PLACE, CARD = 4096, 0x7000, 0x7800
STORAGE = {'emmc': 1, 'sd': 2, 'nvme': 3}
SECTOR = 512
RK3576 = [(34, 0x3FFF), (0x4000, 0x10000)]
# ID, name, protected sectors, sector of the FIT
BOARDS = {
    'tspi3m': (0x35760001, 'TaishanPi 3M', RK3576, 0x4000),
    'cm5io': (0x35760002, 'ArmSoM CM5-IO', RK3576, 0x4000),
    'rock4d': (0x35760003, 'Radxa ROCK 4D', [], 0x300),
    'tspi4m': (0x35880001, 'TaishanPi 4M', [(34, 0x7FF), (0x800, 0x4800)], 0x800),
    'tspi1m': (0x35660001, 'TaishanPi 1M', [(34, 0x2000), (0x5000, 0x77FF)], 0x5000),
}
WRITE, WHOLE_DISK, TIMEOUT_MASKROM, PERSON = 1, 2, 4, 8


def seal(head):
    body = head.ljust(508, b'\0')
    assert len(body) == 508
    return (body + struct.pack('<I', zlib.crc32(body))).ljust(BLOCK, b'\0')


def request(storage, flags, timeout, token):
    return seal(struct.pack('<8sIIII16s', b'USBDAUTO', 2 if flags & PERSON else 1, STORAGE[storage], flags, timeout, token))


def command(what, token):
    return seal(struct.pack('<8sII16s', b'USBDCMD\0', 1, {'restart': 1, 'maskrom': 2}[what], token))


def card(board, fit_head):
    ident, name, regions, fit = BOARDS[board]
    head = struct.pack('<8sIIIIIIQII', b'USBDINFO', 1, ident, 2, 0, 0, 0, 0, 0, len(regions))
    for first, end in regions:
        head += struct.pack('<QQ', first * SECTOR, end * SECTOR)
    head = head.ljust(152, b'\0') + struct.pack('<II', 0, 600) + name.encode().ljust(96, b'\0')
    return seal(head + struct.pack('<QII', fit * SECTOR, 4096, zlib.crc32(fit_head)))[:SECTOR]


def show(b):
    if zlib.crc32(b[:508]) != struct.unpack_from('<I', b, 508)[0]:
        return 'no valid block (CRC)'
    text = lambda at, n: b[at:at + n].split(b'\0')[0].decode('ascii', 'replace')
    if b[:8] == b'USBDAUTO':
        v = struct.unpack_from('<IIII16s', b, 8)
        return f'request v{v[0]}: storage {v[1]}, flags {v[2]:#x}, timeout {v[3]} s, token {v[4].hex().upper()}'
    if b[:8] == b'USBDCMD\0':
        v = struct.unpack_from('<II16s', b, 8)
        return f'command v{v[0]}: {v[1]}, token {v[2].hex().upper()}'
    if b[:8] == b'USBDINFO':
        v = struct.unpack_from('<IIIIIIQII', b, 8)
        regions = [struct.unpack_from('<QQ', b, 48 + 16 * i) for i in range(min(v[8], 4))]
        return '\n'.join([
            f'info v{v[0]}: board {v[1]:08X} {text(160, 32)}, firmware "{text(192, 64)}", takes requests v{v[2]}',
            f'  flags {v[3]:#x}, storage {v[4]}, link {v[5]} Mb/s, {v[6]} bytes, blocks of {v[7]}',
            '  protected ' + (', '.join(f'{a:#x}..{e:#x}' for a, e in regions) or 'none'),
            f'  token {b[112:128].hex().upper()}, unit {text(128, 16)}, code {text(144, 8)}, '
            f'timeout {struct.unpack_from("<I", b, 152)[0]} s, idle {struct.unpack_from("<I", b, 156)[0]} s',
            '  belongs to the FIT at {:#x}, {} bytes, CRC-32 {:08X}'.format(*struct.unpack_from('<QII', b, 256))])
    return 'no block of this contract'


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = p.add_subparsers(dest='what', required=True)
    c = s.add_parser('request')
    c.add_argument('--storage', choices=STORAGE, required=True)
    c.add_argument('--write', action='store_true')
    c.add_argument('--whole-disk', action='store_true')
    c.add_argument('--timeout-maskrom', action='store_true')
    c.add_argument('--person', action='store_true', help='somebody uses the disk: version 2')
    c.add_argument('--timeout', type=int, default=120)
    c.add_argument('--token', type=bytes.fromhex)
    c.add_argument('out')
    c = s.add_parser('command')
    c.add_argument('command', choices=('restart', 'maskrom'))
    c.add_argument('--token', type=bytes.fromhex, required=True)
    c.add_argument('out')
    c = s.add_parser('stamp')
    c.add_argument('--board', choices=BOARDS, required=True)
    c.add_argument('image')
    c = s.add_parser('show')
    c.add_argument('file')
    c.add_argument('--offset', type=lambda x: int(x, 0), default=CARD)
    s.add_parser('vectors')
    a = p.parse_args()

    if a.what in ('request', 'command'):
        token = a.token or os.urandom(16)
        if len(token) != 16 or not any(token):
            sys.exit('a token is 16 bytes, not all zero')
        if a.what == 'command':
            block = command(a.command, token)
        else:
            if not 30 <= a.timeout <= 600 or (a.whole_disk and (not a.write or a.person)):
                sys.exit('timeout is 30 to 600 s, and --whole-disk needs --write and no --person')
            flags = WRITE * a.write | WHOLE_DISK * a.whole_disk | TIMEOUT_MASKROM * a.timeout_maskrom | PERSON * a.person
            block = request(a.storage, flags, a.timeout, token)
        with open(a.out, 'wb') as f:
            f.write(block)
        print(show(block))
    elif a.what == 'stamp':
        with open(a.image, 'r+b') as f:
            f.seek(PLACE)
            old = f.read(BLOCK)
            rest = old[:CARD - PLACE] + old[CARD - PLACE + SECTOR:]
            slot = old[CARD - PLACE:CARD - PLACE + SECTOR]
            if len(old) != BLOCK or any(rest) or (any(slot) and slot[:8] != b'USBDINFO'):
                sys.exit(f'{a.image}: bytes {PLACE:#x} to {PLACE + BLOCK - 1:#x} are in use')
            f.seek(BOARDS[a.board][3] * SECTOR)
            fit_head = f.read(4096)
            if fit_head[:4] != b'\xd0\x0d\xfe\xed' or len(fit_head) != 4096:
                sys.exit(f'{a.image}: no FIT at sector {BOARDS[a.board][3]}')
            f.seek(CARD)
            f.write(card(a.board, fit_head))
        print(show(card(a.board, fit_head)))
    elif a.what == 'show':
        with open(a.file, 'rb') as f:
            f.seek(a.offset)
            b = f.read(BLOCK).ljust(BLOCK, b'\0')
            print(show(b))
            at, size, crc = struct.unpack_from('<QII', b, 256)
            if b[:8] == b'USBDINFO' and size:
                f.seek(at)
                same = size == 4096 and zlib.crc32(f.read(size)) == crc
                print('  and it does' if same else '  BUT ANOTHER FIRMWARE IS THERE')
    else:
        token = bytes(range(0x10, 0x20))
        for name, b in (('request, eMMC, write, 120 s', request('emmc', WRITE, 120, token)),
                        ('request, eMMC, write + whole disk + MaskROM at timeout, 300 s',
                         request('emmc', 7, 300, token)),
                        ('request, eMMC, a person, read only, 600 s', request('emmc', PERSON, 600, token)),
                        ('command, end into MaskROM', command('maskrom', token)),
                        ('card, TaishanPi 4M, FIT head of 4096 zeros', card('tspi4m', bytes(4096)))):
            used = len(b[:508].rstrip(b'\0'))
            print(f'{name}\n  {b[:used].hex()}\n  CRC-32 {struct.unpack_from("<I", b, 508)[0]:08X}')


if __name__ == '__main__':
    main()
