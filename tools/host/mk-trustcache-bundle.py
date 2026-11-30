#!/usr/bin/env python3
"""Build the bootloader's static trust cache bundle from the IPSW's trust cache files.

usage: mk-trustcache-bundle.py --output FILE MODULE [MODULE ...]

Stage S5, BRINGUP-PLAN-UNIXNU-WAY.md section 3 (item 4): the xnu loader hands the kernel a
/chosen/memory-map/TrustCache bundle; kern_trustcache.c reads it as

    u32 count, u32 offsets[count] (from the bundle's start), then the modules' bytes

and takes module 0 as the static trust cache and later ones as engineering modules. Each module is
a version-2 TrustCacheModule1 (EXTERNAL_HEADERS/TrustCache/RawTypes.h): u32 version, uuid[16], u32
numEntries -- 24 bytes -- then numEntries entries of 24 bytes each, so a module is exactly
24 + 24*numEntries bytes long.

The format is UniXNU's scripts/bundle-ipsw-trust.py (github.com/UniXNU/UniXNU, 848a97b,
BSD-2-Clause-Patent); this code is ours, written against the kernel's own reader. Inputs may be
IM4P-wrapped (a DER SEQUENCE of "IM4P", type, description, OCTET STRING) or bare modules.

The IPSW's three files, in the order the kernel expects them (module 0 first):

    141-22233-021.dmg.aea.trustcache   trst   StaticTrustCache          the OS
    141-22145-021.dmg.aea.trustcache   trcs   Cryptex1 SystemTrustCache the SystemOS cryptex
    141-22106-021.dmg.trustcache       trca   Cryptex1 AppTrustCache    the app cryptex

Nothing Apple-derived is printed: only sizes, counts and SHA-256s. The bundle and its JSON sidecar
hold Apple bytes: keep them under ${ICELAND_ROOT}/build, never in a repository.

--owner-cdhash HEX (may repeat) adds an owner module in front of the Apple ones, as UniXNU's
scripts/make-owner-trust-bundle.py does (read, never run here): a version-2 module holding exactly
those CDHashes (20 bytes each, hash type 2 = SHA-256, sorted, no duplicates), module 0, so it is the
static trust cache and the Apple modules become engineering modules. --expect FILE.json names an earlier
bundle's sidecar; every Apple module must still hash what it records, which is how "the Apple modules
stay byte-identical" is enforced rather than promised.
"""
import argparse
import hashlib
import json
import struct
import sys
import uuid
from pathlib import Path

HEADER = 8            # count + at least one offset
MODULE_HEADER = 24
ENTRY = 24
VERSION = 2


def der(data, at):
    """One DER TLV at `at`: (tag, value, next offset)."""
    if at + 2 > len(data):
        raise SystemExit("DER: truncated tag/length")
    tag, size = data[at], data[at + 1]
    at += 2
    if size & 0x80:
        n = size & 0x7f
        if n == 0 or n > 4 or at + n > len(data):
            raise SystemExit("DER: unsupported length encoding")
        size = int.from_bytes(data[at:at + n], "big")
        at += n
    if at + size > len(data):
        raise SystemExit("DER: value runs past the input")
    return tag, data[at:at + size], at + size


def unwrap(path, data):
    """The module bytes of an IM4P-wrapped file, or the file's own bytes when it is raw."""
    if data[:1] != b"\x30":
        return data, "raw"
    tag, seq, end = der(data, 0)
    if tag != 0x30 or end != len(data):
        raise SystemExit(f"{path}: not a single DER SEQUENCE")
    fields = []
    at = 0
    while at < len(seq):
        kind, value, at = der(seq, at)
        fields.append((kind, value))
    if len(fields) < 4 or fields[0][1] != b"IM4P" or fields[3][0] != 0x04:
        raise SystemExit(f"{path}: not an IM4P (\"IM4P\", type, description, OCTET STRING)")
    return fields[3][1], fields[1][1].decode("ascii", "replace").rstrip("\0")


def module(path):
    """One exact version-2 module: its bytes, entry count, IM4P type, and both SHA-256s."""
    raw = Path(path).read_bytes()
    data, kind = unwrap(path, raw)
    if len(data) < MODULE_HEADER:
        raise SystemExit(f"{path}: {len(data)} B is too short for a trust cache module")
    version, = struct.unpack_from("<I", data, 0)
    count, = struct.unpack_from("<I", data, 20)
    if version != VERSION:
        raise SystemExit(f"{path}: module version {version}, expected {VERSION}")
    if len(data) != MODULE_HEADER + ENTRY * count:
        raise SystemExit(f"{path}: {len(data)} B is not {MODULE_HEADER} + {ENTRY} * {count} "
                         f"({MODULE_HEADER + ENTRY * count} B)")
    return {
        "path": str(Path(path).resolve()),
        "im4p_type": kind,
        "module_sha256": hashlib.sha256(data).hexdigest(),
        "input_sha256": hashlib.sha256(raw).hexdigest(),
        "bytes": len(data),
        "entries": count,
        "data": data,
    }


