#!/bin/bash
# SPDX-License-Identifier: MIT
# The PC proof of W1's writer (w1-write.py) and driver (w1-run.sh): never a real disk. A test root shaped like the
# tablet's: dev/sdb, a sparse file of LUN 0's size (61853696 x 4096) holding LUN 0's GPT as the read-only inventory's
# sfdisk dump has it (userdata-nbd.py's Lun0 builds the blocks); dev/sdb15, a sparse file of userdata's size with
# "old" content (random blocks where BlissROM's ciphertext would be); the udev links, sysfs and /proc files the writer
# reads. Then the refusals, the dry run on the real manifest (18 GB streamed and checked), stream faults, a write and
# the driver's gate.
#   w1-test.sh IMAGE_DIR LUN0_SFDISK_DUMP OUT_DIR [OS_LIMIT_MIB]
# The write runs a reduced copy of the manifest (os-a and systemos-a cut to OS_LIMIT_MIB, default 64, their SHA-256
# recomputed): everything else is the real image's. The big sparse files are removed at the end.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
IMG=$(realpath "${1:?image dir}"); DUMP=$(realpath "${2:?sfdisk dump}"); OUT=${3:?out dir}; LIMIT=${4:-64}
mkdir -p "$OUT"; OUT=$(realpath "$OUT")
F=$OUT/fixture
W="python3 -I $HERE/w1-write.py"
REAL_SHA=$(sha256sum "$IMG/userdata.json" | cut -d' ' -f1)
pass=0; fail=0
result() { if [ "$1" = "$2" ]; then echo "PASS  $3 (exit $1)"; pass=$((pass + 1)); else echo "FAIL  $3 (exit $1, expected $2)"; fail=$((fail + 1)); fi; }

echo "== fixture ($F)"
rm -rf "$F"; mkdir -p "$F"
python3 -I - "$F" "$DUMP" "$IMG" "$HERE/userdata-nbd.py" <<'PY'
import importlib.util, json, os, random, sys
F, dump, img, nbd = sys.argv[1:5]
spec = importlib.util.spec_from_file_location('udnbd', nbd)
m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
BLOCK, PART_FIRST, PART_BLOCKS, DISK = 4096, 36683776, 25169659, 61853696
class U: size = PART_BLOCKS * BLOCK
lun = m.Lun0(dump, U())
os.makedirs(f'{F}/dev/disk/by-partlabel'); os.makedirs(f'{F}/dev/disk/by-partuuid')
with open(f'{F}/dev/sdb', 'wb') as f:
    f.truncate(DISK * BLOCK)
    for off, data in lun.fixed:
        f.seek(off); f.write(data)
rnd = random.Random(20261113)
man = json.load(open(f'{img}/userdata.json'))
with open(f'{F}/dev/sdb15', 'wb') as f:
    f.truncate(PART_BLOCKS * BLOCK)
    f.write(rnd.randbytes(1 << 20))                     # "BlissROM's f2fs ciphertext" at the head
    for r in man['ranges']:
        f.seek(r['offset']); f.write(rnd.randbytes(BLOCK))
os.symlink('../../sdb15', f'{F}/dev/disk/by-partlabel/userdata')
os.symlink('../../sdb15', f'{F}/dev/disk/by-partuuid/00000000-0000-0000-0000-000000000000')
os.symlink('../../sdb16', f'{F}/dev/disk/by-partlabel/fedora')
open(f'{F}/dev/sdb16', 'wb').close()
def w(p, s):
    os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'w').write(s + '\n')
w(f'{F}/sys/block/sdb/size', str(DISK * 8)); w(f'{F}/sys/block/sdb/dev', '8:16')
w(f'{F}/sys/block/sdb/queue/logical_block_size', '4096'); w(f'{F}/sys/block/sdb/uevent', 'MAJOR=8\nMINOR=16\nDEVNAME=sdb\nDEVTYPE=disk')
for n, num, start, size, name, mn in (('sdb15', 15, PART_FIRST, PART_BLOCKS, 'userdata', 31), ('sdb16', 16, 3953388, 32730388, 'fedora', 32)):
    d = f'{F}/sys/block/sdb/{n}'
    w(f'{d}/partition', str(num)); w(f'{d}/start', str(start * 8)); w(f'{d}/size', str(size * 8)); w(f'{d}/dev', f'8:{mn}')
    w(f'{d}/uevent', f'MAJOR=8\nMINOR={mn}\nDEVNAME={n}\nDEVTYPE=partition\nPARTN={num}\nPARTNAME={name}')
    os.makedirs(f'{d}/holders')
