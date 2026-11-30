#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
#
# Assemble the iceland macOS kernel source tree:
#   1. Apple's xnu-12377.121.6 (apple-oss-distributions/xnu, tag xnu-12377.121.6)
#   2. the hakios-arm64e-dada kernel patch at 85896d8 (superboyyy/hakios-arm64e-dada, APSL-2.0)
#   3. drivers/xnu/ of this repository copied in (new files only)
#   4. patches/xnu-12377/series (the install-6.9 kernel, tested on hardware)
#   5. optionally patches/xnu-12377-next/series (next-kernel lanes, UNTESTED ON HARDWARE)
#
# usage: scripts/apply-xnu.sh OUT_DIR [--next]
# The generated address and stub files of the native drivers (iokit/Native/*/native_*_{addresses,stubs}_26C5035r.s)
# are not in this repository: they are made from your own macOS 27.3 (26C5035r) kernel collection by each driver's
# gen_abi.py / gen_bindings.py (see docs/building.md).
set -eu
OUT=${1:?usage: apply-xnu.sh OUT_DIR [--next]}
NEXT=${2:-}
HERE=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
XNU_URL=https://github.com/apple-oss-distributions/xnu.git
XNU_TAG=xnu-12377.121.6
DADA_URL=https://raw.githubusercontent.com/superboyyy/hakios-arm64e-dada/85896d84fbb869bf343b0043a1a5198145b407de
DADA_PATCH=kernel/xnu-12377.121.6-dada.patch
DADA_SHA256=4df8910295925933ff066f31608e78908ed7629a9d45610aa01584bdc8966277

[ -e "$OUT" ] && { echo "$OUT exists" >&2; exit 1; }
git clone -q --depth 1 --branch "$XNU_TAG" "$XNU_URL" "$OUT"
rm -rf "$OUT/.git"
curl -fsSL -o "$OUT.dada.patch" "$DADA_URL/$DADA_PATCH"
echo "$DADA_SHA256  $OUT.dada.patch" | sha256sum -c -
(cd "$OUT" && git apply --whitespace=nowarn -p1 "$OUT.dada.patch")
rm -f "$OUT.dada.patch"
cp -a "$HERE/drivers/xnu/." "$OUT/"
apply_series() {
  local dir=$1
  grep -v -E '^(#|$)' "$dir/series" | while read -r p; do
    echo "apply $p"
    (cd "$OUT" && git apply --whitespace=nowarn -p1 "$dir/$p")
  done
}
apply_series "$HERE/patches/xnu-12377"
if [ "$NEXT" = "--next" ]; then
  echo "applying the next-kernel lanes (UNTESTED ON HARDWARE)"
  apply_series "$HERE/patches/xnu-12377-next"
fi
echo "done: $OUT"
