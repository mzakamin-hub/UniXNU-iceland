#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S8-5's QEMU stand-in for the tablet's LUN 0, writable: userdata-nbd.py's "lun0" export (LUN 0's GPT from the inventory's
sfdisk dump, `userdata` = mk-userdata.py's image with the OS windows read from their source images) with every write
kept in a journal instead of in those files, which are only ever read. The journal is the stand-in's state across boots.

  lun0-standin.py serve DIR --lun0 DUMP --journal J [--port P] [--port-file F] [--max-bytes N]
  lun0-standin.py report DIR --lun0 DUMP --journal J              the journal's blocks by window (outside must be none)
  lun0-standin.py hash-outside DIR --lun0 DUMP --journal J        SHA-256 of every LUN 0 byte outside the two windows,
                                                                  as served (sources + journal)
  lun0-standin.py dump DIR --lun0 DUMP --journal J --first B --count N --out FILE   blocks as served, for s8p-decode.py

The windows (xnu hakios_iceland_ufs.c "the data and log windows"): LUN 0 blocks 45587712..61591039 and 61591040..61853183.
The stand-in itself takes every write (so a write outside them would show in report and in hash-outside, not vanish);
TRIM and WRITE ZEROES are refused (EPERM) and counted. Journal records: b"S8PJ", u64 offset, u32 length, the bytes;
appended, fsync'd on FLUSH and on FUA writes; a torn last record (power cut of the host) is ignored on replay.
--max-bytes (default 1 GiB) caps the journal: a write past it fails (ENOSPC) and is logged.
"""
import argparse
import hashlib
import importlib.util
import os
import socket
import struct
import sys
import threading
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('userdata_nbd', HERE / 'userdata-nbd.py')
nbd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(nbd)

BLOCK = 4096
W_DATA, W_LOG, W_END = 45587712, 61591040, 61853184
JMAGIC = b'S8PJ'
JHEAD = struct.Struct('<4sQI')
TFLAG_SEND_FUA, CMD_FLAG_FUA = 8, 1
CMD_TRIM, CMD_WRITE_ZEROES = 4, 6
ENOSPC = 28


def region(block):
    return 'data' if W_DATA <= block < W_LOG else 'log' if W_LOG <= block < W_END else 'OUTSIDE'


class Standin:
    """LUN 0 as served: the base (userdata-nbd.py's Lun0) with the journal's blocks over it."""

    def __init__(self, folder, dump, journal, max_bytes=1 << 30):
        self.base = nbd.Lun0(dump, nbd.Disk(folder))
        self.size = self.base.size
        self.blocks = {}
        self.journal = Path(journal)
        self.max_bytes = max_bytes
        self.records = self.refused = 0
        self.lock = threading.Lock()
        if self.journal.exists():
            data = self.journal.read_bytes()
            at = 0
            while at + JHEAD.size <= len(data):
                magic, offset, length = JHEAD.unpack_from(data, at)
                if magic != JMAGIC or at + JHEAD.size + length > len(data):
                    break
                self._apply(offset, data[at + JHEAD.size:at + JHEAD.size + length])
                at += JHEAD.size + length
                self.records += 1
            self.good = at
            self.torn = len(data) - at
        else:
            self.good = self.torn = 0
        self.fd = None

    def _apply(self, offset, data):
        end = offset + len(data)
        b = offset // BLOCK
        while b * BLOCK < end:
            lo, hi = max(offset, b * BLOCK), min(end, (b + 1) * BLOCK)
            if lo == b * BLOCK and hi == (b + 1) * BLOCK:
                self.blocks[b] = bytes(data[lo - offset:hi - offset])
            else:
                cur = bytearray(self.blocks.get(b) or self.base.read(b * BLOCK, BLOCK))
                cur[lo - b * BLOCK:hi - b * BLOCK] = data[lo - offset:hi - offset]
                self.blocks[b] = bytes(cur)
            b += 1

    def read(self, offset, length):
        out = bytearray(self.base.read(offset, length))
        with self.lock:
            first, last = offset // BLOCK, (offset + length - 1) // BLOCK
            if last - first < len(self.blocks):
                keys = [b for b in range(first, last + 1) if b in self.blocks]
            else:
                keys = [b for b in self.blocks if first <= b <= last]
            for b in keys:
                lo, hi = max(offset, b * BLOCK), min(offset + length, (b + 1) * BLOCK)
                out[lo - offset:hi - offset] = self.blocks[b][lo - b * BLOCK:hi - b * BLOCK]
        return bytes(out)

    def write(self, offset, data, fua):
        with self.lock:
            if self.fd is None:
                self.fd = os.open(self.journal, os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)
                if self.torn:
                    os.ftruncate(self.fd, self.good)
                    self.torn = 0
            if self.good + JHEAD.size + len(data) > self.max_bytes:
                return ENOSPC
            os.write(self.fd, JHEAD.pack(JMAGIC, offset, len(data)) + data)
            self.good += JHEAD.size + len(data)
            self.records += 1
            self._apply(offset, data)
            if fua:
                os.fsync(self.fd)
        return 0

    def flush(self):
        with self.lock:
            if self.fd is not None:
                os.fsync(self.fd)


def serve(sock, disk, log):
    tflags = nbd.TFLAG_HAS_FLAGS | nbd.TFLAG_SEND_FLUSH | TFLAG_SEND_FUA
    sock.sendall(struct.pack('>QQH', nbd.NBDMAGIC, nbd.IHAVEOPT, nbd.FLAG_FIXED_NEWSTYLE | nbd.FLAG_NO_ZEROES))
    (cflags,) = struct.unpack('>I', nbd.recv(sock, 4))

    def reply(opt, kind, data=b''):
        sock.sendall(struct.pack('>QIII', nbd.OPT_REPLY, opt, kind, len(data)) + data)

    while True:
        magic, opt, length = struct.unpack('>QII', nbd.recv(sock, 16))
        data = nbd.recv(sock, length) if length else b''
        if magic != nbd.IHAVEOPT:
            raise ConnectionError('bad option magic')
        if opt == nbd.OPT_EXPORT_NAME:
            if (data.decode(errors='replace') or 'lun0') != 'lun0':
                return
            sock.sendall(struct.pack('>QH', disk.size, tflags) + (b'' if cflags & nbd.FLAG_NO_ZEROES else bytes(124)))
            break
        if opt in (nbd.OPT_INFO, nbd.OPT_GO):
            (n,) = struct.unpack_from('>I', data) if len(data) >= 4 else (0,)
            if (data[4:4 + n].decode(errors='replace') or 'lun0') != 'lun0':
                reply(opt, nbd.REP_ERR_UNKNOWN)
                continue
            reply(opt, nbd.REP_INFO, struct.pack('>HQH', nbd.INFO_EXPORT, disk.size, tflags))
            reply(opt, nbd.REP_INFO, struct.pack('>HIII', nbd.INFO_BLOCK_SIZE, 1, 4096, 32 << 20))
            reply(opt, nbd.REP_ACK)
            if opt == nbd.OPT_GO:
                break
            continue
        if opt == nbd.OPT_ABORT:
            reply(opt, nbd.REP_ACK)
            return
        reply(opt, nbd.REP_ERR_UNSUP)
    log(f'transmission: export "lun0", {disk.size} bytes, writes to {disk.journal}')
    while True:
        magic, flags, kind, handle, offset, length = struct.unpack('>IHHQQI', nbd.recv(sock, 28))
        if magic != nbd.REQUEST:
            raise ConnectionError('bad request magic')
        if kind == nbd.CMD_READ:
            if offset + length > disk.size:
                sock.sendall(struct.pack('>IIQ', nbd.SIMPLE_REPLY, nbd.EINVAL, handle))
                continue
            try:
                sock.sendall(struct.pack('>IIQ', nbd.SIMPLE_REPLY, 0, handle) + disk.read(offset, length))
            except OSError:
                sock.sendall(struct.pack('>IIQ', nbd.SIMPLE_REPLY, nbd.EIO, handle))
        elif kind == nbd.CMD_WRITE:
            data = nbd.recv(sock, length)
            err = nbd.EINVAL if offset + length > disk.size else disk.write(offset, data, flags & CMD_FLAG_FUA)
            if err:
                log(f'write {offset:#x}+{length} refused ({err})')
            else:
                b0, b1 = offset // BLOCK, (offset + length - 1) // BLOCK
                if region(b0) == 'OUTSIDE' or region(b1) == 'OUTSIDE':
                    log(f'WRITE OUTSIDE THE WINDOWS: LUN 0 blocks {b0}..{b1}')
            sock.sendall(struct.pack('>IIQ', nbd.SIMPLE_REPLY, err, handle))
        elif kind == nbd.CMD_FLUSH:
            disk.flush()
            sock.sendall(struct.pack('>IIQ', nbd.SIMPLE_REPLY, 0, handle))
        elif kind == nbd.CMD_DISC:
            disk.flush()
            log(f'disconnect; journal {disk.records} records, {disk.good} bytes')
            return
        else:
            if kind in (CMD_TRIM, CMD_WRITE_ZEROES):
                disk.refused += 1
                log(f'{"TRIM" if kind == CMD_TRIM else "WRITE ZEROES"} {offset:#x}+{length} refused')
            sock.sendall(struct.pack('>IIQ', nbd.SIMPLE_REPLY, nbd.EPERM if kind in (CMD_TRIM, CMD_WRITE_ZEROES)
                                     else nbd.EINVAL, handle))


def report(disk):
    by = {}
    for b in disk.blocks:
        by.setdefault(region(b), []).append(b)
    print(f'journal {disk.journal}: {disk.records} records, {disk.good} bytes{", torn tail ignored" if disk.torn else ""}; '
          f'{len(disk.blocks)} blocks written')
    for name in ('data', 'log', 'OUTSIDE'):
        bl = sorted(by.get(name, []))
        print(f'  {name}: {len(bl)} blocks' + (f', {bl[0]}..{bl[-1]}' if bl else ''))
    return 0 if not by.get('OUTSIDE') else 1


def hash_outside(disk):
    h = hashlib.sha256()
    step = 64 << 20
    for lo, hi in ((0, W_DATA * BLOCK), (W_END * BLOCK, disk.size)):
        sub = hashlib.sha256()
        for at in range(lo, hi, step):
            chunk = disk.read(at, min(step, hi - at))
            h.update(chunk)
            sub.update(chunk)
        print(f'sha256 LUN 0 bytes {lo:#x}..{hi:#x} (blocks {lo // BLOCK}+{(hi - lo) // BLOCK}): {sub.hexdigest()}')
    print(f'outside the two windows: {h.hexdigest()}')
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('what', choices=('serve', 'report', 'hash-outside', 'dump'))
    ap.add_argument('dir')
    ap.add_argument('--lun0', required=True)
    ap.add_argument('--journal', required=True)
    ap.add_argument('--port', type=int, default=0)
    ap.add_argument('--port-file')
    ap.add_argument('--max-bytes', type=int, default=1 << 30)
    ap.add_argument('--first', type=int)
    ap.add_argument('--count', type=int)
    ap.add_argument('--out')
    a = ap.parse_args()
    disk = Standin(a.dir, a.lun0, a.journal, a.max_bytes)
    if a.what == 'report':
        return report(disk)
    if a.what == 'hash-outside':
        return hash_outside(disk)
    if a.what == 'dump':
        Path(a.out).write_bytes(disk.read(a.first * BLOCK, a.count * BLOCK))
        return 0
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind(('127.0.0.1', a.port))
    server.listen(4)
    port = server.getsockname()[1]

    def log(text):
        print(f'lun0-standin: {text}', flush=True)

    log(f'{a.dir} + {a.lun0}: {disk.base.summary}; journal {disk.journal}: {disk.records} records replayed, '
        f'{len(disk.blocks)} blocks; listening on 127.0.0.1:{port}')
    if a.port_file:
        Path(a.port_file).write_text(f'{port}\n')
    while True:
        conn, peer = server.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        log(f'connection from {peer}')

        def run(c=conn):
            try:
                serve(c, disk, log)
            except (ConnectionError, OSError) as e:
                log(f'connection ended: {e}')
            finally:
                c.close()
        threading.Thread(target=run, daemon=True).start()


if __name__ == '__main__':
    sys.exit(main())
