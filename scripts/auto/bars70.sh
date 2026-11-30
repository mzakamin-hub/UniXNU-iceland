#!/bin/bash
# BARS70 (orchestrator, 30 Nov ~10:25): relaunch every lane's queued QEMU bars after the session restart killed WSL; one
# long-lived parent so WSL stays up. Each chain queues on runs/heavy-lane.sh (one guest at a time). Skips bars already finished.
set -u
R=${ICELAND_ROOT}/build/runs; L=$R/auto/bars70.log
say() { echo "$(date +%T) $*" | tee -a $L; }
done_bar() { local d; d=$(ls -td $R/disp/*-kit2-$1-*$2-cpus8 2>/dev/null | head -1); [ -n "$d" ] && { [ -e $d/bar.json ] || [ -e $d/MANIFEST.md ]; }; }
pick() { local s=$1; shift; local out=""; for b in "$@"; do done_bar $s $b && say "skip $b ($s): finished already" || out="$out $b"; done; echo ${out# }; }
B=$(pick 3c736d7 ch2off ch2on); B2=$(pick e8585cb ch2son)
[ -n "$B$B2" ] && (cd $R/ch2/scripts && NO_BUILDS=1 BARS="$B $B2" bash d06-final.sh > ../logs/chain-final3.log 2>&1 < /dev/null) &
B=$(pick b22c09f aud2off aud2on); [ -n "$B" ] && (cd $R/aud2/scripts && NO_BUILDS=1 BARS="$B" bash d01-chain.sh > ../logs/chain-b22c09f-bars3.log 2>&1 < /dev/null) &
B=$(pick d507ba0 eldoff eldon); [ -n "$B" ] && (cd $R/eld1/scripts && NO_BUILDS=1 BARS="$B" bash d01-chain.sh > ../logs/chain-d507ba0-bars3.log 2>&1 < /dev/null) &
B=$(pick c560405 sizeoff sizeon); [ -n "$B" ] && (cd $R/size1/scripts && TAG=c560405 BARS="$B" bash d01-bars.sh > ../logs/chain-bars-c560405-3.log 2>&1 < /dev/null) &
B=$(pick dbbdb06 stab3off stab3on stab3p0 stab3p); [ -n "$B" ] && (cd $R/stab3/scripts && NO_BUILDS=1 BARS="$B" bash d01-chain.sh > ../logs/chain-dbbdb06-bars3.log 2>&1 < /dev/null) &
B=$(pick 6396f3e pwroff pwron); [ -n "$B" ] && (cd $R/pwr/scripts && BARS="$B" bash d02-rerun-bars.sh > ../logs/chain-bars3-6396f3e.log 2>&1 < /dev/null) &
B=$(pick 9f0eaab nmkoff nmkon); [ -n "$B" ] && (cd $R/nmk/scripts && NO_BUILDS=1 BARS="$B" bash d01-chain.sh > ../logs/chain-9f0eaab-bars3.log 2>&1 < /dev/null) &
if ! done_bar 1bd6072 sgnon; then
  (cd $R/sgn/scripts && TAG=1bd6072-drv2-fpk NAME=sgnon SETTLE=900 BAR_MORE="iceappleid=1" bash c20-bar-sgn.sh > ../logs/sgnon-rerun3.log 2>&1 < /dev/null) &
else say "skip sgnon: finished already"; fi
say "chains launched; waiting for all"
wait
say "all chains ended"
