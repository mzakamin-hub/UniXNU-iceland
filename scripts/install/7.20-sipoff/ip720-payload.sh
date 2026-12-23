# INST20 (23 Dec 2026): copy of runs/surv10g/inst19/kit/scripts/ip719-payload.sh for install-7.20-sipoff (kernel-c5-d1 build-65d9e954, add-on INSTALLCAND-720b, trust cache 65b56563; ADT variant = 7.19's copy, same pin 696d7460); names/paths/pins by exact replacement (runs/surv10g/inst20/tools/mk720.py). Logic: launchd-disable=1 instead of 3; guard v2 (check-addon-noclients2.py 1585fac5); nine more keep-words; nine more refused words; the built-in line of the kernel is read (step 1); refuses while a placeholder is in it. All other checks unchanged.
# INST19 (22 Dec 2026): copy of runs/surv10g/inst18/kit/scripts/ip718-payload.sh for install-7.19-sipoff (kernel C3 fixC3 build-16485cbc, W dc092355, add-on INSTALLCAND-36i1 e7c0bbe2 / trustcache 65b56563, line abe68e2a = kcv-install 7bbf46f2 + nm-disk-cache=0, 907 B, 63 words; tablet dir i790). Changes: OUT allow-list install-7.19-sipoff; ARGSF/ARGSSHA defaults = this kit's line; VARF_SRC = 7.18's adt-variant.toml (byte-equal to 7.15's, pin 696d7460 unchanged); ONE added check: check-addon-noclients.py (3a690ed3) right after the NMAdrenoMetal check. All other checks unchanged.
# INST18 (18 Dec 2026): copy of runs/surv10g/inst17r8/kit/scripts/ip717r8-payload.sh for install-7.18-sipoff (kernel inst18w12b 2972d71e, W a59591f1, add-on allk-27w12 73cfdc0d / trustcache 437f9d97, line 585d06fb unchanged; tablet dir i789); retargeted names/paths/pins only, checks unchanged. OUT allow-list: install-7.18-sipoff in place of install-7.17r8-sipoff; ARGSF default = this kit's install-7.18-sipoff-args-tablet.toml (585d06fb; the template named a 7.16r3c file absent from its kit).
# INST17R8 (17 Dec 2026): copy of runs/surv10g/inst17r7/kit/scripts for install-7.17r8-sipoff (kernel inst17r8f fc71c99b, W 6685c6e8, add-on allk-26f 34e63d21 / trustcache 69d1b430, line 585d06fb unchanged; tablet dir i788); retargeted names/paths/pins only, checks unchanged.
# INST17R7 (17 Dec 2026): copy of runs/surv10g/inst17r6/kit/scripts for install-7.17r8-sipoff (kernel inst17r7d 65616575, W ad53a7e1, add-on allk-26c 286b418c / trustcache 69d1b430, line 585d06fb unchanged); retargeted names/paths/pins only, checks unchanged.
# INST17R6 (17 Dec 2026): copy of runs/surv10g/inst17r5e/kit/scripts for install-7.17r8-sipoff (kernel inst17r7 50b2b347, W 1298792e, add-on allk-25r5, line 585d06fb unchanged, iceucsi_ppmwait + icethermal_iopmhot + icethermal_2read); retargeted names/paths/pins only, checks unchanged.
# INST17R5E (16 Dec 2026): copy of runs/surv10g/inst17r5d/kit/scripts for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5, line 585d06fb unchanged, icewifi_rxbatch default 64); retargeted names/paths/pins only, checks unchanged; slot PREV_SHA install-7.16r3c-sipoff 87f48046; rollback target install-7.15 f9a73a60.
# INST17R5D (16 Dec 2026): copy of runs/surv10g/inst17r4/kit/scripts (the r4 kit) for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, driver object ath12k-r5 fe26fd51, add-on allk-25r5, line 585d06fb unchanged); retargeted names/paths/pins only, checks unchanged; the slot script expects the range to hold install-7.16r3c-sipoff 87f48046 (PREV_SHA); rollback target still install-7.15 f9a73a60.
# INST17R4 (16 Dec 2026): copy of runs/surv10g/inst17r3c/kit/scripts/ip716r3c-payload.sh for install-7.16r5e-sipoff (variant B line 585d06fb unchanged: A + icecsr_fs=1; kernel inst17r5e 0bb87668, W c6d1d7d7, driver object ath12k-r5 fe26fd51, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3C (16 Dec 2026): copy of runs/surv10g/inst17r3b/kit/scripts/ip716r3b-payload.sh for install-7.16r5e and install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; the OUT allow-list gains the sipoff dir, ARGSF/ARGSSHA come from the env for variant B (default = line 537a4d06); rollback target still install-7.15 f9a73a60.
# INST17R3B (16 Dec 2026): copy of runs/surv10g/inst17r3/kit/scripts/ip716r3-payload.sh for install-7.16r5e (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3 (16 Dec 2026): copy of runs/surv10g/inst17r2/kit/scripts/ip716r2-payload.sh for install-7.16r5e (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R2 (16 Dec 2026): copy of runs/surv10g/inst17r1/kit/scripts/ip716r1-payload.sh for install-7.16r5e (kernel inst17r5e 0bb87668, icedpo_lazyreg): only the OUT allow-list name and the ARGSF default (r2 kit copy of the unchanged line 537a4d06) differ.
#!/bin/bash
# INST17R1 (16 Dec 2026): copy of runs/surv10g/inst17/kit/scripts/ip716-payload.sh; only change: OUT allow-list names install-7.16r1 and ARGSF default is the r1 kit copy of the unchanged line (537a4d06).
# ip716-payload.sh (INST17 lane, 15 Dec 2026): build the macos-boot image of install-7.16 (or a trial rebuild of 7.15).
# The original ip715-payload.sh (and b715.sh) were lost in the 10:19 wipe (BUILD-7.15.PARTIAL.txt); this script is rebuilt from
# private/install-s0/install7-8/scripts/ip78-payload.sh steps 5-10 (ADT, mk_payload, mk-userdata, dd) with the pins of install-7.15's
# inputs-sha256.txt. PROOF: with the 7.15 inputs (TRIAL=715) it must reproduce 7.15's macos-boot.img f9a73a60 bit for bit.
# Parameters (env): OUT (new dir; never overwritten), KERNEL, KSHA, ADDON_DIR, ADDON_SHA256, TRUST_SHA256, ARGSF, ARGSSHA, ADTMODE=reuse|gen
# Run: bash heavy-lane.sh build bash ip716-payload.sh   (mk-userdata hashes ~17 GB)
ph=0; grep -qE '@[A-Z0-9]+_SHA256@' "$0" || ph=$?; [ "$ph" = 1 ] || { echo "REFUSED: $0 still has an unfilled sha256 placeholder, or cannot be read (runs/surv10g/inst20/tools/fill720.sh fills them)"; exit 9; }
set -euo pipefail
export MTOOLS_SKIP_CHECK=1 TZ=UTC
B=${ICELAND_ROOT}/build
P15=$B/private/install-s0/install-7.15
OUT=${OUT:?OUT}
case "$OUT" in "$B/private/install-s0/install-7.20-sipoff"|"$B/private/install-s0/inst17-trial715"|"$B/private/install-s0/inst17-trial716") ;; *) echo "OUT not allowed: $OUT"; exit 3;; esac
[ ! -e "$OUT" ] || { echo "REFUSED: $OUT exists (never overwrite)"; exit 3; }
KERNEL=${KERNEL:?}; KSHA=${KSHA:?}
ADDON_DIR=${ADDON_DIR:?}; ADDON_SHA256=${ADDON_SHA256:?}; TRUST_SHA256=${TRUST_SHA256:?}
ARGSF=${ARGSF:-$B/runs/surv10g/inst20/kit/install-7.20-sipoff-args-tablet.toml}
ARGSSHA=${ARGSSHA:-96feb8d010f8122d5a22cd3864957348b3fdaf4a5a879b673c4ce2fff9d94b4f}
ADTMODE=${ADTMODE:-reuse}
TOMLNAME=install-7.6-args-tablet.toml
ADDON=$ADDON_DIR/gpu.addon; TRUST=$ADDON_DIR/trustcache.bin
D=$B/runs/merge8/kit/device; C1=$B/c1; C1B=$B/c1b
T=$C1B/tools; U=$C1B/unixnu-dff2765; SRC=$C1B/work/src
UNIXNU_EFI=$C1/out/package-log/Build/UniXNU/DEBUG_CLANGPDB/AARCH64/UniXNU.efi
UNIEFI_SHA=04382dbfd05a6ec4fe6c6e0745e61fea0f3dae34d9c0ac2331d529aeeaf8af9e
SEED=$B/private/install-s0/seeds/seed-install-61g-cam/data-seed.dbr
SEEDSHA=c8badfb1ab540da842ca5b64e744cd72a641a3794678966b06b212de491ee5a1
DB=$B/install-s0/c1tree/build/DarwinBoot/DEBUG_CLANGPDB/AARCH64/DarwinBoot.efi
DBSHA=82497874ee2d18aac8bc21b8b8e6faf7018d0d4bbdb259c7232282ac53f12864
POLICIES=$B/private/app1/policies/root-policies-header-only-app.bin
POLSHA=8fce8d39fa614ac81b4e662f176416481f0be91231c173dde9da9b458bef8e39
APPIMG=$B/private/app1/appos/141-22106-021.dmg
APPIMGSHA=797bb1e07e354e80e75d3be2658d8f586b343dbdc05cb93cb880e772ab0d23d1
APPPOL=$B/verified-root/App/manifest.bin
APPPOLSHA=4a61111432ee94bb08e9eee0ac1ff84083aa21e594e094972dd5d2f0930f8f3d
DBRTOOLS=$B/install-s0/qemu/scripts/dbr-tools.py
CHECKLINE=$B/install-s0/seed/check-line-storage.py
MKU=${ICELAND_ROOT}/research/hakios-macos-app1/base/tools/iceland/mk-userdata.py
SEED2G=$B/private/install-s0/qemu-img/seed-2g.raw
VARF_SRC=$B/private/install-s0/install-7.19-sipoff/adt-variant.toml          # INST20: 7.19's copy (= 7.15's own variant, same pin) (boot-epoch 1796689244 + syscfg-v2 + kern.vm_compressor 4)
VARSHA=696d7460cc42b4761c5455d907591009fc03cab8b62234b390068b8bd9be621d
EPOCH=1796689244
chk() { [ -f "$1" ] && [ "$(sha256sum "$1" | cut -d' ' -f1)" = "$2" ] || { echo "PIN FAIL: $1 is not $2"; exit 1; }; }
echo "== 1 inputs (every sha256 verified)"
chk "$KERNEL" "$KSHA"; chk "$ADDON" "$ADDON_SHA256"; chk "$TRUST" "$TRUST_SHA256"; chk "$ARGSF" "$ARGSSHA"
chk "$SEED" "$SEEDSHA"; chk "$DB" "$DBSHA"; chk "$POLICIES" "$POLSHA"; chk "$APPIMG" "$APPIMGSHA"; chk "$APPPOL" "$APPPOLSHA"
chk "$UNIXNU_EFI" "$UNIEFI_SHA"; chk "$VARF_SRC" "$VARSHA"
[ "$(head -c8 "$ADDON")" = NGPUADD2 ] || { echo "add-on is not NGPUADD2"; exit 1; }
[ "$(git --no-optional-locks -C ${ICELAND_ROOT}/research/hakios-macos-app1 rev-parse HEAD)" = 3943ada74c203ad995761c326b90015a3ad70bc4 ] && \
  [ -z "$(git --no-optional-locks -C ${ICELAND_ROOT}/research/hakios-macos-app1 status --porcelain -- base/tools/iceland/mk-userdata.py)" ] || { echo "hakios-macos-app1 is not app1 3943ada (clean mk-userdata.py)"; exit 1; }
