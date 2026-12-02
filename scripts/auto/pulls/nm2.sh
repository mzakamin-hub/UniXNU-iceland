#!/bin/bash
# nm2's extra pull (NM2, 01 Dec; the orchestrator copies this to runs/auto/pulls/nm2.sh): READ ONLY on the tablet (nothing is
# written, moved or removed there; named queries only, never sysctl -a, never a full ioreg dump).
# = runs/ws1/lines/pulls/ws1.sh (dc675524) with its files named nm2-*, + the Shader Cache's status twice (SC3's sc3-pull.sh looks,
# moved inside the short standard: sc3bq's look 2 at +15 min found the tablet already reset).
# Short standard (reset-after=780, icegst=240: idle 1 240-~367, move 1 -~496, idle 2 -~621, move 2 -~750 s uptime). The collector
# starts this ~2 min after macOS is up (sc3bq: uptime ~3.5 min), so +60 s is in idle 1 and +330 s in idle 2.
#   ping.txt, wdt-1/2.txt   final1's two pulls (PWR's ping bursts, CH2's watchdog look at 13 min)
#   nm2-ws.txt              one SSH session runs a sampling loop ON the tablet by its own uptime (kern.boottime, a named sysctl),
#                           230-762 s: every 10 s ps of WindowServer, RedwoodGPU and kernel_task (cumulative CPU), every 30 s
#                           ps -M of WindowServer and the kernel log mirror's iceft / icegesture / icecpu ramp lines
#   nm2-kmsg.txt            those kernel lines, each once
#   nm2-ft.txt              this host: runs/ws1/scripts/ft-table.py --summary on nm2-kmsg.txt ("FPS1 moveN:" fps while drawing,
#                           late %, a / b / c; "WS1 moveN:" the input kinds' fps, the late share by CPU / clock)
#   nm2-ft-full.txt         the whole table
#   nm2-ws-sum.txt          WindowServer's (and RedwoodGPU's, kernel_task's) CPU % per 10 s, and its busiest threads
#   nm2-shc-1.txt / -2.txt  the Shader Cache: the app's --status (state, build, failedFunctions, unprimable, settled), the worker's
#                           ps line, the ledger's line counts (prime-fn2 / prime-refused2 / prime-na2 / prime-done), prime.log's tail
# UUIDs are replaced by <uuid> and serial-number lines dropped before anything is kept.
C=${1:?case}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
S=${ICELAND_ROOT}/build/runs/ws1/scripts
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
[ -n "$IP" ] || { echo "no last-ip" > $O/nm2-ws.txt; exit 0; }
clean() { sed -E 's/[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}/<uuid>/g' | grep -v -i -E 'serial|crashReporterKey|incident|sleepWakeUUID'; }
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 13 &
# the Shader Cache looks (SC3's, read only), in the background beside the sampling loop
SC=/private/var/tmp/NativeAdrenoMetal.cache
t0=$(date +%s)
r() { timeout 90 ssh $OPTS iceland@$IP "$1" 2>&1; }
shc() {
	local n=$1 at=$2 now
	now=$(( $(date +%s) - t0 )); [ $now -lt $at ] && sleep $(( at - now ))
	[ -e $A/STOP ] && return
	{
		echo "== $(date +%T) look $n"
		echo "-- uptime / kern.osversion"; r "/usr/bin/uptime; /usr/sbin/sysctl -n kern.osversion"
		echo "-- status"; r "'/Applications/Shader Cache.app/Contents/MacOS/ShaderCache' --status"
		echo "-- worker ps (pid %cpu rss time nice command)"; r "/bin/ps -A -o pid=,pcpu=,rss=,time=,nice=,comm= | /usr/bin/grep -i ShaderCacheWorker | /usr/bin/grep -v grep || echo 'no ShaderCacheWorker process'"
		echo "-- ledger lines (fn2 refused2 na2 done)"; r "cd $SC && /usr/bin/wc -l prime-fn2 prime-refused2 prime-na2 prime-done 2>&1"
		echo "-- prime.log tail"; r "/usr/bin/tail -n 20 $SC/prime.log"
	} 2>&1 | clean > $O/nm2-shc-$n.txt
}
{ shc 1 60; shc 2 330; } &
# the sampling loop, run by the tablet's /bin/sh (read from this pull's stdin; nothing is stored there)
timeout 900 ssh $OPTS iceland@$IP /bin/sh -s > $O/nm2-ws.raw 2>&1 <<'REMOTE'
b=$(/usr/sbin/sysctl -n kern.boottime | /usr/bin/sed -E 's/^[^0-9]*sec = ([0-9]+),.*/\1/')
n=0
echo "== boottime $b, now $(/bin/date +%s)"
k() { /bin/cat /private/var/tmp/iceland-kmsg/last.txt 2>/dev/null | /usr/bin/grep -aE 'iceft: |icegesture: |icecpu: ramp: |icegesture: icegesture_hz' | /usr/bin/sed 's/^/K /'; }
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
grep -v '^K ' $O/nm2-ws.raw | clean > $O/nm2-ws.txt
grep -a '^K ' $O/nm2-ws.raw | cut -c3- | awk '!seen[$0]++' | clean > $O/nm2-kmsg.txt
rm -f $O/nm2-ws.raw
python3 -I $S/ft-table.py $O/nm2-kmsg.txt --summary > $O/nm2-ft.txt 2>&1
python3 -I $S/ft-table.py $O/nm2-kmsg.txt > $O/nm2-ft-full.txt 2>&1
# this host's digest: CPU % per slice from the ps lines (cumulative [[h:]m:]s.cc), and WindowServer's busiest threads (ps -M:
# the CPU time column of each thread, the last look)
python3 -I - $O/nm2-ws.txt > $O/nm2-ws-sum.txt 2>&1 <<'PY'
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
echo "threads looks: $(grep -c '^-- ps -M' $O/nm2-ws.txt); kernel lines $(wc -l < $O/nm2-kmsg.txt)" >> $O/nm2-ws-sum.txt
wait
echo "done $(date +%T)" >> $O/nm2-ws-sum.txt
