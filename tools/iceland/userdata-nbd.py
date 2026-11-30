#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Serve mk-userdata.py's image over NBD, read only, with each window read from its source image: the QEMU disk of
plan S8-1 (MACOS-REPLACES-BLISSROM.md) without a copy of the OS images.

  userdata-nbd.py DIR [--lun0 SFDISK_DUMP] [--tamper OFFSET] [--host 127.0.0.1] [--port 0] [--port-file FILE]

DIR holds userdata.json and userdata.img. The export "userdata" is the whole partition: every range whose manifest
source is another file (the OS and SystemOS windows) is read from that file; everything else from userdata.img (its
holes read as zeros). Writes are refused (EPERM): the exports are read only, and QEMU opens them so.

--lun0 adds the export "lun0", a stand-in for the tablet's LUN 0 for QEMU's UFS logical unit (-device ufs-lu): the
partition table of an `sfdisk -d` dump of LUN 0 (4096-byte sectors; the read-only inventory's dump), built as a GPT
with the dump's identities, its last block the backup header, every partition reading as zeros except `userdata`,
which is the "userdata" export at the dump's start block (whose size must be the manifest's).

--tamper OFFSET is a negative control: that one byte of the userdata export (and so of lun0) is served with bit 0
flipped, nothing else changes; the kernel must refuse the 4 KiB block that holds it.