[ "$(stat -c %s "$SEED2G")" = 2147483648 ] || { echo "no 2 GiB seed"; exit 1; }
[ -f "$D/board.toml" ] && [ -d "$D/dts" ] || { echo "no device dir"; exit 1; }
for f in "$T/mk_adt.py" "$T/mk_payload.py" "$T/adt_tool.py" "$T/db_parse_kernel.py" "$DBRTOOLS" "$CHECKLINE" "$MKU"; do [ -f "$f" ] || { echo "no tool $f"; exit 1; }; done
python3 -I - "$POLICIES" <<'PY' || exit 1
import struct, sys
b = open(sys.argv[1], 'rb').read()
magic, version, count, total = struct.unpack_from('<8sQQQ', b)
if magic != b'VROOTB01' or version != 1 or not 1 <= count <= 16 or total != len(b): raise SystemExit('policies: not VROOTB01')
print('policies: VROOTB01, %d envelopes, %d B' % (count, total))
PY
# INST20: the kernel's built-in line (its one string with 100 or more word=value entries; its messages hold some of the same words and do not count)
python3 -I - "$KERNEL" <<'PY' || { echo "REFUSED: the kernel's built-in line is not the one of install-7.20"; exit 1; }
import sys
want = {'iceufs_late': '1', 'iceufs_startwait': '0', 'icesnd_tone': '1', 'icevrr': '0', 'icewifi_5g': '0'}
off = ('icebatt_weak', 'icebatt_halt')                 # may be missing (their code default is 0) or 0, nothing else
lines = []
for s in open(sys.argv[1], 'rb').read().split(b'\0'):
    if len(s) >= 1000 and s.isascii():
        w = s.decode().split()
        if sum('=' in x for x in w) >= 100: lines.append(w)
