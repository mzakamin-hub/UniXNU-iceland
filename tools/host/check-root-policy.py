#!/usr/bin/env python3
"""Check an owner-signed VerifiedRoot policy against the original image, in place, and name the boot set.

usage: check-root-policy.py verify  --manifest FILE --image FILE --volume-uuid UUID
                                   [--trusted-key FILE] [--public-key FILE]
                                   [--minimum-generation 1] [--output verification.json]
       check-root-policy.py boot-set --os-manifest FILE --systemos-manifest FILE [--output FILE]

Stage S5, BRINGUP-PLAN-UNIXNU-WAY.md section 3 ("Block verification: VerifiedRoot") and D14. This is
the offline half of VerifiedRoot's tools/verify_image.py (974f043) without the kit's C library: the
kit's reader authenticates the 160-byte header with the anchor and RSA-3072, then every block; here
openssl does the signature and Python the block hashes, and the assertions are the same ones
src/verified_root.c makes:

  * the header's magic, version, header size, block size, reserved word and generation;
  * image_bytes equals the image's actual size, block_count equals ceil(image_bytes / 4096), and the
    envelope's length equals 544 + 32 * block_count;
  * the 395-byte anchor: magic, a 3072-bit modulus with the top bit set and an odd low byte, the
    65537 exponent, and its SHA-256 equal to the header's anchor hash;
  * the RSA-3072 PKCS#1 v1.5 SHA-256 signature over the header, with openssl;
  * the hash table's SHA-256 equal to the header's table hash;
  * the volume UUID equal to the one the caller expects;
  * every 4 KiB block's SHA-256 equal to its table entry, and the image's SHA-256 equal to the
    header's image hash.

Nothing is written to the image: it is opened read-only and read in place. The report says what was
checked and never claims a boot (hardware_tested and boot_root_authenticated are false).

boot-set composes the value the kernel publishes for the owner image set, exactly as
offline-owner-boot-manifest.patch does:

    SHA-384("VerifiedRoot.OwnerBootSet.v1\0" || 01 || SHA-384(OS envelope)
                                            || 02 || SHA-384(SystemOS envelope))

Ported from VerifiedRoot (github.com/UniXNU/VerifiedRoot, 974f043), tools/verify_image.py and
src/verified_root.c, and UniXNU's scripts/check-owner-boot-manifest-checkpoints.py:15-23.
BSD-2-Clause-Patent. Our port: the reference scripts are read, never run.

Policies describe Apple images and carry the owner's signature: keep them under
${ICELAND_ROOT}/build/verified-root/, never in a repository.
"""
import argparse
import hashlib
import json
import re
import struct
import subprocess
import sys
import tempfile
import uuid
from pathlib import Path

HEADER_BYTES = 160
BLOCK_BYTES = 4096
SIGNATURE_BYTES = 384
ANCHOR_BYTES = 395
MAGIC = b"VROOT01\0"
KEY_MAGIC = b"VROOTKEY"
DOMAIN = b"VerifiedRoot.OwnerBootSet.v1\0"


def openssl(*args):
    return subprocess.run(["openssl", *args], check=True, capture_output=True, text=True).stdout


def check_anchor(anchor, public_key):
    """The 395-byte anchor: its shape, its key parameters, and that the key file is the same key."""
    if len(anchor) != ANCHOR_BYTES or anchor[:8] != KEY_MAGIC:
        raise SystemExit("the anchor is not 395 B beginning VROOTKEY")
    modulus = anchor[8:392]
    if not modulus[0] & 0x80 or not modulus[-1] & 1:
        raise SystemExit("the anchor's modulus is not an actual 3072-bit RSA modulus")
    if anchor[392:] != b"\x01\x00\x01":
        raise SystemExit("the anchor's exponent is not 65537")
    if public_key is None:
        return
    text = openssl("rsa", "-pubin", "-in", str(public_key), "-text", "-noout")
    if not re.search(r"(?:Exponent|exponent): 65537\b", text):
        raise SystemExit(f"{public_key}: the exponent is not 65537")
    line = openssl("rsa", "-pubin", "-in", str(public_key), "-modulus", "-noout").strip()
    if bytes.fromhex(line.split("=", 1)[1]) != modulus:
        raise SystemExit(f"{public_key}: the key does not match the anchor")