def main():
    ap = argparse.ArgumentParser(description="bundle version-2 trust cache modules for the loader")
    ap.add_argument("--output", required=True, help="the bundle to write; its JSON sidecar is <output>.json")
    ap.add_argument("--owner-cdhash", action="append", default=[], metavar="HEX",
                    help="CDHash (20 bytes, 40 hex) for the owner module placed before the Apple modules")
    ap.add_argument("--owner-uuid", help="the owner module's UUID (default: uuid5 of its CDHashes)")
    ap.add_argument("--expect", help="an earlier sidecar: the Apple modules must hash what it records")
    ap.add_argument("modules", nargs="+", help="module files, module 0 first (IM4P or raw)")
    args = ap.parse_args()

    modules = [module(path) for path in args.modules]
    if args.expect:
        expected = json.loads(Path(args.expect).read_text())
        wanted = [entry["module_sha256"] for entry in expected["modules"]]
        if len(wanted) != len(modules):
            raise SystemExit(f"{args.expect} records {len(wanted)} modules, {len(modules)} given")
        for index, (entry, want) in enumerate(zip(modules, wanted)):
            if entry["module_sha256"] != want:
                raise SystemExit(f"{entry['path']}: module {index} hashes {entry['module_sha256']}, "
                                 f"{args.expect} says {want}: the Apple modules must stay unchanged")
    owner = None
    if args.owner_cdhash:
        hashes = sorted({bytes.fromhex(value) for value in args.owner_cdhash})
        if any(len(value) != 20 for value in hashes):
            raise SystemExit("--owner-cdhash takes 40 hexadecimal characters (20 bytes)")
        if len(hashes) != len(args.owner_cdhash):
            raise SystemExit("duplicate --owner-cdhash")
        if args.owner_uuid:
            identifier = uuid.UUID(args.owner_uuid)
        else:
            identifier = uuid.uuid5(uuid.NAMESPACE_URL, "base/tools/mk-trustcache-bundle.py:" + "".join(h.hex() for h in hashes))
        data = struct.pack("<I16sI", VERSION, identifier.bytes, len(hashes)) + \
            b"".join(value + bytes([2, 0, 0, 0]) for value in hashes)
        owner = {"path": "(owner module)", "im4p_type": "own", "module_sha256": hashlib.sha256(data).hexdigest(),
                 "input_sha256": "", "bytes": len(data), "entries": len(hashes), "data": data,
                 "cdhashes": [value.hex() for value in hashes]}
        modules = [owner, *modules]
    if len(modules) > 15:
        raise SystemExit(f"{len(modules)} modules: the kernel's loader takes at most 15")
    header = 4 + 4 * len(modules)
    offsets, cursor = [], header
    for entry in modules:
        offsets.append(cursor)
        cursor += entry["bytes"]
    bundle = struct.pack(f"<{1 + len(modules)}I", len(modules), *offsets)
    bundle += b"".join(entry["data"] for entry in modules)

    out = Path(args.output)
    out.write_bytes(bundle)
    record = {
        "format": "u32 count, u32 offsets[count] from the bundle start, then the modules' bytes",
        "written_by": "base/tools/mk-trustcache-bundle.py",
        "bundle": {"path": str(out.resolve()), "sha256": hashlib.sha256(bundle).hexdigest(),
                   "bytes": len(bundle), "count": len(modules), "offsets": offsets},
        "modules": [{key: entry[key] for key in
                     ("path", "im4p_type", "input_sha256", "module_sha256", "bytes", "entries")}
                    for entry in modules],
        "owner_module": None if owner is None else {"cdhashes": owner["cdhashes"], "bytes": owner["bytes"],
                                                    "module_sha256": owner["module_sha256"]},
    }
    Path(str(out) + ".json").write_text(json.dumps(record, indent=2) + "\n")

    print(f"{out}: {len(bundle)} B, {len(modules)} modules, offsets {offsets}")
    for index, entry in enumerate(modules):
        print(f"  {index}: {entry['im4p_type']:4s} {entry['bytes']:7d} B, {entry['entries']:6d} entries, "
              f"{entry['module_sha256'][:16]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