if len(lines) != 1: sys.exit('the kernel has %d built-in lines, 1 expected' % len(lines))
got = {}
for x in lines[0]: got.setdefault(x.partition('=')[0], []).append(x.partition('=')[2])
bad = ['%s=%s wanted, found %s' % (k, v, got.get(k, 'nothing')) for k, v in want.items() if got.get(k) != [v]]
bad += ['%s must be missing or 0, found %s' % (k, got[k]) for k in off if got.get(k, ['0']) != ['0']]
if bad: sys.exit('built-in line: ' + '; '.join(bad))
print('built-in line of the kernel: %d words; %s; %s' % (len(lines[0]), ' '.join('%s=%s' % i for i in want.items()),
      ', '.join('%s %s' % (k, '= 0' if k in got else 'not in it (code default 0)') for k in off)))
PY
# the add-on's NMAdrenoMetal plug-in must exist
python3 -I - "$ADDON" <<'PY' || exit 1
import struct, sys, zlib
a = open(sys.argv[1], 'rb').read(); assert a[:8] == b'NGPUADD2'
n, _, total = struct.unpack_from('<IIQ', a, 8); assert total == len(a)
rows, at = {}, 24
for _ in range(n):
    nb, mode, size, packed = struct.unpack_from('<IIQQ', a, at); at += 24
    name = a[at:at + nb - 1].decode(); at += (nb + 7) & ~7
    data = zlib.decompress(a[at:at + packed]); at += (packed + 7) & ~7
    assert len(data) == size, name
    rows[name] = data
