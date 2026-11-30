#!/usr/bin/env python3
"""Build the macOS Data seed for the owner Data mount: a 2 GiB case-insensitive APFS volume with the
Data role, holding the system volume's /System/Library/Templates/Data the way UniXNU's macOS seed does,
plus the packed DBRDISK1 form the loader's PackedRAMDisk entry carries.

Our Linux port of UniXNU's scripts/make-macos-data-seed.py (read only, never run: it needs a Mac,
hdiutil and ditto). The rules are its own:

  KEEP   = private/, Users/, Library/Preferences/, Library/Keychains/ - real files, as the system
           writes them.
  READONLY = Library/Apple, Library/Application Support/Apple, Library/Documentation,
           Library/WebServer - one symbolic link per directory to its template directory (a link
           inside a signed bundle would break its signature).
  every other regular file - a symbolic link to /System/Library/Templates/Data/<path>.
  template symbolic links - kept as they are.

Where ours differs (named deviations):
  D22: built on Linux by our own APFS writer (userland-ipad/tools/mkapfs.py), not by newfs_apfs and
       ditto: owners and modes come from the image, ACLs and extended attributes are not carried.
  D23: 2 GiB logical, where UniXNU's minimum is 3.

usage: mk-macos-data-seed.py OS_IMAGE OUTPUT_DIR [--uuid UUID] [--gib N] [--volume-name NAME]

OS_IMAGE is the read-only OS image (141-22233-...); nothing is written to it. The output directory
gets data-seed.img (the raw container), data-seed.dbr (packed, at most 256 MiB) and data-seed.json
(the report). Apple-derived content: keep it outside every repository.
"""
import argparse
import hashlib
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import time
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import apfs_read  # noqa: E402

TEMPLATE = 'System/Library/Templates/Data'
KEEP = ('private/', 'Users/', 'Library/Preferences/', 'Library/Keychains/')
READONLY = ('Library/Apple', 'Library/Application Support/Apple', 'Library/Documentation', 'Library/WebServer')
S_IFMT = 0o170000
S_IFDIR = 0o040000
S_IFLNK = 0o120000
MAX_PACKED = 256 * 1024 ** 2
PAGE = 4096


def log(message):
    print('mk-macos-data-seed: ' + message, file=sys.stderr)


def walk_template(volume, oid, rel, out):
    """Every entry of the template, in path order, with the template's own metadata."""
    inode = volume.inode(oid)
    for name, file_id, _dtype in volume.dir_entries(oid):
        path = rel + '/' + name if rel else name
        child = volume.inode(file_id)
        if child is None:
            raise SystemExit('mk-macos-data-seed: %s has no inode' % path)
        out.append((path, child))
        if child.is_dir:
            walk_template(volume, file_id, path, out)


def is_keep(path):
    return path.startswith(KEEP)


def under_readonly(path):
    for root in READONLY:
        if path == root or path.startswith(root + '/'):
            return True
    return False


def build_tree(entries, stage):
    """The staging tree: real directories, the KEEP files, everything else through the manifest."""
    os.makedirs(stage, exist_ok=True)
    manifest = []
    counts = dict(dirs=0, keep_files=0, keep_bytes=0, links=0, dir_links=0, symlinks=0)
    for path, inode in entries:
        if under_readonly(path):
            continue
        target = '/' + TEMPLATE + '/' + path
        if inode.is_dir:
            os.makedirs(os.path.join(stage, path), exist_ok=True)
            manifest.append('%o\t%d\t%d\t%s' % (inode.mode, inode.owner, inode.group, path))
            counts['dirs'] += 1
        elif inode.is_link:
            link = os.path.join(stage, path)
            os.makedirs(os.path.dirname(link), exist_ok=True)
            if os.path.lexists(link):
                os.unlink(link)
            os.symlink(inode.symlink_target() or '', link)
            manifest.append('%o\t%d\t%d\t%s\t%s' % (inode.mode, inode.owner, inode.group, path,
                                                   inode.symlink_target() or ''))
            counts['symlinks'] += 1
        elif is_keep(path):
            data = inode.contents()
            if len(data) != inode.logical_size():
                raise SystemExit('mk-macos-data-seed: %s read %d of %d bytes' % (path, len(data), inode.logical_size()))
            dst = os.path.join(stage, path)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, 'wb') as handle:
                handle.write(data)
            os.chmod(dst, inode.mode & 0o7777)
            manifest.append('%o\t%d\t%d\t%s' % (inode.mode, inode.owner, inode.group, path))
            counts['keep_files'] += 1
            counts['keep_bytes'] += len(data)
        else:
            # a symbolic link to the template's own file
            manifest.append('%o\t%d\t%d\t%s\t%s' % (S_IFLNK | 0o777, inode.owner, inode.group, path, target))
            counts['links'] += 1
    # the READONLY directory links, one entry each
    for path in READONLY:
        inode = next((i for p, i in entries if p == path), None)
        if inode is None or not inode.is_dir:
            continue
        manifest.append('%o\t%d\t%d\t%s\t%s' % (S_IFLNK | 0o777, inode.owner, inode.group, path,
                                               '/' + TEMPLATE + '/' + path))
        counts['dir_links'] += 1
    manifest.sort()
    return manifest, counts


