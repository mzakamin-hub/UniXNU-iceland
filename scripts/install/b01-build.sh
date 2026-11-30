#!/bin/bash
# INST69 b01: syntax check, then the install-6.9 payload / userdata build through the build lane (PC only).
#   bash b01-build.sh [check]     check: bash -n + the diff against v20 only
H=${ICELAND_ROOT}/build/install-s0/install6-9
S=$H/scripts/ip69-payload.sh
bash -n "$S" || { echo "bash -n FAILED"; exit 1; }
echo "bash -n OK: $S $(sha256sum "$S" | cut -c1-16)"
diff ${ICELAND_ROOT}/build/install-s0/install6-2/ip6-payload-v20.sh "$S" > $H/logs/ip69-vs-v20.diff
echo "diff vs v20: $(grep -c '^[<>]' $H/logs/ip69-vs-v20.diff) changed lines -> $H/logs/ip69-vs-v20.diff"
[ "${1:-}" = check ] && exit 0
[ -e ${ICELAND_ROOT}/build/private/install-s0/install-6.9 ] && [ "${REBUILD:-0}" != 1 ] && { echo "OUT exists (REBUILD=1 to replace it)"; exit 3; }
cd $H || exit 1
REBUILD=${REBUILD:-0} bash ${ICELAND_ROOT}/build/runs/heavy-lane.sh build bash "$S"
echo "build exit $?"
