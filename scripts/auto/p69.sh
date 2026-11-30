#!/bin/bash
# P69 (orchestrator, 30 Nov; owner: "Automate all the fixes and testing till instal 6.9 and minimize the time needed"):
# the install-6.9 path end to end, in the shortest order; stops at READY (the write itself stays the orchestrator's, owner 3).
#   1 s02 now (agx-set=1 kit rebuild, case i690s) -> stage i690s + rules, queue it right after gpu3s
#   2 INSTALL-FIRST = all1off all1on2: only the install's own QEMU bars (and the rehearsal) take the lane until they are done
#   3 wait for: rst1o, gpu3s, i690s verdicts (runs/auto done.txt), rehearsal B (PROGRESS.txt), the all1off / all1on2 bars
#   4 after i690s is back in Arch: copy macos-boot.img.zst to the tablet, decompress, check the sha256 (Arch home only)
#   5 write runs/auto/READY69.txt with every result, remove INSTALL-FIRST and P69-ACTIVE, exit 0 (any FAIL: exit 2 at once)
set -u
B=${ICELAND_ROOT}/build; A=$B/runs/auto; I=$B/install-s0/install6-9; O=$B/private/install-s0/install-6.9
LOG=$A/p69.log; R=$A/READY69.txt
say() { echo "$(date +%T) $*" | tee -a $LOG; }
fail() { say "STOP: $*"; echo "P69 STOPPED $(date +%T): $*" >> $R; rm -f $A/INSTALL-FIRST $A/P69-ACTIVE; exit 2; }
touch $A/P69-ACTIVE; : > $R
[ -e $A/INSTALL-FIRST ] || printf 'all1off\nall1on2\n' > $A/INSTALL-FIRST
say "start: INSTALL-FIRST all1off all1on2; P69-ACTIVE set"
# 1 the agx-set swap (owner 1a) and its RAM-test case
TEST=${TEST:-i690s}
if [ "${SKIP_S02:-0}" != 1 ]; then
G=$B/private/install6-gpu/addon-kit2-set-1
bash $I/scripts/s02-swap-agxset.sh $G cad89c6a110e7b13d9e466b4a6a74291b780ffef61920b2249114178b5dd66a9 2f15c8f218802dc4175a713f0ea8ea27a0b8926e7ee30bb1ab36f698cc8fdb33 i690s > $A/p69-s02.out 2>&1 \
  || fail "s02 failed: $(tail -3 $A/p69-s02.out | tr '\n' ' ')"
