#!/usr/bin/env python3
"""Pack files into the boot payload's GPU/boot-shim addon (NGPUADD2), the format the kernel installs.

usage: mk-gpu-addon.py -o FILE PATH=SOURCE[:MODE] [PATH=SOURCE[:MODE] ...]

Format (UniXNU scripts/make-gpu-addon.py, github.com/UniXNU/UniXNU 9248bda, BSD-2-Clause-Patent - read,
never run here): little endian, "NGPUADD2", u32 file count, u32 0, u64 total bytes; per file u32 path
bytes (with the NUL, at most 160), u32 mode, u64 size, u64 zlib-compressed size, the path padded to 8
bytes, the zlib stream padded to 8 bytes. Every file is zlib-compressed; the kernel inflates each one
and writes only the ones whose content or mode differs.

The kernel's installer (kern_exec.c native_gpu_addon_install) places the paths on the mounted Data
volume: "GPUBundles/..." under /Library/GPUBundles (the Metal plugin, protected for IOGPU), "Library/..."
under /Library, and every other path under /private/var/ngpu/. q33e's boot shim is
bootshim/apfs_boot_util -> /private/var/ngpu/bootshim/apfs_boot_util, the directory
native_owner_macos_boot_shims shows over apfs.fs/Contents/Resources when apfs-boot-shim=1.

Nothing Apple-derived is printed: paths, sizes, modes and SHA-256s only. The output is a payload input:
keep it under ${ICELAND_ROOT}/build, never in a repository.
"""
import argparse
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path

MAGIC = b'NGPUADD2'


def pad8(data):
    return data + bytes(-len(data) % 8)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('files', nargs='+', help='PATH=SOURCE[:MODE]; MODE is octal, default 0644')
    args = ap.parse_args()

    entries = []
    for spec in args.files:
        path_spec, _, source = spec.partition('=')
        mode = 0o644
        if ':' in source:
            source, _, mode_text = source.rpartition(':')
            try:
                mode = int(mode_text, 8)
            except ValueError:
                raise SystemExit(f'{spec}: MODE must be octal (e.g. 0755)')
        if not path_spec or path_spec.startswith('/') or '..' in path_spec.split('/'):
            raise SystemExit(f'{spec}: the path must be relative, without ".."')
        encoded = path_spec.encode() + b'\0'
        if len(encoded) > 160:
            raise SystemExit(f'{spec}: the path is longer than 159 bytes')
        if mode & ~0o777:
            raise SystemExit(f'{spec}: mode {mode:o} has bits outside 0777')
        data = Path(source).read_bytes()
        entries.append(dict(path=path_spec, encoded=encoded, mode=mode, size=len(data),
                            packed=zlib.compress(data, 9), sha256=hashlib.sha256(data).hexdigest()))

    body = b''
    for entry in entries:
        body += struct.pack('<IIQQ', len(entry['encoded']), entry['mode'], entry['size'], len(entry['packed']))
        body += pad8(entry['encoded']) + pad8(entry['packed'])
    blob = MAGIC + struct.pack('<IIQ', len(entries), 0, 24 + len(body)) + body
    out = Path(args.output)
    out.write_bytes(blob)
    record = {
        'written_by': 'base/tools/mk-gpu-addon.py',
        'format': 'NGPUADD2: 8s magic, u32 count, u32 0, u64 total; per file u32 path bytes, u32 mode, u64 size, u64 packed, path and zlib stream padded to 8',
        'addon': {'path': str(out.resolve()), 'sha256': hashlib.sha256(blob).hexdigest(), 'bytes': len(blob)},
        'files': [{k: e[k] for k in ('path', 'mode', 'size', 'sha256')} for e in entries],
    }
    Path(str(out) + '.json').write_text(json.dumps(record, indent=2) + '\n')
    print(f'{out}: {len(blob)} B, {len(entries)} files')
    for entry in entries:
        print('  %04o %10d %s (%s)' % (entry['mode'], entry['size'], entry['path'], entry['sha256'][:16]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