os.makedirs(f'{F}/sys/class/block')
for n, t in (('sdb', '../../block/sdb'), ('sdb15', '../../block/sdb/sdb15'), ('sdb16', '../../block/sdb/sdb16')):
    os.symlink(t, f'{F}/sys/class/block/{n}')
w(f'{F}/proc/self/mountinfo', '\n'.join([
    '23 1 253:3 /fedora-root / rw,relatime shared:1 - btrfs /dev/mapper/iceland-fedorap3 rw',
    '40 23 253:2 / /bootfs rw,relatime shared:20 - ext4 /dev/mapper/iceland-fedorap2 rw',
    '41 23 253:1 / /boot/efi rw,relatime shared:21 - vfat /dev/mapper/iceland-fedorap1 rw']))
w(f'{F}/proc/swaps', 'Filename\t\t\t\tType\t\tSize\t\tUsed\t\tPriority\n/dev/zram0                              partition\t8388604\t\t0\t\t100')
print('fixture: dev/sdb', DISK, 'blocks (', lun.summary, '); dev/sdb15', PART_BLOCKS, 'blocks')
PY
marks() { python3 -I - "$F/dev/sdb15" "$IMG/userdata.json" <<'PY'
import hashlib, json, sys
f = open(sys.argv[1], 'rb'); h = hashlib.sha256()
for r in json.load(open(sys.argv[2]))['ranges']:
    f.seek(r['offset']); h.update(f.read(4096))
f.seek(0); h.update(f.read(1 << 20)); print(h.hexdigest())
PY
}
lun0sum() { python3 -I -c 'import hashlib,sys; f=open(sys.argv[1],"rb"); a=f.read(6*4096); f.seek((61853696-5)*4096); print(hashlib.sha256(a+f.read(5*4096)).hexdigest())' "$F/dev/sdb"; }
M0=$(marks); G0=$(lun0sum)
echo "old content marks $M0; LUN 0 GPT blocks $G0"

echo "== the reduced manifest for the write (os-a, systemos-a cut to $LIMIT MiB)"
S=$OUT/image-small; rm -rf "$S"; mkdir -p "$S"; ln -s "$IMG/userdata.img" "$S/userdata.img"
python3 -I - "$IMG/userdata.json" "$S/userdata.json" "$LIMIT" <<'PY'
import hashlib, json, sys
m = json.load(open(sys.argv[1])); cut = int(sys.argv[3]) << 20
for r in m['ranges']:
    if r['source']['file'] != 'userdata.img' and r['bytes'] > cut:
        h = hashlib.sha256(); f = open(r['source']['file'], 'rb'); f.seek(r['source']['offset']); h.update(f.read(cut))
        r['bytes'], r['sha256'] = cut, h.hexdigest()
        r['name'] += f' (first {sys.argv[3]} MiB: test)'
m['write'] = {'ranges': len(m['ranges']), 'bytes': sum(r['bytes'] for r in m['ranges'])}
json.dump(m, open(sys.argv[2], 'w'), indent=1); open(sys.argv[2], 'a').write('\n')
print('reduced manifest:', m['write'])
PY
SMALL_SHA=$(sha256sum "$S/userdata.json" | cut -d' ' -f1)

