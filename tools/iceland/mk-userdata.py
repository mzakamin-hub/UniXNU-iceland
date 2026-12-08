#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The macOS image of iceland's `userdata` partition (plan S8, MACOS-REPLACES-BLISSROM.md section 3, deviation D-S8a).

  mk-userdata.py build --out DIR --payload-volume FAT [options]   make DIR/userdata.img and DIR/userdata.json
  mk-userdata.py check DIR                                        re-check an image against its manifest

The image is exactly as large as the partition (25,169,659 blocks of 4096 bytes on LUN 0 from block 36,683,776,
GUID 00000000-0000-0000-0000-000000000000) and sparse: it holds only our own regions. The OS and SystemOS windows are
not copied into it; the manifest names their source files, so the writer (W1) and the QEMU disk read them from there.

Layout (blocks of 4096 bytes; every region starts on a MiB):
  0..5              the inner GPT (D-S8a): protective MBR, the header at block 1 (byte 4096: the "EFI PART" that closes
                    U-Boot's gate 0013, boot_menu.c qcom_userdata_check), 128 entries of 128 bytes; the backup GPT in the
                    last 5 blocks
  macos-boot        512 MiB FAT32 with 4096-byte sectors: the payload volume's tree (EFI/UniXNU: UniXNU.efi, unixnu.toml,
                    Payloads/DarwinBoot.efi, the kernel collection, ADT, trust cache, seed, add-on), the header-only root
                    policies as Payloads/kernel.macho.vroot (--pack-policies), and /previous (the payload before, empty
                    in a first image). piano's ESP on UFS
  os-a, systemos-a  the macOS 27.3 OS and SystemOS disk images, byte for byte (source files, not copies)
  vroot-a           block 0: a SHNGROOT version 2 manifest (sheng's root manifest, UniXNU scripts/unixnu/userdata.py:
                    "SHNGROOT", u32 version, u32 count, u64 image bytes, 128-byte entries {name[32], u64 offset, u64 size,
                    u32 block size, u32 flags, sha256[32], 40 reserved}, the SHA-256 of bytes 0..4063 at 4064), naming the
                    OS and SystemOS windows (offsets in userdata, block 512, flags 1) and the objects OS.vroot and
                    SystemOS.vroot (the hash tables of the header-only policies, block 4096, flags 3); the tables follow,
                    each on a MiB
  os-b, systemos-b  reserved for the next macOS update: not written
  data              the Data store window (RamBlock PersistOverlay.h): block 0 the SHNGDATA version 1 header for this seed
                    (page count, the seed identity of SeedDisk.h: the plain SHA-256 of a disk of at most 2 GiB, generation 1,
                    CRC-32), blocks 1..B the presence bitmap, all zero; the pages are not written (their bits are clear).
                    data-store-lba = the window's first block on LUN 0 (piano's binding by LBA)
  log               1 GiB, last: sheng's log reserve. Its last 32 MiB are the log window (BootLog.c layout) with an
                    SHLOG001 version 5 header in block 0 (no rounds, nothing exported); the export region is the 256 MiB
                    below the window

The manifest lists every range the writer must write ("ranges"): offset and size in the partition, SHA-256, and where
its bytes come from (userdata.img itself, or a source image). check re-reads all of them, the GPT (header and entry
CRCs, the backup, the identity of userdata) and the bounds, and that block 1 holds the GPT header.
"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib
from pathlib import Path

BLOCK = 4096
MIB = 1 << 20
MIB_BLOCKS = MIB // BLOCK
CHUNK = 8 * MIB

# userdata on LUN 0, from the read-only inventory build/runs/s8/20261113-181634-bliss-inventory (W1 re-reads it)
USERDATA = {'name': 'userdata', 'guid': '00000000-0000-0000-0000-000000000000', 'lun': 0,
            'first_lba': 36683776, 'blocks': 25169659}

GPT_ENTRIES = 128
GPT_ENTRY_BYTES = 128
GPT_ENTRY_BLOCKS = GPT_ENTRIES * GPT_ENTRY_BYTES // BLOCK          # 4
NS = uuid.uuid5(uuid.NAMESPACE_URL, 'https://github.com/iceland-macos/userdata')


def tguid(name):
    return str(uuid.uuid5(NS, 'type/' + name)).upper()