def pack_dbr(raw_path, dbr_path):
    """The DBRDISK1 form: header, one (offset, length) pair per run of nonzero 4 KiB pages, then the
    pages; the layout NativeRamBlock.cpp's ramPackedLayout reads (magic, version 1, page 4096,
    logical bytes, extent count)."""
    logical = os.path.getsize(raw_path)
    if logical % PAGE:
        raise SystemExit('mk-macos-data-seed: the raw image is not page aligned')
    extents = []            # [offset, bytearray]
    total = 32
    with open(raw_path, 'rb') as raw:
        position = 0
        try:
            while True:
                try:
                    start = os.lseek(raw.fileno(), position, os.SEEK_DATA)
                except OSError:
                    break
                end = min(os.lseek(raw.fileno(), start, os.SEEK_HOLE), logical)
                raw.seek(start)
                data = raw.read(end - start)
                for at in range(0, len(data), PAGE):
                    page = data[at:at + PAGE]
                    if not any(page):
                        continue
                    if extents and extents[-1][0] + len(extents[-1][1]) == start + at:
                        extents[-1][1].extend(page)
                    else:
                        extents.append([start + at, bytearray(page)])
                        total += 16
                    total += PAGE
                position = end
        except OSError:
            pass
    if total > MAX_PACKED:
        raise SystemExit('mk-macos-data-seed: %d bytes packed, over the 256 MiB bound' % total)
    with open(dbr_path, 'wb') as out:
        out.write(struct.pack('<8sIIQQ', b'DBRDISK1', 1, PAGE, logical, len(extents)))
        for offset, data in extents:
            out.write(struct.pack('<QQ', offset, len(data)))
        for _offset, data in extents:
            out.write(data)
    return dict(logical=logical, extents=len(extents), bytes=os.path.getsize(dbr_path))