echo "################ refusals: each must exit 2 with nothing written"
refuse() {      # name, the refusal text expected, a setup command, its undo
	local name=$1 expect=$2 setup=$3 undo=$4
	eval "$setup"
	$W emit "$S" 2>/dev/null | $W write --manifest-sha256 "${SHA_OVERRIDE:-$SMALL_SHA}" --test-root "$F" > "$OUT/refuse-$name.txt" 2>&1
	local rc=${PIPESTATUS[1]}
	eval "$undo"
	grep -h 'W1 REFUSED' "$OUT/refuse-$name.txt" | cut -c1-200
	grep -q "W1 REFUSED: .*$expect" "$OUT/refuse-$name.txt" || rc="$rc, not for \"$expect\""
	result "$rc" 2 "refused: $name"
}
refuse wrong-manifest-sha 'not the confirmed' 'SHA_OVERRIDE=$(printf %064d 0)' 'unset SHA_OVERRIDE'
refuse no-partlabel 'by-partlabel/userdata is not there' 'mv $F/dev/disk/by-partlabel/userdata $F/pl.bak' 'mv $F/pl.bak $F/dev/disk/by-partlabel/userdata'
refuse partuuid-elsewhere 'by-partuuid' 'ln -sfn ../../sdb16 $F/dev/disk/by-partuuid/00000000-0000-0000-0000-000000000000' 'ln -sfn ../../sdb15 $F/dev/disk/by-partuuid/00000000-0000-0000-0000-000000000000'
refuse sysfs-start 'at 36683777' 'echo $((36683777 * 8)) > $F/sys/block/sdb/sdb15/start' 'echo $((36683776 * 8)) > $F/sys/block/sdb/sdb15/start'
refuse sysfs-size '25169658 blocks' 'echo $((25169658 * 8)) > $F/sys/block/sdb/sdb15/size' 'echo $((25169659 * 8)) > $F/sys/block/sdb/sdb15/size'
refuse parent-size 'not 61853696' 'echo $((61853695 * 8)) > $F/sys/block/sdb/size' 'echo $((61853696 * 8)) > $F/sys/block/sdb/size'
refuse block-512 'logical block size 512' 'echo 512 > $F/sys/block/sdb/queue/logical_block_size' 'echo 4096 > $F/sys/block/sdb/queue/logical_block_size'
refuse partname "PARTNAME 'userdatb'" 'sed -i s/PARTNAME=userdata/PARTNAME=userdatb/ $F/sys/block/sdb/sdb15/uevent' 'sed -i s/PARTNAME=userdatb/PARTNAME=userdata/ $F/sys/block/sdb/sdb15/uevent'
refuse two-userdata "'sdb15', 'sdb16'" 'sed -i s/PARTNAME=fedora/PARTNAME=userdata/ $F/sys/block/sdb/sdb16/uevent' 'sed -i "s/PARTNAME=userdata/PARTNAME=fedora/" $F/sys/block/sdb/sdb16/uevent'
refuse mounted 'is mounted' 'echo "99 23 8:31 / /mnt rw - f2fs /dev/sdb15 rw" >> $F/proc/self/mountinfo' 'sed -i "/^99 23 8:31/d" $F/proc/self/mountinfo'
refuse holder 'has holders' 'mkdir $F/sys/block/sdb/sdb15/holders/dm-7' 'rmdir $F/sys/block/sdb/sdb15/holders/dm-7'
refuse swap 'is swap' 'echo "/dev/sdb15 partition 1 0 -2" >> $F/proc/swaps' 'sed -i "/sdb15/d" $F/proc/swaps'
refuse partition-file-short 'the device is' 'truncate -s $((25169658 * 4096)) $F/dev/sdb15' 'truncate -s $((25169659 * 4096)) $F/dev/sdb15'
# GPT changes in the LUN 0 file: the userdata entry's GUID, then fedora's start (CRCs recomputed: a GPT that is valid
# but not the inventory's)
gptedit() { python3 -I - "$F/dev/sdb" "$1" <<'PY'
import struct, sys, uuid, zlib
path, what = sys.argv[1], sys.argv[2]
f = open(path, 'r+b'); B = 4096; LAST = 61853695
def fix(hdr_lba):
    f.seek(hdr_lba * B); ent_lba = struct.unpack('<Q', f.read(80)[72:80])[0]
    f.seek(ent_lba * B); ents = bytearray(f.read(B))
    for i in range(32):
        nm = ents[i * 128 + 56:i * 128 + 128].decode('utf-16-le').rstrip('\0')
        if what == 'guid' and nm == 'userdata':
            ents[i * 128 + 16] ^= 1
        if what == 'guid-undo' and nm == 'userdata':
            ents[i * 128 + 16] ^= 1
        if what == 'backup-only' and hdr_lba == LAST and nm == 'userdata':    # (twice = undone)
            ents[i * 128 + 16] ^= 1
        if what in ('fedora', 'fedora-undo') and nm == 'fedora':
            v = struct.unpack_from('<Q', ents, i * 128 + 32)[0]
            struct.pack_into('<Q', ents, i * 128 + 32, v + (1 if what == 'fedora' else -1))
    f.seek(ent_lba * B); f.write(ents)
    f.seek(hdr_lba * B); h = bytearray(f.read(B))
    struct.pack_into('<I', h, 88, zlib.crc32(bytes(ents[:32 * 128])) & 0xffffffff)
    struct.pack_into('<I', h, 16, 0); struct.pack_into('<I', h, 16, zlib.crc32(bytes(h[:92])) & 0xffffffff)
    f.seek(hdr_lba * B); f.write(h)
fix(1); fix(LAST)
PY
}
refuse gpt-userdata-guid 'userdata is' 'gptedit guid' 'gptedit guid-undo'
refuse gpt-fedora-moved 'fedora is' 'gptedit fedora' 'gptedit fedora-undo'
refuse gpt-backup-differs 'backup GPT' 'gptedit backup-only' 'gptedit backup-only'
refuse range-outside-partition 'outside the partition' 'cp $S/userdata.json $S/u.bak; python3 -I -c "import json,sys; p=sys.argv[1]; m=json.load(open(p)); m[\"ranges\"][-1][\"offset\"]=25169659*4096-4096; m[\"ranges\"][-1][\"bytes\"]=8192; m[\"write\"][\"bytes\"]=sum(r[\"bytes\"] for r in m[\"ranges\"]); json.dump(m,open(p,\"w\"))" $S/userdata.json; SHA_OVERRIDE=$(sha256sum $S/userdata.json | cut -d" " -f1)' 'mv $S/u.bak $S/userdata.json; unset SHA_OVERRIDE'
printf 'not a W1 stream at all, padded to be long enough........' | $W write --manifest-sha256 "$SMALL_SHA" --test-root "$F" \
	> "$OUT/refuse-stream-mark.txt" 2>&1; rc=$?
