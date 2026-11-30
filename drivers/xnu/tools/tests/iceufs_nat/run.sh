#!/bin/bash
# The native UFS path's host tests (lane B): nat_test (hakios_iceland_ufs_nat.h) and wl_test (the driver's own whitelist
# and command builders, cut out of bsd/dev/hakios_iceland_ufs.c). run.sh [OUTDIR] -- exit 0 = both PASS.
set -u
T=$(cd "$(dirname "$0")" && pwd)
X=$(cd "$T/../../.." && pwd)
O=${1:-${TMPDIR:-/tmp}/iceufs_nat_test}
mkdir -p "$O"
st=0
cc -O1 -Wall -Werror -o "$O/nat_test" "$T/nat_test.c" && "$O/nat_test" || st=1
python3 -I "$T/wl_test.py" "$X/bsd/dev/hakios_iceland_ufs.c" "$X/bsd/dev/hakios_iceland_ufs_nat.h" "$O" || st=1
echo "iceufs_nat host tests: $([ $st = 0 ] && echo PASS || echo FAIL)"
exit $st
