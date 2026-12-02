#!/bin/bash
# INSTALL72 e03: from install7-1/scripts/s4-slot-i711-local.sh (not edited; pinned to 7.1 kit3-59 0814c58d) make
#   s4-slot-i720-local.sh      the install-7.2 write: IMG = install-7.2/macos-boot.img, RIMG ~/iceland-install/i720, PREV_SHA = 7.1
#                              0814c58d, yes word --owner-yes-install-7.2, record names -i720
#   s4-slot-i711back-local.sh  the rollback: IMG = 7.1 kit3-59 0814c58d from ~/iceland-install/i711, PREV_SHA = the 7.2 image,
#                              yes word --owner-yes-rollback-7.1, record names -i711back
#   bash e03-mk-slots72.sh <LINE sha>
# Neither is run (bash -n and the refusal without the yes word only: exit 9 before any step).
set -eu
H=${ICELAND_ROOT}/build/install-s0/install7-2
SRC=${ICELAND_ROOT}/build/install-s0/install7-1/scripts/s4-slot-i711-local.sh
OUT=${ICELAND_ROOT}/build/private/install-s0/install-7.2
LSHA=${1:?LINE sha}
P=0814c58d9de641d236aab1ed5fd71eecc42d373fd4d06ee5e7c0e8ea6c1aeea1      # 7.1 kit3-59 (installed)
OLDP=6f16f18afd40e882d52a88123994130c92b74759110933263fbc4f3dd70b715e   # 7.0b (what i711 guards)
N=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
[[ "$N" =~ ^[0-9a-f]{64}$ ]] && [ "$(sha256sum $OUT/macos-boot.img | cut -d' ' -f1)" = $N ] || { echo "no verified image in $OUT"; exit 1; }
[ "$(sha256sum ${ICELAND_ROOT}/build/private/install-s0/install-7.1-kit3-59/macos-boot.img | cut -d' ' -f1)" = $P ] || { echo "7.1 image is not $P"; exit 1; }
grep -q "^export IMG_SHA256=$P\$" $SRC && grep -q "^PREV_SHA=$OLDP " $SRC || { echo "$SRC is not pinned 7.1 0814c58d over 7.0b"; exit 1; }
Y=$(grep -n '^\[ "${1:-}" = --owner-yes-install-7.1 \]' $SRC | cut -d: -f1); [ -n "$Y" ] || { echo "no yes line in $SRC"; exit 1; }
W=$H/scripts/s4-slot-i720-local.sh; R=$H/scripts/s4-slot-i711back-local.sh
{ sed -n 1p $SRC
  echo "# s4-slot-i720-local.sh (INSTALL72 lane, 02 Dec, made by install7-2/scripts/e03-mk-slots72.sh): a NEW COPY of"
  echo "# install7-1/scripts/s4-slot-i711-local.sh (not edited) with IMG = install-7.2 (macos-boot ${N:0:8}; kernel kit2-dpa3 83ad67cd"
  echo "# kernel-dc d8d64e6b; add-on nm2-1 817222e9 / 65f5b992; line install7-2/install-7.2-args-tablet.toml ${LSHA:0:8} = 7.1's fc041f70"
  echo "# + icedpa=79), RIMG ~/iceland-install/i720/macos-boot.img, PREV_SHA = install-7.1 kit3-59 0814c58d (the range must hold it),"
  echo "# record names -i720, yes word --owner-yes-install-7.2. NOT RUN by the lane. Rollback (new yes):"
  echo "# install7-2/scripts/s4-slot-i711back-local.sh --owner-yes-rollback-7.1. The s4-slot-i711-local.sh header follows."
  sed -n "2,$((Y-1))p" $SRC
  sed -n "$Y,\$p" $SRC | sed \
    -e 's/--owner-yes-install-7\.1\b/--owner-yes-install-7.2/g' -e 's/the install-7\.1 write/the install-7.2 write/' \
    -e "s#^export IMG=${ICELAND_ROOT}/build/private/install-s0/install-7.1-kit3-59/macos-boot.img#export IMG=$OUT/macos-boot.img#" \
    -e "s/^export IMG_SHA256=$P/export IMG_SHA256=$N/" \
    -e 's#~/iceland-install/i711/macos-boot.img#~/iceland-install/i720/macos-boot.img#' \
    -e "s/^PREV_SHA=$OLDP   # install-7.0b:/PREV_SHA=$P   # install-7.1 kit3-59:/" \
    -e 's/i711/i720/g' \
    -e "s/install-7\.0b's/install-7.1's/; s/pre-write: install-7\.0b /pre-write: install-7.1 /" \
    -e "s/(install-7\.1 kit3-59: macos-boot/(install-7.2: macos-boot/g; s/line fc041f70/line ${LSHA:0:8}/g" \
    -e 's#^echo "ROLLBACK.*#echo "ROLLBACK (a new owner yes): bash ${ICELAND_ROOT}/build/install-s0/install7-2/scripts/s4-slot-i711back-local.sh --owner-yes-rollback-7.1 (7.1 $PREV_SHA from ~/iceland-install/i711/macos-boot.img)"#'
} > $W
{ sed -n 1p $SRC
  echo "# s4-slot-i711back-local.sh (INSTALL72 lane, 02 Dec, made by install7-2/scripts/e03-mk-slots72.sh): the ROLLBACK from install-7.2"
  echo "# (macos-boot ${N:0:8}) to install-7.1 kit3-59: a NEW COPY of install7-1/scripts/s4-slot-i711-local.sh (not edited) with the same"
  echo "# IMG (7.1 kit3-59 0814c58d, tablet copy ~/iceland-install/i711/macos-boot.img) but PREV_SHA = the 7.2 image ${N:0:8} (the range"
  echo "# must hold 7.2), record names -i711back, yes word --owner-yes-rollback-7.1. NOT RUN by the lane; only with a new owner yes."
  echo "# The s4-slot-i711-local.sh header follows."
  sed -n "2,$((Y-1))p" $SRC
  sed -n "$Y,\$p" $SRC | sed \
    -e 's/--owner-yes-install-7\.1\b/--owner-yes-rollback-7.1/g' -e 's/the install-7\.1 write/the rollback-to-7.1 write/' \
    -e "s/^PREV_SHA=$OLDP   # install-7.0b:/PREV_SHA=$N   # install-7.2:/" \
    -e 's/-i711\.log/-i711back.log/; s/install-s4-i711/install-s4-i711back/g; s/s4-i711-dry/s4-i711back-dry/; s/after-s4-i711\.txt/after-s4-i711back.txt/g' \
    -e "s/install-7\.0b's/install-7.2's/; s/pre-write: install-7\.0b /pre-write: install-7.2 /" \
    -e 's/(install-7\.1 kit3-59: macos-boot/(rollback to install-7.1 kit3-59: macos-boot/g' \
    -e 's#^echo "ROLLBACK.*#echo "BACK ON 7.1 (0814c58d). To return to 7.2 (a new owner yes): bash ${ICELAND_ROOT}/build/install-s0/install7-2/scripts/s4-slot-i720-local.sh --owner-yes-install-7.2"#'
} > $R
chmod +x $W $R
for f in $W $R; do
  bash -n $f || { echo "bash -n FAILED $f"; exit 1; }
  rc=0; bash $f < /dev/null > /tmp/i72-norun.txt 2>&1 || rc=$?; first=$(head -1 /tmp/i72-norun.txt); rm -f /tmp/i72-norun.txt
  [ $rc = 9 ] || { echo "$f: without the yes word exit $rc, not 9"; exit 1; }
  echo "$(basename $f) $(sha256sum $f | cut -c1-16): bash -n OK; no yes word: exit 9 ($first)"
  if sed -n "$Y,\$p" $f | grep -v '^\s*#' | grep -nE '7\.0b|6f16f18a|i701|--owner-yes-install-7\.1\b'; then echo "STALE text left in $f"; exit 1; fi
done
if sed -n "$Y,\$p" $W | grep -v '^\s*#' | grep -n 'i711' | grep -v 'i711back\|iceland-install/i711'; then echo "STALE i711 in $W"; exit 1; fi
grep -nE '^(export (IMG|IMG_SHA256|RIMG)|PREV_SHA|LOG)=|^\[ "\$\{1' $W $R | cut -c1-200
diff $SRC $W > $H/logs/s4-i720-vs-i711.diff || true; diff $SRC $R > $H/logs/s4-i711back-vs-i711.diff || true