p = rows.get('GPUBundles/NMAdrenoMetal.bundle/Contents/MacOS/NMAdrenoMetal')
if p is None: sys.exit('no NMAdrenoMetal plug-in')
print('add-on: %d members, NMAdrenoMetal %d B' % (len(rows), len(p)))
PY
python3 -I "$B/runs/surv10g/inst20/kit/scripts/check-addon-noclients2.py" "$ADDON" || { echo "REFUSED: install add-on carries test clients"; exit 1; }
echo "== 4 outputs dir $OUT"
free_mb=$(df --output=avail -B1M "$B" | tail -1 | tr -d ' '); [ "$free_mb" -ge 4096 ] || { echo "only $free_mb MiB free"; exit 1; }
mkdir -p "$OUT"; chmod 700 "$OUT"
cp "$ARGSF" "$OUT/$TOMLNAME"; cp "$VARF_SRC" "$OUT/adt-variant.toml"
echo "== 5 the ADT ($ADTMODE)"
if [ "$ADTMODE" = reuse ]; then
	cp "$P15/kernel.macho.adt" "$OUT/kernel.macho.adt"; cp "$P15/iceland-hw.dtb" "$OUT/iceland-hw.dtb"
	python3 -I $T/adt_tool.py dump "$OUT/kernel.macho.adt" > "$OUT/adt-dump.txt"
