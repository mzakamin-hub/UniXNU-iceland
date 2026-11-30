#!/bin/bash
# P70 (orchestrator, 30 Nov; owner: "Now run all the kits automated be the only judge"): every unattended next-round tablet kit,
# each staged and queued only when its lane's QEMU bar pair finished with 0 panic / esr 0x96000010 / smmu FAULT (a generic gate;
# the orchestrator judges every bar and every case in full afterwards). auto-loop.ps1 runs the queue while P70-ACTIVE exists.
#   p70.sh      (state: runs/auto/p70.state, log: runs/auto/p70.log; exit 0 when every case is queued or blocked)
set -u
B=${ICELAND_ROOT}/build; R=$B/runs; A=$R/auto; ST=$A/p70.state; LOG=$A/p70.log
say() { echo "$(date +%T) $*" | tee -a $LOG; }
touch $A/P70-ACTIVE $ST
# case | lane .cases file | rules (lane-dir relative, '-' none) | pulls ('-' none) | watch min | gate bars "sha7:bar ..." ('-' none)
CASES="gpu3|-|-|-|18|-
all1|$R/all1/lines/q7-cases-all1.txt|-|-|16|-
pwra|$R/pwr/lines/pwr.cases|$R/pwr/lines/pwra.rules|$R/pwr/lines/pulls/pwra.sh|21|6396f3e:pwron
pwrb|$R/pwr/lines/pwr.cases|$R/pwr/lines/pwrb.rules|$R/pwr/lines/pulls/pwrb.sh|21|6396f3e:pwron
aud2|$R/aud2/lines/aud2.cases|$R/aud2/lines/aud2.rules|-|15|b22c09f:aud2on
stab3|$R/stab3/lines/stab3.cases|$R/stab3/lines/stab3.rules|-|12|dbbdb06:stab3on
ch2|$R/ch2/lines/ch2.cases|$R/ch2/lines/ch2.rules|$R/ch2/lines/pulls/ch2.sh|22|3c736d7:ch2on
sizet1|$R/size1/lines/size1.cases|$R/size1/lines/sizet1.rules|-|17|c560405:sizeon"
# extra cases appended later by the orchestrator (eld*, nmk1) in runs/auto/p70-extra.txt, same format
gate() {   # 0 pass, 1 not yet, 2 failed
  local g=$1 s b d
  [ "$g" = - ] && return 0
  for x in $g; do
    s=${x%%:*}; b=${x#*:}
    d=$(ls -td $R/disp/*-kit2-$s-*$b-cpus8 2>/dev/null | head -1)
    [ -n "$d" ] || return 1
    pgrep -f "qemu-system-aarch64.*$(basename $d)" > /dev/null && return 1
    [ -e $d/bar.json ] || [ -e $d/MANIFEST.md ] || return 1
    [ "$(grep -ac 'panic(cpu' $d/serial.log 2>/dev/null)" = 0 ] && [ "$(grep -ac 'esr 0x96000010' $d/serial.log 2>/dev/null)" = 0 ] || { echo "$b: $d"; return 2; }
  done; return 0
}
stage() {  # case cases rules pulls watch
  local c=$1 f=$2 r=$3 p=$4 w=$5
  if [ "$f" != - ]; then
    grep -qE "^\s*$c\)" $f || { say "$c: no '$c)' line in $f: BLOCKED"; echo "$c BLOCKED-nocase" >> $ST; return; }
    grep -E "^\s*$c\)" $f > $A/inserts/70-$c.cases
  fi
  [ "$r" != - ] && cp $r $A/rules/$c.rules
  [ "$p" != - ] && cp $p $A/pulls/$c.sh
  grep -qE "^$c " $A/queue.txt || echo "$c $w" >> $A/queue.txt
  echo "$c QUEUED" >> $ST; say "$c: staged + queued (watch $w)"
}
t0=$(date +%s)
while [ $(( $(date +%s) - t0 )) -lt 43200 ]; do
  [ -e $A/STOP ] && { say "STOP present: P70 ends"; break; }
  left=0
  while IFS='|' read -r c f r p w g; do
    [ -n "$c" ] || continue
    grep -qE "^$c (QUEUED|BLOCKED)" $ST && continue
    left=1; gate "$g" > $A/p70-gate.tmp; rc=$?
    case $rc in
      0) stage "$c" "$f" "$r" "$p" "$w";;
      2) say "$c: gate FAILED ($(cat $A/p70-gate.tmp)): BLOCKED"; echo "$c BLOCKED-bar" >> $ST;;
    esac
  done < <(echo "$CASES"; cat $A/p70-extra.txt 2>/dev/null)
  [ $left = 0 ] && { say "every case queued or blocked"; break; }
  sleep 60
done
rm -f $A/P70-ACTIVE; say "P70 done; state:"; cat $ST | tee -a $LOG
