#!/bin/bash
# fps1a / fps1b's extra pull (FPS1, 01 Dec; the orchestrator copies this to runs/auto/pulls/fps1a.sh and fps1b.sh): READ ONLY on
# the tablet (nothing is written, moved or removed there; named queries only, never sysctl -a, never a full ioreg dump).
# Short standard (reset-after=780, icegst=240: idle 1 240-360, move 1 360-480, idle 2 480-600, move 2 600-720 s uptime).
#   ping.txt, wdt-1/2.txt   final1's two pulls (PWR's ping bursts, CH2's watchdog look; ch2-pull's second look at 13 - 6 = 7 min
#                           after its start, i.e. before the 780-s reset)
#   fps1-ws.txt             one SSH session runs a sampling loop ON the tablet by its own uptime (kern.boottime, a named
#                           sysctl), 230-722 s: every 10 s ps of WindowServer, RedwoodGPU and kernel_task (cumulative CPU), every
#                           30 s ps -M of WindowServer; then, at once (the reset comes at 780 s), the kernel log mirror's newest
#                           1 MiB (/private/var/tmp/iceland-kmsg/last.txt, as the collector reads it) and the unified log's
#                           kernel "iceft:" / "icegesture:" / "disp: icefps_pipe" lines of the last 9 min
#   fps1-kmsg.txt           those kernel lines (the probe's 10-s reports and the player's phase lines)
#   fps1-ft.txt             this host: runs/fps1/scripts/ft-table.py --summary on fps1-kmsg.txt: per move phase fps while
#                           drawing, late %, the a / b / c split, the pipe's outcome (the rules show these lines)
#   fps1-ft-full.txt        the whole table
#   fps1-ws-sum.txt         WindowServer's CPU % per 10 s
#   fps1-log.txt            WindowServer frame / hitch lines (log show, if the time before the reset allows)
# UUIDs are replaced by <uuid> and serial-number lines dropped before anything is kept.
C=${1:?case}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
S=${ICELAND_ROOT}/build/runs/fps1/scripts
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
[ -n "$IP" ] || { echo "no last-ip" > $O/fps1-ws.txt; exit 0; }
clean() { sed -E 's/[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}/<uuid>/g' | grep -v -i -E 'serial|crashReporterKey|incident|sleepWakeUUID'; }
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 13 &
# the sampling loop and the kernel lines, run by the tablet's /bin/sh (read from this pull's stdin; nothing is stored there)
timeout 900 ssh $OPTS iceland@$IP /bin/sh -s > $O/fps1-ws.raw 2>&1 <<'REMOTE'
b=$(/usr/sbin/sysctl -n kern.boottime | /usr/bin/sed -E 's/.*sec = ([0-9]+).*/\1/')
n=0
echo "== boottime $b, now $(/bin/date +%s)"
while :; do
	u=$(( $(/bin/date +%s) - b ))
	[ $u -ge 722 ] && break
	if [ $u -lt 230 ]; then
		/bin/sleep $(( 230 - u ))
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
echo "== KMSG"
/bin/cat /private/var/tmp/iceland-kmsg/last.txt 2>/dev/null | /usr/bin/grep -aE 'iceft: |icegesture: |icefps_pipe|disp: [0-9]+ s: direct|icedtr: [0-9]+ s: refreshes'
/usr/bin/log show --last 9m --style compact --predicate 'process BEGINSWITH "kernel"' 2>/dev/null | /usr/bin/grep -aE 'iceft: |icegesture: |icefps_pipe'
echo "== KMSG END"
REMOTE
sed -n '1,/^== KMSG$/p' $O/fps1-ws.raw | grep -v '^== KMSG$' > $O/fps1-ws.txt
sed -n '/^== KMSG$/,/^== KMSG END$/p' $O/fps1-ws.raw | grep -v '^== KMSG' | awk '!seen[$0]++' | clean > $O/fps1-kmsg.txt
rm -f $O/fps1-ws.raw
python3 -I $S/ft-table.py $O/fps1-kmsg.txt --summary > $O/fps1-ft.txt 2>&1
python3 -I $S/ft-table.py $O/fps1-kmsg.txt > $O/fps1-ft-full.txt 2>&1
[ -e $A/STOP ] || {
	echo "== $(date +%T) log show, the last 9 min"
	echo "-- WindowServer: frame / hitch / vsync / deadline / late / skip lines (count, then the newest 200)"
	timeout 50 ssh $OPTS iceland@$IP "/usr/bin/log show --last 9m --style compact --predicate 'process == \"WindowServer\" AND (eventMessage CONTAINS[c] \"frame\" OR eventMessage CONTAINS[c] \"hitch\" OR eventMessage CONTAINS[c] \"vsync\" OR eventMessage CONTAINS[c] \"deadline\" OR eventMessage CONTAINS[c] \"late\" OR eventMessage CONTAINS[c] \"skip\")' 2>/dev/null | /usr/bin/awk '{a[NR%200]=\$0} END{print NR \" lines\"; s=NR>200?NR-199:1; for(i=s;i<=NR;i++) print a[i%200]}'" 2>&1
} 2>&1 | clean > $O/fps1-log.txt
# this host's digest: WindowServer's CPU % per slice from the ps lines (cumulative [[h:]m:]s.cc)
python3 -I - $O/fps1-ws.txt > $O/fps1-ws-sum.txt 2>&1 <<'PY'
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
echo "done $(date +%T)" >> $O/fps1-ws-sum.txt