def sha256(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as handle:
        for chunk in iter(lambda: handle.read(1 << 22), b''):
            digest.update(chunk)
    return digest.hexdigest()


def check_dbr(path):
    """Parse the header the way ramPackedLayout does (magic, version 1, page 4096, logical, count,
    then extent pairs), and say whether every rule holds."""
    with open(path, 'rb') as handle:
        head = handle.read(32)
        magic, version, page, logical, count = struct.unpack('<8sIIQQ', head)
        if magic != b'DBRDISK1' or version != 1 or page != PAGE:
            raise SystemExit('mk-macos-data-seed: bad DBR header')
        if not 0 < logical <= (1 << 40) or logical % PAGE or count > 65536:
            raise SystemExit('mk-macos-data-seed: DBR header values out of range')
        size = os.path.getsize(path)
        if count > (size - 32) // 16:
            raise SystemExit('mk-macos-data-seed: extent table past the end')
        cursor = 32 + count * 16
        previous_end = 0
        for i in range(count):
            offset, length = struct.unpack('<QQ', handle.read(16))
            if not length or (offset | length) % PAGE or offset < previous_end or offset > logical \
                    or length > logical - offset or length > size - cursor:
                raise SystemExit('mk-macos-data-seed: extent %d is malformed' % i)
            previous_end = offset + length
            cursor += length
        if cursor != size:
            raise SystemExit('mk-macos-data-seed: %d trailing bytes' % (size - cursor))
    return dict(magic=magic.decode(), version=version, page=page, logical=logical, extents=count)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('image', help='the read-only OS image (raw APFS)')
    ap.add_argument('output', help='the output directory')
    ap.add_argument('--uuid', help='the Data volume UUID (the kernel mounts by it)')
    ap.add_argument('--gib', type=int, default=2, help='the container size in GiB (default 2)')
    ap.add_argument('--volume-name', default='Data')
    ap.add_argument('--time', type=int, default=1735689600, help='every timestamp (2025-01-01T00:00:00Z)')
    ap.add_argument('--stage-keep', action='store_true', help='do not remove the staging tree (debugging)')
    args = ap.parse_args()

    if args.gib < 1:
        ap.error('--gib must be at least 1')
    volume_uuid = args.uuid or str(uuid.uuid4()).upper()
    try:
        uuid.UUID(volume_uuid)
    except ValueError:
        ap.error('--uuid is not a UUID')
    out_dir = os.path.abspath(args.output)
    os.makedirs(out_dir, exist_ok=True)
    stage = os.path.join(out_dir, 'staging')
    if os.path.isdir(stage):
        shutil.rmtree(stage)

    container = apfs_read.Container(os.path.abspath(args.image))
    try:
        volumes = container.volumes()
        if not volumes:
            raise SystemExit('mk-macos-data-seed: no APFS volume in %s' % args.image)
        volume = next((v for v in volumes if v.role_name == 'system'), volumes[0])
        hit = volume.lookup(TEMPLATE)
        if hit is None:
            raise SystemExit('mk-macos-data-seed: no /%s in the image' % TEMPLATE)
        started = time.time()
        entries = []
        walk_template(volume, hit[0], '', entries)
        log('%d template entries, %.1f MiB of file content, walked in %.1fs'
            % (len(entries), sum(i.logical_size() for _p, i in entries if i.is_reg) / 2 ** 20, time.time() - started))
        manifest, counts = build_tree(entries, stage)
        manifest_path = os.path.join(out_dir, 'data-seed.manifest')
        with open(manifest_path, 'w', encoding='utf-8', errors='surrogateescape') as handle:
            handle.write('\n'.join(manifest) + '\n')
    finally:
        container.close()

    image_path = os.path.join(out_dir, 'data-seed.img')
    dbr_path = os.path.join(out_dir, 'data-seed.dbr')
    for path in (image_path, dbr_path):
        if os.path.exists(path):
            os.unlink(path)
    mkapfs = os.path.join(HERE, '..', '..', 'userland-ipad', 'tools', 'mkapfs.py')
    command = [sys.executable, os.path.normpath(mkapfs), '-o', image_path,
               '--blocks', str(args.gib * 1024 ** 3 // PAGE),
               '--case-insensitive', '--role', 'data', '--volume-uuid', volume_uuid,
               '--time', str(args.time),
               '%s=%s,manifest=%s' % (args.volume_name, stage, manifest_path)]
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode:
        raise SystemExit('mkapfs.py failed:\n' + result.stdout + result.stderr)
    for line in result.stderr.splitlines() + result.stdout.splitlines():
        if line.strip():
            log(line.strip())

    check = apfs_read.Container(image_path)
    try:
        seed = check.volumes()[0]
        readback = dict(name=seed.volname, uuid=seed.uuid_string, role=seed.role_name,
                        case_insensitive=seed.case_insensitive, files=seed.num_files,
                        directories=seed.num_directories, symlinks=seed.num_symlinks,
                        block_size=check.block_size, blocks=check.block_count,
                        bytes=check.block_count * check.block_size)
    finally:
        check.close()
    if readback['uuid'] != volume_uuid.upper():
        raise SystemExit('mk-macos-data-seed: the volume reads back as %s, not %s'
                         % (readback['uuid'], volume_uuid.upper()))
    if readback['role'] != 'data' or not readback['case_insensitive']:
        raise SystemExit('mk-macos-data-seed: role/flag readback is %r' % (readback,))

    packed = pack_dbr(image_path, dbr_path)
    header = check_dbr(dbr_path)
    if header['logical'] != readback['bytes']:
        raise SystemExit('mk-macos-data-seed: the packed logical size is not the container size')

    apfsck = shutil.which('apfsck') or '${ICELAND_ROOT}/build/apfsprogs/apfsck/apfsck'
    apfsck_result = None
    if os.path.exists(apfsck):
        run = subprocess.run([apfsck, image_path], capture_output=True, text=True)
        apfsck_result = dict(path=apfsck, status=run.returncode, output=(run.stdout + run.stderr).strip())
        if run.returncode:
            raise SystemExit('mk-macos-data-seed: apfsck refused the image:\n' + apfsck_result['output'])
    else:
        log('no apfsck found: the clean-image check did not run')

    if not args.stage_keep:
        shutil.rmtree(stage, ignore_errors=True)   # the manifest (mode, owner, group, path, link target) stays

    report = dict(
        image=os.path.abspath(args.image), template=TEMPLATE,
        volume=readback, uuid=volume_uuid.upper(), gib=args.gib,
        counts=counts, template_entries=len(entries),
        keep_bytes=counts['keep_bytes'],
        manifest=manifest_path,
        raw=dict(path=image_path, bytes=readback['bytes'], sha256=sha256(image_path)),
        packed=dict(path=dbr_path, **packed, sha256=sha256(dbr_path), header=header),
        apfsck=apfsck_result,
    )
    report_path = os.path.join(out_dir, 'data-seed.json')
    with open(report_path, 'w') as handle:
        json.dump(report, handle, indent=2)
        handle.write('\n')
    print(json.dumps(dict(output=report_path, uuid=report['uuid'], raw_sha256=report['raw']['sha256'],
                          packed_sha256=report['packed']['sha256'], packed_bytes=report['packed']['bytes']),
                     indent=2))


if __name__ == '__main__':
    main()
