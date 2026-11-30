#!/bin/bash
# The loader's iPad identity (iPad17,3 / J820AP, iPad Pro 13-inch (M5)) from the pinned iPadOS 26.6.2 IPSW's device
# tree. Apple's data: it stays in ~/ipsw (never in a repository); xnuloader/build.sh iceland picks it up.
#   mk-identity.sh [DeviceTree.j820ap.bin] [OUT.h]
# has-exclaves / exclaves-enabled are written as 0: with them iOS 26's CoreAnimation (backboardd) builds
# exclave-backed indicators that need Apple silicon's secure monitors and aborts (SILManager).
set -euo pipefail
BASE=$(cd "$(dirname "$0")/../.." && pwd)
DT=${1:-$HOME/ipsw/work/dt/DeviceTree.j820ap.bin}
OUT=${2:-$HOME/ipsw/work/ipad-root/identity/identity-j820ap.h}
mkdir -p "$(dirname "$OUT")"
python3 "$BASE/xnuloader/mkidentity.py" "$DT" --zero has-exclaves,exclaves-enabled > "$OUT.tmp"
mv "$OUT.tmp" "$OUT"
grep -c '^	{ "' "$OUT" | sed "s|^|$OUT: |;s|$| properties|"
