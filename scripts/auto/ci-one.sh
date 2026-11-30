#!/bin/bash
# AUTO: dispatch gpu-userland.yml c12 for ONE already-pushed, reviewed branch, poll until the run is really completed (gh run
# watch can return between jobs), download on success. Never dispatches while another run of the workflow is not completed.
#   ci-one.sh <branch>
set -u
B=${1:?branch}; R=mzakamin-hub/iceland-gpu-userland; O=${ICELAND_ROOT}/build/gpu-ci/out
busy() { gh run list -R $R -w gpu-userland.yml -L 10 --json status -q '[.[]|select(.status!="completed")]|length'; }
for i in $(seq 1 120); do [ "$(busy)" = 0 ] && break; sleep 30; done
[ "$(busy)" = 0 ] || { echo "another run still active after 60 min: not dispatching"; exit 2; }
before=$(gh run list -R $R -w gpu-userland.yml -b $B -L 1 --json databaseId -q '.[0].databaseId' 2>/dev/null)
gh workflow run gpu-userland.yml -R $R --ref $B -f stage=c12 -f reuse=yes || exit 1
id=""; for i in $(seq 1 30); do sleep 10; id=$(gh run list -R $R -w gpu-userland.yml -b $B -L 1 --json databaseId -q '.[0].databaseId'); [ -n "$id" ] && [ "$id" != "$before" ] && break; id=""; done
[ -n "$id" ] || { echo "no run appeared"; exit 1; }
echo "$(date +%T) $B run $id started"
while :; do st=$(gh run view $id -R $R --json status -q .status); [ "$st" = completed ] && break; sleep 30; done
c=$(gh run view $id -R $R --json conclusion -q .conclusion); echo "$(date +%T) $B run $id: $c"
[ "$c" = success ] && { mkdir -p $O/$id && gh run download $id -R $R -D $O/$id && echo "downloaded $O/$id"; }
echo "RUN $id $c"
