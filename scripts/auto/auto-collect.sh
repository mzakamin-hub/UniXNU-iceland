#!/bin/bash
# AUTO (29 Nov, orchestrator): read-only evidence collector for one unattended tablet case.
#   auto-collect.sh <case> <minutes-after-macOS-up>
# Waits (up to 30 min) for macOS to rewrite macos-live-diag/last-ip, then pulls over key-login SSH at +2, +5 and
# +(minutes-2) min: the kernel log mirror (iceland-kmsg boot.txt), unified-log lines (native-metal / OUT_OF_DEVICE_MEMORY /
# kernel camera + GPU lines), crash-report names, and for GPU cases the Core Image probe (probe-phase ci). Each pull
# overwrites the last, so the newest complete pull wins. Never writes on the tablet.
C=${1:?case}; W=${2:-12}; SINCE=${3:-}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
S=${LEAD_DIR}
O=$A/results/$C; mkdir -p "$O"
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
log() { echo "$(date +%T) $*" | tee -a "$O/collect.log"; }
start=${SINCE:-$(date +%s)}; log "$C: waiting for macOS (last-ip newer than $(date -d @$start +%T))"
# 30 Nov: if this case's run ends (run-one logs "<case> finished") while macOS never reached the network, stop waiting
fin0=$(grep -c "$C: run-one: .* $C finished" $A/LOG.md)
while [ "$(stat -c %Y $D/last-ip)" -le "$start" ]; do
  # run-one's gate can hold a case for up to 180 min before it boots, so wait 210 min (STOP file ends it early)
  [ -e $A/STOP ] && { log "STOP: collector ends"; exit 4; }
  [ "$(grep -c "$C: run-one: .* $C finished" $A/LOG.md)" -gt "$fin0" ] && { log "run ended with no macOS on the network (no Wi-Fi?)"; echo NONET > "$O/boot.txt"; exit 3; }
  [ $(( $(date +%s) - start )) -gt 12600 ] && { log "no macOS in 210 min"; echo NOBOOT > "$O/boot.txt"; exit 3; }
  sleep 10
done
IP=$(cat $D/last-ip); up=$(date +%s); log "macOS up after $(( up - start )) s"
echo "UP $(( up - start ))" > "$O/boot.txt"
pull() {
  local tag=$1
  timeout 25 ssh $OPTS iceland@$IP true 2>/dev/null || { log "pull $tag: macOS not reachable (reset already?): kept the last pull"; return; }
  timeout 90 ssh $OPTS iceland@$IP "cat /private/var/tmp/iceland-kmsg/boot.txt 2>/dev/null" > "$O/kmsg.tmp" 2>/dev/null
  [ -s "$O/kmsg.tmp" ] && mv -f "$O/kmsg.tmp" "$O/kmsg.txt" || rm -f "$O/kmsg.tmp"
  # boot.txt is capped at 1 MiB (the start of the run); last.txt holds the newest lines: keep both, and judge on both
  timeout 90 ssh $OPTS iceland@$IP "cat /private/var/tmp/iceland-kmsg/last.txt 2>/dev/null" > "$O/kmsg-last.tmp" 2>/dev/null
  [ -s "$O/kmsg-last.tmp" ] && mv -f "$O/kmsg-last.tmp" "$O/kmsg-last.txt" || rm -f "$O/kmsg-last.tmp"
  # the kmsg mirror keeps only the newest 1 MiB (it started at ~33 s uptime in cam3t), so early boot lines are lost there;
  # the unified log keeps the kernel's own lines from boot: take them too (our words, faults, panics); --last boot,
  # because the unified log spans reboots (pbva's 30 min window held chgb1f's icedtr lines)
  timeout 180 ssh $OPTS iceland@$IP "/usr/bin/log show --last boot --style compact --predicate 'process BEGINSWITH \"kernel\"' 2>/dev/null | grep -aE 'ice|panic|esr 0x|smmu|SMMU|FAULT|carve|GDSC|PAS |RPMh|bootargs|boot-args' | tail -20000" > "$O/klog.tmp" 2>/dev/null
  [ -s "$O/klog.tmp" ] && mv -f "$O/klog.tmp" "$O/klog.txt" || rm -f "$O/klog.tmp"
  cat "$O/klog.txt" "$O/kmsg.txt" "$O/kmsg-last.txt" 2>/dev/null | awk '!seen[$0]++' > "$O/kmsg-all.txt"
  # /usr/bin/log: the login shell is zsh, whose own `log` builtin shadows Apple's tool
  timeout 150 ssh $OPTS iceland@$IP "/usr/bin/log show --last boot --style compact 2>/dev/null | grep -aE 'native-metal:|OUT_OF_DEVICE_MEMORY|agx-cishaderwrite' | tail -400" > "$O/ulog.tmp" 2>&1
  [ -s "$O/ulog.tmp" ] && mv -f "$O/ulog.tmp" "$O/ulog.txt" || { mv -f "$O/ulog.tmp" "$O/ulog-empty-$tag.txt" 2>/dev/null; }
  timeout 60 ssh $OPTS iceland@$IP "ls -1t /Library/Logs/DiagnosticReports ~/Library/Logs/DiagnosticReports 2>/dev/null | grep -E 'WindowServer|Dock|iconservicesagent|Finder|Photo Booth|FaceTime|Safari' | head -30" > "$O/crashes.txt" 2>&1
  log "pull $tag: kmsg $(wc -l < "$O/kmsg.txt" 2>/dev/null || echo 0) lines, klog $(wc -l < "$O/klog.txt" 2>/dev/null || echo 0), ulog $(wc -l < "$O/ulog.txt" 2>/dev/null || echo 0), crashes $(grep -cv '^$' "$O/crashes.txt")"
}
sleep 120; pull a
case "$C" in gpa*|gpb*|chg*|all1*|gpu3*|eld*) bash "$S/probe-phase.sh" "$O" ci > "$O/probe.log" 2>&1; log "probe-phase ci exit $?";; esac
# a case may bring its own extra pull (runs/auto/pulls/<case>.sh <case>): started beside the collector after pull a
[ -f $A/pulls/$C.sh ] && { bash $A/pulls/$C.sh "$C" > "$O/extra-pull.log" 2>&1 & log "extra pull pulls/$C.sh started"; }
sleep 180; pull b
rest=$(( (W - 2) * 60 - ( $(date +%s) - up ) )); [ $rest -gt 0 ] && sleep $rest
pull c
wait; log "done"