grep -h 'W1 REFUSED' "$OUT/refuse-stream-mark.txt"; grep -q 'W1 mark' "$OUT/refuse-stream-mark.txt" || rc="$rc?"
result "$rc" 2 "refused: a stream without the W1 mark"
M1=$(marks); G1=$(lun0sum)
[ "$M1" = "$M0" ] && [ "$G1" = "$G0" ] && r=0 || r=1; result $r 0 "after the refusals: userdata's old content and LUN 0's GPT unchanged"

echo "################ dry run, the REAL manifest (all 10 ranges, 18 GB streamed and checked; nothing written)"
$W emit "$IMG" | $W write --manifest-sha256 "$REAL_SHA" --dry-run --test-root "$F" > "$OUT/dryrun-real.txt" 2>&1
rc=${PIPESTATUS[1]}; cat "$OUT/dryrun-real.txt"
result $rc 0 "dry run on the real manifest"
[ "$(marks)" = "$M0" ] && r=0 || r=1; result $r 0 "dry run: nothing written"

echo "################ stream faults (partial writes: they stop at the bad range)"
CORRUPT_AT=$(python3 -I -c 'import os,sys; print(16 + 8 + os.path.getsize(sys.argv[1]) + 24576 + 1000)' "$S/userdata.json")
$W emit "$S" | python3 -I -c '
import sys
at = int(sys.argv[1]); i = 0; o = sys.stdout.buffer
while True:
    b = sys.stdin.buffer.read(1 << 20)
    if not b: break
    if i <= at < i + len(b):
        b = bytearray(b); b[at - i] ^= 0x01; b = bytes(b)
    i += len(b); o.write(b)
