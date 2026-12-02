#!/bin/bash
# INSTALL73 e03: from install7-2/scripts/s4-slot-i720-local.sh (not edited; pinned to 7.2 8d206739 over 7.1 0814c58d) make
#   s4-slot-i730-local.sh      the install-7.3 write: IMG = install-7.3/macos-boot.img, RIMG ~/iceland-install/i730, PREV_SHA = 7.2
#                              8d206739, yes word --owner-yes-install-7.3, record names -i730
#   s4-slot-i720back-local.sh  the rollback: IMG = 7.2 8d206739 from ~/iceland-install/i720, PREV_SHA = the 7.3 image,
#                              yes word --owner-yes-rollback-7.2, record names -i720back
#   bash e03-mk-slots73.sh <LINE sha>
# Neither is run (bash -n and the refusal without the yes word only: exit 9 before any step).
set -eu
H=${ICELAND_ROOT}/build/install-s0/install7-3
SRC=${ICELAND_ROOT}/build/install-s0/install7-2/scripts/s4-slot-i720-local.sh
OUT=${ICELAND_ROOT}/build/private/install-s0/install-7.3
LSHA=${1:?LINE sha}
P=8d206739d7dc92844703222bc6258e74499fa3248a613c31a68a46879be5d8b8      # 7.2 (installed)
OLDP=0814c58d9de641d236aab1ed5fd71eecc42d373fd4d06ee5e7c0e8ea6c1aeea1   # 7.1 (what i720 guards)
N=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
[[ "$N" =~ ^[0-9a-f]{64}$ ]] && [ "$(sha256sum $OUT/macos-boot.img | cut -d' ' -f1)" = $N ] || { echo "no verified image in $OUT"; exit 1; }
[ "$(sha256sum ${ICELAND_ROOT}/build/private/install-s0/install-7.2/macos-boot.img | cut -d' ' -f1)" = $P ] || { echo "7.2 image is not $P"; exit 1; }
grep -q "^export IMG_SHA256=$P\$" $SRC && grep -q "^PREV_SHA=$OLDP " $SRC || { echo "$SRC is not pinned 7.2 8d206739 over 7.1"; exit 1; }
Y=$(grep -n '^\[ "${1:-}" = --owner-yes-install-7.2 \]' $SRC | cut -d: -f1); [ -n "$Y" ] || { echo "no yes line in $SRC"; exit 1; }
W=$H/scripts/s4-slot-i730-local.sh; R=$H/scripts/s4-slot-i720back-local.sh
{ sed -n 1p $SRC
  echo "# s4-slot-i730-local.sh (INSTALL73 lane, 02 Dec, made by install7-3/scripts/e03-mk-slots73.sh): a NEW COPY of"
  echo "# install7-2/scripts/s4-slot-i720-local.sh (not edited) with IMG = install-7.3 (macos-boot ${N:0:8}; kernel kit2-dpa3 83ad67cd"
  echo "# kernel-dc d8d64e6b; add-on addon-kit2-g3-1 63de8aab / a70bb083; line install7-3/install-7.3-args-tablet.toml ${LSHA:0:8} = 7.2's"
  echo "# 98e2e512 + icegpu_uifloor=1000), RIMG ~/iceland-install/i730/macos-boot.img, PREV_SHA = install-7.2 8d206739 (the range must"
  echo "# hold it), record names -i730, yes word --owner-yes-install-7.3. NOT RUN by the lane. Rollback (new yes):"
  echo "# install7-3/scripts/s4-slot-i720back-local.sh --owner-yes-rollback-7.2. The s4-slot-i720-local.sh header follows."
  sed -n "2,$((Y-1))p" $SRC
  sed -n "$Y,\$p" $SRC | sed \
    -e 's/--owner-yes-install-7\.2\b/--owner-yes-install-7.3/g' -e 's/the install-7\.2 write/the install-7.3 write/' \
    -e "s#^export IMG=${ICELAND_ROOT}/build/private/install-s0/install-7.2/macos-boot.img#export IMG=$OUT/macos-boot.img#" \
    -e "s/^export IMG_SHA256=$P/export IMG_SHA256=$N/" \
    -e 's#~/iceland-install/i720/macos-boot.img#~/iceland-install/i730/macos-boot.img#' \
    -e "s/^PREV_SHA=$OLDP   # install-7.1 kit3-59:/PREV_SHA=$P   # install-7.2:/" \
    -e 's/i720/i730/g' \
    -e "s/install-7\.1's/install-7.2's/; s/pre-write: install-7\.1 /pre-write: install-7.2 /" \
    -e "s/(install-7\.2: macos-boot/(install-7.3: macos-boot/g; s/line 98e2e512/line ${LSHA:0:8}/g" \
    -e 's#^echo "ROLLBACK.*#echo "ROLLBACK (a new owner yes): bash ${ICELAND_ROOT}/build/install-s0/install7-3/scripts/s4-slot-i720back-local.sh --owner-yes-rollback-7.2 (7.2 $PREV_SHA from ~/iceland-install/i720/macos-boot.img)"#'
} > $W
{ sed -n 1p $SRC
  echo "# s4-slot-i720back-local.sh (INSTALL73 lane, 02 Dec, made by install7-3/scripts/e03-mk-slots73.sh): the ROLLBACK from install-7.3"
  echo "# (macos-boot ${N:0:8}) to install-7.2: a NEW COPY of install7-2/scripts/s4-slot-i720-local.sh (not edited) with the same IMG"
  echo "# (7.2 8d206739, tablet copy ~/iceland-install/i720/macos-boot.img) but PREV_SHA = the 7.3 image ${N:0:8} (the range must hold"
  echo "# 7.3), record names -i720back, yes word --owner-yes-rollback-7.2. NOT RUN by the lane; only with a new owner yes."
  echo "# The s4-slot-i720-local.sh header follows."
  sed -n "2,$((Y-1))p" $SRC
  sed -n "$Y,\$p" $SRC | sed \
    -e 's/--owner-yes-install-7\.2\b/--owner-yes-rollback-7.2/g' -e 's/the install-7\.2 write/the rollback-to-7.2 write/' \
    -e "s/^PREV_SHA=$OLDP   # install-7.1 kit3-59:/PREV_SHA=$N   # install-7.3:/" \
    -e 's/-i720\.log/-i720back.log/; s/install-s4-i720/install-s4-i720back/g; s/s4-i720-dry/s4-i720back-dry/; s/after-s4-i720\.txt/after-s4-i720back.txt/g' \
    -e "s/install-7\.1's/install-7.3's/; s/pre-write: install-7\.1 /pre-write: install-7.3 /" \
    -e 's/(install-7\.2: macos-boot/(rollback to install-7.2: macos-boot/g' \
    -e 's#^echo "ROLLBACK.*#echo "BACK ON 7.2 (8d206739). To return to 7.3 (a new owner yes): bash ${ICELAND_ROOT}/build/install-s0/install7-3/scripts/s4-slot-i730-local.sh --owner-yes-install-7.3"#'
} > $R
chmod +x $W $R
for f in $W $R; do
  bash -n $f || { echo "bash -n FAILED $f"; exit 1; }
  rc=0; bash $f < /dev/null > /tmp/i73-norun.txt 2>&1 || rc=$?; first=$(head -1 /tmp/i73-norun.txt); rm -f /tmp/i73-norun.txt
  [ $rc = 9 ] || { echo "$f: without the yes word exit $rc, not 9"; exit 1; }
  echo "$(basename $f) $(sha256sum $f | cut -c1-16): bash -n OK; no yes word: exit 9 ($first)"
  if sed -n "$Y,\$p" $f | grep -v '^\s*#' | grep -nE '7\.1|0814c58d|i711|kit3-59|--owner-yes-install-7\.2\b'; then echo "STALE text left in $f"; exit 1; fi
done
if sed -n "$Y,\$p" $W | grep -v '^\s*#' | grep -n 'i720' | grep -v 'i720back\|iceland-install/i720'; then echo "STALE i720 in $W"; exit 1; fi
grep -nE '^(export (IMG|IMG_SHA256|RIMG)|PREV_SHA|LOG)=|^\[ "\$\{1' $W $R | cut -c1-200
diff $SRC $W > $H/logs/s4-i730-vs-i720.diff || true; diff $SRC $R > $H/logs/s4-i720back-vs-i720.diff || true