say "s02 done: $(grep -iE 'dry run|PASS|sha' $A/p69-s02.out | tail -2 | tr '\n' ' ')"
C=$I/lines/95-i690s.cases; [ -s $C ] || C=$(ls -t $I/lines/*i690s*.cases 2>/dev/null | head -1)
[ -s "$C" ] || fail "no i690s .cases from s02"
grep -q 'SOUND=quiet' $C || fail "i690s case is not SOUND=quiet"
cp $C $A/inserts/95-i690s.cases
{ cat $A/rules/i690q.rules; echo "MUST ulog.txt agx-set=1: on by the set: agx-usecount=cb agx-present-sync=1 agx-bindcache=1 agx-cbsched=1 agx-cbwait=1"; } > $A/rules/i690s.rules
python3 - <<'EOF'
A='${ICELAND_ROOT}/build/runs/auto'
q=open(A+'/queue.txt').read().splitlines()
if not any(l.startswith('i690s ') for l in q):
    i=next((k for k,l in enumerate(q) if l.startswith('gpu3s ')), len(q)-1)
    q.insert(i+1,'i690s 12')
open(A+'/queue.txt','w').write('\n'.join(q)+'\n')
EOF
say "i690s staged ($(sha256sum $A/inserts/95-i690s.cases | cut -c1-8)) and queued after gpu3s"
else say "resume: s02 skipped; RAM test case $TEST"; fi
NEED="rst1o $TEST"; [ $TEST = i690s ] && NEED="rst1o gpu3s i690s"
# 3 wait for every result (8 h at most)
v() { grep -E "^$1 " $A/done.txt | tail -1 | awk '{print $2}'; }
t0=$(date +%s); copied=0; bars=0; reh=
while [ $(( $(date +%s) - t0 )) -lt 28800 ]; do
  [ -e $A/STOP ] && fail "runs/auto/STOP present"
  for c in $NEED; do x=$(v $c); case "$x" in ''|PASS|PARTIAL) ;; *) fail "$c first-pass $x";; esac; done
  reh=$(grep -E '== B: (PASS|FAIL)' $I/rehearsal/PROGRESS.txt | tail -1)
  case "$reh" in *FAIL*) fail "rehearsal $reh";; esac
  if [ $bars = 0 ] && [ -s $B/runs/all1/logs/all1on2-642f4b8-drv2.out ] && ! pgrep -f c20-bar-all1.sh > /dev/null; then
    bars=1; rm -f $A/INSTALL-FIRST; say "all1 bars finished: INSTALL-FIRST removed (the lane bars may run)"
    bash $B/runs/all1/scripts/h02-bar-verdict.sh all1off 642f4b8 > $A/p69-all1off.txt 2>&1
    bash $B/runs/all1/scripts/h02-bar-verdict.sh all1on2 642f4b8 > $A/p69-all1on2.txt 2>&1
    grep -hE 'counts|serial' $A/p69-all1off.txt $A/p69-all1on2.txt | tee -a $LOG
  fi
  # 4 the tablet copy, once i690s is judged and the tablet is idle in Arch
  if [ $copied = 0 ] && [ -n "$(v $TEST)" ] && [ -z "$(cat $B/runs/lead5/TABLET-BUSY 2>/dev/null)" ]; then
    S=$(sha256sum $O/macos-boot.img | cut -d' ' -f1)
    if timeout 900 bash -c "ssh -o BatchMode=yes -o ConnectTimeout=8 tablet 'mkdir -p ~/iceland-install/i690' && scp -q -o BatchMode=yes $O/macos-boot.img.zst tablet:iceland-install/i690/macos-boot.img.zst && ssh -o BatchMode=yes tablet 'cd ~/iceland-install/i690 && rm -f macos-boot.img && zstd -q -d macos-boot.img.zst -o macos-boot.img && sha256sum macos-boot.img && sha256sum ~/iceland-install/i689/macos-boot.img'" > $A/p69-copy.txt 2>&1 \
       && grep -q "^$S " $A/p69-copy.txt; then copied=1; say "tablet copy OK: $(cut -c1-16 $A/p69-copy.txt | tr '\n' ' ')"
    else say "tablet copy failed (will retry): $(tail -2 $A/p69-copy.txt | tr '\n' ' ')"; sleep 120; fi
  fi
  ok=1; for c in $NEED; do [ -n "$(v $c)" ] || ok=0; done
  if [ $ok = 1 ] && [ -n "$reh" ] && [ $bars = 1 ] && [ $copied = 1 ]; then
    { echo "P69 READY $(date '+%F %T') (first-pass verdicts; the orchestrator judges, then tells the owner, then writes)"
      for c in $NEED; do echo "$c $(v $c)"; done; echo "rehearsal $reh"
      grep -hE 'counts|serial' $A/p69-all1off.txt $A/p69-all1on2.txt
      echo "kit: macos-boot.img $(sha256sum $O/macos-boot.img | cut -c1-16); line $(sha256sum $I/install-6.9-args-tablet.toml | cut -c1-16)"
      echo "tablet copy:"; cat $A/p69-copy.txt; } > $R
    rm -f $A/P69-ACTIVE; say "READY: $R"; exit 0
  fi
  sleep 60
done
fail "8 h passed without every result"
