#!/bin/bash
# INSTALL73 b73: the install-7.3 kit in one command (PC only, nothing touches the tablet):
#   bash ${ICELAND_ROOT}/build/install-s0/install7-3/scripts/b73.sh       (REBUILD=1 to replace private/install-s0/install-7.3)
# 1 the line (7.2 98e2e512 + icegpu_uifloor=1000), its diff vs the 7.2 line, iceset-words.py --check vs 83ad67c
# 2 ip73-payload.sh from ip72 (e02), the build lane -> private/install-s0/install-7.3; payload listing check (kernel / add-on / trust)
# 3 the write + rollback scripts (e03): s4-slot-i730-local.sh / s4-slot-i720back-local.sh;  4 install7-3/BUILD-7.3.txt
set -euo pipefail
H=${ICELAND_ROOT}/build/install-s0/install7-3; B=${ICELAND_ROOT}/build
K=$B/private/kit2-gpu/build-83ad67c-lxpwr-drv2-strong-pmk
L72=$B/install-s0/install7-2/install-7.2-args-tablet.toml
echo "== b73 $(date '+%F %T')"
out=$(python3 -I $H/scripts/e01-mk-line73.py); echo "$out"
ARGSF=$(echo "$out" | sed -n 's/^ARGSF=//p'); ARGSSHA=$(echo "$out" | sed -n 's/^ARGSSHA=//p')
[[ "$ARGSSHA" =~ ^[0-9a-f]{64}$ ]] || { echo "no ARGSSHA"; exit 1; }
python3 -I - "$L72" "$ARGSF" <<'PY'
import sys, tomllib
a = tomllib.load(open(sys.argv[1], 'rb'))['payload']['kernel_args']
b = tomllib.load(open(sys.argv[2], 'rb'))['payload']['kernel_args']
if b != a + ['icegpu_uifloor=1000']:
    raise SystemExit('the 7.3 line is not exactly 7.2 + icegpu_uifloor=1000')
print('line diff vs install-7.2-args-tablet.toml: + icegpu_uifloor=1000 (only)')
PY
python3 -I $B/runs/size1/patches/iceset-words.py $K --args "$ARGSF" --check
python3 -I $B/runs/size1/patches/iceset-words.py $K --args "$ARGSF" --words | grep -x 'icegpu_uifloor=[0-9]*' | tr '\n' ' ' | grep -qx 'icegpu_uifloor=1000 ' || { echo "icegpu_uifloor=1000 is not the effective floor"; exit 1; }
echo "effective: icegpu_uifloor=1000 (line wins over the built-in 726)"
echo "== build"
bash $H/scripts/e02-mk-ip73.sh
OUT=$B/private/install-s0/install-7.3
[ -e $OUT ] && [ "${REBUILD:-0}" != 1 ] && { echo "$OUT exists (REBUILD=1 to replace it)"; exit 3; }
LOGF=$H/logs/build-ip73.out
[ -e $LOGF ] && mv -f $LOGF $LOGF.$(date +%H%M%S)
cd $H
ARGSSHA=$ARGSSHA REBUILD=${REBUILD:-0} bash $B/runs/heavy-lane.sh build bash $H/scripts/ip73-payload.sh > $LOGF 2>&1 || true
grep -q '^OUT: ' $LOGF && grep -q 'mk-userdata check: PASS' $LOGF && grep -q 'decompresses to' $LOGF || { tail -25 $LOGF; echo "BUILD FAILED ($LOGF)"; exit 1; }
grep -E 'args file =|line: =|ADT dump: = install|range macos-boot|new: |zst:' $LOGF | cut -c1-200
echo "== payload listing (macos-boot-listing.txt)"
LST=$OUT/macos-boot-listing.txt
for x in 'EFI/UniXNU/Payloads/kernel.macho .* d8d64e6b09410df91e56c042a9b1853ff311c3e4e6c108334df01abafbdc265f' \
         'EFI/UniXNU/Payloads/kernel.macho.gpuaddon .* 63de8aab1787fd01b0ce24ea596aebe2751ae8fc296bb972594a57164b30e360' \
         'EFI/UniXNU/Payloads/kernel.macho.trustcache .* a70bb0834f84e727ba660bf3f36c50545c7a1ba580e5ef46cdcc29763903e369'; do
  grep -Eq "^$x\$" $LST || { echo "payload listing lacks: $x"; exit 1; }
done
grep -E 'kernel.macho |gpuaddon|trustcache' $LST
echo "== the write / rollback scripts"
bash $H/scripts/e03-mk-slots73.sh $ARGSSHA
MB=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
{ echo "install-7.3 built $(date '+%F %T') by install7-3/scripts/b73.sh"
  echo "line          $ARGSSHA  $ARGSF (7.2 98e2e512 + icegpu_uifloor=1000)"
  cat $OUT/SHA256SUMS $OUT/macos-boot.img.zst.sha256
  grep -E '^(kernel.macho|gpu.addon|trustcache.bin|kernel head|rollback img|epoch|build script)' $OUT/inputs-sha256.txt
  echo "write         bash $H/scripts/s4-slot-i730-local.sh --owner-yes-install-7.3   (tablet copy first: ~/iceland-install/i730/macos-boot.img = $MB)"
  echo "rollback      bash $H/scripts/s4-slot-i720back-local.sh --owner-yes-rollback-7.2   (7.2 8d206739 from ~/iceland-install/i720)"
  echo "scripts       $(sha256sum $H/scripts/s4-slot-i730-local.sh | cut -c1-16) s4-slot-i730-local.sh; $(sha256sum $H/scripts/s4-slot-i720back-local.sh | cut -c1-16) s4-slot-i720back-local.sh"
} > $H/BUILD-7.3.txt
cat $H/BUILD-7.3.txt
echo "== b73 done $(date '+%F %T'): macos-boot $MB"
