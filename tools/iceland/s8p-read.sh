#!/bin/bash
# SPDX-License-Identifier: MIT
# S8-5, on the tablet's Fedora, READ ONLY: what the macOS kernel wrote into userdata's data and log windows
# (MACOS-REPLACES-BLISSROM.md section 4; xnu hakios_iceland_ufs.c "the data and log windows"). Run it as fedora-sha.sh is:
#   timeout 300 ssh -o ConnectTimeout=8 -o BatchMode=yes tablet 'bash -s' < s8p-read.sh > s8p-read.txt
#   (arguments for the log decoder after --: ssh tablet 'bash -s -- --tail 200' < s8p-read.sh)
# Userdata is resolved only as /dev/disk/by-partlabel/userdata (sdX names change per boot) and checked to be the one W1
# wrote (its disk 4096-byte blocks, 61853696 of them; PARTNAME userdata at block 36683776 for 25169659 blocks; unique
# GUID 00000000-0000-0000-0000-000000000000). Reads are `sudo -n dd ... iflag=direct`; nothing is written to any block
# device and Fedora's read-only flags on the UFS partitions are left as they are. Printed:
#   - the log window (LUN 0 blocks 61844992..61853183): the SHLOG001 header, the slots by boot, the stream's last lines;
#   - the Data store (45587712..45587728): the SHNGDATA header and the pages present;
#   - the write self-test's block (61591040).
# The decoder below is base/tools/iceland/s8p-decode.py verbatim (written in by runs/s8p/scripts/gen-read.py).
set -u
set -o pipefail
fail() { echo "STOP: $*"; exit 1; }
[ -L /dev/disk/by-partlabel/userdata ] || fail "no /dev/disk/by-partlabel/userdata"
PART=$(readlink -f /dev/disk/by-partlabel/userdata)
pname=$(basename "$PART")
dname=$(basename "$(dirname "$(readlink -f /sys/class/block/$pname)")")
DEV=/dev/$dname
[ -b "$DEV" ] && [ -b "$PART" ] || fail "$DEV / $PART are not block devices"
sudo -n true 2>/dev/null || fail "sudo -n is refused (a password would be needed): nothing read"
[ "$(cat /sys/block/$dname/queue/logical_block_size)" = 4096 ] || fail "$DEV: logical block size is not 4096"
[ "$(cat /sys/block/$dname/size)" = $((61853696 * 8)) ] || fail "$DEV is not 61853696 x 4096 B"
p=/sys/class/block/$pname
[ "$(sed -n 's/^PARTNAME=//p' $p/uevent)" = userdata ] || fail "$pname is not PARTNAME userdata"
[ "$(cat $p/start)" = $((36683776 * 8)) ] && [ "$(cat $p/size)" = $((25169659 * 8)) ] || fail "$pname is not at 36683776+25169659"
[ "$(lsblk -dno PARTUUID "$PART" | tr 'A-F' 'a-f')" = 00000000-0000-0000-0000-000000000000 ] || fail "$pname is not W1's GUID"
echo "LUN 0: $DEV; $pname userdata at 36683776+25169659 ($(date -u '+%F %T UTC'), $(uname -r), boot $(cat /proc/sys/kernel/random/boot_id))"
DECODER=$(cat <<'PY'
#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S8-5: decode what the kernel wrote into userdata's data and log windows (MACOS-REPLACES-BLISSROM.md section 4). Read
only: it reads bytes from a file or stdin and prints; s8p-read.sh feeds it from the tablet's userdata, the QEMU proof from
lun0-standin.py dumps.

  s8p-decode.py log FILE [--text OUT] [--tail N]   the log window: 8192 blocks of 4096 bytes from LUN 0 block 61844992
  s8p-decode.py data FILE                         the Data store's header and presence bitmap: 17 blocks from 45587712
  s8p-decode.py wtest FILE                        the write self-test's block: LUN 0 block 61591040
FILE may be - (stdin).

The log window (xnu hakios_iceland_ufs.c "the log window"; sheng's BootLog.c layout, version 5): block 0 the SHLOG001
header, blocks 1..32 the message area (msg_mode 1: the stream ring, msg_head bytes in all), blocks 33.. 509 slots of 16
blocks; each slot "#slot S boot B t=Ts n=N crc=C" (64 bytes), N stream bytes, a NUL. A slot counts only when the header
names it (S in [slots_written - 509, slots_written), at index S mod 509) and its CRC-32 holds; the stream is the named
slots in order of S. Printed: the header, the slots by boot, and the stream's last lines (all of it with --text OUT).

The data window (UniXNU RamBlock PersistOverlay.h): block 0 "SHNGDATA", version 1, header bytes 64, page count, the seed's
SHA-256, generation, CRC-32 of bytes 0..59; blocks 1..16 the presence bitmap (bit i: page i is in the window at block
17 + i). Printed: the header, its CRC, and the pages present.
"""
import argparse
import hashlib
import re
import struct
import sys
import zlib

BLOCK = 4096
L_WIN, W_DATA, W_TEST = 61844992, 45587712, 61591040
HEADER = struct.Struct('<8sIIQQ8I6I32s7I4I')
FIELDS = ('magic', 'version', 'header_bytes', 'boot_id', 'first_lba', 'window_blocks', 'msg_first', 'msg_blocks',
          'msg_bytes', 'slot_first', 'slot_blocks', 'slot_count', 'slots_written', 'uptime_s', 'rounds', 'write_errors',
          'gpt_open', 'gpt_last', 'state', 'tag', 'export_first', 'export_blocks', 'export_bytes', 'export_generation',
          'export_below', 'diag_first', 'diag_bytes', 'msg_mode', 'msg_resyncs', 'msg_head_lo', 'msg_head_hi')
STATES = {0: 'off', 1: 'waiting', 2: 'writing', 3: 'stopped after errors', 4: 'stopped: GPT changed',
          5: 'last round at loader return'}
SLOT = re.compile(rb'#slot (\d+) boot (\S*) t=(\d+)s n=(\d+) crc=([0-9a-f]{8})')


def read_input(path, size):
    f = sys.stdin.buffer if path == '-' else open(path, 'rb')
    data = f.read(size)
    if len(data) < size:
        raise SystemExit(f'{path}: {len(data)} bytes, {size} expected')
    return data


def log(a):
    w = read_input(a.file, 8192 * BLOCK)
    h = dict(zip(FIELDS, HEADER.unpack_from(w)))
    h['tag'] = h['tag'].split(b'\0')[0].decode(errors='replace')
    head = h['msg_head_hi'] << 32 | h['msg_head_lo']
    print(f'header: magic {h["magic"]!r} version {h["version"]} ({h["header_bytes"]} B), LUN 0 block {h["first_lba"]}, '
          f'{h["window_blocks"]} blocks; tag "{h["tag"]}"')
    if h['magic'] != b'SHLOG001' or h['version'] != 5 or h['first_lba'] != L_WIN:
        print('NOT the S8-5 log header')
        return 1
    print(f'  last boot: boot_id {h["boot_id"]:#x}, up {h["uptime_s"]} s, {h["rounds"]} rounds, {h["write_errors"]} write '
          f'errors, state {h["state"]} ({STATES.get(h["state"], "?")}), GPT open {h["gpt_open"]} last {h["gpt_last"]}')
    print(f'  slots: {h["slots_written"]} written in all, {h["slot_count"]} in the ring of {h["slot_blocks"]} blocks from '
          f'block {h["slot_first"]}; message area: mode {h["msg_mode"]}, {head} bytes streamed in all, {h["msg_bytes"]} '
          f'held, {h["msg_resyncs"]} resyncs')
    count, written, sb = h['slot_count'], h['slots_written'], h['slot_blocks'] * BLOCK
    slots, torn = [], []
    for s in range(max(0, written - count), written):
        at = (h['slot_first'] + (s % count) * h['slot_blocks']) * BLOCK
        raw = w[at:at + sb]
        m = SLOT.match(raw[:64])
        ok = m and int(m.group(1)) == s and raw[63:64] == b'\n'
        if ok:
            n = int(m.group(4))
            text = raw[64:64 + n]
            ok = 64 + n < sb and raw[64 + n] == 0 and '%08x' % (zlib.crc32(text) & 0xffffffff) == m.group(5).decode()
        if ok:
            slots.append((s, m.group(2).decode(), int(m.group(3)), text))
        else:
            torn.append(s)
    boots = {}
    for s, b, t, text in slots:
        e = boots.setdefault(b, [s, s, 0, 0])
        e[1], e[2], e[3] = s, max(e[2], t), e[3] + len(text)
    print(f'  {len(slots)} slots named by the header hold (CRC-32), {len(torn)} do not'
          + (f' (slots {torn[:8]}{"..." if len(torn) > 8 else ""})' if torn else ''))
    for b, (s0, s1, t, n) in boots.items():
        print(f'  boot {b}: slots {s0}..{s1}, {n} bytes, up to t={t} s')
    stream = b''.join(text for _, _, _, text in slots)
    if a.text:
        with open(a.text, 'wb') as f:
            for s, b, t, text in slots:
                f.write(f'\n#### slot {s} boot {b} t={t}s\n'.encode() + text)
        print(f'  the stream ({len(stream)} bytes, slot markers) written to {a.text}')
    ring = w[h['msg_first'] * BLOCK:(h['msg_first'] + h['msg_blocks']) * BLOCK]
    held = min(head, len(ring))
    tail_ring = (ring[head % len(ring):] + ring[:head % len(ring)])[len(ring) - held:] if held else b''
    same = stream.endswith(tail_ring[-min(len(tail_ring), len(stream)):]) if tail_ring and stream else not tail_ring
    print(f'  message area: its newest {held} bytes {"end the slot stream" if same else "DIFFER from the slot stream"}')
    lines = stream.decode(errors='replace').splitlines()
    print(f'--- the stream\'s last {min(a.tail, len(lines))} of {len(lines)} lines')
    for line in lines[-a.tail:]:
        print(line[:240])
    return 0 if not torn or len(torn) == 1 and torn[0] == written - count else 1


def data(a):
    w = read_input(a.file, 17 * BLOCK)
    magic, version, hbytes, pages = struct.unpack_from('<8sIIQ', w)
    seed, generation, crc = w[24:56], struct.unpack_from('<I', w, 56)[0], struct.unpack_from('<I', w, 60)[0]
    crc_ok = zlib.crc32(w[:60]) & 0xffffffff == crc
    print(f'header: magic {magic!r} version {version} ({hbytes} B), {pages} pages, seed {seed.hex()}, generation '
          f'{generation}, CRC {"ok" if crc_ok else "WRONG"}')
    if magic != b'SHNGDATA' or version != 1 or hbytes != 64 or not crc_ok or not 0 < pages <= 16 * 8 * BLOCK:
        print('NOT a SHNGDATA version 1 header this bitmap fits')
        return 1
    bitmap = w[BLOCK:17 * BLOCK]
    present = [i for i in range(pages) if bitmap[i >> 3] >> (i & 7) & 1]
    beyond = sum(bin(b).count('1') for b in bitmap[(pages + 7) // 8:])
    print(f'bitmap: {len(present)} of {pages} pages present'
          + (f', first {present[0]}, last {present[-1]}' if present else '')
          + f'; sha256 {hashlib.sha256(bitmap).hexdigest()[:16]}; bits past the last page: {beyond}')
    return 0 if beyond == 0 else 1


def wtest(a):
    w = read_input(a.file, BLOCK)
    stamp, lba = struct.unpack_from('<QQ', w, 32)
    tag = w[16:32]
    pattern = all(w[i] == ((i * 131) ^ tag[i & 15]) & 0xff for i in range(64, BLOCK))
    print(f'wtest block: magic {w[:16]!r}, stamp {stamp:#x}, LBA {lba}, pattern {"ok" if pattern else "NOT the pattern"}')
    return 0 if w[:16] == b'ICELAND-VARTEST1' and lba == W_TEST and pattern else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='what', required=True)
    p = sub.add_parser('log')
    p.add_argument('file')
    p.add_argument('--text')
    p.add_argument('--tail', type=int, default=40)
    sub.add_parser('data').add_argument('file')
    sub.add_parser('wtest').add_argument('file')
    a = ap.parse_args()
    return {'log': log, 'data': data, 'wtest': wtest}[a.what](a)


if __name__ == '__main__':
    sys.exit(main())
PY
)
rd() { sudo -n dd if="$DEV" bs=4096 skip="$1" count="$2" iflag=direct status=none; }
echo "=== the log window (LUN 0 61844992 + 8192)"
rd 61844992 8192 | python3 -c "$DECODER" log - "$@"; echo "(log decoder exit $?)"
echo "=== the Data store (LUN 0 45587712 + 17)"
rd 45587712 17 | python3 -c "$DECODER" data -; echo "(data decoder exit $?)"
echo "=== the write self-test block (LUN 0 61591040)"
rd 61591040 1 | python3 -c "$DECODER" wtest -; echo "(wtest decoder exit $?; 1 before the first boot that wrote)"
