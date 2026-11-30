#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
#
# Copy auto/, install/, q7/ and tools/ to OUT with the path placeholders filled from the environment.
# usage: ICELAND_ROOT=... LEAD_DIR=... TABLET_IP=... TABLET_SSH_KEY=... scripts/configure-paths.sh OUT
set -eu
OUT=${1:?usage: configure-paths.sh OUT}
HERE=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
mkdir -p "$OUT"
cp -a "$HERE/scripts/auto" "$HERE/scripts/install" "$HERE/scripts/q7" "$HERE/tools" "$OUT/"
for v in ICELAND_ROOT ICELAND_ROOT_WIN WSL_HOME_WIN LEAD_DIR LEAD_DIR_WIN WIN_HOME WIN_HOME_WIN IPSW_DIR; do
  val=${!v:-}
  [ -z "$val" ] && { echo "note: $v not set, its placeholder stays"; continue; }
  grep -r -l -F "\${$v}" "$OUT" | while read -r f; do
    V="$val" perl -pi -e "s/\\\$\\{$v\\}/\$ENV{V}/g" "$f"
  done
done
echo "configured copy in $OUT (TABLET_IP and TABLET_SSH_KEY are read at run time)"