def verify(args):
    manifest_path = Path(args.manifest)
    image = Path(args.image)
    data = manifest_path.read_bytes()
    if len(data) < HEADER_BYTES + SIGNATURE_BYTES:
        raise SystemExit(f"{manifest_path}: {len(data)} B is shorter than the signed header")
    magic, version, header_bytes, block_bytes, reserved = struct.unpack_from("<8s4I", data, 0)
    image_bytes, block_count = struct.unpack_from("<QQ", data, 24)
    volume_uuid = data[40:56]
    image_sha256 = data[56:88]
    table_sha256 = data[88:120]
    anchor_sha256 = data[120:152]
    generation, = struct.unpack_from("<Q", data, 152)
    if magic != MAGIC or version != 1 or header_bytes != HEADER_BYTES or block_bytes != BLOCK_BYTES or reserved != 0:
        raise SystemExit(f"{manifest_path}: not a VROOT01 version-1, 160 B header, 4096 B block envelope")
    if generation < args.minimum_generation or generation == 0:
        raise SystemExit(f"{manifest_path}: generation {generation} is below {args.minimum_generation}")
    if not image.is_file():
        raise SystemExit(f"{image}: not a regular file")
    actual_bytes = image.stat().st_size
    if image_bytes != actual_bytes:
        raise SystemExit(f"{image}: {actual_bytes} B, the envelope signs {image_bytes} B")
    wanted_count = (actual_bytes + BLOCK_BYTES - 1) // BLOCK_BYTES
    if block_count != wanted_count:
        raise SystemExit(f"{manifest_path}: block_count {block_count}, expected {wanted_count}")
    if len(data) != HEADER_BYTES + SIGNATURE_BYTES + 32 * block_count:
        raise SystemExit(f"{manifest_path}: {len(data)} B, expected {HEADER_BYTES + SIGNATURE_BYTES + 32 * block_count}")

    anchor = Path(args.trusted_key).read_bytes()
    if hashlib.sha256(anchor).digest() != anchor_sha256:
        raise SystemExit(f"{args.trusted_key}: SHA-256 differs from the header's anchor hash")
    check_anchor(anchor, Path(args.public_key) if args.public_key else None)

    table = data[HEADER_BYTES + SIGNATURE_BYTES:]
    if hashlib.sha256(table).digest() != table_sha256:
        raise SystemExit(f"{manifest_path}: the hash table's SHA-256 differs from the header's")
    if volume_uuid != uuid.UUID(str(args.volume_uuid)).bytes:
        raise SystemExit(f"{manifest_path}: volume UUID {uuid.UUID(bytes=volume_uuid)} is not "
                         f"{args.volume_uuid}")

    with tempfile.TemporaryDirectory() as scratch:
        header = Path(scratch) / "header.bin"
        signature = Path(scratch) / "signature.bin"
        header.write_bytes(data[:HEADER_BYTES])
        signature.write_bytes(data[HEADER_BYTES:HEADER_BYTES + SIGNATURE_BYTES])
        try:
            subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(args.public_key),
                            "-signature", str(signature), str(header)],
                           check=True, capture_output=True)
        except subprocess.CalledProcessError:
            raise SystemExit(f"{manifest_path}: the RSA signature does not verify under {args.public_key}")

    image_hash = hashlib.sha256()
    with image.open("rb") as stream:
        for index in range(block_count):
            want = min(BLOCK_BYTES, image_bytes - index * BLOCK_BYTES)
            block = stream.read(want)
            if len(block) != want:
                raise SystemExit(f"{image}: short read at block {index}")
            if hashlib.sha256(block).digest() != table[index * 32:(index + 1) * 32]:
                raise SystemExit(f"{image}: block {index} does not match its signed hash")
            image_hash.update(block)
        if stream.read(1):
            raise SystemExit(f"{image}: grew past the signed bounds")
    if image_hash.digest() != image_sha256:
        raise SystemExit(f"{image}: the complete image's SHA-256 differs from the signed digest")

    report = dict(
        image_bytes=image_bytes, blocks_verified=block_count, image_sha256=image_hash.hexdigest(),
        volume_uuid=str(args.volume_uuid).upper(), generation=generation,
        trusted_key_sha256=hashlib.sha256(anchor).hexdigest(),
        manifest_sha256=hashlib.sha256(data).hexdigest(), hash_table_sha256=hashlib.sha256(table).hexdigest(),
        signature_algorithm="RSA3072-PKCS1v1.5-SHA256", signature_verified_by_openssl=True,
        every_block_verified_by_sha256=True, envelope_length_checked=True,
        original_image_read_in_place=True, original_image_modified=False,
        host_only=True, hardware_tested=False, boot_root_authenticated=False)
    if args.output:
        Path(args.output).write_text(json.dumps(report, indent=2) + "\n")
    print(f"PASS: {image_bytes} B, {block_count} blocks, image sha256 {image_hash.hexdigest()}, "
          f"uuid {report['volume_uuid']}, generation {generation}")
    print(f"PASS: anchor sha256 {report['trusted_key_sha256']}, table hash and RSA signature verified; "
          f"the image was read in place and not modified")


