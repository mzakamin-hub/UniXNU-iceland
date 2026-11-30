#!/bin/bash
# INST69 s03 (30 Nov ~05:15, gpu3s FAILED): back to the proven v2 kit: line GPUWORD=agx-usecount=cb (must be f53bdbea),
# add-on addon-kit2-all1-1 ee79ed2a / 13553da5, kernel 642f4b87 (the script default); rebuild, re-pin the slot copy, dry run.
set -euo pipefail
H=${ICELAND_ROOT}/build/install-s0/install6-9
O=${ICELAND_ROOT}/build/private/install-s0/install-6.9
LOG=$H/logs/back-to-v2-$(date +%Y%m%d-%H%M%S).out
exec > >(tee -a "$LOG") 2>&1
echo "== s03 $(date '+%F %T'); before: line $(sha256sum $H/install-6.9-args-tablet.toml | cut -c1-8), macos-boot $(cut -c1-8 $O/macos-boot.img.sha256 2>/dev/null)"
grep -E '^(gpu.addon|trustcache|kernel head)' $O/inputs-sha256.txt 2>/dev/null || true
echo "== 1 the v2 line"
out=$(REMAKE=1 GPUWORD=agx-usecount=cb python3 -I $H/scripts/e01-mk-line.py); echo "$out"
[ "$(sha256sum $H/install-6.9-args-tablet.toml | cut -d' ' -f1)" = f53bdbeaf6e63f08c3c0984aba95f781613cd3568c6f4d562c45ecf73eb4dd40 ] || { echo "the line is NOT f53bdbea"; exit 1; }
echo "line = v2 f53bdbea"
echo "== 2 rebuild (all1-1 pins, 642f4b87)"
mv -f $H/logs/build-ip69.out $H/logs/build-ip69-agxset-$(date +%H%M%S).out 2>/dev/null || true
REBUILD=1 ARGSSHA=f53bdbeaf6e63f08c3c0984aba95f781613cd3568c6f4d562c45ecf73eb4dd40 \
	ADDON_DIR=${ICELAND_ROOT}/build/private/install6-gpu/addon-kit2-all1-1 \
	ADDON_SHA256=ee79ed2a3f884ea6e4eda695f2f0249e11dd3f3cfd856c17d9eb93b362f2d779 \
	TRUST_SHA256=13553da5b4cbcdd3ab12d8472479f4f3c7b2bc9576d62a8942fe6fd32c0b7c3f \
	KHEAD=642f4b87 KERNEL=${ICELAND_ROOT}/build/private/kit2-gpu/build-642f4b8-drv2-strong-pmk/kernel-dc/kernel.macho \
	KSHA=687f0f194aeb00560c747a262f7623812f973446a9a0a38cb6af7ab4ac2e8b11 \
	bash $H/scripts/b01-build.sh > $H/logs/build-ip69.out 2>&1 || true
grep -q '^build exit 0' $H/logs/build-ip69.out || { tail -20 $H/logs/build-ip69.out; echo "BUILD FAILED"; exit 1; }
grep -E 'GPU word|iceusbh 0x|range macos|new: ' $H/logs/build-ip69.out
echo "== 3 slot pin + dry run"
bash $H/scripts/e03-pin-slot.sh
mv -f $H/logs/dryrun-pc.out $H/logs/dryrun-pc-agxset-$(date +%H%M%S).out 2>/dev/null || true
CASE=i690r bash $H/scripts/d01-dryrun-pc.sh > $H/logs/dryrun-pc.out 2>&1 || { tail -20 $H/logs/dryrun-pc.out; echo "DRY RUN FAILED"; exit 1; }
tail -1 $H/logs/dryrun-pc.out
echo "== record"
cat $O/SHA256SUMS $O/macos-boot.img.zst.sha256
grep -E '^(kernel.macho|gpu.addon|trustcache|args line|kernel head|ADT variant|epoch)' $O/inputs-sha256.txt
grep -n 'export IMG_SHA256=' $H/scripts/s4-slot-i690-local.sh
echo "== s03 done $(date '+%F %T')"
