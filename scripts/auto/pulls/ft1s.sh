#!/bin/bash
# ft1's extra pull (FT1, 01 Dec; the orchestrator copies this to runs/auto/pulls/ft1.sh): READ ONLY on the tablet (nothing is
# written, moved or removed there; named queries only, never sysctl -a, never a full ioreg dump).
#   final1's two pulls as runs/final1/lines/pulls/final1.sh runs them (PWR's ping bursts -> ping.txt, CH2's watchdog look ->
#   wdt-1/2.txt; the rules keep their checks), plus the userland side of the frame-time probe:
#   ft1-ws.txt   one SSH session runs a sampling loop ON the tablet, by its own uptime (kern.boottime, a named sysctl): from
#                470 s to 1010 s after boot (the gesture series: idle 1 from 480 s, move 1 ~611-739, idle 2, move 2 ~865-993),
#                every 10 s: "== u=<s>" and ps -A -o pid=,time=,comm= of WindowServer, RedwoodGPU and kernel_task (their
#                cumulative CPU time: the 10-s difference is their CPU in that slice); every 30 s ps -M of WindowServer (each
#                thread's user / system time). ft-table.py's (a) wscpu per frame is the kernel's view of the same CPU.
#   ft1-log.txt  after the series: log show of the last 14 min, WindowServer's lines that name frames, hitches, vsync, deadlines,
#                late or skipped work (their count, then the newest 200, cut by awk in the pipe: no file on the tablet), and
#                QuartzCore / SkyLight error / fault lines (the newest 200)
#   ft1-ws-sum.txt  this host's digest of ft1-ws.txt: WindowServer's CPU % per 10 s with the uptime (read with the phases)
# UUIDs are replaced by <uuid> and serial-number lines dropped before anything is kept. The sampling adds one ps every
# 10 s on the tablet (a few ms of CPU), the price of a userland number beside the kernel's.
C=${1:-ft1}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
[ -n "$IP" ] || { echo "no last-ip" > $O/ft1-ws.txt; exit 0; }
clean() { sed -E 's/[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}/<uuid>/g' | grep -v -i -E 'serial|crashReporterKey|incident|sleepWakeUUID'; }
# final1's two pulls, as final1.sh runs them
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 20 &
# the sampling loop, run by the tablet's /bin/sh (read from this pull's stdin; nothing is stored there)
timeout 1500 ssh $OPTS iceland@$IP /bin/sh -s > $O/ft1-ws.txt 2>&1 <<'REMOTE'
b=$(/usr/sbin/sysctl -n kern.boottime | /usr/bin/sed -E 's/.*sec = ([0-9]+).*/\1/')
n=0
echo "== boottime $b, now $(/bin/date +%s)"
while :; do
	u=$(( $(/bin/date +%s) - b ))
	[ $u -ge 1010 ] && break
	if [ $u -lt 470 ]; then
		/bin/sleep $(( 470 - u ))
		continue
	fi
	echo "== u=$u"
	/bin/ps -A -o pid=,time=,comm= | /usr/bin/grep -E 'WindowServer$|RedwoodGPU$|kernel_task$'
	if [ $(( n % 3 )) -eq 0 ]; then
		w=$(/usr/bin/pgrep -x WindowServer | /usr/bin/head -1)
		[ -n "$w" ] && { echo "-- ps -M $w"; /bin/ps -M -p $w; }
	fi
	n=$(( n + 1 ))
	/bin/sleep 10
done
echo "== done u=$u"
REMOTE
[ -e $A/STOP ] || {
	echo "== $(date +%T) log show, the last 14 min"
	echo "-- WindowServer: frame / hitch / vsync / deadline / late / skip lines (count, then the newest 200)"
	timeout 240 ssh $OPTS iceland@$IP "/usr/bin/log show --last 14m --style compact --predicate 'process == \"WindowServer\" AND (eventMessage CONTAINS[c] \"frame\" OR eventMessage CONTAINS[c] \"hitch\" OR eventMessage CONTAINS[c] \"vsync\" OR eventMessage CONTAINS[c] \"deadline\" OR eventMessage CONTAINS[c] \"late\" OR eventMessage CONTAINS[c] \"skip\")' 2>/dev/null | /usr/bin/awk '{a[NR%200]=\$0} END{print NR \" lines\"; s=NR>200?NR-199:1; for(i=s;i<=NR;i++) print a[i%200]}'" 2>&1
	echo "-- QuartzCore / SkyLight error and fault lines (count, then the newest 200)"
	timeout 240 ssh $OPTS iceland@$IP "/usr/bin/log show --last 14m --style compact --predicate '(subsystem == \"com.apple.coreanimation\" OR subsystem == \"com.apple.SkyLight\") AND (messageType == error OR messageType == fault)' 2>/dev/null | /usr/bin/tail -200" 2>&1
} 2>&1 | clean > $O/ft1-log.txt
# this host's digest: WindowServer's CPU % per slice from the ps lines (cumulative [[h:]m:]s.cc)
python3 -I - $O/ft1-ws.txt > $O/ft1-ws-sum.txt 2>&1 <<'PY'
import re, sys
u = None; last = {}
def secs(s):
    p = [float(x) for x in s.split(':')]
    return sum(v * 60 ** i for i, v in enumerate(reversed(p)))
for line in open(sys.argv[1], errors='replace'):
    m = re.match(r'== u=(\d+)', line)
    if m:
        u = int(m.group(1)); continue
    m = re.match(r'\s*(\d+)\s+([0-9:.]+)\s+(\S+)$', line)
    if m and u is not None:
        name = m.group(3).rsplit('/', 1)[-1]; t = secs(m.group(2))
        if name in last and u > last[name][0]:
            du, dt = u - last[name][0], t - last[name][1]
            print(f'u={u} {name} {100 * dt / du:.1f}% over {du} s')
        last[name] = (u, t)
PY
wait
echo "done $(date +%T)" >> $O/ft1-ws-sum.txt