def boot_set(args):
    os_data = Path(args.os_manifest).read_bytes()
    systemos_data = Path(args.systemos_manifest).read_bytes()
    for name, data in (("OS", os_data), ("SystemOS", systemos_data)):
        if len(data) < HEADER_BYTES + SIGNATURE_BYTES or data[:8] != MAGIC:
            raise SystemExit(f"the {name} policy is not a VROOT01 envelope")
        block_count, = struct.unpack_from("<Q", data, 32)
        if len(data) != HEADER_BYTES + SIGNATURE_BYTES + 32 * block_count:
            raise SystemExit(f"the {name} policy's length is not its header's block count")
    digest = hashlib.sha384(DOMAIN + b"\x01" + hashlib.sha384(os_data).digest()
                            + b"\x02" + hashlib.sha384(systemos_data).digest()).hexdigest()
    record = dict(domain=DOMAIN[:-1].decode(), encoding="role 1 = OS, role 2 = SystemOS; "
                  "SHA-384 per complete envelope", expected_boot_manifest_hash=digest.upper(),
                  os_manifest_sha384=hashlib.sha384(os_data).hexdigest(),
                  systemos_manifest_sha384=hashlib.sha384(systemos_data).hexdigest())
    if args.output:
        Path(args.output).write_text(json.dumps(record, indent=2) + "\n")
    print(digest.upper())


def main():
    parser = argparse.ArgumentParser(description="check owner-signed VerifiedRoot policies offline")
    sub = parser.add_subparsers(dest="command", required=True)

    verify_parser = sub.add_parser("verify", help="authenticate one policy and every image block")
    verify_parser.add_argument("--manifest", required=True)
    verify_parser.add_argument("--image", required=True)
    verify_parser.add_argument("--volume-uuid", type=uuid.UUID, required=True)
    verify_parser.add_argument("--trusted-key", required=True, help="the 395-byte owner anchor")
    verify_parser.add_argument("--public-key", required=True, help="owner.pub.pem, for openssl")
    verify_parser.add_argument("--minimum-generation", type=int, default=1)
    verify_parser.add_argument("--output")
    verify_parser.set_defaults(function=verify)

    set_parser = sub.add_parser("boot-set", help="compose the owner image set's boot-manifest hash")
    set_parser.add_argument("--os-manifest", required=True)
    set_parser.add_argument("--systemos-manifest", required=True)
    set_parser.add_argument("--output")
    set_parser.set_defaults(function=boot_set)

    args = parser.parse_args()
    args.function(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
