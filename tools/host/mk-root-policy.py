#!/usr/bin/env python3
"""Build an owner-signed VerifiedRoot policy envelope, bundle envelopes, and emit the anchor.

usage: mk-root-policy.py make   --image FILE --private-key FILE --public-key FILE
                                --volume-uuid UUID --output DIR [--generation N]
       mk-root-policy.py bundle --output FILE DIR [DIR ...]
       mk-root-policy.py anchor --public-key FILE --output FILE.c

Stage S5, BRINGUP-PLAN-UNIXNU-WAY.md section 3 ("Block verification: VerifiedRoot") and D12-D15.
VirtioMmioBlock/NativeVirtioBlock never reads an unverified block: the kernel authenticates this
envelope with the public anchor in RootAnchor.c and then checks every 4 KiB block against the table
the envelope carries.

The envelope is exactly what the kit's C reader authenticates:

    160 B  header, little-endian:
             char magic[8]        "VROOT01\0"
             u32  version         1
             u32  header_bytes    160
             u32  block_bytes     4096
             u32  reserved        0
             u64  image_bytes
             u64  block_count     ceil(image_bytes / 4096)
             u8   volume_uuid[16]
             u8   image_sha256[32]
             u8   hash_table_sha256[32]
             u8   anchor_sha256[32]      SHA-256 of the 395-byte anchor
             u64  generation
    384 B  RSA-3072 PKCS#1 v1.5 SHA-256 signature over the 160 header bytes
    32 B   SHA-256 of each 4 KiB block, in image order (the last block keeps its exact length)

The public anchor is 395 bytes: "VROOTKEY", the 384-byte modulus, then the 65537 exponent. Only the
anchor is ever compiled into the kernel; the private key signs offline and stays outside every
repository (D15).

A bundle is the format UniXNU-sheng puts in its source storage:

    32 B   header: char magic[8] "VROOTB01", u64 version (1), u64 count, u64 total length
    count x (u64 offset, u64 size), offsets from the bundle's start
    the envelopes, contiguous from 32 + 16 * count

Ported from VerifiedRoot (github.com/UniXNU/VerifiedRoot, 974f043), tools/manifest.py and the
envelope in include/verified_root.h; the bundle layout from UniXNU-sheng (c7a0346),
scripts/build-sheng-source-storage.py:155-161. BSD-2-Clause-Patent. This is our port: the reference
scripts are read, never run.

Nothing here is Apple-derived, but a policy describes an Apple image and the signature is the
owner's: keep policies under ${ICELAND_ROOT}/build/verified-root/, never in a repository.
"""
import argparse
import hashlib
import json
import re
import struct
import subprocess
import sys
import uuid
from pathlib import Path

MAGIC = b"VROOT01\0"
VERSION = 1
HEADER_BYTES = 160
BLOCK_BYTES = 4096
SIGNATURE_BYTES = 384
ANCHOR_BYTES = 395
KEY_MAGIC = b"VROOTKEY"
BUNDLE_MAGIC = b"VROOTB01"
BUNDLE_VERSION = 1
DOMAIN = b"VerifiedRoot.OwnerBootSet.v1\0"


def openssl(*args):
    return subprocess.run(["openssl", *args], check=True, capture_output=True, text=True).stdout


def public_anchor(public_key):
    """The 395-byte anchor: magic, the 384-byte modulus, then 65537."""
    text = openssl("rsa", "-pubin", "-in", str(public_key), "-text", "-noout")
    if not re.search(r"(?:Exponent|exponent): 65537\b", text):
        raise SystemExit(f"{public_key}: require exponent 65537")
    line = openssl("rsa", "-pubin", "-in", str(public_key), "-modulus", "-noout").strip()
    modulus = bytes.fromhex(line.split("=", 1)[1])
    if len(modulus) != 384:
        raise SystemExit(f"{public_key}: modulus is {len(modulus)} B, require an RSA-3072 key")
    if not modulus[0] & 0x80 or not modulus[-1] & 1:
        raise SystemExit(f"{public_key}: not an actual 3072-bit RSA modulus")
    return KEY_MAGIC + modulus + b"\x01\x00\x01"


