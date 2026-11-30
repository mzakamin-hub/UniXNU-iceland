#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""W1, the one storage write of plan S8 (MACOS-REPLACES-BLISSROM.md section 5): mk-userdata.py's image into the
tablet's `userdata` partition -- only its manifest's ranges -- from Fedora, guarded. W1 is done only after the owner's
yes in chat, by w1-run.sh --i-have-the-owners-yes.

  PC:      w1-write.py emit DIR                              the stream on stdout (DIR/userdata.json, then every range)
  Fedora:  w1-write.py write --manifest-sha256 HEX [--dry-run]                    as root; the stream on stdin
           w1-write.py write --manifest-sha256 HEX --dry-run --no-stream --manifest FILE   checks + read-back only

The image never lands on Fedora's disk: w1-run.sh pipes `emit` on the PC into `ssh tablet sudo -n python3 -I
w1-write.py write ...`, and the writer takes each range from the pipe straight to the partition.

Before anything is written (any difference stops it, exit 2, nothing written):
  - the target is resolved only as /dev/disk/by-partlabel/userdata: a block device, the only partition named
    "userdata" (sysfs uevent PARTNAME), the same node as /dev/disk/by-partuuid/<its GUID>, its major:minor = sysfs's;
  - sysfs: start 36683776 and size 25169659 blocks of 4096 bytes (in 512-byte units, as sysfs counts), the parent disk
    61853696 x 4096 (logical block size 4096);
  - the parent's GPT, read here (primary and backup, header and entry CRCs): disk GUID 7C8BE9EA-..., the entry named
    "userdata" with unique GUID 00000000-0000-0000-0000-000000000000, type 1B81E7E6-..., blocks 36683776..61853434, its
    entry number = the kernel's partition number; the neighbours fedora 3953388 + 32730388 and super 385772 + 3567616
    (the read-only inventory build/runs/s8/20261113-181634-bliss-inventory);
  - not in use: not in /proc/self/mountinfo, no holders (dm, md), not swap; opened O_EXCL (EBUSY if claimed);
  - the device's size by lseek = the partition's;
  - the manifest (the stream's first part): its SHA-256 = --manifest-sha256 (the number on W1-SHEET.md, which the owner
    confirmed); userdata's identity in it = the above; every range 4096-aligned, whole blocks, inside the partition,
    in order, not overlapping; the count and total = its "write" record.
Then (write): each range from the stream, in the manifest's order (the inner GPT first, so the BlissROM entry closes
even if the write stops), written with O_DIRECT at its offset in the partition; the stream's SHA-256 of each range is
compared at its end (a mismatch stops the write there); fsync and BLKFLSBUF; then every range read back with O_DIRECT
and its SHA-256 compared with the manifest's; LUN 0's own GPT blocks (0..5 and the backup's) hashed before and after
(unchanged); userdata's block 1 = "EFI PART" (U-Boot's gate 0013 closes). A per-range report and one verdict line.
--dry-run: every check above, the stream consumed and its ranges' SHA-256 checked (the transport), the CURRENT
content of every range read (O_DIRECT) and hashed; nothing is opened for writing.

--test-root DIR (the PC proof only, w1-test.sh): every system path (/dev, /sys, /proc) is read under DIR, whose
"devices" must be regular files; a block or character device under it is refused, so this mode cannot reach a disk.
Exit: 0 pass, 1 failed after the write began, 2 refused before any write, 3 usage.
"""
import argparse
import hashlib
import json
import mmap
import os
import re
import stat
import struct
import sys
import time
import uuid
import zlib

BLOCK = 4096
PART_NAME = 'userdata'
PART_GUID = '00000000-0000-0000-0000-000000000000'
PART_TYPE = '1B81E7E6-F50D-419B-A739-2AEEF8DA3335'
PART_FIRST = 36683776
PART_BLOCKS = 25169659
DISK_BLOCKS = 61853696
DISK_GUID = '00000000-0000-0000-0000-000000000000'
NEIGHBOURS = {'fedora': (3953388, 32730388), 'super': (385772, 3567616)}
LABEL = '/dev/disk/by-partlabel/userdata'
MAGIC = b'ICELAND-W1-STRM1'
END = b'ICELAND-W1-END\0\0'
CHUNK = 4 << 20
BLKFLSBUF = 0x1261


class Refuse(Exception):
    """A check failed before any write: nothing was written."""


class Failed(Exception):
    """Something failed after the write began."""


def say(*a):
    print(*a, flush=True)


# ------------------------------------------------------------------------------------------------------- the stream
def emit(folder):
    """PC side: DIR/userdata.json, then each range's bytes from its source, then the end mark and their SHA-256."""
    raw = open(os.path.join(folder, 'userdata.json'), 'rb').read()
    m = json.loads(raw)
    out = sys.stdout.buffer
    out.write(MAGIC + struct.pack('<Q', len(raw)) + raw)
    total = hashlib.sha256()
    for r in m['ranges']:
        src = r['source']['file']
        path = src if os.path.isabs(src) else os.path.join(folder, src)
        with open(path, 'rb') as f:
            f.seek(r['source']['offset'])
            left = r['bytes']
            while left:
                data = f.read(min(CHUNK, left))
                if not data:
                    raise SystemExit(f'emit: {path} is short for {r["name"]}')
                total.update(data)
                out.write(data)
                left -= len(data)
    out.write(END + total.digest())
    out.flush()
    return 0


class Stream:
    def __init__(self, f):
        self.f = f

    def into(self, view):
        got = 0
        while got < len(view):
            n = self.f.readinto(view[got:])
            if not n:
                raise Failed(f'the stream ended early ({got} of {len(view)} bytes of a piece)')
            got += n

    def read(self, n):
        b = bytearray(n)
        self.into(memoryview(b))
        return bytes(b)


# ---------------------------------------------------------------------------------------------------------- checks
class Env:
    """System paths, or the same paths under --test-root."""

    def __init__(self, root):
        self.root = os.path.realpath(root) if root else ''

    def p(self, path):
        return self.root + path if self.root else path

    def device(self, path, what):
        """A /dev node: a block device (or, under --test-root, a regular file inside the root)."""
        real = os.path.realpath(path)
        st = os.stat(real)
        if self.root:
            if not real.startswith(self.root + '/dev/'):
                raise Refuse(f'{what}: {real} lies outside the test root')
            if stat.S_ISBLK(st.st_mode) or stat.S_ISCHR(st.st_mode):
                raise Refuse(f'{what}: {real} is a device: --test-root never touches one')
            if not stat.S_ISREG(st.st_mode):
                raise Refuse(f'{what}: {real} is not a regular file')
        else:
            if not real.startswith('/dev/') or not stat.S_ISBLK(st.st_mode):
                raise Refuse(f'{what}: {real} is not a block device')
        return real, st


def sysread(path):
    with open(path) as f:
        return f.read().strip()


def odirect(env):
    return os.O_DIRECT if hasattr(os, 'O_DIRECT') else 0


def pread_exact(fd, view, offset):
    got = 0
    while got < len(view):
        n = os.preadv(fd, [view[got:]], offset + got)
        if n <= 0:
            raise OSError(f'short read at {offset + got}')
        got += n


def parse_gpt(block1, entries):
    if block1[:8] != b'EFI PART':
        raise Refuse('LUN 0: no GPT header')
    (_, _, size, crc, _, my, alt, fu, lu, disk, elba, n, esz, ecrc) = struct.unpack_from('<8sIIIIQQQQ16sQIII', block1)
    h = bytearray(block1[:size])
    struct.pack_into('<I', h, 16, 0)
    if zlib.crc32(h) & 0xffffffff != crc:
        raise Refuse('LUN 0: GPT header CRC')
    table = entries[:n * esz]
    if esz != 128 or len(table) != n * esz or zlib.crc32(table) & 0xffffffff != ecrc:
        raise Refuse('LUN 0: GPT entry CRC or geometry')
    ents = []
    for i in range(n):
        t, u, f, l, a, nm = struct.unpack_from('<16s16sQQQ72s', table, i * esz)
        if t != bytes(16):
            ents.append({'number': i + 1, 'type': str(uuid.UUID(bytes_le=t)).upper(),
                         'guid': str(uuid.UUID(bytes_le=u)).upper(), 'first': f, 'last': l,
                         'name': nm.decode('utf-16-le').rstrip('\0')})
    return {'my': my, 'alt': alt, 'first_usable': fu, 'last_usable': lu, 'disk': str(uuid.UUID(bytes_le=disk)).upper(),
            'entries_lba': elba, 'n': n, 'ecrc': ecrc}, ents


def identify(env):
    """Every check of the target; returns its facts. Raises Refuse."""
    facts = {}
    label = env.p(LABEL)
    if not os.path.islink(label):
        raise Refuse(f'{LABEL} is not there (a udev symlink)')
    part, pst = env.device(label, LABEL)
    name = os.path.basename(part)
    facts['part'] = part
    sys_part = env.p('/sys/class/block/' + name)
    if not os.path.exists(os.path.join(sys_part, 'partition')):
        raise Refuse(f'{name}: sysfs says it is not a partition')
    parent = os.path.basename(os.path.dirname(os.path.realpath(sys_part)))
    sys_parent = env.p('/sys/class/block/' + parent)
    facts['parent'] = parent
    uevent = dict(l.split('=', 1) for l in sysread(os.path.join(sys_part, 'uevent')).splitlines() if '=' in l)
    if uevent.get('PARTNAME') != PART_NAME:
        raise Refuse(f'{name}: PARTNAME {uevent.get("PARTNAME")!r}, not {PART_NAME!r}')
    named = []
    for e in sorted(os.listdir(env.p('/sys/class/block'))):
        try:
            if f'PARTNAME={PART_NAME}' in sysread(env.p(f'/sys/class/block/{e}/uevent')).splitlines():
                named.append(e)
        except OSError:
            pass
    if named != [name]:
        raise Refuse(f'partitions named {PART_NAME!r}: {named} (exactly one, {name}, is required)')
    number = int(sysread(os.path.join(sys_part, 'partition')))
    start, size = int(sysread(os.path.join(sys_part, 'start'))), int(sysread(os.path.join(sys_part, 'size')))
    lbs = int(sysread(os.path.join(sys_parent, 'queue/logical_block_size')))
    dsize = int(sysread(os.path.join(sys_parent, 'size')))
    facts.update(number=number, start=start, size=size, lbs=lbs, dsize=dsize)
    if lbs != BLOCK:
        raise Refuse(f'{parent}: logical block size {lbs}, not {BLOCK}')
    if dsize != DISK_BLOCKS * 8:
        raise Refuse(f'{parent}: {dsize} x 512 B, not {DISK_BLOCKS} x {BLOCK} B')
    if start != PART_FIRST * 8 or size != PART_BLOCKS * 8:
        raise Refuse(f'{name}: at {start // 8} + {size // 8} blocks, not {PART_FIRST} + {PART_BLOCKS}')
    pdev, ddev = sysread(os.path.join(sys_part, 'dev')), sysread(os.path.join(sys_parent, 'dev'))
    facts.update(pdev=pdev, ddev=ddev)
    disk, dst = env.device(env.p('/dev/' + parent), 'the parent disk')
    if not env.root:
        if f'{os.major(pst.st_rdev)}:{os.minor(pst.st_rdev)}' != pdev or \
                f'{os.major(dst.st_rdev)}:{os.minor(dst.st_rdev)}' != ddev:
            raise Refuse('the /dev nodes are not the devices sysfs names')
    facts['disk'] = disk
    byuuid = env.p('/dev/disk/by-partuuid/' + PART_GUID.lower())
    if not os.path.exists(byuuid) or os.path.realpath(byuuid) != part:
        raise Refuse(f'/dev/disk/by-partuuid/{PART_GUID.lower()} is not {part}')
    # the parent's GPT, read here
    fd = os.open(disk, os.O_RDONLY | odirect(env))
    try:
        buf = mmap.mmap(-1, 64 * BLOCK)
        view = memoryview(buf)
        pread_exact(fd, view[:6 * BLOCK], 0)
        head = bytes(view[:6 * BLOCK])
        hdr, ents = parse_gpt(head[BLOCK:2 * BLOCK], head[2 * BLOCK:6 * BLOCK])
        if hdr['my'] != 1 or hdr['alt'] != DISK_BLOCKS - 1 or hdr['entries_lba'] != 2:
            raise Refuse(f'LUN 0: primary GPT at {hdr["my"]}, backup at {hdr["alt"]}, entries at {hdr["entries_lba"]}')
        pread_exact(fd, view[:5 * BLOCK], (DISK_BLOCKS - 5) * BLOCK)
        tail = bytes(view[:5 * BLOCK])
        # the backup's entries where its header puts them, inside the last 5 blocks (right below it, or 4 below)
        belba = struct.unpack_from('<Q', tail, 4 * BLOCK + 72)[0]
        if not DISK_BLOCKS - 5 <= belba < DISK_BLOCKS - 1:
            raise Refuse(f'LUN 0: the backup GPT\'s entries at {belba}, not in the last 5 blocks')
        bhdr, bents = parse_gpt(tail[4 * BLOCK:], tail[(belba - (DISK_BLOCKS - 5)) * BLOCK:4 * BLOCK])
        if bhdr['my'] != DISK_BLOCKS - 1 or bhdr['alt'] != 1 or bhdr['ecrc'] != hdr['ecrc'] or bents != ents:
            raise Refuse('LUN 0: the backup GPT does not match the primary')
        if hdr['disk'] != DISK_GUID:
            raise Refuse(f'LUN 0: disk GUID {hdr["disk"]}, not {DISK_GUID}')
        by = {}
        for e in ents:
            by.setdefault(e['name'], []).append(e)
        u = by.get(PART_NAME, [])
        if len(u) != 1:
            raise Refuse(f'LUN 0 GPT: {len(u)} entries named {PART_NAME}')
        u = u[0]
        if (u['guid'], u['type'], u['first'], u['last'], u['number']) != \
                (PART_GUID, PART_TYPE, PART_FIRST, PART_FIRST + PART_BLOCKS - 1, number):
            raise Refuse(f'LUN 0 GPT: userdata is {u}, not GUID {PART_GUID}, type {PART_TYPE}, '
                         f'{PART_FIRST}..{PART_FIRST + PART_BLOCKS - 1}, entry {number}')
        for n, (first, blocks) in NEIGHBOURS.items():
            e = by.get(n, [])
            if len(e) != 1 or (e[0]['first'], e[0]['last']) != (first, first + blocks - 1):
                raise Refuse(f'LUN 0 GPT: {n} is {e}, not {first} + {blocks}')
        facts['gpt_sha'] = hashlib.sha256(head + tail).hexdigest()
        facts['gpt_entries'] = len(ents)
    finally:
        os.close(fd)
    # not in use
    for line in open(env.p('/proc/self/mountinfo')):
        f = line.split()
        if len(f) > 4 and f[2] in (pdev, ddev):
            raise Refuse(f'{name} or {parent} is mounted: {f[4]}')
    holders = os.path.join(sys_part, 'holders')
    if os.path.isdir(holders) and os.listdir(holders):
        raise Refuse(f'{name} has holders: {os.listdir(holders)}')
    swaps = env.p('/proc/swaps')
    if os.path.exists(swaps) and any(l.split()[0] in (part, '/dev/' + name) for l in open(swaps).readlines()[1:] if l.split()):
        raise Refuse(f'{name} is swap')
    return facts


def check_manifest(raw, want):
    got = hashlib.sha256(raw).hexdigest()
    if got != want.lower():
        raise Refuse(f'the manifest is {got}, not the confirmed {want.lower()}')
    m = json.loads(raw)
    u = m['userdata']
    if (u['guid'], u['first_lba'], u['blocks'], u['block_bytes']) != (PART_GUID, PART_FIRST, PART_BLOCKS, BLOCK) or \
            m['image']['bytes'] != PART_BLOCKS * BLOCK:
        raise Refuse(f'the manifest is for another partition: {u}')
    rs = m['ranges']
    end = 0
    for r in rs:
        if not (isinstance(r['offset'], int) and isinstance(r['bytes'], int) and re.fullmatch('[0-9a-f]{64}', r['sha256'])):
            raise Refuse(f'range {r.get("name")}: malformed')
        if r['offset'] % BLOCK or r['bytes'] % BLOCK or r['bytes'] <= 0:
            raise Refuse(f'range {r["name"]}: not whole {BLOCK}-byte blocks')
        if r['offset'] < end:
            raise Refuse(f'range {r["name"]}: out of order or overlapping')
        if r['offset'] + r['bytes'] > PART_BLOCKS * BLOCK:
            raise Refuse(f'range {r["name"]}: outside the partition')
        end = r['offset'] + r['bytes']
    if len(rs) != m['write']['ranges'] or sum(r['bytes'] for r in rs) != m['write']['bytes'] or not rs:
        raise Refuse('the ranges do not add up to the manifest\'s "write" record')
    if rs[0]['offset'] != 0 or rs[0]['name'] != 'gpt':
        raise Refuse('the first range is not the inner GPT at 0')
    return m, got


def lba(off):
    return PART_FIRST + off // BLOCK


def hash_range(fd, view, offset, nbytes):
    h = hashlib.sha256()
    left, at = nbytes, offset
    while left:
        n = min(CHUNK, left)
        pread_exact(fd, view[:n], at)
        h.update(view[:n])
        at += n
        left -= n
    return h.hexdigest()


def gpt_now(disk):
    fd = os.open(disk, os.O_RDONLY | os.O_DIRECT)
    try:
        buf = mmap.mmap(-1, 11 * BLOCK)
        view = memoryview(buf)
        pread_exact(fd, view[:6 * BLOCK], 0)
        pread_exact(fd, view[6 * BLOCK:11 * BLOCK], (DISK_BLOCKS - 5) * BLOCK)
        return hashlib.sha256(view[:11 * BLOCK]).hexdigest()
    finally:
        os.close(fd)


# ----------------------------------------------------------------------------------------------------------- write
def write(a):
    env = Env(a.test_root)
    mode = 'DRY RUN' if a.dry_run else 'WRITE'
    say(f'W1 {mode}: {time.strftime("%Y-%m-%d %H:%M:%S %Z")}, {os.uname().release}'
        f'{", test root " + env.root if env.root else ""}')
    try:
        facts = identify(env)
        say(f'W1 target: {LABEL} -> {facts["part"]} (dev {facts["pdev"]}, partition {facts["number"]} of '
            f'{facts["parent"]}); start {facts["start"] // 8}, {facts["size"] // 8} blocks of {facts["lbs"]} B; disk '
            f'{facts["dsize"] // 8} blocks; GUID {PART_GUID} (GPT and by-partuuid); neighbours fedora, super as the '
            f'inventory; not mounted, no holders, not swap')
        say(f'W1 LUN 0 GPT: {facts["gpt_entries"]} entries, disk {DISK_GUID}; blocks 0..5 + the last 5: sha256 '
            f'{facts["gpt_sha"]}')
        stream = None
        if a.no_stream:
            if not a.dry_run or not a.manifest:
                raise Refuse('--no-stream is only for --dry-run, with --manifest')
            raw = open(a.manifest, 'rb').read()
        else:
            stream = Stream(sys.stdin.buffer)
            if stream.read(16) != MAGIC:
                raise Refuse('the stream does not start with the W1 mark')
            (n,) = struct.unpack('<Q', stream.read(8))
            if n > 1 << 20:
                raise Refuse('the manifest is implausibly large')
            raw = stream.read(n)
        m, msha = check_manifest(raw, a.manifest_sha256)
        rs = m['ranges']
        say(f'W1 manifest: sha256 {msha} (confirmed); {len(rs)} ranges, {m["write"]["bytes"]} bytes; userdata '
            f'{PART_GUID} {PART_FIRST} + {PART_BLOCKS}')
        flags = os.O_RDONLY if a.dry_run else os.O_RDWR | (0 if env.root else os.O_EXCL)
        fd = os.open(facts['part'], flags | odirect(env))
    except Refuse as e:
        say(f'W1 REFUSED: {e}. Nothing was written.')
        return 2
    try:
        if os.lseek(fd, 0, os.SEEK_END) != PART_BLOCKS * BLOCK:
            say(f'W1 REFUSED: the device is {os.lseek(fd, 0, os.SEEK_END)} bytes, not {PART_BLOCKS * BLOCK}. '
                'Nothing was written.')
            return 2
        buf = mmap.mmap(-1, CHUNK)
        view = memoryview(buf)
        rows, total = [], hashlib.sha256()
        t0 = time.time()
        if a.dry_run:
            for i, r in enumerate(rs, 1):
                now = hash_range(fd, view, r['offset'], r['bytes'])
                rows.append([i, r, now, None])
        written, stopped = 0, None
        if stream is not None:
            try:
                for i, r in enumerate(rs, 1):
                    h, left, at, t1 = hashlib.sha256(), r['bytes'], r['offset'], time.time()
                    if not a.dry_run:
                        rows.append([i, r, None, False])        # (in the report even if the stream ends inside it)
                    while left:
                        n = min(CHUNK, left)
                        stream.into(view[:n])
                        h.update(view[:n])
                        total.update(view[:n])
                        if not a.dry_run:
                            done = 0
                            while done < n:
                                done += os.pwrite(fd, view[done:n], at + done)
                            written += n
                        at += n
                        left -= n
                    ok = h.hexdigest() == r['sha256']
                    rows[i - 1][3] = ok
                    say(f'W1 {"checked" if a.dry_run else "wrote"} range {i}/{len(rs)} {r["name"]}: {r["bytes"]} B in '
                        f'{time.time() - t1:.1f} s, stream {"ok" if ok else "MISMATCH"}')
                    if not ok:
                        stopped = (f'range {i} {r["name"]}: the stream\'s bytes are not the manifest\'s (sha256 '
                                   f'{h.hexdigest()}): stopped there')
                        break
                if stopped is None:
                    tail = stream.read(16 + 32)
                    if tail[:16] != END or tail[16:] != total.digest():
                        stopped = 'the stream\'s end mark or its total SHA-256 is wrong'
                    elif sys.stdin.buffer.read(1):
                        stopped = 'bytes after the stream\'s end'
                    else:
                        say(f'W1 stream: all {len(rs)} ranges, sha256 of the whole stream {total.hexdigest()}')
            except Failed as ex:
                stopped = str(ex)
        if not a.dry_run:
            os.fsync(fd)
            if not env.root:
                import fcntl
                fcntl.ioctl(fd, BLKFLSBUF, 0)
            say(f'W1 written: {written} bytes in {time.time() - t0:.1f} s, fsync done{"; STOPPED: " + stopped if stopped else ""}')
            rfd = os.open(facts['part'], os.O_RDONLY | odirect(env))
            try:
                for row in rows:
                    row[2] = hash_range(rfd, view, row[1]['offset'], row[1]['bytes'])
                pread_exact(rfd, view[:2 * BLOCK], 0)
                gate = bytes(view[BLOCK:BLOCK + 8])
            finally:
                os.close(rfd)
        else:
            pread_exact(fd, view[:2 * BLOCK], 0)
            gate = bytes(view[BLOCK:BLOCK + 8])
    finally:
        os.close(fd)
    gpt_after = gpt_now(facts['disk'])
    bad = 0
    for i, r, back, ok in rows:
        first = lba(r['offset'])
        blocks = r['bytes'] // BLOCK
        col = (f'W1 range {i:2}/{len(rs)} {r["name"]:26} LUN 0 {first}..{first + blocks - 1} ({blocks} blocks, '
               f'{r["bytes"]} B) manifest {r["sha256"][:16]}')
        if a.dry_run:
            st = '-' if ok is None else 'ok' if ok else 'MISMATCH'
            col += f' | stream {st} | now {back[:16]} ({"already the image" if back == r["sha256"] else "differs"})'
            bad += ok is False
        else:
            eq = back == r['sha256']
            col += f' | stream {"ok" if ok else "MISMATCH"} | read-back {back[:16]} {"EQUAL" if eq else "DIFFERS"}'
            bad += (not ok) + (not eq)
        say(col)
    gpt_same = gpt_after == facts['gpt_sha']
    say(f'W1 LUN 0 GPT after: sha256 {gpt_after} ({"unchanged" if gpt_same else "CHANGED"})')
    say(f'W1 userdata block 1: {gate!r} ({"EFI PART: U-Boot gate 0013 closes" if gate == b"EFI PART" else "no GPT header: gate 0013 stays open"})')
    if a.dry_run:
        verdict = not bad and stopped is None and gpt_same and (stream is not None or a.no_stream)
        say(f'W1 DRY RUN: {"PASS" if verdict else "FAIL"}: every check passed; '
            f'{"stream " + ("ok" if stopped is None else "FAILED: " + stopped) if stream is not None else "no stream"}; '
            f'{len(rows)} ranges read as they are now; nothing was written')
        return 0 if verdict else 1
    verdict = not bad and stopped is None and len(rows) == len(rs) and gpt_same and gate == b'EFI PART'
    say(f'W1 VERDICT: {"PASS" if verdict else "FAIL"}: {sum(1 for row in rows if row[2] == row[1]["sha256"])} of '
        f'{len(rs)} ranges written and read back equal, {written} bytes; LUN 0 GPT {"unchanged" if gpt_same else "CHANGED"}'
        f'{"; " + stopped if stopped else ""}')
    return 0 if verdict else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    e = sub.add_parser('emit')
    e.add_argument('dir')
    w = sub.add_parser('write')
    w.add_argument('--manifest-sha256', required=True)
    w.add_argument('--dry-run', action='store_true')
    w.add_argument('--no-stream', action='store_true')
    w.add_argument('--manifest')
    w.add_argument('--test-root')
    a = ap.parse_args()
    if a.cmd == 'emit':
        try:
            return emit(a.dir)
        except BrokenPipeError:
            # the writer stopped reading (it refused, or stopped at a bad range): its report says why
            os.dup2(os.open(os.devnull, os.O_WRONLY), sys.stdout.fileno())
            print('w1-write.py emit: the writer stopped reading', file=sys.stderr)
            return 1
    if not re.fullmatch('[0-9a-fA-F]{64}', a.manifest_sha256):
        print('--manifest-sha256: 64 hex digits', file=sys.stderr)
        return 3
    try:
        return write(a)
    except Failed as ex:
        say(f'W1 FAILED: {ex}')
        return 1


if __name__ == '__main__':
    sys.exit(main())