A user-space process on 127.0.0.1 only; nothing is mounted or attached. --port 0 picks a free port, written to
--port-file once the socket listens.
"""
import argparse
import json
import os
import socket
import struct
import sys
import threading
import uuid
import zlib
from pathlib import Path

NBDMAGIC = 0x4E42444D41474943
IHAVEOPT = 0x49484156454F5054
OPT_REPLY = 0x3E889045565A9
REQUEST = 0x25609513
SIMPLE_REPLY = 0x67446698
FLAG_FIXED_NEWSTYLE, FLAG_NO_ZEROES = 1, 2
TFLAG_HAS_FLAGS, TFLAG_READ_ONLY, TFLAG_SEND_FLUSH = 1, 2, 4
OPT_EXPORT_NAME, OPT_ABORT, OPT_INFO, OPT_GO = 1, 2, 6, 7
REP_ACK, REP_INFO, REP_ERR_UNSUP, REP_ERR_UNKNOWN = 1, 3, (1 << 31) + 1, (1 << 31) + 6
INFO_EXPORT, INFO_BLOCK_SIZE = 0, 3
CMD_READ, CMD_WRITE, CMD_DISC, CMD_FLUSH = 0, 1, 2, 3
EPERM, EIO, EINVAL = 1, 5, 22


class Disk:
    def __init__(self, folder):
        folder = Path(folder)
        m = json.loads((folder / 'userdata.json').read_text())
        self.size = m['image']['bytes']
        base = os.open(folder / m['image']['file'], os.O_RDONLY)
        if os.fstat(base).st_size != self.size:
            raise SystemExit('userdata.img is not the size the manifest gives')
        self.segments = []      # (start, end, fd, file offset): the ranges that come from another file
        for r in m['ranges']:
            if r['source']['file'] != 'userdata.img':
                fd = os.open(r['source']['file'], os.O_RDONLY)
                if os.fstat(fd).st_size < r['source']['offset'] + r['bytes']:
                    raise SystemExit(f'{r["source"]["file"]} is shorter than its range')
                self.segments.append((r['offset'], r['offset'] + r['bytes'], fd, r['source']['offset']))
        self.segments.sort()
        self.base = base
        self.windows = [(s, e) for s, e, _, _ in self.segments]

    tamper = None       # --tamper: one byte of the export served with bit 0 flipped (a negative control)

    def read(self, offset, length):
        out = bytearray()
        start, end = offset, offset + length
        while offset < end:
            fd, src, stop = self.base, offset, end
            for s, e, f, o in self.segments:
                if s <= offset < e:
                    fd, src, stop = f, o + offset - s, min(end, e)
                    break
                if offset < s < stop:
                    stop = s
            chunk = os.pread(fd, stop - offset, src)
            if len(chunk) != stop - offset:
                raise OSError('short read')
            out += chunk
            offset = stop
        if self.tamper is not None and start <= self.tamper < end:
            out[self.tamper - start] ^= 1
        return bytes(out)


BLOCK = 4096


def parse_sfdisk(text):
    """The header fields and partitions of an `sfdisk -d` dump of a GPT disk with 4096-byte sectors."""
    head, parts = {}, []
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        if ' : ' in line:
            device, rest = line.split(' : ', 1)
            digits = len(device) - len(device.rstrip('0123456789'))
            fields = {'index': int(device[-digits:]) - 1 if digits else len(parts)}
            for item in rest.split(', '):
                key, _, value = item.partition('=')
                fields[key.strip()] = value.strip().strip('"')
            parts.append(fields)
        elif ': ' in line:
            key, _, value = line.partition(': ')
            head[key.strip()] = value.strip()
    if head.get('label') != 'gpt' or head.get('sector-size') != '4096':
        raise SystemExit('--lun0: not a GPT dump with 4096-byte sectors')
    return head, parts


def gpt_attributes(text):
    bits = 0
    for word in (text or '').split():
        if word.startswith('GUID:'):
            for b in word[5:].split(','):
                bits |= 1 << int(b)
        else:
            bits |= 1 << {'RequiredPartition': 0, 'NoBlockIOProtocol': 1, 'LegacyBIOSBootable': 2}[word]
    return bits


class Lun0:
    """LUN 0 as the dump describes it: its GPT, zeros, and `userdata` = the composed userdata disk."""

    def __init__(self, dump, userdata):
        head, parts = parse_sfdisk(Path(dump).read_text())
        first_usable, last_usable = int(head['first-lba']), int(head['last-lba'])
        count = int(head.get('table-length', 128))
        # A Qualcomm LUN keeps 4 entry blocks and the header at each end whatever the table length (first-lba 6 =
        # 2 + 4), so the unit is last-lba + 6 blocks: 61,853,696 on iceland, as U-Boot's log reports LUN 0.
        blocks = last_usable + 6
        self.size = blocks * BLOCK
        entries = bytearray(max(count * 128, BLOCK))
        self.userdata_at = None
        for p in parts:
            i = p['index']              # /dev/sdaN is entry N - 1
            if not 0 <= i < count or entries[i * 128:i * 128 + 16] != bytes(16):
                raise SystemExit(f'--lun0: entry {i + 1} is outside the table or given twice')
            start, size = int(p['start']), int(p['size'])
            if start < first_usable or start + size - 1 > last_usable:
                raise SystemExit(f'--lun0: {p.get("name")} lies outside the usable blocks')
            name = p.get('name', '')
            struct.pack_into('<16s16sQQQ72s', entries, i * 128, uuid.UUID(p['type']).bytes_le,
                             uuid.UUID(p['uuid']).bytes_le, start, start + size - 1, gpt_attributes(p.get('attrs')),
                             name.encode('utf-16-le').ljust(72, b'\0'))
            if name == 'userdata':
                if size * BLOCK != userdata.size:
                    raise SystemExit(f'--lun0: userdata is {size} blocks, the image {userdata.size // BLOCK}')
                self.userdata_at = start * BLOCK
        if self.userdata_at is None:
            raise SystemExit('--lun0: no userdata partition')
        table = bytes(entries[:count * 128])
        crc = zlib.crc32(table) & 0xffffffff
        disk = uuid.UUID(head['label-id']).bytes_le
        entry_blocks = (len(table) + BLOCK - 1) // BLOCK

        def header(my, alternate, entries_lba):
            h = bytearray(BLOCK)
            struct.pack_into('<8sIIIIQQQQ16sQIII', h, 0, b'EFI PART', 0x00010000, 92, 0, 0, my, alternate,
                             first_usable, last_usable, disk, entries_lba, count, 128, crc)
            struct.pack_into('<I', h, 16, zlib.crc32(bytes(h[:92])) & 0xffffffff)
            return bytes(h)

        mbr = bytearray(BLOCK)
        struct.pack_into('<B3sB3sII', mbr, 446, 0, b'\x00\x02\x00', 0xEE, b'\xff\xff\xff', 1,
                         min(blocks - 1, 0xffffffff))
        mbr[510:512] = b'\x55\xaa'
        padded = table.ljust(entry_blocks * BLOCK, b'\0')
        last = blocks - 1
        # (backup entries right below the backup header: the tablet's own placement is read in S8-2)
        self.fixed = [(0, bytes(mbr) + header(1, last, 2) + padded),
                      ((last - entry_blocks) * BLOCK, padded + header(last, 1, last - entry_blocks))]
        self.userdata = userdata
        self.windows = [(self.userdata_at, self.userdata_at + userdata.size)]
        self.summary = (f'{blocks} blocks, {len(parts)} partitions, userdata at block {self.userdata_at // BLOCK}, '
                        f'GPT entries CRC {crc:08x}')

    def read(self, offset, length):
        out = bytearray(length)
        end = offset + length
        for start, data in self.fixed:
            lo, hi = max(offset, start), min(end, start + len(data))
            if lo < hi:
                out[lo - offset:hi - offset] = data[lo - start:hi - start]
        lo, hi = max(offset, self.userdata_at), min(end, self.userdata_at + self.userdata.size)
        if lo < hi:
            out[lo - offset:hi - offset] = self.userdata.read(lo - self.userdata_at, hi - lo)
        return bytes(out)


def recv(sock, n):
    data = bytearray()
    while len(data) < n:
        part = sock.recv(n - len(data))
        if not part:
            raise ConnectionError('closed')
        data += part
    return bytes(data)


def serve(sock, exports, log):
    tflags = TFLAG_HAS_FLAGS | TFLAG_READ_ONLY | TFLAG_SEND_FLUSH
    sock.sendall(struct.pack('>QQH', NBDMAGIC, IHAVEOPT, FLAG_FIXED_NEWSTYLE | FLAG_NO_ZEROES))
    (cflags,) = struct.unpack('>I', recv(sock, 4))

    def reply(opt, kind, data=b''):
        sock.sendall(struct.pack('>QIII', OPT_REPLY, opt, kind, len(data)) + data)

    while True:
        magic, opt, length = struct.unpack('>QII', recv(sock, 16))
        data = recv(sock, length) if length else b''
        if magic != IHAVEOPT:
            raise ConnectionError('bad option magic')
        if opt == OPT_EXPORT_NAME:
            name = data.decode(errors='replace') or 'userdata'
            if name not in exports:
                return                  # (the old-style option has no error reply: the server closes)
            disk = exports[name]
            sock.sendall(struct.pack('>QH', disk.size, tflags) + (b'' if cflags & FLAG_NO_ZEROES else bytes(124)))
            break
        if opt in (OPT_INFO, OPT_GO):
            (n,) = struct.unpack_from('>I', data) if len(data) >= 4 else (0,)
            name = data[4:4 + n].decode(errors='replace') or 'userdata'
            if name not in exports:
                reply(opt, REP_ERR_UNKNOWN)
                continue
            disk = exports[name]
            reply(opt, REP_INFO, struct.pack('>HQH', INFO_EXPORT, disk.size, tflags))
            reply(opt, REP_INFO, struct.pack('>HIII', INFO_BLOCK_SIZE, 1, 4096, 32 << 20))
            reply(opt, REP_ACK)
            if opt == OPT_GO:
                break
            continue
        if opt == OPT_ABORT:
            reply(opt, REP_ACK)
            return
        reply(opt, REP_ERR_UNSUP)
    log(f'transmission: export "{name}", {disk.size} bytes, read only')
    reads = bytes_read = 0
    while True:
        magic, flags, kind, handle, offset, length = struct.unpack('>IHHQQI', recv(sock, 28))
        if magic != REQUEST:
            raise ConnectionError('bad request magic')
        if kind == CMD_READ:
            if offset + length > disk.size:
                sock.sendall(struct.pack('>IIQ', SIMPLE_REPLY, EINVAL, handle))
                continue
            try:
                data = disk.read(offset, length)
                sock.sendall(struct.pack('>IIQ', SIMPLE_REPLY, 0, handle) + data)
                reads += 1
                bytes_read += length
            except OSError:
                sock.sendall(struct.pack('>IIQ', SIMPLE_REPLY, EIO, handle))
        elif kind == CMD_WRITE:
            recv(sock, length)
            sock.sendall(struct.pack('>IIQ', SIMPLE_REPLY, EPERM, handle))
        elif kind == CMD_DISC:
            log(f'disconnect after {reads} reads, {bytes_read} bytes')
            return
        elif kind == CMD_FLUSH:
            sock.sendall(struct.pack('>IIQ', SIMPLE_REPLY, 0, handle))
        else:
            sock.sendall(struct.pack('>IIQ', SIMPLE_REPLY, EINVAL if kind != 4 and kind != 6 else EPERM, handle))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('dir')
    ap.add_argument('--lun0', metavar='SFDISK_DUMP')
    ap.add_argument('--tamper', metavar='OFFSET', type=lambda s: int(s, 0),
                    help='negative control: serve the byte at OFFSET of the userdata export with bit 0 flipped')
    ap.add_argument('--host', default='127.0.0.1')
    ap.add_argument('--port', type=int, default=0)
    ap.add_argument('--port-file')
    a = ap.parse_args()
    if a.host not in ('127.0.0.1', 'localhost', '::1'):
        raise SystemExit('loopback only')
    disk = Disk(a.dir)
    if a.tamper is not None:
        if not 0 <= a.tamper < disk.size:
            raise SystemExit('--tamper: outside the export')
        disk.tamper = a.tamper
    exports = {'userdata': disk}
    if a.lun0:
        exports['lun0'] = Lun0(a.lun0, disk)
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind((a.host, a.port))
    server.listen(4)
    port = server.getsockname()[1]

    def log(text):
        print(f'userdata-nbd: {text}', flush=True)

    log(f'{a.dir}: {disk.size} bytes, windows from their sources at '
        + ', '.join(f'{s:#x}..{e:#x}' for s, e in disk.windows) + f'; listening on {a.host}:{port}')
    if a.lun0:
        log(f'lun0: {exports["lun0"].summary}')
    if a.tamper is not None:
        log(f'NEGATIVE CONTROL: byte {a.tamper:#x} of the userdata export is served with bit 0 flipped')
    if a.port_file:
        Path(a.port_file).write_text(f'{port}\n')
    while True:
        conn, peer = server.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        log(f'connection from {peer}')

        def run(c=conn):
            try:
                serve(c, exports, log)
            except (ConnectionError, OSError) as e:
                log(f'connection ended: {e}')
            finally:
                c.close()
        threading.Thread(target=run, daemon=True).start()


if __name__ == '__main__':
    main()
