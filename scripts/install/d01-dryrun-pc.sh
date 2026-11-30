#!/bin/bash
# INST69 d01: the install flow's dry run, PC ONLY, up to (not including) anything on the tablet. Nothing is written outside
# install6-9/logs; no ssh, no lock taken, no PAUSE file. It runs:
#   A  step1-macos-boot-local683.sh's section 1 (the PC checks of the image) on install-6.9's macos-boot.img, as its own copy
#   B  the S4 slot script s4-slot-i690-local.sh: bash -n, its refusal without the yes word, the diff against s4-slot-i689-local.sh
#   C  the pieces the slot calls: step1 / writer (= the writer the 6.8.9 write used), the helper scripts, the rollback image
#   D  check-line-storage.py on the i690r RAM-test line; the payload's unixnu.toml = the install line
#   E  where the blockers stand (the 642f4b87 bars, TABLET-FIRST) - read only
set -u
export MTOOLS_SKIP_CHECK=1 LC_ALL=C
B=${ICELAND_ROOT}/build
I=$B/install-s0
H=$I/install6-9
OUT=$B/private/install-s0/install-6.9
PREV=$B/private/install-s0/install-6.8.9
IMG=$OUT/macos-boot.img
SHA=$(cut -d' ' -f1 "$OUT/macos-boot.img.sha256")
SLOT=$H/scripts/s4-slot-i690-local.sh
R=$H/logs/dryrun-pc; mkdir -p "$R"
fail=0; bad() { echo "FAIL: $*"; fail=1; }
echo "== A step 1 section 1 (PC): $IMG"
[ "$(stat -c %s "$IMG")" = 536870912 ] || bad "image size $(stat -c %s "$IMG")"
got=$(sha256sum "$IMG" | cut -d' ' -f1)
[ "$got" = "$SHA" ] && echo "image: 536870912 bytes, sha256 $got (= macos-boot.img.sha256)" || bad "sha $got"
grep -q "IMG_SHA256=$SHA" "$SLOT" && echo "the slot script pins the same sha256" || bad "the slot script does not pin $SHA"
python3 -I - "$IMG" <<'EOF' || bad "not FAT32 / 4096-byte sectors"
import struct, sys
b = open(sys.argv[1], 'rb').read(512)
bps, = struct.unpack_from('<H', b, 11)
ok = b[510:512] == b'\x55\xaa' and bps == 4096 and b[82:87] == b'FAT32'
print('boot sector: bytes/sector %d, FAT32 %s, 55AA %s' % (bps, b[82:87] == b'FAT32', b[510:512] == b'\x55\xaa'))
sys.exit(0 if ok else 1)
EOF
for f in EFI/UniXNU/UniXNU.efi EFI/UniXNU/unixnu.toml EFI/UniXNU/Payloads/DarwinBoot.efi EFI/UniXNU/Payloads/kernel.macho; do
	mdir -i "$IMG" "::/$f" > /dev/null 2>&1 || bad "no /$f"
done
mtype -i "$IMG" ::/EFI/UniXNU/unixnu.toml > "$R/unixnu.toml"
grep -q 'reenter-uboot=1' "$R/unixnu.toml" && bad "reenter-uboot=1 in unixnu.toml"
grep -q 'reset-after=' "$R/unixnu.toml" && bad "reset-after= in unixnu.toml (a test payload)"
LINE=$(sed -n 's/^args = "\(.*\)"$/\1/p' "$R/unixnu.toml" | head -1)
case " $LINE " in *" epoch="*) bad "epoch= on the line";; esac
echo "files: UniXNU.efi, unixnu.toml, DarwinBoot.efi, kernel.macho present; line ${#LINE} B, no epoch=, no reenter-uboot=1, no reset-after="
WANT=$(python3 -I -c 'import sys, tomllib; print(" ".join(tomllib.load(open(sys.argv[1], "rb"))["payload"]["kernel_args"]))' $H/install-6.9-args-tablet.toml)
[ "$LINE" = "$WANT" ] && echo "unixnu.toml line = install-6.9-args-tablet.toml (68 words)" || bad "unixnu.toml line differs from the args file"
echo "== the macos-boot files vs install-6.8.9's (what the write changes)"
diff <(sed -n '/hashed from the image/,$p' "$PREV/macos-boot-listing.txt" | grep EFI) \
     <(sed -n '/hashed from the image/,$p' "$OUT/macos-boot-listing.txt" | grep EFI) | grep '^[<>]' | sed 's/^</  6.8.9:/; s/^>/  6.9:  /'

