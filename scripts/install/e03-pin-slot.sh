#!/bin/bash
# INST69 e03: pin the S4 slot copy (install6-9/scripts/s4-slot-i690-local.sh ONLY) to the macos-boot.img of the current
# private/install-s0/install-6.9 build, after a rebuild (a kernel pin swap). Prints the old and new pins.
set -eu
H=${ICELAND_ROOT}/build/install-s0/install6-9
OUT=${ICELAND_ROOT}/build/private/install-s0/install-6.9
SLOT=$H/scripts/s4-slot-i690-local.sh
new=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
[[ "$new" =~ ^[0-9a-f]{64}$ ]] || { echo "no sha256 in $OUT/macos-boot.img.sha256"; exit 1; }
[ "$(sha256sum $OUT/macos-boot.img | cut -d' ' -f1)" = "$new" ] || { echo "macos-boot.img is not its .sha256"; exit 1; }
old=$(sed -n 's/^export IMG_SHA256=\([0-9a-f]\{64\}\)$/\1/p' $SLOT)
[ -n "$old" ] || { echo "no IMG_SHA256 line in $SLOT"; exit 1; }
khead=$(sed -n 's/^kernel head   kit2-all1 \([0-9a-f]\{8\}\).*/\1/p' $OUT/inputs-sha256.txt)
sed -i "s/^export IMG_SHA256=$old\$/export IMG_SHA256=$new/; s/(macos-boot ${old:0:8}; kernel kit2-all1 [0-9a-f]\{8\}/(macos-boot ${new:0:8}; kernel kit2-all1 $khead/" $SLOT
bash -n $SLOT
echo "slot pin: $old -> $new (kernel head $khead)"
grep -n 'IMG_SHA256=\|macos-boot [0-9a-f]\{8\}; kernel' $SLOT | head -3
