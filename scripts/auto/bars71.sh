#!/bin/bash
# BARS71 (orchestrator, 30 Nov; owner "A": run tablet + QEMU together, shorter bars, drop pwroff / nmkoff / nmkon / nmk1).
# 1 stop the waiting bar chains of aud2 / eld1 / stab3 / size1 / pwr / nmk / sgn (never the running guest's: ch2 stays)
# 2 remove their stale .out files of bars that never reached a guest (the "exists: stop" trap)
# 3 relaunch the remaining bars with NOW=1 (no wait for a tablet-free window; heavy-lane still runs one guest at a time)
set -u
R=${ICELAND_ROOT}/build/runs; L=$R/auto/bars71.log
say() { echo "$(date +%T) $*" | tee -a $L; }
for pid in $(pgrep -f 'bash (d0[0-9]-chain|d01-bars|d02-rerun-bars)\.sh|c20-bar-(aud2|eld1|stab3|size1|pwr|nmk|sgn)\.sh|bar-(aud2|eld1|stab3|size1|pwr|nmk|sgn)\.sh|bars70\.sh'); do
  cwd=$(readlink /proc/$pid/cwd 2>/dev/null); args=$(tr '\0' ' ' < /proc/$pid/cmdline 2>/dev/null)
  case "$cwd $args" in *runs/ch2/*|*ch2/scripts*) continue;; esac
  kill $pid 2>/dev/null && say "stopped $pid ($cwd: ${args:0:80})"
done
sleep 3
# heavy-lane / q60 waiters of those bars (args name the bar)
for b in aud2on eldon stab3on stab3p0 stab3p sizeon pwroff pwron nmkoff nmkon sgnon; do
  for pid in $(pgrep -f "(heavy-lane|q60-i685)\.sh.* $b\$"); do kill $pid 2>/dev/null && say "stopped waiter $pid ($b)"; done
done
sleep 2
stale() { local f=$1 b=$2 s=$3; ls -d $R/disp/2026113*-kit2-$s-*$b-cpus8 >/dev/null 2>&1 && { say "keep $f (a run folder exists)"; return; }; [ -e $f ] && rm -f -- $f && say "removed stale $f"; }
stale $R/aud2/logs/aud2on-b22c09f-drv2.out aud2on b22c09f
stale $R/eld1/logs/eldon-d507ba0-drv2.out eldon d507ba0
for b in stab3on stab3p0 stab3p; do stale $R/stab3/logs/$b-dbbdb06-drv2.out $b dbbdb06; done
stale $R/size1/logs/sizeon-c560405-drv2.out sizeon c560405
stale $R/pwr/logs/pwron-6396f3e-drv2.out pwron 6396f3e
stale $R/sgn/logs/sgnon-1bd6072-drv2-fpk.out sgnon 1bd6072
ls $R/*/logs/*-{b22c09f,d507ba0,dbbdb06,c560405,6396f3e}-drv2.out $R/sgn/logs/sgnon-1bd6072-drv2-fpk.out 2>/dev/null | sed 's#^#left: #' | tee -a $L
export NOW=1
(cd $R/aud2/scripts && NO_BUILDS=1 BARS="aud2on" bash d01-chain.sh > ../logs/chain-b22c09f-bars4.log 2>&1 < /dev/null) &
(cd $R/eld1/scripts && NO_BUILDS=1 BARS="eldon" bash d01-chain.sh > ../logs/chain-d507ba0-bars4.log 2>&1 < /dev/null) &
(cd $R/stab3/scripts && NO_BUILDS=1 BARS="stab3on stab3p0 stab3p" bash d01-chain.sh > ../logs/chain-dbbdb06-bars4.log 2>&1 < /dev/null) &
(cd $R/size1/scripts && TAG=c560405 BARS="sizeon" bash d01-bars.sh > ../logs/chain-bars-c560405-4.log 2>&1 < /dev/null) &
(cd $R/pwr/scripts && BARS="pwron" bash d02-rerun-bars.sh > ../logs/chain-bars4-6396f3e.log 2>&1 < /dev/null) &
(cd $R/sgn/scripts && TAG=1bd6072-drv2-fpk NAME=sgnon SETTLE=900 BAR_MORE="iceappleid=1" bash c20-bar-sgn.sh > ../logs/sgnon-rerun4.log 2>&1 < /dev/null) &
say "relaunched with NOW=1: aud2on eldon stab3on stab3p0 stab3p sizeon pwron sgnon (ch2 chain left running: ch2on, then ch2son)"
wait; say "all relaunched chains ended"