def make(args):
    image = Path(args.image)
    if not image.is_file():
        raise SystemExit(f"{image}: not a regular file")
    if args.generation <= 0:
        raise SystemExit("require a positive generation")
    image_bytes = image.stat().st_size
    if image_bytes <= 0:
        raise SystemExit(f"{image}: empty")
    block_count = (image_bytes + BLOCK_BYTES - 1) // BLOCK_BYTES
    anchor = public_anchor(Path(args.public_key))
    if len(anchor) != ANCHOR_BYTES:
        raise SystemExit(f"anchor is {len(anchor)} B, require {ANCHOR_BYTES}")

    out = Path(args.output)
    out.mkdir(parents=True, exist_ok=True)
    table = out / "hashes.bin.tmp"
    image_hash, table_hash = hashlib.sha256(), hashlib.sha256()
    done = 0
    with image.open("rb") as stream, table.open("wb") as hashes:
        while done < image_bytes:
            want = min(BLOCK_BYTES, image_bytes - done)
            data = stream.read(want)
            if len(data) != want:
                raise SystemExit(f"{image}: short read at {done}")
            digest = hashlib.sha256(data).digest()
            image_hash.update(data)
            table_hash.update(digest)
            hashes.write(digest)
            done += want
        if stream.read(1):
            raise SystemExit(f"{image}: grew past its declared size")

    header = struct.pack("<8s4I2Q16s32s32s32sQ", MAGIC, VERSION, HEADER_BYTES, BLOCK_BYTES, 0,
                         image_bytes, block_count, uuid.UUID(str(args.volume_uuid)).bytes,
                         image_hash.digest(), table_hash.digest(), hashlib.sha256(anchor).digest(),
                         args.generation)
    if len(header) != HEADER_BYTES:
        raise SystemExit(f"header is {len(header)} B")
    (out / "header.bin").write_bytes(header)
    (out / "trusted-key.bin").write_bytes(anchor)
    signature = out / "signature.bin"
    # The only step that reads the private key, by path, and it never leaves openssl.
    subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(args.private_key),
                    "-out", str(signature), str(out / "header.bin")], check=True)
    signature_bytes = signature.read_bytes()
    if len(signature_bytes) != SIGNATURE_BYTES:
        raise SystemExit(f"signature is {len(signature_bytes)} B, require {SIGNATURE_BYTES}")
    subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(args.public_key),
                    "-signature", str(signature), str(out / "header.bin")],
                   check=True, capture_output=True)

    manifest = out / "manifest.bin"
    with manifest.open("wb") as envelope:
        envelope.write(header)
        envelope.write(signature_bytes)
        with table.open("rb") as hashes:
            for chunk in iter(lambda: hashes.read(1 << 20), b""):
                envelope.write(chunk)
    table.unlink()
    expected = HEADER_BYTES + SIGNATURE_BYTES + 32 * block_count
    if manifest.stat().st_size != expected:
        raise SystemExit(f"{manifest}: {manifest.stat().st_size} B, expected {expected}")

    record = dict(
        version=VERSION, block_bytes=BLOCK_BYTES, image_bytes=image_bytes, block_count=block_count,
        volume_uuid=str(args.volume_uuid).upper(), generation=args.generation,
        image_sha256=image_hash.hexdigest(), hash_table_sha256=table_hash.hexdigest(),
        trusted_key_sha256=hashlib.sha256(anchor).hexdigest(),
        manifest_sha256=hashlib.sha256(manifest.read_bytes()).hexdigest(),
        manifest_bytes=manifest.stat().st_size,
        signature_algorithm="RSA3072-PKCS1v1.5-SHA256", signature_verified_by_openssl=True,
        image_modified=False, hardware_tested=False, boot_root_authenticated=False)
    (out / "manifest.json").write_text(json.dumps(record, indent=2) + "\n")
    print(json.dumps(record, indent=2))


