#!/bin/bash
# AUTO: read-only memory probe for one case: resident / physical footprint of WindowServer, Dock and the GPU-related
# daemons over key-login SSH, at +4 and +8 min after macOS comes up (named processes only; no sudo).
#   mem-probe.sh <case> [since-epoch]
C=${1:?case}; SINCE=${2:-$(date +%s)}
A=${ICELAND_ROOT}/build/runs/auto; O=$A/results/$C; mkdir -p "$O"
D=${ICELAND_ROOT}/build/runs/macos-live-diag
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
end=$(( $(date +%s) + 12600 ))
while [ "$(stat -c %Y $D/last-ip)" -le "$SINCE" ]; do [ $(date +%s) -gt $end ] && exit 3; [ -e $A/STOP ] && exit 4; sleep 10; done
IP=$(cat $D/last-ip)
for t in 240 480; do
  sleep $(( t - ( t == 480 ? 240 : 0 ) ))
  timeout 60 ssh $OPTS iceland@$IP "date +%T; ps -axo pid,rss,vsz,comm | grep -E 'WindowServer|/Dock\.app|Dock\$|iconservicesagent|ShaderCache|VTDecoderXPC' | grep -v grep; vm_stat | head -8" > "$O/mem-$t.txt" 2>&1
done
echo "$(date +%T) mem probe done" >> "$O/collect.log"