else
	python3 -I $T/db_parse_kernel.py "$KERNEL" | tail -1
	python3 -I $T/mk_adt.py --unixnu "$U" --device "$D" --variant "$OUT/adt-variant.toml" --soc $SRC/soc-3072083.toml \
		--overlay $C1B/private/identity-overlay.toml --seed-file $C1B/private/unique-chip-id.txt \
		--data --trust --addon --policies --out "$OUT/kernel.macho.adt" --dtb-out "$OUT/iceland-hw.dtb"
	python3 -I $T/adt_tool.py dump "$OUT/kernel.macho.adt" > "$OUT/adt-dump.txt"
fi
grep -q 'RootPolicies' "$OUT/adt-dump.txt" || { echo "the ADT has no RootPolicies"; exit 1; }
python3 -I - "$OUT/kernel.macho.adt" "$EPOCH" "$T" <<'PY' || exit 1
import sys, struct
adt, epoch, tools = sys.argv[1], int(sys.argv[2]), sys.argv[3]
sys.path.insert(0, tools)
import adt_tool
root, _ = adt_tool.parse(open(adt, 'rb').read()); nodes = dict(adt_tool.walk(root))
def prop(n, k, ln):
    g = dict(nodes[n]['props']).get(k)
    if g is None or len(g) != ln: raise SystemExit('ADT %s/%s bad' % (n, k))
    return g
if struct.unpack('<Q', prop('/chosen', 'boot-epoch', 8))[0] != epoch: raise SystemExit('boot-epoch')
prop('/chosen', 'random-seed', 256); prop('/chosen', 'unique-chip-id', 8); prop('/chosen', 'chip-id', 4)
for slot in ('PackedRAMDisk', 'TrustCache', 'GpuAddon', 'RootPolicies'):
    if dict(nodes['/chosen/memory-map']['props']).get(slot) != bytes(16): raise SystemExit('slot ' + slot)
if int.from_bytes(dict(nodes['/defaults']['props'])['kern.vm_compressor'], 'little') != 4: raise SystemExit('vm_compressor')
if prop('/chosen', 'syscfg-v2-data', 24) != bytes.fromhex('676643531800000018000000000002000000000000000000'): raise SystemExit('syscfg')
print('ADT: boot-epoch, random-seed 256, identity, 4 empty slots, vm_compressor 4, syscfg-v2 OK')
PY
# the dump must equal 7.15's except nothing (the dump redacts the seed)
if diff -q "$P15/adt-dump.txt" "$OUT/adt-dump.txt" >/dev/null; then echo "ADT dump: identical to install-7.15's"; else echo "ADT dump DIFFERS from install-7.15's:"; diff "$P15/adt-dump.txt" "$OUT/adt-dump.txt" | head; exit 1; fi
echo "== 6 payload volume"
python3 -I $T/mk_payload.py --unixnu "$U" --board "$D/board.toml" --variant "$ARGSF" \
	--kernel "$KERNEL" --adt "$OUT/kernel.macho.adt" --trust "$TRUST" --addon "$ADDON" --data "$SEED" \
	--darwinboot "$DB" --unixnu-efi "$UNIXNU_EFI" --out-dir "$OUT" --name payload.img > "$OUT/build.log"