def bundle(args):
    directories = [Path(d) for d in args.members]
    if not 1 <= len(directories) <= 15:
        raise SystemExit(f"{len(directories)} policies: the loader's entry and the bundle hold one or more")
    envelopes, anchors = [], set()
    for directory in directories:
        manifest = directory / "manifest.bin"
        anchor = (directory / "trusted-key.bin").read_bytes()
        if len(anchor) != ANCHOR_BYTES:
            raise SystemExit(f"{directory}: trusted-key.bin is {len(anchor)} B, require the complete anchor")
        record = json.loads((directory / "manifest.json").read_text())
        data = manifest.read_bytes()
        if len(data) != record["manifest_bytes"]:
            raise SystemExit(f"{manifest}: {len(data)} B does not match its record")
        if data[56:88].hex() != record["image_sha256"] or data[120:152].hex() != hashlib.sha256(anchor).hexdigest():
            raise SystemExit(f"{manifest}: envelope does not describe the recorded image and anchor")
        envelopes.append(data)
        anchors.add(anchor)
    if len(anchors) != 1:
        raise SystemExit("the policies do not share one owner anchor")

    cursor = 32 + 16 * len(envelopes)
    table = b"".join(struct.pack("<QQ", cursor + sum(len(e) for e in envelopes[:i]), len(e))
                     for i, e in enumerate(envelopes))
    total = cursor + sum(len(e) for e in envelopes)
    out = Path(args.output)
    out.write_bytes(struct.pack("<8sQQQ", BUNDLE_MAGIC, BUNDLE_VERSION, len(envelopes), total)
                    + table + b"".join(envelopes))
    print(f"{out}: {total} bytes, {len(envelopes)} policies, anchor sha256 "
          f"{hashlib.sha256(next(iter(anchors))).hexdigest()}")


def anchor(args):
    """RootAnchor.c: the anchor bytes, and the linked-manifest placeholder NativeVirtioBlock expects."""
    public_key = Path(args.public_key)
    raw = public_anchor(public_key)
    body = ",".join(str(b) for b in raw)
    Path(args.output).write_text(
        "/* Generated by base/tools/mk-root-policy.py: the owner's public anchor only.\n"
        " * The signed envelope arrives through /chosen/memory-map/RootPolicies, so the linked\n"
        " * manifest is empty until a kit links one in (VerifiedRoot's probe does). */\n"
        "#include <stdint.h>\n"
        f"const uint8_t verified_root_key[{ANCHOR_BYTES}] = {{{body}}};\n"
        "const uint8_t verified_root_manifest[1] = {0};\n"
        "const uint64_t verified_root_manifest_bytes = 0;\n")
    print(f"{args.output}: anchor {ANCHOR_BYTES} B, sha256 {hashlib.sha256(raw).hexdigest()}")


def main():
    parser = argparse.ArgumentParser(description="owner-signed VerifiedRoot policies")
    sub = parser.add_subparsers(dest="command", required=True)

    make_parser = sub.add_parser("make", help="sign one image's ordered block hashes")
    make_parser.add_argument("--image", required=True, help="the original image, read in place")
    make_parser.add_argument("--private-key", required=True, help="the owner key; only openssl reads it")
    make_parser.add_argument("--public-key", required=True)
    make_parser.add_argument("--volume-uuid", type=uuid.UUID, required=True)
    make_parser.add_argument("--generation", type=int, default=1)
    make_parser.add_argument("--output", required=True, help="the policy directory")
    make_parser.set_defaults(function=make)

    bundle_parser = sub.add_parser("bundle", help="pack policy envelopes into VROOTB01")
    bundle_parser.add_argument("--output", required=True)
    bundle_parser.add_argument("members", nargs="+", help="policy directories, in role order")
    bundle_parser.set_defaults(function=bundle)

    anchor_parser = sub.add_parser("anchor", help="emit RootAnchor.c for the public key")
    anchor_parser.add_argument("--public-key", required=True)
    anchor_parser.add_argument("--output", required=True)
    anchor_parser.set_defaults(function=anchor)

    args = parser.parse_args()
    args.function(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
