#!/bin/bash
# INST69 s02: ONE COMMAND for the owner-1a swap: GPU3's add-on (addon-kit2-set-1, word agx-set=1) into install-6.9.
#   bash s02-swap-agxset.sh <ADDON_DIR> <ADDON_SHA256> <TRUST_SHA256> [CASE]      (CASE default i690s: a NEW q7 case name)
# Steps (any failure stops; nothing touches the tablet):
#   1 the add-on dir: gpu.addon / trustcache.bin = the given sha256s, NGPUADD2
#   2 the line: agx-usecount=cb -> agx-set=1 (e01, GPUWORD=agx-set=1; 6 B shorter), its sha256 is the new ARGSSHA
#   3 the RAM-test line + .cases file for CASE with the new add-on pins (e02)
#   4 the rebuild through the build lane (b01, REBUILD=1, the kernel pin as it stands: KHEAD / KERNEL / KSHA from the env or
#     the script default 642f4b87)
#   5 the S4 slot copy re-pinned to the new macos-boot.img (e03), then the PC dry run (d01)
# Log: install6-9/logs/swap-agxset-<ts>.out. Afterwards: insert lines/95-<CASE>.cases, run it, then the S4 slot as before.
set -euo pipefail
H=${ICELAND_ROOT}/build/install-s0/install6-9
AD=${1:?ADDON_DIR}; AS=${2:?ADDON_SHA256}; TS=${3:?TRUST_SHA256}; CASE=${4:-i690s}
LOG=$H/logs/swap-agxset-$(date +%Y%m%d-%H%M%S).out
exec > >(tee -a "$LOG") 2>&1
echo "== s02 swap to agx-set=1: add-on $AD, case $CASE $(date '+%F %T')"
for h in "$AS" "$TS"; do [[ "$h" =~ ^[0-9a-f]{64}$ ]] || { echo "not a full sha256: $h"; exit 3; }; done
[[ "$CASE" =~ ^[a-z0-9]+$ ]] || { echo "bad case name $CASE"; exit 3; }
[ "$(sha256sum "$AD/gpu.addon" | cut -d' ' -f1)" = "$AS" ] || { echo "$AD/gpu.addon is not $AS"; exit 1; }
[ "$(sha256sum "$AD/trustcache.bin" | cut -d' ' -f1)" = "$TS" ] || { echo "$AD/trustcache.bin is not $TS"; exit 1; }
[ "$(head -c8 "$AD/gpu.addon")" = NGPUADD2 ] || { echo "$AD/gpu.addon is not NGPUADD2"; exit 1; }
echo "== 1 add-on OK: $(basename "$AD") ${AS:0:8} / ${TS:0:8}"
echo "== 2 the line"
out=$(REMAKE=1 GPUWORD=agx-set=1 python3 -I $H/scripts/e01-mk-line.py); echo "$out"
ARGSSHA=$(echo "$out" | sed -n 's/^ARGSSHA=//p'); [[ "$ARGSSHA" =~ ^[0-9a-f]{64}$ ]] || { echo "no ARGSSHA"; exit 1; }
echo "== 3 the RAM-test line and case $CASE"
REMAKE=1 CASE=$CASE ADDON=$(basename "$AD") ADPIN=${AS:0:8} TCPIN=${TS:0:8} python3 -I $H/scripts/e02-mk-i690r.py
echo "== 4 the rebuild (build lane)"
mv -f $H/logs/build-ip69.out $H/logs/build-ip69-before-agxset-$(date +%H%M%S).out 2>/dev/null || true
REBUILD=1 ARGSSHA=$ARGSSHA ADDON_DIR=$AD ADDON_SHA256=$AS TRUST_SHA256=$TS bash $H/scripts/b01-build.sh > $H/logs/build-ip69.out 2>&1 || {
	tail -20 $H/logs/build-ip69.out; echo "BUILD FAILED"; exit 1; }
grep -q '^build exit 0' $H/logs/build-ip69.out || { tail -20 $H/logs/build-ip69.out; echo "BUILD FAILED"; exit 1; }
tail -4 $H/logs/build-ip69.out
echo "== 5 the slot pin and the PC dry run"
bash $H/scripts/e03-pin-slot.sh
CASE=$CASE bash $H/scripts/d01-dryrun-pc.sh > $H/logs/dryrun-pc.out 2>&1 || { tail -20 $H/logs/dryrun-pc.out; echo "DRY RUN FAILED"; exit 1; }
tail -1 $H/logs/dryrun-pc.out
echo "== s02 done $(date '+%F %T'): line $ARGSSHA, macos-boot $(cut -d' ' -f1 ${ICELAND_ROOT}/build/private/install-s0/install-6.9/macos-boot.img.sha256), case file $H/lines/95-$CASE.cases"
