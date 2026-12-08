#!/bin/bash
# install-7.6k b76k (K4T lane, 08 Dec 2026): the FINAL install-7.6 kit in one command (PC only, nothing touches the tablet).
# From install7-6/scripts/b76.sh 2aa3d632 + runs/k4t/draft/b76.k4t.sh 81b4e5bf + runs/i76g/scripts/b76g.sh. Contents:
#   kernel  kern-4 f0c52b1b (ckpt-7.6 kern-3 36ad6e3f + iceufs_trim=1 built in; off-word iceufs_trim=0), kernel-dc 0b3ec7ab
#   line    runs/i76g/lines/install-7.6-args-tablet.toml 64bdd7a3 (952 B: 7.6's 2dc3cc42 + iceagx_impclean=0 iceagx_impinval=0),
#           copied into this folder; it carries NO iceufs_trim word (TRIM comes from the built-in list)
#   add-on  addon-kit2-fast-1 (nm-a840-fast 8e51fc4: 0044 + 0045 force-sysmem + 0046 FastSync): a PARAMETER
# Writes only private/install-s0/install7-6k (scripts, line, logs, BUILD-7.6k.txt) and private/install-s0/install-7.6k (image).
#   bash b76k.sh --prep                                   every check that needs no add-on; payload made; no build
#   ADDON_DIR=$B/private/install6-gpu/addon-kit2-fast-1 ADDON_SHA256=<64> TRUST_SHA256=<64> ADDON_TAG=<12> bash b76k.sh
#                                                         the build + the slot / rollback / copy scripts (e03-mk-slots76k.sh)
set -euo pipefail
B=${ICELAND_ROOT}/build; H=$B/private/install-s0/install7-6k
MODE=${1:-build}
case "$MODE" in --prep|build) ;; *) echo "b76k: --prep or no argument"; exit 9;; esac
KDIR=$B/private/kit2-gpu/build-f0c52b1-lxcc-drv2-pmk-strong     # -> build-f0c52b1-lxcc-drv2-strong-pmk
KHEAD=f0c52b1b
KSHA=0b3ec7ab81917fbd6b082b7b3c33e4dad40b8e4cc118ae8517abd9abc806d3f6
KSYMS=$KDIR/kernel/mach.development.iceland.unstripped.noctf
KG=${ICELAND_ROOT}/research/xnu-macos-kern-4
LSRC=$B/runs/i76g/lines/install-7.6-args-tablet.toml
LSHA=64bdd7a305cb2c702d49e6cb0b6dee5e2c94eac157d055365fcaccde8f8434fa
ARGSF=$H/install-7.6-args-tablet.toml
echo "== b76k $MODE $(date '+%F %T')"
umask 077
mkdir -p $H/scripts $H/logs
[ "$(git -C $KG rev-parse kern-4)" = "$(git -C $KG rev-parse f0c52b1b)" ] || { echo "kern-4 is not f0c52b1b"; exit 1; }
[ "$(git -C $KG rev-parse kern-4^)" = 36ad6e3f476fe66d1c7d79962bbf857a5452755b ] || { echo "kern-4 is not ckpt-7.6 + one commit"; exit 1; }
[ "$(sha256sum $KDIR/kernel-dc/kernel.macho | cut -d' ' -f1)" = $KSHA ] || { echo "kernel-dc is not $KSHA"; exit 1; }
echo "kernel: kern-4 f0c52b1b (parent 36ad6e3f), kernel-dc $KSHA"
[ "$(sha256sum $LSRC | cut -d' ' -f1)" = $LSHA ] || { echo "$LSRC is not $LSHA"; exit 1; }
[ -f $ARGSF ] || install -m 600 $LSRC $ARGSF
[ "$(sha256sum $ARGSF | cut -d' ' -f1)" = $LSHA ] || { echo "$ARGSF is not $LSHA"; exit 1; }
LINE=$(python3 -I -c 'import sys, tomllib; print(" ".join(tomllib.load(open(sys.argv[1], "rb"))["payload"]["kernel_args"]))' $ARGSF)
[ ${#LINE} = 952 ] || { echo "the line is ${#LINE} B, not 952"; exit 1; }
grep -q iceufs_trim $ARGSF && { echo "the line carries an iceufs_trim word: TRIM must come from the built-in list"; exit 1; }
for w in icewl_root=8 iceautofix=1 iceidle_lock=0 iceagx_impclean=0 iceagx_impinval=0; do
  case " $LINE " in *" $w "*) ;; *) echo "the line lacks $w"; exit 1;; esac