echo "== B the S4 slot script"
bash -n "$SLOT" && echo "bash -n OK: $SLOT $(sha256sum "$SLOT" | cut -c1-16)" || bad "bash -n $SLOT"
out=$(bash "$SLOT" 2>&1); rc=$?
[ $rc = 9 ] && echo "without the yes word: exit 9, '$out' (nothing ran)" || bad "the slot without the yes word gave exit $rc: $out"
diff $I/s4/s4-slot-i689-local.sh "$SLOT" > "$R/slot-vs-i689.diff"; echo "diff vs s4-slot-i689-local.sh: $(grep -c '^[<>]' "$R/slot-vs-i689.diff") lines -> $R/slot-vs-i689.diff"
grep -E '^[<>] (\[|export|bash|grep|timeout|LOG|touch|pgrep|rm)' "$R/slot-vs-i689.diff" | head -20

echo "== C what the slot calls"
S=${LEAD_DIR}
for f in $I/s4/step1-macos-boot-local683.sh $I/s4/iw-range-write.py $S/lead7/q7-s2.sh $S/s8p_outside_v2.sh $S/install-fable/ro-baseline.sh; do
	[ -f "$f" ] && echo "present: $f $(sha256sum "$f" | cut -c1-16)" || bad "missing $f"
done
bash -n $I/s4/step1-macos-boot-local683.sh && echo "bash -n OK: step1-macos-boot-local683.sh"
[ "$(sha256sum $I/s4/iw-range-write.py | cut -d' ' -f1)" = 3824f29e6444c8309d578d46197d8c1f973208629468c5554130e80207ea4f69 ] && \
	echo "writer = 3824f29e (the one the 6.8.9 write used on the tablet, s4-slot-20261128-085503.log)" || bad "the writer changed"
python3 -I -m py_compile $I/s4/iw-range-write.py 2>/dev/null; echo "writer py_compile exit $?"
grep -q "^outside: 5c286e82" $B/runs/s8p/tablet/outside-after-install-s4-i689.txt && echo "outside v2 after the 6.8.9 write: 5c286e82 (the slot's expected value)" || bad "no 5c286e82 record"
[ "$(sha256sum $PREV/macos-boot.img | cut -d' ' -f1)" = e2e7fcdc0d06791c79f5ab1b74fd07a03525680d7cbd6f4b21ea93457132a5d2 ] && \
	echo "rollback image: $PREV/macos-boot.img e2e7fcdc (+ .zst 530f95f7); slot: $I/s4/s4-slot-i689-local.sh --owner-yes-install-6.8.9" || bad "rollback image"
[ "$(zstd -dc $PREV/macos-boot.img.zst | sha256sum | cut -d' ' -f1)" = e2e7fcdc0d06791c79f5ab1b74fd07a03525680d7cbd6f4b21ea93457132a5d2 ] && echo "rollback .zst decompresses to e2e7fcdc" || bad "rollback .zst"
[ "$(zstd -dc $OUT/macos-boot.img.zst | sha256sum | cut -d' ' -f1)" = "$SHA" ] && echo "install-6.9 .zst decompresses to $SHA" || bad "6.9 .zst"

echo "== D the RAM-test line"
python3 -I $I/seed/check-line-storage.py $H/lines/s1-${CASE:-i690r}-args-tablet.toml --seed $B/private/install-s0/seeds/seed-install-61g-cam/data-seed.dbr | sed 's/^/check-line-storage(i690r): /'
python3 -I $I/seed/check-line-storage.py $H/install-6.9-args-tablet.toml --seed $B/private/install-s0/seeds/seed-install-61g-cam/data-seed.dbr | sed 's/^/check-line-storage(install line): /'
python3 -I - $H/lines/s1-${CASE:-i690r}-args-tablet.toml <<'PY'
import sys, tomllib
w = tomllib.load(open(sys.argv[1], 'rb'))['payload']['kernel_args']
l = ' '.join(w)
print('i690r: %d words, %d B, len + 18 = %d (<= 970: %s); reset-after %s, reenter-uboot %s' % (len(w), len(l), len(l) + 18,
      len(l) + 18 <= 970, 'reset-after=600' in w, 'reenter-uboot=1' in w))
PY

echo "== E blockers (read only)"
ls -la $B/runs/auto/TABLET-FIRST 2>/dev/null && echo "TABLET-FIRST is set: QEMU jobs wait"
tail -2 $B/runs/auto/LOG.md | cut -c1-200
for f in $B/runs/all1/logs/all1off-642f4b8-drv2.out $B/runs/all1/logs/all1on2-642f4b8-drv2.out; do
	[ -f "$f" ] && { echo "-- $f"; tail -3 "$f" | cut -c1-200; } || echo "-- $f: not started"
done
ls -d $B/runs/disp/*642f4b8* 2>/dev/null || echo "no 642f4b8 bar folder in runs/disp yet"
ls -la $B/runs/chx/REPORT.md 2>/dev/null || echo "CHX: no REPORT.md (not handed back)"
echo "== dry run: $( [ $fail = 0 ] && echo PASS || echo FAIL ) (PC only; nothing on the tablet ran)"
exit $fail
