#!/bin/bash
# INSTALL72 b72: the install-7.2 kit in one command (PC only, nothing touches the tablet):
#   bash ${ICELAND_ROOT}/build/install-s0/install7-2/scripts/b72.sh       (REBUILD=1 to replace private/install-s0/install-7.2)
# 1 the line (7.1 fc041f70 + icedpa=79; = dpa3s minus run-only), its diff vs the 7.1 line, iceset-words.py --check vs 83ad67c
# 2 ip72-payload.sh from ip71 (e02), the build lane -> private/install-s0/install-7.2
# 3 the write + rollback scripts (e03): s4-slot-i720-local.sh / s4-slot-i711back-local.sh;  4 install7-2/BUILD-7.2.txt
set -euo pipefail
H=${ICELAND_ROOT}/build/install-s0/install7-2; B=${ICELAND_ROOT}/build
K=$B/private/kit2-gpu/build-83ad67c-lxpwr-drv2-strong-pmk
L71=$B/install-s0/install7-1/install-7.1-kit3-59-args-tablet.toml
echo "== b72 $(date '+%F %T')"
out=$(python3 -I $H/scripts/e01-mk-line72.py); echo "$out"
ARGSF=$(echo "$out" | sed -n 's/^ARGSF=//p'); ARGSSHA=$(echo "$out" | sed -n 's/^ARGSSHA=//p')
[[ "$ARGSSHA" =~ ^[0-9a-f]{64}$ ]] || { echo "no ARGSSHA"; exit 1; }
python3 -I - "$L71" "$ARGSF" <<'PY'
import sys, tomllib
a = tomllib.load(open(sys.argv[1], 'rb'))['payload']['kernel_args']
b = tomllib.load(open(sys.argv[2], 'rb'))['payload']['kernel_args']
if b != a + ['icedpa=79']:
    raise SystemExit('the 7.2 line is not exactly 7.1 + icedpa=79')
print('line diff vs install-7.1-kit3-59-args-tablet.toml: + icedpa=79 (only)')
PY
python3 -I $B/runs/size1/patches/iceset-words.py $K --args "$ARGSF" --check
python3 -I $B/runs/size1/patches/iceset-words.py $K --args "$ARGSF" --words | grep -qx 'icedpa=79' || { echo "icedpa=79 is not effective"; exit 1; }
echo "== build"
bash $H/scripts/e02-mk-ip72.sh
OUT=$B/private/install-s0/install-7.2
[ -e $OUT ] && [ "${REBUILD:-0}" != 1 ] && { echo "$OUT exists (REBUILD=1 to replace it)"; exit 3; }
LOGF=$H/logs/build-ip72.out
[ -e $LOGF ] && mv -f $LOGF $LOGF.$(date +%H%M%S)
cd $H
ARGSSHA=$ARGSSHA REBUILD=${REBUILD:-0} bash $B/runs/heavy-lane.sh build bash $H/scripts/ip72-payload.sh > $LOGF 2>&1 || true
grep -q '^OUT: ' $LOGF && grep -q 'mk-userdata check: PASS' $LOGF && grep -q 'decompresses to' $LOGF || { tail -25 $LOGF; echo "BUILD FAILED ($LOGF)"; exit 1; }
grep -E 'args file =|line: =|ADT dump: = install|range macos-boot|new: |zst:' $LOGF | cut -c1-200
echo "== the write / rollback scripts"
bash $H/scripts/e03-mk-slots72.sh $ARGSSHA
MB=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
{ echo "install-7.2 built $(date '+%F %T') by install7-2/scripts/b72.sh"
  echo "line          $ARGSSHA  $ARGSF (7.1 fc041f70 + icedpa=79)"
  cat $OUT/SHA256SUMS $OUT/macos-boot.img.zst.sha256
  grep -E '^(kernel.macho|gpu.addon|trustcache.bin|kernel head|rollback img|epoch|build script)' $OUT/inputs-sha256.txt
  echo "write         bash $H/scripts/s4-slot-i720-local.sh --owner-yes-install-7.2   (tablet copy first: ~/iceland-install/i720/macos-boot.img = $MB)"
  echo "rollback      bash $H/scripts/s4-slot-i711back-local.sh --owner-yes-rollback-7.1   (7.1 0814c58d from ~/iceland-install/i711)"
  echo "scripts       $(sha256sum $H/scripts/s4-slot-i720-local.sh | cut -c1-16) s4-slot-i720-local.sh; $(sha256sum $H/scripts/s4-slot-i711back-local.sh | cut -c1-16) s4-slot-i711back-local.sh"
} > $H/BUILD-7.2.txt
cat $H/BUILD-7.2.txt
echo "== b72 done $(date '+%F %T'): macos-boot $MB"