TYPES = {
    'esp': 'C12A7328-F81F-11D2-BA4B-00A0C93EC93B',        # EFI system partition (macos-boot)
    'apfs': '7C3457EF-0000-11AA-AA11-00306543ECAC',       # Apple APFS container (os-a, systemos-a)
    'reserved': tguid('reserved'),                        # os-b, systemos-b until an update fills them
    'vroot': tguid('vroot'),
    'data': tguid('data-store'),
    'log': tguid('log'),
}

DEFAULTS = {
    'os': '~/ipsw/macos-27.3-26C5035r/images/141-22233-021.dmg',
    'systemos': '~/ipsw/macos-27.3-26C5035r/images/141-22145-021.dmg',
    'os_policy': '${ICELAND_ROOT}/build/verified-root/OS/manifest.bin',
    'systemos_policy': '${ICELAND_ROOT}/build/verified-root/SystemOS/manifest.bin',
    'seed_raw': '${ICELAND_ROOT}/build/data-seed/fixed-run1/data-seed.img',
}

VR_HEADER = 160
VR_SIG = 384
LOG_WINDOW_BLOCKS = 8192           # 32 MiB (BootLog.c: the last 32 MiB of the reserve)
LOG_EXPORT_BLOCKS = 65536          # 256 MiB below the window


class Fail(Exception):
    pass


def sha256_file(path, offset=0, size=None):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        f.seek(offset)
        left = os.path.getsize(path) - offset if size is None else size
        while left:
            data = f.read(min(CHUNK, left))
            if not data:
                raise Fail(f'{path}: short read at {offset + (size or 0) - left}')
            h.update(data)
            left -= len(data)
    return h.hexdigest()


def up(value, unit):
    return (value + unit - 1) // unit * unit


# ---------------------------------------------------------------------------------------------------------- the layout
# app-a (APP1, install-7.4): the App cryptex (Cryptex1,AppOS: Safari) window, UniXNU's third userdata window. It is carved
# from the END of os-b (reserved, 14 GiB; the OS image is 13.5 GiB), so every other partition keeps its first block and
# size, and it is the NINTH GPT entry, so entries 0..7 keep their slots (only os-b's last LBA changes).
APP_PART_BYTES = 128 * MIB


def layout_app(parts):
    """`parts` with app-a carved from the end of os-b (appended last: the ninth GPT entry)."""
    osb = next(p for p in parts if p[0] == 'os-b')
    blocks = APP_PART_BYTES // BLOCK
    osb[3] -= blocks
    parts.append(['app-a', 'apfs', osb[2] + osb[3], blocks])
    return parts