mcopy -i "$OUT/payload.img" "$POLICIES" ::/EFI/UniXNU/Payloads/kernel.macho.vroot
cmp <(mtype -i "$OUT/payload.img" ::/EFI/UniXNU/Payloads/kernel.macho.vroot) "$POLICIES" || { echo ".vroot differs"; exit 1; }
mdir -/ -i "$OUT/payload.img" :: > "$OUT/payload-listing.txt" 2>&1
mtype -i "$OUT/payload.img" ::/EFI/UniXNU/unixnu.toml > "$OUT/payload-unixnu.toml"
echo "$EPOCH" > "$OUT/epoch.txt"
mh() { mtype -i "$OUT/payload.img" "::/$1" | sha256sum | cut -d' ' -f1; }
[ "$(mh EFI/UniXNU/Payloads/scratch-data.img)" = "$SEEDSHA" ] || { echo "seed not pinned"; exit 1; }
[ "$(mh EFI/UniXNU/Payloads/kernel.macho)" = "$KSHA" ] || { echo "kernel not pinned"; exit 1; }
LINE=$(sed -n 's/^args = "\(.*\)"$/\1/p' "$OUT/payload-unixnu.toml" | head -1)
[ -n "$LINE" ] || { echo "no args line"; exit 1; }
echo "line (${#LINE} B): $LINE" | cut -c1-200
[ $(( ${#LINE} + 18 )) -le 970 ] && [ "${#LINE}" -le 952 ] || { echo "line too long: ${#LINE}"; exit 1; }
[ "$LINE" = "$(python3 -I -c 'import sys, tomllib; print(" ".join(tomllib.load(open(sys.argv[1], "rb"))["payload"]["kernel_args"]))' "$ARGSF")" ] || { echo "payload line != args file"; exit 1; }
for w in icessh=1 launchd-disable=1 icewl_root=8 iceautofix=1 iceidle_lock=0 icegpu=6 icegpu_persist=1 icegpu_metal=1 iceagx_client=1 gpu-addon=1 gpu-addon-daemons=1 exec-log=0 stderr-log=0 iceusb=1 native-source-storage=1 icecsr_fs=1 agx-bindcache=0 iceufs_write=1 data-persist=2 vm_compressor=2 nm-disk-cache=0 icevideo=0 iceufs_trimskip=30 icewifi_dhcpfix=0; do
	case " $LINE " in *" $w "*) ;; *) echo "REFUSED: line lacks $w"; exit 1;; esac; done
python3 -I - "$LINE" <<'PY' || exit 1
import sys
bad = {'reenter-uboot','reset-after','epoch','icequiet','iceft','icedpfake','icegpu_fixtest','icecpu_ddr','iceufs_trim','icewdt','icedtr','icerender','icemem','iceiowl_log','icecrash','icespot','icewilog','icegpu_restart','icegst','applog','icewk_log','icesplit','agx-nmv2','dadawifi_pcie','outside-memtest','soft-gpu','uc-trace','icestatesnap','iceufs_sha','icewifi_rxfail','icecs_upl_abort','icebatt_weak','icebatt_halt','mastand','ctxoff','iceusbh_t8'}
hits = [w for w in sys.argv[1].split() if w.split('=', 1)[0] in bad]
if hits: raise SystemExit('REFUSED: line carries %r' % (hits,))
print('line words %d: no run-only / diag word' % len(sys.argv[1].split()))
PY
python3 -I "$CHECKLINE" --line "$LINE" --seed "$SEED" | tee "$OUT/check-line-storage.txt"
echo "== 7 mk-userdata build + patch-store + check"
python3 -I "$MKU" build --out "$OUT/userdata" --payload-volume "$OUT/payload.img" --pack-policies --seed-raw "$SEED2G" \
	--app "$APPIMG" --app-policy "$APPPOL" > "$OUT/mk-userdata-build.txt" 2>&1 || { tail -20 "$OUT/mk-userdata-build.txt"; exit 1; }
tail -3 "$OUT/mk-userdata-build.txt"
python3 -I "$DBRTOOLS" patch-store "$SEED" "$OUT/userdata" | tee "$OUT/store-header.txt"
python3 -I "$MKU" check "$OUT/userdata" > "$OUT/mk-userdata-check.txt" 2>&1 || { tail -20 "$OUT/mk-userdata-check.txt"; exit 1; }
grep -q 'mk-userdata check: PASS' "$OUT/mk-userdata-check.txt" || { echo "mk-userdata check did not PASS"; exit 1; }
tail -1 "$OUT/mk-userdata-check.txt"
echo "== 8 macos-boot image"
dd if="$OUT/userdata/userdata.img" of="$OUT/macos-boot.img" bs=1M skip=1 count=512 status=none
[ "$(stat -c %s "$OUT/macos-boot.img")" = 536870912 ] || { echo "macos-boot not 536870912 B"; exit 1; }
MBSHA=$(sha256sum "$OUT/macos-boot.img" | cut -d' ' -f1)
echo "$MBSHA  macos-boot.img" > "$OUT/macos-boot.img.sha256"
python3 -I - "$OUT/macos-boot.img" <<'PY' || exit 1
import struct, sys
b = open(sys.argv[1], 'rb').read(512)
bps, = struct.unpack_from('<H', b, 11)
ok = b[510:512] == b'\x55\xaa' and bps == 4096 and b[82:87] == b'FAT32'
print('macos-boot: bytes/sector %d, %s, 55AA %s' % (bps, b[82:87].decode(), b[510:512] == b'\x55\xaa')); sys.exit(0 if ok else 1)
PY
mdir -/ -i "$OUT/macos-boot.img" :: > "$OUT/macos-boot-listing.txt" 2>&1
{ echo; echo "== the same files, hashed from the image:"; } >> "$OUT/macos-boot-listing.txt"
mbhash() { mtype -i "$OUT/macos-boot.img" "::/$1" | sha256sum | cut -d' ' -f1; }
mbsize() { mtype -i "$OUT/macos-boot.img" "::/$1" | wc -c; }
for f in EFI/UniXNU/UniXNU.efi EFI/UniXNU/unixnu.toml EFI/UniXNU/Payloads/kernel.macho EFI/UniXNU/Payloads/kernel.macho.adt EFI/UniXNU/Payloads/kernel.macho.vroot EFI/UniXNU/Payloads/DarwinBoot.efi EFI/UniXNU/Payloads/kernel.macho.gpuaddon EFI/UniXNU/Payloads/kernel.macho.trustcache EFI/UniXNU/Payloads/scratch-data.img; do
	sz=$(mbsize "$f"); [ "$sz" -gt 0 ] || { echo "macos-boot has no /$f"; exit 1; }
	printf '%-50s %12s  %s\n' "$f" "$sz" "$(mbhash "$f")" >> "$OUT/macos-boot-listing.txt"
done
[ "$(mbhash EFI/UniXNU/Payloads/kernel.macho)" = "$KSHA" ] || { echo "image kernel not pinned"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/scratch-data.img)" = "$SEEDSHA" ] || { echo "image seed not pinned"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/kernel.macho.gpuaddon)" = "$ADDON_SHA256" ] || { echo "image addon not pinned"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/kernel.macho.trustcache)" = "$TRUST_SHA256" ] || { echo "image trustcache not pinned"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/kernel.macho.vroot)" = "$POLSHA" ] || { echo "image vroot not pinned"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/DarwinBoot.efi)" = "$DBSHA" ] || { echo "image DarwinBoot not pinned"; exit 1; }
[ "$(mbhash EFI/UniXNU/UniXNU.efi)" = "$UNIEFI_SHA" ] || { echo "image UniXNU.efi not pinned"; exit 1; }
echo "== 9 range comparison against install-7.15's manifest: only macos-boot may differ"
python3 -I - "$OUT/userdata/userdata.json" "$P15/userdata/userdata.json" "$MBSHA" <<'PY' || exit 1
import json, sys
a, b = (json.load(open(p)) for p in sys.argv[1:3]); mb = sys.argv[3]
ra = {r['name']: r for r in a['ranges']}; rb = {r['name']: r for r in b['ranges']}
if set(ra) != set(rb): raise SystemExit('range names differ')
for n in ra:
    same = (ra[n]['offset'], ra[n]['bytes'], ra[n]['sha256']) == (rb[n]['offset'], rb[n]['bytes'], rb[n]['sha256'])
    if n == 'macos-boot':
        assert ra[n]['offset'] == rb[n]['offset'] and ra[n]['bytes'] == rb[n]['bytes'] and ra[n]['sha256'] == mb
        print('range macos-boot %s (7.15 %s) %s' % (mb[:16], rb[n]['sha256'][:16], 'SAME' if same else 'CHANGED'))
    elif not same: raise SystemExit('range %s differs from install-7.15' % n)
