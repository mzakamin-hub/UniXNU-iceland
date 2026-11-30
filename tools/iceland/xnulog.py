#!/usr/bin/env python3
"""The pre-made log file of the iceland XNU loader (\\EFI\\iceland-xnu\\xnulog.bin).

The loader writes its log and the kernel's into this file's blocks after the header, and only after it
has found, by a raw read of the ESP, this very header at first_lba (xnuloader/loader.c, esp_log_init).

  xnulog.py header FIRST_LBA BLOCKS BLOCK_SIZE [TAG_HEX]   the header block, to stdout
  xnulog.py fat-extent IMAGE PATH_IN_IMAGE                 first LBA + block count of a contiguous file in a
                                                           FAT image (QEMU tests; mtools' mshowfat)
  xnulog.py text FILE                                      the log text of a read-back xnulog.bin
  xnulog.py export FILE OUT                                20pc: the packed pipeline cache the loader put into the
                                                           file's second half ("SHEXP001", for gpu2/tools/m2vpack.py)
"""
import os, re, struct, subprocess, sys

MAGIC = b"ICELAND-XNULOG01"
EXP_MAGIC = b"ICELAND-XNUEXP01"
EXP_AT = 4 << 20        # bytes into the data part (the log takes at most the first 4 MB: the loader's out_buf)


def header(first_lba, blocks, block_size, tag=None):
    tag = tag if tag is not None else os.urandom(32)
    h = MAGIC + struct.pack("<QQII", first_lba, blocks, block_size, 0) + tag
    return h + b"\0" * (block_size - len(h))


def fat_extent(image, path):
    bs = open(image, "rb").read(512)
    bytes_per_sector, spc, reserved, nfats = struct.unpack_from("<HBHB", bs, 11)
    root_entries, total16, _, fatsz16 = struct.unpack_from("<HHBH", bs, 17)
    fatsz = fatsz16 or struct.unpack_from("<I", bs, 36)[0]
    root_secs = (root_entries * 32 + bytes_per_sector - 1) // bytes_per_sector
    data_start = reserved + nfats * fatsz + root_secs
    out = subprocess.run(["mshowfat", "-i", image, "::" + path], capture_output=True, text=True, check=True).stdout
    runs = re.findall(r"<(\d+)(?:-(\d+))?>", out)
    if len(runs) != 1:
        sys.exit("not contiguous: %s" % out.strip())
    first, last = int(runs[0][0]), int(runs[0][1] or runs[0][0])
    lba = data_start + (first - 2) * spc
    return lba, (last - first + 1) * spc, bytes_per_sector


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "header":
        tag = bytes.fromhex(sys.argv[5]) if len(sys.argv) > 5 else None
        sys.stdout.buffer.write(header(int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), tag))
    elif cmd == "fat-extent":
        print("%d %d %d" % fat_extent(sys.argv[2], sys.argv[3]))
    elif cmd == "text":
        d = open(sys.argv[2], "rb").read()
        bsz = struct.unpack_from("<I", d, 32)[0] if d[:16] == MAGIC else 512
        body = d[bsz:bsz + EXP_AT]      # (the second half may hold a pipeline-cache export)
        # with a kernel log the loader ends it with the marker (the kernel's buffer holds binary parts, e.g. the
        # panic's stackshot); a loader-only log ends at its NUL. The loader's own text has no NUL, so the kernel
        # log's separator must come before the first NUL: else this run has no kernel log, and an end marker
        # further on is a stale one of an earlier run (the file is overwritten in place, never truncated)
        nul = body.find(b"\0")
        head = body if nul < 0 else body[:nul]
        end = body.find(b"\n== END OF LOG ==\n") if b"\n== KERNEL LOG" in head else -1
        body = body[:end + 18] if end >= 0 else head
        text = bytes(c for c in body if c in (9, 10) or 32 <= c < 127 or c >= 128)
        sys.stdout.write(text.decode("utf-8", "replace"))
    elif cmd == "export":
        d = open(sys.argv[2], "rb").read()
        bsz = struct.unpack_from("<I", d, 32)[0] if d[:16] == MAGIC else 512
        at = bsz + EXP_AT
        if d[at:at + 16] != EXP_MAGIC:
            sys.exit("no export in this file (no header at %d)" % at)
        length, fnv = struct.unpack_from("<QQ", d, at + 16)
        # the header takes one of the loader's blocks (U-Boot's block size, at most 4096): find the pack after it
        start = next((at + b for b in (512, 1024, 2048, 4096) if d[at + b:at + b + 8] == b"SHEXP001"), None)
        if start is None:
            sys.exit("an export header but no SHEXP001 after it")
        blob = d[start:start + length]
        h = 0xcbf29ce484222325
        for c in blob:
            h = ((h ^ c) * 0x100000001b3) & 0xffffffffffffffff
        if len(blob) != length or h != fnv:
            sys.exit("export damaged: %d of %d bytes, fnv %x, header says %x" % (len(blob), length, h, fnv))
        open(sys.argv[3], "wb").write(blob)
        print("export: %d bytes (fnv %x) -> %s" % (length, fnv, sys.argv[3]))
    else:
        sys.exit(__doc__)