def layout(os_bytes, systemos_bytes, total_blocks):
    """The partitions in order, MiB aligned: (name, type, first block, blocks)."""
    first_usable = 2 + GPT_ENTRY_BLOCKS
    last_usable = total_blocks - 2 - GPT_ENTRY_BLOCKS       # backup entries, then the backup header in the last block
    parts, cursor = [], MIB_BLOCKS
    for name, kind, size in (('macos-boot', 'esp', 512 * MIB), ('os-a', 'apfs', up(os_bytes, MIB)),
                             ('systemos-a', 'apfs', up(systemos_bytes, MIB)), ('vroot-a', 'vroot', 256 * MIB),
                             ('os-b', 'reserved', 14 << 30), ('systemos-b', 'reserved', 3 << 30)):
        parts.append([name, kind, cursor, size // BLOCK])
        cursor += size // BLOCK
    log_end = (last_usable + 1) // MIB_BLOCKS * MIB_BLOCKS
    log_first = log_end - (1 << 30) // BLOCK
    if log_first <= cursor:
        raise Fail('no room for the data region')
    parts.append(['data', 'data', cursor, log_first - cursor])
    parts.append(['log', 'log', log_first, log_end - log_first])
    assert parts[0][2] >= first_usable and log_end - 1 <= last_usable
    return parts, first_usable, last_usable


def part_guid(name):
    return str(uuid.uuid5(NS, f'{USERDATA["guid"]}/{name}')).upper()


# ------------------------------------------------------------------------------------------------------------- the GPT
def gpt_blocks(parts, total_blocks, first_usable, last_usable):
    disk = uuid.uuid5(NS, f'{USERDATA["guid"]}/disk')
    entries = bytearray(GPT_ENTRIES * GPT_ENTRY_BYTES)
    for i, (name, kind, first, blocks) in enumerate(parts):
        struct.pack_into('<16s16sQQQ72s', entries, i * GPT_ENTRY_BYTES, uuid.UUID(TYPES[kind]).bytes_le,
                         uuid.UUID(part_guid(name)).bytes_le, first, first + blocks - 1, 0,
                         name.encode('utf-16-le').ljust(72, b'\0'))
    entries_crc = zlib.crc32(entries) & 0xffffffff

    def header(my, alternate, entries_lba):
        h = bytearray(BLOCK)
        struct.pack_into('<8sIIIIQQQQ16sQIII', h, 0, b'EFI PART', 0x00010000, 92, 0, 0, my, alternate,
                         first_usable, last_usable, disk.bytes_le, entries_lba, GPT_ENTRIES, GPT_ENTRY_BYTES, entries_crc)
        struct.pack_into('<I', h, 16, zlib.crc32(bytes(h[:92])) & 0xffffffff)
        return bytes(h)

    last = total_blocks - 1
    mbr = bytearray(BLOCK)
    struct.pack_into('<B3sB3sII', mbr, 446, 0, b'\x00\x02\x00', 0xEE, b'\xff\xff\xff', 1, min(last, 0xffffffff))
    mbr[510:512] = b'\x55\xaa'
    primary = bytes(mbr) + header(1, last, 2) + bytes(entries)
    backup = bytes(entries) + header(last, 1, last - GPT_ENTRY_BLOCKS)
    return primary, backup, str(disk).upper(), entries_crc


def parse_gpt(block1, entries_bytes):
    """(header fields, entries) of a GPT header block and its entry array; Fail on any inconsistency."""
    if block1[:8] != b'EFI PART':
        raise Fail('no "EFI PART" signature')
    (sig, rev, size, crc, _, my, alt, fu, lu, disk, elba, n, esz, ecrc) = struct.unpack_from('<8sIIIIQQQQ16sQIII', block1)
    h = bytearray(block1[:size])
    struct.pack_into('<I', h, 16, 0)
    if zlib.crc32(h) & 0xffffffff != crc:
        raise Fail('GPT header CRC')
    if n != GPT_ENTRIES or esz != GPT_ENTRY_BYTES or len(entries_bytes) != n * esz:
        raise Fail('GPT entry geometry')
    if zlib.crc32(entries_bytes) & 0xffffffff != ecrc:
        raise Fail('GPT entries CRC')
    ents = []
    for i in range(n):
        t, u, f, l, a, nm = struct.unpack_from('<16s16sQQQ72s', entries_bytes, i * esz)
        if t == bytes(16):
            continue
        ents.append({'type': str(uuid.UUID(bytes_le=t)).upper(), 'guid': str(uuid.UUID(bytes_le=u)).upper(),
                     'first': f, 'last': l, 'name': nm.decode('utf-16-le').rstrip('\0')})
    return {'my_lba': my, 'alternate_lba': alt, 'first_usable': fu, 'last_usable': lu,
            'disk_guid': str(uuid.UUID(bytes_le=disk)).upper(), 'entries_lba': elba, 'entries_crc': ecrc}, ents


# ----------------------------------------------------------------------------------------------------------- the FAT
def make_macos_boot(work, payload_volume, header_only, blocks):
    """A FAT32 of `blocks` 4096-byte sectors with the payload volume's tree; returns (image path, listing)."""
    env = dict(os.environ, MTOOLS_SKIP_CHECK='1', TZ='UTC', SOURCE_DATE_EPOCH='315532800')
    tree = work / 'tree'
    tree.mkdir()
    subprocess.run(['mcopy', '-s', '-n', '-i', str(payload_volume), '::/EFI', str(tree)], check=True, env=env)
    if not (tree / 'EFI' / 'UniXNU' / 'UniXNU.efi').is_file():
        raise Fail(f'{payload_volume}: no EFI/UniXNU/UniXNU.efi: not a UniXNU payload volume')
    if header_only is not None:
        shutil.copyfile(header_only, tree / 'EFI' / 'UniXNU' / 'Payloads' / 'kernel.macho.vroot')
    (tree / 'previous').mkdir()
    (tree / 'previous' / 'README.TXT').write_text(
        'The payload before the one in EFI/UniXNU goes here when an update replaces it. A first image has none.\n')
    for p in sorted(tree.rglob('*')):
        os.utime(p, (315532800, 315532800))
    os.utime(tree, (315532800, 315532800))
    img = work / 'macos-boot.img'
    subprocess.run(['mformat', '-C', '-F', '-S', '5', '-T', str(blocks), '-c', '1', '-v', 'MACOSBOOT', '-N', '49434542',
                    '-i', str(img), '::'], check=True, env=env, capture_output=True)
    for e in sorted(tree.iterdir()):
        subprocess.run(['mcopy', '-s', '-Q', '-m', '-i', str(img), str(e), '::/'], check=True, env=env)
    listing = []
    for p in sorted(tree.rglob('*')):
        if p.is_file():
            listing.append({'path': '/' + str(p.relative_to(tree)), 'bytes': p.stat().st_size, 'sha256': sha256_file(p)})
    if img.stat().st_size != blocks * BLOCK:
        raise Fail(f'macos-boot image is {img.stat().st_size} bytes, not {blocks * BLOCK}')
    return img, listing


# ------------------------------------------------------------------------------------------------- the headers we write
def data_header(pages, seed_identity):
    h = bytearray(BLOCK)
    struct.pack_into('<8sIIQ32sI', h, 0, b'SHNGDATA', 1, 64, pages, bytes.fromhex(seed_identity), 1)
    struct.pack_into('<I', h, 60, zlib.crc32(bytes(h[:60])) & 0xffffffff)
    return bytes(h)


def log_header(first_lba_abs, window_blocks):
    # BootLog.c struct boot_log_header, version 5 (168 bytes with its tail padding): nothing written yet, state 0
    h = bytearray(BLOCK)
    slot_first, slot_blocks = 33, 16
    slot_count = (window_blocks - slot_first) // slot_blocks
    tag = b'iceland mk-userdata: empty'.ljust(32, b'\0')
    struct.pack_into('<8sIIQQ8I6I32s5I2I4I', h, 0, b'SHLOG001', 5, 168, 0, first_lba_abs,
                     window_blocks, 1, 32, 0, slot_first, slot_blocks, slot_count, 0,
                     0, 0, 0, 0, 0, 0, tag, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0)
    return bytes(h)


def shngroot(entries, image_bytes):
    h = bytearray(BLOCK)
    h[0:8] = b'SHNGROOT'
    struct.pack_into('<IIQ', h, 8, 2, len(entries), image_bytes)
    for i, (name, offset, size, block, flags, digest) in enumerate(entries):
        struct.pack_into('<32sQQII32s40s', h, 24 + 128 * i, name.encode(), offset, size, block, flags,
                         bytes.fromhex(digest), bytes(40))
    h[4064:4096] = hashlib.sha256(bytes(h[:4064])).digest()
    return bytes(h)


def header_only_bundle(policies):
    count = len(policies)
    cursor = 32 + count * 16
    table, body = b'', b''
    for env in policies:
        table += struct.pack('<QQ', cursor, len(env))
        body += env
        cursor += len(env)
    return b'VROOTB01' + struct.pack('<QQQ', 1, count, cursor) + table + body


def read_policy(path, image_path, image_bytes):
    data = Path(path).read_bytes()
    magic, ver, hdr, blk, _, ibytes, count = struct.unpack_from('<8s4IQQ', data, 0)
    uuid_b, isha, tsha, asha, gen = struct.unpack_from('<16s32s32s32sQ', data, 40)
    if magic != b'VROOT01\0' or hdr != VR_HEADER or blk != BLOCK or ibytes != image_bytes:
        raise Fail(f'{path}: not the VerifiedRoot envelope of a {image_bytes}-byte image')
    table = data[VR_HEADER + VR_SIG:]
    if len(table) != count * 32 or hashlib.sha256(table).digest() != tsha:
        raise Fail(f'{path}: the hash table does not match its signed digest')
    return {'path': str(path), 'envelope_sha256': hashlib.sha256(data).hexdigest(), 'header_only': data[:VR_HEADER + VR_SIG],
            'table': table, 'image_sha256': isha.hex(), 'volume_uuid': str(uuid.UUID(bytes=uuid_b)).upper(),
            'table_sha256': tsha.hex(), 'blocks': count, 'generation': gen}


# ------------------------------------------------------------------------------------------------------------- build
def build(a):
    total_blocks = USERDATA['blocks']
    out = Path(a.out)
    if out.exists() and any(out.iterdir()):
        raise Fail(f'{out} exists and is not empty')
    out.mkdir(parents=True, exist_ok=True)
    src = {k: Path(os.path.expanduser(getattr(a, k))).resolve() for k in DEFAULTS}
    for k, p in src.items():
        if not p.is_file():
            raise Fail(f'--{k.replace("_", "-")}: no {p}')
    payload = Path(a.payload_volume).resolve()
    os_bytes, sys_bytes = src['os'].stat().st_size, src['systemos'].stat().st_size
    if os_bytes % BLOCK or sys_bytes % BLOCK:
        raise Fail('the OS images are not whole 4096-byte blocks')
    print(f'mk-userdata: hashing the OS image ({os_bytes} B) and the SystemOS image ({sys_bytes} B)', flush=True)
    os_sha, sys_sha = sha256_file(src['os']), sha256_file(src['systemos'])
    pol = {'OS': read_policy(src['os_policy'], src['os'], os_bytes),
           'SystemOS': read_policy(src['systemos_policy'], src['systemos'], sys_bytes)}
    if pol['OS']['image_sha256'] != os_sha or pol['SystemOS']['image_sha256'] != sys_sha:
        raise Fail('an image does not match its signed policy (image SHA-256)')
    app = None
    if bool(a.app) != bool(a.app_policy):
        raise Fail('--app and --app-policy go together')
    if a.app:
        app_path = Path(os.path.expanduser(a.app)).resolve()
        if not app_path.is_file():
            raise Fail(f'--app: no {app_path}')
        app_bytes = app_path.stat().st_size
        if app_bytes % BLOCK or app_bytes > APP_PART_BYTES:
            raise Fail(f'the App image ({app_bytes} B) is not whole 4096-byte blocks or does not fit app-a')
        print(f'mk-userdata: hashing the App image ({app_bytes} B)', flush=True)
        app_sha = sha256_file(app_path)
        pol['App'] = read_policy(Path(os.path.expanduser(a.app_policy)).resolve(), app_path, app_bytes)
        if pol['App']['image_sha256'] != app_sha:
            raise Fail('the App image does not match its signed policy (image SHA-256)')
        app = {'path': app_path, 'bytes': app_bytes, 'sha256': app_sha}
    seed_bytes = src['seed_raw'].stat().st_size
    if seed_bytes % BLOCK or seed_bytes > 0x80000000:
        raise Fail('the seed identity here is the plain SHA-256 of a disk of at most 2 GiB (SeedDisk.h)')
    seed_id = sha256_file(src['seed_raw'])
    seed_pages = seed_bytes // BLOCK

    parts, first_usable, last_usable = layout(os_bytes, sys_bytes, total_blocks)
    if app:
        parts = layout_app(parts)
    P = {p[0]: {'name': p[0], 'type': TYPES[p[1]], 'kind': p[1], 'guid': part_guid(p[0]), 'first': p[2], 'blocks': p[3]}
         for p in parts}
    primary, backup, disk_guid, entries_crc = gpt_blocks(parts, total_blocks, first_usable, last_usable)

    img_path = out / 'userdata.img'
    ranges = []

    def put(f, name, offset, data):
        f.seek(offset)
        f.write(data)
        ranges.append({'name': name, 'offset': offset, 'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest(),
                       'source': {'file': 'userdata.img', 'offset': offset}})

    with tempfile.TemporaryDirectory(dir=out) as tmp, open(img_path, 'wb') as f:
        f.truncate(total_blocks * BLOCK)
        put(f, 'gpt', 0, primary)
        # macos-boot: the whole region is a range (zeros included: the FAT's free entries are zeros)
        bundle = header_only_bundle([pol[r]['header_only'] for r in pol])   # OS, SystemOS[, App]
        (out / 'root-policies-header-only.bin').write_bytes(bundle)
        mb = P['macos-boot']
        fat, listing = make_macos_boot(Path(tmp), payload, out / 'root-policies-header-only.bin' if a.pack_policies else None,
                                       mb['blocks'])
        h = hashlib.sha256()
        with open(fat, 'rb') as g:
            pos = mb['first'] * BLOCK
            while True:
                chunk = g.read(CHUNK)
                if not chunk:
                    break
                h.update(chunk)
                for i in range(0, len(chunk), BLOCK):       # keep the image sparse: zero blocks stay holes
                    piece = chunk[i:i + BLOCK]
                    if piece.count(0) != len(piece):
                        f.seek(pos + i)
                        f.write(piece)
                pos += len(chunk)
        ranges.append({'name': 'macos-boot', 'offset': mb['first'] * BLOCK, 'bytes': mb['blocks'] * BLOCK,
                       'sha256': h.hexdigest(), 'source': {'file': 'userdata.img', 'offset': mb['first'] * BLOCK}})
        # the windows: from their source images, not copied
        sources = [('os-a', src['os'], os_bytes, os_sha), ('systemos-a', src['systemos'], sys_bytes, sys_sha)]
        if app:
            sources.append(('app-a', app['path'], app['bytes'], app['sha256']))
        for name, path, nbytes, sha in sources:
            ranges.append({'name': name, 'offset': P[name]['first'] * BLOCK, 'bytes': nbytes, 'sha256': sha,
                           'source': {'file': str(path), 'offset': 0}})
        # vroot-a: the root manifest, then the two tables
        vr = P['vroot-a']
        base = vr['first'] * BLOCK
        cursor = MIB
        objects = []
        for role in pol:   # OS, SystemOS[, App]: App.vroot after SystemOS.vroot, the first two where they were
            t = pol[role]['table']
            put(f, f'vroot-a:{role}.vroot', base + cursor, t)
            objects.append((f'{role}.vroot', base + cursor, len(t), BLOCK, 3, hashlib.sha256(t).hexdigest()))
            cursor += up(len(t), MIB)
        if cursor > vr['blocks'] * BLOCK:
            raise Fail('the hash tables do not fit vroot-a')
        windows = [('OS', P['os-a']['first'] * BLOCK, os_bytes, 512, 1, os_sha),
                   ('SystemOS', P['systemos-a']['first'] * BLOCK, sys_bytes, 512, 1, sys_sha)]
        entries = windows + objects[:2]
        if app:   # appended: the first four entries are the ones every earlier image carries
            entries += [('App', P['app-a']['first'] * BLOCK, app['bytes'], 512, 1, app['sha256']), objects[2]]
        root_manifest = shngroot(entries, total_blocks * BLOCK)
        put(f, 'vroot-a:SHNGROOT', base, root_manifest)
        # data: the store header for this seed and an all-zero bitmap
        bitmap_blocks = (seed_pages + 8 * BLOCK - 1) // (8 * BLOCK)
        store_blocks = 1 + bitmap_blocks + seed_pages
        if store_blocks > P['data']['blocks']:
            raise Fail('the Data store window does not fit the data region')
        put(f, 'data:store-header+bitmap', P['data']['first'] * BLOCK,
            data_header(seed_pages, seed_id) + bytes(bitmap_blocks * BLOCK))
        # log: the window is the last 32 MiB of the reserve
        lg = P['log']
        win_first = lg['first'] + lg['blocks'] - LOG_WINDOW_BLOCKS
        put(f, 'log:header', win_first * BLOCK, log_header(USERDATA['first_lba'] + win_first, LOG_WINDOW_BLOCKS))
        put(f, 'gpt-backup', (total_blocks - 1 - GPT_ENTRY_BLOCKS) * BLOCK, backup)

    ranges.sort(key=lambda r: r['offset'])
    manifest = {
        'tool': 'base/tools/iceland/mk-userdata.py', 'format': 1,
        'plan': 'MACOS-REPLACES-BLISSROM.md section 3 (D-S8a); S8-1',
        'userdata': dict(USERDATA, block_bytes=BLOCK, bytes=total_blocks * BLOCK),
        'gpt': {'lba_bytes': BLOCK, 'disk_guid': disk_guid, 'entries': GPT_ENTRIES, 'entry_bytes': GPT_ENTRY_BYTES,
                'entries_crc32': f'{entries_crc:08x}', 'first_usable': first_usable, 'last_usable': last_usable,
                'header_lba': 1, 'backup_lba': total_blocks - 1, 'types': TYPES},
        'partitions': [dict(p, bytes=p['blocks'] * BLOCK, lun_first_lba=USERDATA['first_lba'] + p['first'])
                       for p in P.values()],
        'windows': {'OS': {'partition': 'os-a', 'image': str(src['os']), 'bytes': os_bytes, 'sha256': os_sha,
                           'volume_uuid': pol['OS']['volume_uuid']},
                    'SystemOS': {'partition': 'systemos-a', 'image': str(src['systemos']), 'bytes': sys_bytes,
                                 'sha256': sys_sha, 'volume_uuid': pol['SystemOS']['volume_uuid']},
                    **({'App': {'partition': 'app-a', 'image': str(app['path']), 'bytes': app['bytes'],
                                'sha256': app['sha256'], 'volume_uuid': pol['App']['volume_uuid']}} if app else {})},
        'policies': {r: {k: v for k, v in pol[r].items() if k not in ('header_only', 'table')} for r in pol},
        'root_policies_header_only': {'file': 'root-policies-header-only.bin', 'bytes': len(bundle),
                                      'sha256': hashlib.sha256(bundle).hexdigest(), 'in_pack': bool(a.pack_policies)},
        'vroot_manifest': {'offset': base, 'sha256': hashlib.sha256(root_manifest).hexdigest(),
                           'objects': [{'name': o[0], 'offset': o[1], 'bytes': o[2], 'sha256': o[5]} for o in objects]},
        'data_store': {'partition': 'data', 'first': P['data']['first'], 'window_blocks': store_blocks,
                       'data_store_lba': USERDATA['first_lba'] + P['data']['first'], 'pages': seed_pages,
                       'bitmap_blocks': bitmap_blocks, 'seed': str(src['seed_raw']), 'seed_identity': seed_id,
                       'generation': 1, 'data_persist': 2},
        'log': {'partition': 'log', 'window_first': win_first, 'window_blocks': LOG_WINDOW_BLOCKS,
                'window_lun_lba': USERDATA['first_lba'] + win_first, 'export_blocks': LOG_EXPORT_BLOCKS},
        'macos_boot': {'payload_volume': str(payload), 'payload_volume_sha256': sha256_file(payload), 'sector_bytes': BLOCK,
                       'files': listing},
        'ranges': ranges,
        'write': {'ranges': len(ranges), 'bytes': sum(r['bytes'] for r in ranges)},
        'image': {'file': 'userdata.img', 'bytes': total_blocks * BLOCK},
    }
    (out / 'userdata.json').write_text(json.dumps(manifest, indent=1) + '\n')
    print(f'mk-userdata: {img_path} ({total_blocks} blocks), {len(ranges)} ranges, '
          f'{manifest["write"]["bytes"]} bytes to write', flush=True)
    return check(out)


# ------------------------------------------------------------------------------------------------------------- check
def check(out):
    out = Path(out)
    m = json.loads((out / 'userdata.json').read_text())
    img = out / m['image']['file']
    total = m['userdata']['blocks']
    rows, bad = [], 0

    def row(name, ok, value=''):
        nonlocal bad
        rows.append(f'{"PASS" if ok else "FAIL"}  {name}{": " + str(value) if value != "" else ""}')
        bad += not ok

    row('userdata identity', m['userdata']['guid'] == USERDATA['guid'] and m['userdata']['first_lba'] == USERDATA['first_lba']
        and total == USERDATA['blocks'], f'{m["userdata"]["guid"]} {m["userdata"]["first_lba"]} + {total}')
    row('image size = the partition', img.stat().st_size == total * BLOCK, img.stat().st_size)
    with open(img, 'rb') as f:
        head = f.read((2 + GPT_ENTRY_BLOCKS) * BLOCK)
        f.seek((total - 1 - GPT_ENTRY_BLOCKS) * BLOCK)
        tail = f.read((1 + GPT_ENTRY_BLOCKS) * BLOCK)
    row('gate 0013: block 1 (byte 4096) starts with "EFI PART"', head[4096:4104] == b'EFI PART', head[4096:4104])
    row('protective MBR', head[510:512] == b'\x55\xaa' and head[450] == 0xEE)
    try:
        hdr, ents = parse_gpt(head[BLOCK:2 * BLOCK], head[2 * BLOCK:])
        bhdr, bents = parse_gpt(tail[-BLOCK:], tail[:-BLOCK])
        row('GPT header and entry CRCs (primary, backup)', True)
        row('GPT primary/backup agree', ents == bents and hdr['disk_guid'] == bhdr['disk_guid'] and
            hdr['alternate_lba'] == total - 1 and bhdr['my_lba'] == total - 1 and bhdr['alternate_lba'] == 1,
            f'disk {hdr["disk_guid"]}')
        want = {p['name']: p for p in m['partitions']}
        got = {e['name']: e for e in ents}
        row('GPT entries = the manifest', set(got) == set(want) and all(
            got[n]['first'] == want[n]['first'] and got[n]['last'] == want[n]['first'] + want[n]['blocks'] - 1 and
            got[n]['type'] == want[n]['type'] and got[n]['guid'] == want[n]['guid'] for n in want), ', '.join(got))
        spans = sorted((e['first'], e['last'], e['name']) for e in ents)
        row('entries inside the usable blocks, no overlap', spans[0][0] >= hdr['first_usable'] and
            spans[-1][1] <= hdr['last_usable'] and all(a[1] < b[0] for a, b in zip(spans, spans[1:])),
            f'{hdr["first_usable"]}..{hdr["last_usable"]}')
    except Fail as e:
        row('GPT', False, e)
        got = {}
    rs = m['ranges']
    row('ranges inside userdata, 4096-aligned, no overlap', all(r['offset'] % BLOCK == 0 and r['offset'] + r['bytes'] <= total * BLOCK
                                                                for r in rs) and
        all(a['offset'] + a['bytes'] <= b['offset'] for a, b in zip(rs, rs[1:])), f'{len(rs)} ranges')
    owner = {}
    for r in rs:
        blk = r['offset'] // BLOCK
        inside = [n for n, e in got.items() if e['first'] <= blk and blk + (r['bytes'] + BLOCK - 1) // BLOCK - 1 <= e['last']]
        owner[r['name']] = inside[0] if inside else ('(GPT)' if r['name'].startswith('gpt') else None)
    row('every range in its partition (the GPT copies outside them)', all(owner.values()),
        ', '.join(f'{k}->{v}' for k, v in owner.items()))
    for r in rs:
        s = r['source']
        path = img if s['file'] == 'userdata.img' else Path(s['file'])
        digest = sha256_file(path, s['offset'], r['bytes'])
        row(f'range {r["name"]} @{r["offset"]:#x} +{r["bytes"]} sha256', digest == r['sha256'], digest[:16])
    vr = m['vroot_manifest']
    with open(img, 'rb') as f:
        f.seek(vr['offset'])
        blk = f.read(BLOCK)
        f.seek(m['data_store']['first'] * BLOCK)
        dh = f.read(64)
        f.seek(m['log']['window_first'] * BLOCK)
        lh = f.read(40)
    row('vroot-a block 0: SHNGROOT v2, self-hash', blk[:8] == b'SHNGROOT' and struct.unpack_from('<I', blk, 8)[0] == 2 and
        hashlib.sha256(blk[:4064]).digest() == blk[4064:])
    row('data: SHNGDATA v1 header for the seed', dh[:8] == b'SHNGDATA' and zlib.crc32(dh[:60]) & 0xffffffff ==
        struct.unpack_from('<I', dh, 60)[0] and dh[24:56].hex() == m['data_store']['seed_identity'],
        f'data-store-lba {m["data_store"]["data_store_lba"]}')
    row('log: SHLOG001 v5 header with its LUN-0 LBA', lh[:8] == b'SHLOG001' and
        struct.unpack_from('<Q', lh, 24)[0] == m['log']['window_lun_lba'], m['log']['window_lun_lba'])
    print('\n'.join(rows))
    print(f'mk-userdata check: {"PASS" if not bad else f"FAIL ({bad})"}')
    (out / 'check.txt').write_text('\n'.join(rows) + f'\n{"PASS" if not bad else "FAIL"}\n')
    return 0 if not bad else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build')
    b.add_argument('--out', required=True)
    b.add_argument('--payload-volume', required=True, help='a UniXNU payload volume (FAT image with EFI/UniXNU)')
    b.add_argument('--pack-policies', action='store_true', help='put the header-only root policies in the pack')
    b.add_argument('--app', default=None, help='the App cryptex image (Cryptex1,AppOS): adds the app-a window (APP1)')
    b.add_argument('--app-policy', default=None, help="the App image's owner policy (manifest.bin)")
    for k, v in DEFAULTS.items():
        b.add_argument('--' + k.replace('_', '-'), dest=k, default=v)
    c = sub.add_parser('check')
    c.add_argument('dir')
    a = ap.parse_args()
    try:
        sys.exit(build(a) if a.cmd == 'build' else check(a.dir))
    except Fail as e:
        print(f'mk-userdata: {e}', file=sys.stderr)
        sys.exit(2)


if __name__ == '__main__':
    main()
