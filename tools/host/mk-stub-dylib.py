#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Write an empty arm64e macOS Mach-O dylib that only names an install path (a link stub, exports nothing).

usage: mk-stub-dylib.py OUT INSTALL_NAME [MINOS] [SDK]

ld64 refuses to link a dynamic image without libSystem, and the ld64-956 on this host reads no .tbd. A plugin linked with
-flat_namespace -undefined dynamic_lookup needs only the load command; this stub gives ld64 one to record. Written by hand,
nothing Apple-derived in it: a header, an empty __TEXT segment, LC_ID_DYLIB, LC_BUILD_VERSION, an empty symbol table and
an empty exports trie.
"""
import struct
import sys


def ver(text):
    parts = [int(x) for x in text.split('.')] + [0, 0]
    return parts[0] << 16 | parts[1] << 8 | parts[2]


def main():
    out, name = sys.argv[1], sys.argv[2]
    minos = ver(sys.argv[3] if len(sys.argv) > 3 else '14.0')
    sdk = ver(sys.argv[4] if len(sys.argv) > 4 else '27.0')
    page = 0x4000
    cmds = []
    # LC_SEGMENT_64 __TEXT, no sections: the whole first page (header and load commands)
    cmds.append(struct.pack('<II16sQQQQIIII', 0x19, 72, b'__TEXT', 0, page, 0, page, 5, 5, 0, 0))
    # LC_SEGMENT_64 __LINKEDIT: the empty trie and string table
    linkedit_off = page
    cmds.append(struct.pack('<II16sQQQQIIII', 0x19, 72, b'__LINKEDIT', page, page, linkedit_off, 16, 1, 1, 0, 0))
    path = name.encode() + b'\0'
    path += bytes(-(24 + len(path)) % 8)
    cmds.append(struct.pack('<IIIIII', 0xd, 24 + len(path), 24, 2, 0x05470000, 0x10000) + path)          # LC_ID_DYLIB
    cmds.append(struct.pack('<IIIIII', 0x32, 24, 1, minos, sdk, 0))                                       # LC_BUILD_VERSION macos
    cmds.append(struct.pack('<IIII', 0x80000033, 16, linkedit_off, 8))                                    # LC_DYLD_EXPORTS_TRIE
    cmds.append(struct.pack('<IIIIII', 0x2, 24, 0, 0, linkedit_off + 8, 8))                               # LC_SYMTAB
    cmds.append(struct.pack('<II18I', 0xb, 80, *([0] * 18)))                                              # LC_DYSYMTAB
    body = b''.join(cmds)
    header = struct.pack('<IIIIIIII', 0xfeedfacf, 0x0100000c, 0x80000002, 6, len(cmds), len(body), 0x00100085, 0)
    image = header + body
    image += bytes(page - len(image))
    image += bytes(16)                    # trie: an empty root node (0 terminal size, 0 children), then the string table
    open(out, 'wb').write(image)


if __name__ == '__main__':
    main()
