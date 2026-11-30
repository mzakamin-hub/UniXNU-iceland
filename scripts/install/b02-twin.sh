#!/bin/bash
# INST69 b02: the QEMU twin of install-6.9 for the install rehearsal. A NEW copy of install-s0/qemu/scripts/v9wq-10-image-cam600.sh
# (not edited) with: the kit2-all1 kernel's WEAK build (QEMU needs it; the bars' kind) of the install kernel pin (642f4b87
# 8401c73f by default), the install seed 61g-cam, the ADT = the QEMU A3 2-CPU variant + boot-epoch fallback 1767225600 +
# the install's CHK X1 /chosen syscfg-v2-data, the line = v9wq's QEMU line (cpus=2, reset-after=600, QEMU UFS words) + the
# install-6.9 words that QEMU takes inert (iceusbh=469237687 without iceusb=1 strips the host role; icepcie_force /
# icegpu_eco25 / icecam_cam3: no such hardware; the GPU word: the stand-in add-on), the c1b stand-in add-on + trust cache.
# The twin's userdata must equal install-6.9's in every range except macos-boot (the same seed, OS, SystemOS, vroot, log):
# so the rehearsal boots exactly what the S4 write leaves on LUN 0, with only the macos-boot payload QEMU's.
# OUT: private/install-s0/install-6.9-qemu/twin (new). Build lane: bash runs/heavy-lane.sh build bash b02-twin.sh
set -euo pipefail
export PATH=$PATH:/usr/sbin:/sbin
export MTOOLS_SKIP_CHECK=1 TZ=UTC
B=${ICELAND_ROOT}/build
H=$B/install-s0/install6-9
R=$B/runs/a3; D=$R/device; S8=$B/runs/s8
C1=$B/c1; C1B=$B/c1b
T=$C1B/tools; U=$C1B/unixnu-dff2765; SRC1B=$C1B/work/src; IN=$C1B/inputs
UNIXNU_EFI=$C1/out/package-log/Build/UniXNU/DEBUG_CLANGPDB/AARCH64/UniXNU.efi
DB=$B/install-s0/c1tree/build/DarwinBoot/DEBUG_CLANGPDB/AARCH64/DarwinBoot.efi
DB_SHA=82497874ee2d18aac8bc21b8b8e6faf7018d0d4bbdb259c7232282ac53f12864
KWEAK=${KWEAK:-$B/runs/kit2/integ/build-642f4b8-drv2-weak/kernel-dc/kernel.macho}
KWEAKSHA=${KWEAKSHA:-8401c73f6f3f7ecc0f9318e88e8d286fe0f2d1ee9c425149921a9fae02748f97}
POLICIES=$S8/20261113-183943-s8-1-userdata/root-policies-header-only.bin
MKU=${ICELAND_ROOT}/research/hakios-macos/base/tools/iceland/mk-userdata.py
DBRTOOLS=$B/install-s0/qemu/scripts/dbr-tools.py
SEEDDBR=$B/private/install-s0/seeds/seed-install-61g-cam/data-seed.dbr
SEEDSHA=c8badfb1ab540da842ca5b64e744cd72a641a3794678966b06b212de491ee5a1
SEED2G=$B/private/install-s0/qemu-img/seed-2g.raw
REAL=$B/private/install-s0/install-6.9                      # the install build this is the twin of
QARGS=$B/install-s0/qemu/scripts/v9wq-args-cpus2-ra600.toml
QVAR=qemu-a3-2cpu-variant.toml
BOOT_EPOCH=1767225600
W=$B/private/install-s0/install-6.9-qemu/twin
echo "== b02 twin of $REAL: kernel $KWEAK"
[ "${HEAVY_LANE:-}" = build ] || { echo "run it through heavy-lane.sh build"; exit 1; }
[ "$(sha256sum "$DB" | cut -d' ' -f1)" = "$DB_SHA" ] || { echo "DarwinBoot.efi is not $DB_SHA"; exit 1; }
[ "$(sha256sum "$KWEAK" | cut -d' ' -f1)" = "$KWEAKSHA" ] || { echo "the weak kernel is not $KWEAKSHA"; exit 1; }
[ "$(sha256sum "$SEEDDBR" | cut -d' ' -f1)" = "$SEEDSHA" ] || { echo "the seed is not $SEEDSHA"; exit 1; }
[ -f "$REAL/userdata/userdata.json" ] || { echo "no install-6.9 build at $REAL"; exit 1; }
case "$W" in $B/private/install-s0/install-6.9-qemu/*) ;; *) exit 3;; esac
rm -rf "$W"; mkdir -p "$W"; chmod 700 "$(dirname "$W")" "$W"
# the line: v9wq's QEMU line + the install-6.9 words QEMU takes inert
python3 -I - "$QARGS" "$REAL/install-6.9-args-tablet.toml" "$W/twin-args.toml" <<'PY'
import sys, tomllib
q = tomllib.load(open(sys.argv[1], 'rb'))['payload']['kernel_args']
inst = tomllib.load(open(sys.argv[2], 'rb'))['payload']['kernel_args']
add = [w for w in inst if w.split('=', 1)[0] in ('iceusbh', 'icepcie_force', 'icegpu_eco25', 'icecam_cam3', 'agx-usecount', 'agx-set')]
assert len(add) == 5, add
words = q + add
open(sys.argv[3], 'w').write('# INST69 b02: v9wq-args-cpus2-ra600.toml + the install-6.9 words QEMU takes inert\n[payload]\nkernel_args = [%s]\n'
                             % ', '.join('"%s"' % w for w in words))
print('twin line: %d words (+ %s)' % (len(words), ' '.join(add)))
PY
# the ADT: QEMU variant + boot-epoch (its last table is [adt.chosen.u64]) + the install's syscfg-v2-data
grep -q '^\[adt.chosen.u64\]' $D/$QVAR && [ "$(tail -2 $D/$QVAR | head -1)" = '[adt.chosen.u64]' ] || { echo "$QVAR: [adt.chosen.u64] is not its last table"; exit 1; }
{ cat $D/$QVAR; echo "\"boot-epoch\" = \"$BOOT_EPOCH\""; echo; echo '[adt.chosen.bytes]';
  echo '"syscfg-v2-data" = "676643531800000018000000000002000000000000000000"'; } > "$W/qemu-twin-variant.toml"
QM=(-M virt,gic-version=3,virtualization=off,secure=off -cpu cortex-a710,pauth-impdef=on -smp 2 -m 6G
    -accel tcg,tb-size=1024 -device bochs-display -display none -no-reboot)
qemu-system-aarch64 "${QM[@]}" -machine dumpdtb="$W/qemu-dumped.dtb" >/dev/null 2>&1 || true
[ -s "$W/qemu-dumped.dtb" ] || { echo "dumpdtb failed"; exit 1; }
python3 -I $T/mk_adt.py --unixnu $U --device $D --variant "$W/qemu-twin-variant.toml" --soc $SRC1B/soc-3072083.toml \
  --overlay $C1B/private/identity-overlay.toml --seed-file $C1B/private/unique-chip-id.txt --data --trust --addon --policies \
  --out "$W/qemu-pre.adt" --dtb-out "$W/qemu-hw.dtb" > "$W/mk-adt.log" 2>&1
python3 -I $T/adt_qemu.py --in "$W/qemu-pre.adt" --out "$W/kernel.macho.adt" --qemu-dtb "$W/qemu-dumped.dtb" --slots "" > "$W/adt-qemu.log" 2>&1
python3 -I $T/adt_tool.py dump "$W/kernel.macho.adt" > "$W/adt-dump.txt"
rm -f "$W/qemu-pre.adt"
grep -q "boot-epoch *0x$(printf %x $BOOT_EPOCH)\b" "$W/adt-dump.txt" || { echo "the ADT's boot-epoch is not the fallback"; exit 1; }
grep -q 'syscfg-v2-data' "$W/adt-dump.txt" && echo "ADT: syscfg-v2-data kept by adt_qemu.py" || echo "NOTE: adt_qemu.py dropped syscfg-v2-data"
python3 -I $T/mk_payload.py --unixnu $U --board $D/board.toml --variant $D/$QVAR --variant "$W/twin-args.toml" \
  --kernel $KWEAK --adt "$W/kernel.macho.adt" --trust $IN/trustcache.bin --addon $IN/gpuaddon.bin --data "$SEEDDBR" \
  --darwinboot "$DB" --unixnu-efi "$UNIXNU_EFI" --out-dir "$W" --name payload.img > "$W/payload-build.log" 2>&1
mcopy -i "$W/payload.img" "$POLICIES" ::/EFI/UniXNU/Payloads/kernel.macho.vroot
mtype -i "$W/payload.img" ::/EFI/UniXNU/unixnu.toml > "$W/payload-unixnu.toml"
grep '^args' "$W/payload-unixnu.toml" | cut -c1-400
grep -q 'epoch=' "$W/payload-unixnu.toml" && { echo "the line has epoch="; exit 1; }
python3 -I $MKU build --out "$W/userdata" --payload-volume "$W/payload.img" --pack-policies --seed-raw $SEED2G > "$W/mk-userdata-build.txt" 2>&1 || { tail -20 "$W/mk-userdata-build.txt"; exit 1; }
python3 -I $DBRTOOLS patch-store "$SEEDDBR" "$W/userdata" | tee "$W/store-header.txt"
python3 -I $MKU check "$W/userdata" > "$W/mk-userdata-check.txt" 2>&1 || { tail -20 "$W/mk-userdata-check.txt"; exit 1; }
grep -q 'mk-userdata check: PASS' "$W/mk-userdata-check.txt" || { echo "mk-userdata check did not PASS"; exit 1; }
echo "mk-userdata check: PASS"
python3 -I - "$W/userdata/userdata.json" "$REAL/userdata/userdata.json" <<'PY'
import json, sys
a, b = (json.load(open(p)) for p in sys.argv[1:3])
ra = {r['name']: r for r in a['ranges']}; rb = {r['name']: r for r in b['ranges']}
assert set(ra) == set(rb)
diff = [n for n in ra if (ra[n]['offset'], ra[n]['bytes'], ra[n]['sha256']) != (rb[n]['offset'], rb[n]['bytes'], rb[n]['sha256'])]
if diff != ['macos-boot']:
    raise SystemExit('the twin differs from install-6.9 beyond macos-boot: %r' % diff)
for k in ('userdata', 'gpt', 'partitions', 'windows', 'policies', 'vroot_manifest', 'data_store', 'log', 'write'):
    assert a[k] == b[k], k
print('twin = install-6.9 in every range but macos-boot (QEMU payload %s vs the tablet\'s %s)' % (ra['macos-boot']['sha256'][:16], rb['macos-boot']['sha256'][:16]))
PY
sha256sum $KWEAK "$W/payload.img" "$W/kernel.macho.adt" "$W/userdata/userdata.json" > "$W/inputs-sha256.txt"
cat "$W/inputs-sha256.txt"; du -sh "$W"
echo "TWIN DIR: $W"