done
echo "line: $ARGSF $LSHA, ${#LINE} B, no iceufs_trim, icewl_root / iceautofix / iceidle_lock + both walk-off words present"
python3 -I $H/scripts/mk-ip76k.py
bash -n $H/scripts/ip76k-payload.sh
python3 -I $B/runs/size1/patches/iceset-words.py $KSYMS --args "$ARGSF" --check
EFF=$(python3 -I $B/runs/size1/patches/iceset-words.py $KSYMS --args "$ARGSF" --words)
for w in icewk_map=1 winid=1 icewifi_rxwd=1 icepcie_stopsafe=1 icestor=1 iceufs_trim=1 agx-nmfb=1 nm-disk-cache=0 icekmsg=0 iceagx_impclean=0 iceagx_impinval=0; do
  echo "$EFF" | grep -qx -- "$w" || { echo "effective words lack $w"; exit 1; }
done
for p in 'dyld-align16k=' 'icequiet=' 'agx-nmv2=' 'native-ufs-wb=' 'reset-after=' 'reenter-uboot=' 'nm-imm-preamble='; do
  echo "$EFF" | grep -q "^$p" && { echo "effective words carry $p"; exit 1; }
done
echo "effective: iceufs_trim=1 (built in) + iceagx_impclean=0 iceagx_impinval=0 + 7.6's gains; no icequiet / agx-nmv2 / wb / run / nm-imm-preamble words"
if [ "$MODE" = --prep ]; then
  bash -n $H/scripts/e03-mk-slots76k.sh
  sha256sum $ARGSF $H/scripts/* | awk '{print substr($1,1,16), $2}'
  echo "== b76k --prep done $(date '+%F %T'): no build (the add-on is a parameter)"
  exit 0
fi
echo "== the add-on parameters"
[ -n "${ADDON_DIR:-}" ] && [[ "${ADDON_SHA256:-}" =~ ^[0-9a-f]{64}$ ]] && [[ "${TRUST_SHA256:-}" =~ ^[0-9a-f]{64}$ ]] && [[ "${ADDON_TAG:-}" =~ ^[0-9a-f]{12}$ ]] || {
  echo "REFUSED: set ADDON_DIR, ADDON_SHA256, TRUST_SHA256 (64 hex) and ADDON_TAG (12 hex)"; exit 3; }
[ "$ADDON_DIR" = $B/private/install6-gpu/addon-kit2-fast-1 ] || { echo "REFUSED: ADDON_DIR is not private/install6-gpu/addon-kit2-fast-1"; exit 3; }
[ "$(sha256sum $ADDON_DIR/gpu.addon | cut -d' ' -f1)" = "$ADDON_SHA256" ] && [ "$(sha256sum $ADDON_DIR/trustcache.bin | cut -d' ' -f1)" = "$TRUST_SHA256" ] || {
  echo "REFUSED: the add-on files are not the given pins"; exit 3; }
echo "add-on: $ADDON_DIR gpu.addon $ADDON_SHA256, trustcache.bin $TRUST_SHA256, tag $ADDON_TAG"
echo "== build"
OUT=$B/private/install-s0/install-7.6k
[ -e $OUT ] && [ "${REBUILD:-0}" != 1 ] && { echo "$OUT exists (REBUILD=1 to replace it)"; exit 3; }
LOGF=$H/logs/build-ip76k.out
[ -e $LOGF ] && mv -f $LOGF $LOGF.$(date +%H%M%S)
cd $H
OUT=$OUT ARGSSHA=$LSHA ADDON_DIR=$ADDON_DIR ADDON_SHA256=$ADDON_SHA256 TRUST_SHA256=$TRUST_SHA256 ADDON_TAG=$ADDON_TAG REBUILD=${REBUILD:-0} \
  bash $B/runs/heavy-lane.sh build bash $H/scripts/ip76k-payload.sh > $LOGF 2>&1 || true
grep -q '^OUT: ' $LOGF && grep -q 'mk-userdata check: PASS' $LOGF && grep -q 'decompresses to' $LOGF && grep -q '^plug-in: PASS' $LOGF || { tail -25 $LOGF; echo "BUILD FAILED ($LOGF)"; exit 1; }
grep -E '^plug-in: |args file =|^line \(|ADT dump: = install|^range |partitions:|manifest:|explained|kernel strings: kern-4|install-7.6: the built-in|iceset set 2|mk-userdata check|macos-boot: bytes|zst:|decompresses' $LOGF | cut -c1-240
echo "== payload listing"
LST=$OUT/macos-boot-listing.txt
for x in "EFI/UniXNU/Payloads/kernel.macho .* $KSHA" \
         "EFI/UniXNU/Payloads/kernel.macho.gpuaddon .* $ADDON_SHA256" \
         "EFI/UniXNU/Payloads/kernel.macho.trustcache .* $TRUST_SHA256" \
         'EFI/UniXNU/Payloads/kernel.macho.vroot .* 8fce8d39fa614ac81b4e662f176416481f0be91231c173dde9da9b458bef8e39'; do
  grep -Eq "^$x\$" $LST || { echo "payload listing lacks: $x"; exit 1; }
done
grep -E 'kernel.macho |gpuaddon|trustcache|vroot' $LST
echo "== the line inside the image"
IL=$(mtype -i $OUT/macos-boot.img ::/EFI/UniXNU/unixnu.toml | sed -n 's/^args = "\(.*\)"$/\1/p' | head -1)
[ "$IL" = "$LINE" ] || { echo "the image's line is not the args file's"; exit 1; }
case " $IL " in *" epoch="*|*" reenter-uboot="*|*" reset-after="*|*" icequiet="*|*" iceufs_trim="*) echo "the image's line has a run-only / trim word"; exit 1;; esac
echo "line in macos-boot.img: ${#IL} B, = the args file's words, no epoch= / reenter-uboot / reset-after / icequiet / iceufs_trim"
echo "== the slot write / rollback / copy scripts"
bash $H/scripts/e03-mk-slots76k.sh $LSHA
MB=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
{ echo "install-7.6k built $(date '+%F %T') by private/install-s0/install7-6k/scripts/b76k.sh (K4T lane)"
  echo "line          $LSHA  $ARGSF (${#IL} B: 7.6's 2dc3cc42 + iceagx_impclean=0 iceagx_impinval=0; = runs/i76g/lines)"
  echo "kernel        kern-4 $KHEAD: ckpt-7.6 + iceufs_trim=1 built in (TRIM: APFS trims free space at every Data mount, ~8-10 s; iceufs_trim=0 on a line is off)"
  echo "add-on        $ADDON_DIR tag $ADDON_TAG (nm-a840-fast: 0044 + 0045 force-sysmem + 0046 FastSync)"
  cat $OUT/SHA256SUMS $OUT/macos-boot.img.zst.sha256
  grep -E '^(kernel.macho|gpu.addon|trustcache.bin|kernel head|range anchor|epoch|build script|policies|data-seed|App )' $OUT/inputs-sha256.txt
  echo "copy first    bash $H/scripts/c76k-copy.sh   (dry: --dry; tablet ~/iceland-install/i761)"
  echo "write         OUTSIDE_WANT=1de00653 bash $H/scripts/s4-slot-i76k-local.sh --owner-yes-install-7.6k   (the range must hold 7.5 734291c3; battery floor 40 %)"
  echo "rollback      OUTSIDE_WANT=1de00653 bash $H/scripts/s4-slot-i76kback-local.sh --owner-yes-rollback-7.5   (7.5 734291c3 from ~/iceland-install/i750)"
  echo "pc check      bash $H/scripts/s4-slot-i76k-local.sh --pc-check   (and the rollback's: PC only, no ssh)"
  echo "fallback      install-7.6 edb99779 and install-s0/install7-6/scripts are untouched"
  echo "scripts       $(cd $H/scripts && sha256sum b76k.sh mk-ip76k.py ip76k-payload.sh e03-mk-slots76k.sh s4-slot-i76k-local.sh s4-slot-i76kback-local.sh c76k-copy.sh step1-macos-boot-local683-batt.sh | awk '{printf "%s %s; ", substr($1,1,16), $2}')"
} > $H/BUILD-7.6k.txt
cat $H/BUILD-7.6k.txt
echo "== b76k done $(date '+%F %T'): macos-boot $MB"
