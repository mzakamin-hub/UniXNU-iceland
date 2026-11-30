#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""USBH-B (27 Nov 2026): our own object's __DATA,__const becomes __DATA,__data, so the kernel link places it in __DATA
instead of __DATA_CONST (MakeInc.def renames every __DATA,__const to __DATA_CONST,__const).

Why: IcelandXhciHost.cpo's constants are its vtables (AppleUSBXHCI's 427 slots, the nub's IOService 272, two metaclasses: ~6.2
KB). With them __DATA_CONST's content ended 1,232 B past 0x1c8000, the segment grew a 16 KB page and XnuPrelink 440589b
refused the layout ("Native __LASTDATA_CONST overlaps a retained segment"). __DATA keeps a fixed 0x284000 with ~12 KB of
slack. The vtables then sit in writable memory; nothing else changes (same bytes, same relocations, same alignment). The
existing section name (not a new one) keeps the kernel's load commands the size they were: one more section header moved
__TEXT's 4 KiB boundary up and its vmsize past 0x1d8000 (cd4ce86: 0x1dc000, XnuPrelink 8f4f386 no longer able to link it).
The object has no __DATA,__data of its own (checked: refused otherwise).
Rewrites the 16-byte sectname field of that one section header in place; a second run finds nothing and leaves the file.
  datamove.py OBJECT
"""
import struct
import sys

path = sys.argv[1]
d = bytearray(open(path, 'rb').read())
assert struct.unpack_from('<I', d, 0)[0] == 0xfeedfacf, 'not a 64-bit Mach-O object'
ncmds, p, moved = struct.unpack_from('<I', d, 16)[0], 32, 0
NEW = b'__data'
heads = []
for _ in range(ncmds):
    cmd, size = struct.unpack_from('<II', d, p)
    if cmd == 0x19:
        for i in range(struct.unpack_from('<I', d, p + 64)[0]):
            s = p + 72 + i * 80
            heads.append((s, d[s:s + 16].rstrip(b'\0'), d[s + 16:s + 32].rstrip(b'\0')))
    p += size
const = [s for s, name, seg in heads if seg == b'__DATA' and name == b'__const']
if const and any(seg == b'__DATA' and name == NEW for _, name, seg in heads):
    sys.exit(f'{path}: has __DATA,__const and a __DATA,__data of its own: refused')
for s in const:                         # none: already moved (a later make pass), the file is left as it is
    d[s:s + 16] = NEW.ljust(16, b'\0')
    moved += 1
if moved:
    open(path, 'wb').write(d)
print(f'{path}: {moved} __DATA,__const section(s) renamed __DATA,__data')
