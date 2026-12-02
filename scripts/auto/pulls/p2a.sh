#!/bin/bash
# p2a / p2b extra pull (P2, 01 Dec; = runs/ws1/lines/pulls/ws1.sh with P2 file names and lines; the orchestrator copies this to runs/auto/pulls/p2a.sh and p2b.sh): READ ONLY on the tablet (nothing is
# written, moved or removed there; named queries only, never sysctl -a, never a full ioreg dump). FPS1's pulls/fps1.sh with
# its two faults fixed:
#  (1) fps1a's ws file was empty and its kernel lines ended at ~182 s: "sysctl -n kern.boottime" prints
#      "{ sec = <s>, usec = <us> } ...", and FPS1's sed (".*sec = ([0-9]+).*") took the usec, so the uptime came out as ~1.8e9
#      and the loop ended at once (fps1-ws.txt: "== boottime 504200", "== done u=1795617227"); the sed now takes the sec.
#  (2) the kernel log mirror keeps the newest 1 MiB, ~2 min of this run's lines, so one look at the end cannot hold both move
#      phases: the loop now greps the mirror for the probe's and the player's lines every 30 s, and the host keeps each line
#      once.
# Short standard (reset-after=780, icegst=240: idle 1 240-~367, move 1 -~496, idle 2 -~621, move 2 -~750 s uptime).
#   ping.txt, wdt-1/2.txt   final1's two pulls (PWR's ping bursts, CH2's watchdog look at 13 min)
#   p2-ws.txt              one SSH session runs a sampling loop ON the tablet by its own uptime (kern.boottime, a named sysctl),
#                           230-762 s: every 10 s ps of WindowServer, RedwoodGPU and kernel_task (cumulative CPU), every 30 s
#                           ps -M of WindowServer (its threads' CPU) and the kernel log mirror's iceft / icegesture / icecpu
#                           ramp lines; then the mirror once more (the reset comes at 780 s)
#   p2-kmsg.txt            those kernel lines, each once
#   p2-ft.txt              this host: runs/ws1/scripts/ft-table.py --summary on p2-kmsg.txt (per move phase "FPS1 moveN:" fps
#                           while drawing, late %, a / b / c; "WS1 moveN:" the input kinds' fps, the late share by CPU / clock)
#   p2-ft-full.txt         the whole table
#   p2-ws-sum.txt          WindowServer's (and RedwoodGPU's, kernel_task's) CPU % per 10 s, and its busiest threads
# UUIDs are replaced by <uuid> and serial-number lines dropped before anything is kept.
C=${1:?case}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
S=${ICELAND_ROOT}/build/runs/ws1/scripts
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
[ -n "$IP" ] || { echo "no last-ip" > $O/p2-ws.txt; exit 0; }
clean() { sed -E 's/[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}/<uuid>/g' | grep -v -i -E 'serial|crashReporterKey|incident|sleepWakeUUID'; }
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 13 &
# the sampling loop, run by the tablet's /bin/sh (read from this pull's stdin; nothing is stored there)
timeout 900 ssh $OPTS iceland@$IP /bin/sh -s > $O/p2-ws.raw 2>&1 <<'REMOTE'
b=$(/usr/sbin/sysctl -n kern.boottime | /usr/bin/sed -E 's/^[^0-9]*sec = ([0-9]+),.*/\1/')
n=0
echo "== boottime $b, now $(/bin/date +%s)"
k() { /bin/cat /private/var/tmp/iceland-kmsg/last.txt 2>/dev/null | /usr/bin/grep -aE 'iceft: |icegesture: |icecpu: ramp: |icegesture: icegesture_hz|disp: icep2|gl4: |icedtr: .*scan-write' | /usr/bin/sed 's/^/K /'; }
while :; do
	u=$(( $(/bin/date +%s) - b ))
	[ $u -ge 762 ] && break
	if [ $u -lt 230 ]; then
		/bin/sleep $(( 230 - u ))
		continue
	fi
	echo "== u=$u"
	/bin/ps -A -o pid=,time=,comm= | /usr/bin/grep -E 'WindowServer$|RedwoodGPU$|kernel_task$'
	if [ $(( n % 3 )) -eq 0 ]; then
		w=$(/usr/bin/pgrep -x WindowServer | /usr/bin/head -1)
		[ -n "$w" ] && { echo "-- ps -M $w"; /bin/ps -M -p $w; }
		k
	fi
	n=$(( n + 1 ))
	/bin/sleep 10
done
echo "== done u=$u"
k
echo "== END"
REMOTE
grep -v '^K ' $O/p2-ws.raw | clean > $O/p2-ws.txt
grep -a '^K ' $O/p2-ws.raw | cut -c3- | awk '!seen[$0]++' | clean > $O/p2-kmsg.txt
rm -f $O/p2-ws.raw
python3 -I $S/ft-table.py $O/p2-kmsg.txt --summary > $O/p2-ft.txt 2>&1
python3 -I $S/ft-table.py $O/p2-kmsg.txt > $O/p2-ft-full.txt 2>&1
# this host's digest: CPU % per slice from the ps lines (cumulative [[h:]m:]s.cc), and WindowServer's busiest threads (ps -M:
# the CPU time column of each thread, the first and the last look)
python3 -I - $O/p2-ws.txt > $O/p2-ws-sum.txt 2>&1 <<'PY'
import re, sys
u = None; last = {}; looks = []
def secs(s):
    p = [float(x) for x in s.split(':')]
    return sum(v * 60 ** i for i, v in enumerate(reversed(p)))
cur = None
for line in open(sys.argv[1], errors='replace'):
    m = re.match(r'== u=(\d+)', line)
    if m:
        u = int(m.group(1)); cur = None; continue
    if line.startswith('-- ps -M'):
        cur = []; looks.append((u, cur)); continue
    if cur is not None:
        f = line.split()
        t = [x for x in f if re.fullmatch(r'\d+:\d+\.\d+', x)]
        if t and 'PID' not in line:
            cur.append((sum(secs(x) for x in t), '', line.strip()[:120]))   # STIME + UTIME (ps -M's two time columns)
        continue
    m = re.match(r'\s*(\d+)\s+([0-9:.]+)\s+(\S+)$', line)
    if m and u is not None:
        name = m.group(3).rsplit('/', 1)[-1]; t = secs(m.group(2))
        if name in last and u > last[name][0]:
            du, dt = u - last[name][0], t - last[name][1]
            print(f'u={u} {name} {100 * dt / du:.1f}% over {du} s')
        last[name] = (u, t)
for u0, th in looks[-1:]:
    print(f'-- WindowServer threads at u={u0} (ps -M, cumulative CPU), the busiest 12:')
    for s, _, l in sorted(th, reverse=True)[:12]:
        print(f'   {s:8.2f} s  {l}')
PY
echo "threads looks: $(grep -c '^-- ps -M' $O/p2-ws.txt); kernel lines $(wc -l < $O/p2-kmsg.txt)" >> $O/p2-ws-sum.txt
wait
echo "done $(date +%T)" >> $O/p2-ws-sum.txt
# P2: the kernel lines the loop took (with P2's and GL4's) through runs/p2/scripts/p2-table.py: per move phase fps while
# drawing, late %, glat / sv / gv and the verdict "the swap waits for its GPU work", the icep2 sums, GL4's write counts
python3 -I ${ICELAND_ROOT}/build/runs/p2/scripts/p2-table.py $O/p2-kmsg.txt > $O/p2-table.txt 2>&1