' "$CORRUPT_AT" | $W write --manifest-sha256 "$SMALL_SHA" --test-root "$F" > "$OUT/fault-flip.txt" 2>&1
rc=${PIPESTATUS[2]}; grep -E 'wrote range|STOPPED|VERDICT|range  [0-9]' "$OUT/fault-flip.txt" | cut -c1-200
result $rc 1 "one byte flipped in macos-boot's stream: FAIL, stopped at range 2"
grep -q "wrote range 3/" "$OUT/fault-flip.txt" && r=1 || r=0; result $r 0 "ranges after the bad one were not written"
$W emit "$S" | head -c 600000000 | $W write --manifest-sha256 "$SMALL_SHA" --test-root "$F" > "$OUT/fault-short.txt" 2>&1
rc=${PIPESTATUS[2]}; grep -E 'STOPPED|VERDICT' "$OUT/fault-short.txt" | cut -c1-200
result $rc 1 "the stream cut at 600 MB: FAIL"

echo "################ the write (reduced manifest), then an independent re-hash"
$W emit "$S" | $W write --manifest-sha256 "$SMALL_SHA" --test-root "$F" > "$OUT/write-small.txt" 2>&1
rc=${PIPESTATUS[1]}; cat "$OUT/write-small.txt"
result $rc 0 "the write: PASS"
python3 -I - "$F/dev/sdb15" "$S/userdata.json" <<'PY' > "$OUT/write-small-rehash.txt"
import hashlib, json, sys
f = open(sys.argv[1], 'rb'); bad = 0
for r in json.load(open(sys.argv[2]))['ranges']:
    f.seek(r['offset']); h = hashlib.sha256(); left = r['bytes']
    while left:
        b = f.read(min(left, 8 << 20)); h.update(b); left -= len(b)
    ok = h.hexdigest() == r['sha256']; bad += not ok
    print(f'{"EQUAL" if ok else "DIFFERS"} {r["name"]} @{r["offset"]:#x} +{r["bytes"]}')
f.seek(4096); print('block 1:', f.read(8)); print('bad', bad)
PY
cat "$OUT/write-small-rehash.txt"
grep -q '^bad 0$' "$OUT/write-small-rehash.txt" && r=0 || r=1; result $r 0 "independent re-hash of the partition file = the manifest"
[ "$(lun0sum)" = "$G0" ] && r=0 || r=1; result $r 0 "LUN 0's GPT blocks unchanged"

echo "################ the driver (w1-run.sh, W1_TEST_ROOT: no ssh)"
bash "$HERE/w1-run.sh" --manifest-sha256 "$SMALL_SHA" --image "$S" > "$OUT/run-noflag.txt" 2>&1; rc=$?
cat "$OUT/run-noflag.txt"; result $rc 3 "w1-run.sh without --dry-run / --i-have-the-owners-yes: nothing done"
W1_TEST_ROOT=$F bash "$HERE/w1-run.sh" --i-have-the-owners-yes --manifest-sha256 "$REAL_SHA" --image "$S" --out "$OUT/run-wrongsha" > /dev/null 2>&1; rc=$?
tail -2 "$OUT/run-wrongsha/w1-run.log"; result $rc 2 "w1-run.sh with a manifest SHA-256 that is not the image's: stops"
W1_TEST_ROOT=$F bash "$HERE/w1-run.sh" --dry-run --manifest-sha256 "$SMALL_SHA" --image "$S" --out "$OUT/run-dryrun" > /dev/null 2>&1; rc=$?
grep -E 'DRY RUN|range ' "$OUT/run-dryrun/w1-run.log" | cut -c1-220; result $rc 0 "w1-run.sh --dry-run (after the write: every range already the image)"
W1_TEST_ROOT=$F bash "$HERE/w1-run.sh" --i-have-the-owners-yes --manifest-sha256 "$SMALL_SHA" --image "$S" --out "$OUT/run-write" > /dev/null 2>&1; rc=$?
grep -E 'VERDICT|W1 RUN' "$OUT/run-write/w1-run.log" | cut -c1-220; result $rc 0 "w1-run.sh --i-have-the-owners-yes: PASS"

echo "################ $pass passed, $fail failed"
du -sh "$F" 2>/dev/null
rm -f "$F/dev/sdb" "$F/dev/sdb15"
[ $fail = 0 ]