for k in a:
    if k not in ('ranges',) and a[k] != b[k]: print('manifest key differs (info):', k)
print('all %d other ranges = install-7.15\'s' % (len(ra) - 1))
PY
echo "== 10 record"
( cd "$OUT" && sha256sum payload.img kernel.macho.adt macos-boot.img userdata/userdata.json "$TOMLNAME" adt-variant.toml > SHA256SUMS )
{
	echo "== install-7.16 inputs ($(date -u '+%F %T UTC')) (ip716-payload.sh, INST17 lane)"
	echo "kernel.macho  $KSHA  $KERNEL"
	echo "data-seed.dbr $SEEDSHA  $SEED"
	echo "DarwinBoot.efi $DBSHA  $DB"
	echo "UniXNU.efi    $UNIEFI_SHA  $UNIXNU_EFI"
	echo "args line     $ARGSSHA  $ARGSF"
	echo "ADT variant   $VARSHA  $VARF_SRC; ADT mode $ADTMODE"
	echo "policies      $POLSHA  $POLICIES"
	echo "gpu.addon     $ADDON_SHA256  $ADDON"
	echo "trustcache.bin $TRUST_SHA256  $TRUST"
	echo "epoch         $EPOCH (NOT on the line)"
	echo "line          ${#LINE} B"
	echo "App image     $APPIMGSHA  $APPIMG"
	echo "App policy    $APPPOLSHA  $APPPOL"
	echo "ranges        = install-7.15's userdata.json except macos-boot ($MBSHA)"
	echo "tools         $(sha256sum "$MKU" "$DBRTOOLS" "$CHECKLINE" "$T/mk_adt.py" "$T/mk_payload.py" "$T/adt_tool.py" | awk '{printf "%s %s; ", substr($1,1,16), $2}')"
	echo "build script  $(sha256sum "$0" | cut -d' ' -f1)  $0"
} > "$OUT/inputs-sha256.txt"
zstd -q -19 -T0 -f "$OUT/macos-boot.img" -o "$OUT/macos-boot.img.zst"
[ "$(zstd -dc "$OUT/macos-boot.img.zst" | sha256sum | cut -d' ' -f1)" = "$MBSHA" ] || { echo "zst mismatch"; exit 1; }
( cd "$OUT" && sha256sum macos-boot.img.zst > macos-boot.img.zst.sha256 )
chmod -R go-rwx "$OUT"
cat "$OUT/SHA256SUMS"; ls -la "$OUT/macos-boot.img.zst"
echo "OUT: $OUT   macos-boot $MBSHA"
echo "STAGED ONLY: no tablet write."
