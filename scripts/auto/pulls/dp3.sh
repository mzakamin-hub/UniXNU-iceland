#!/bin/bash
# dp3's extra pull (DP3, 30 Nov; the orchestrator copies this to runs/auto/pulls/<case>.sh) = DP2's runs/dp2/lines/pulls/dp2.sh
# (dbaf9583) with the files named dp3-<n>.txt and one more look per pass: a screenshot of display 2 (the fake one).
# READ ONLY on the tablet but for that screenshot: named queries only (never sysctl -a, never a full ioreg dump). The one thing
# written there is /private/var/tmp/iceland-dp3-d2-<n>.png (screencapture -x -D 2, as the key-login user), read back over the
# same SSH the way auto-collect.sh / pbva-pull.sh read /private/var/tmp files; nothing is removed or changed on the tablet.
# Beside final1's own pull (ping bursts, watchdog).
#   dp3-<n>.txt, twice (+7 min: after the schedule's plug / unplug / re-plug; +(minutes - 5) min):
#     system_profiler SPDisplaysDataType      how many displays macOS lists, their resolution, main / mirror / online
#     ioreg -r -c NativeLegacyDisplay -d 1    the two framebuffer instances: hot plug and mode properties (selected keys)
#     log show (WindowServer, "display" lines, the last 25 min, the newest 300)
#     screencapture -x -D 2                   its exit status and stderr; the PNG copied to dp3-shots/shot-d2-<n>.png
#   dp3-shots/shots.txt: runs/pbv/scripts/pb-shots.py over the copied shots (size, colours, non-black share; NONBLACK lines)
#   UUIDs are replaced by <uuid> and serial-number lines dropped before anything is kept.
C=${1:-dp3}; M=${2:-20}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O/dp3-shots
[ -n "$IP" ] || { echo "no last-ip" > $O/dp3-1.txt; exit 0; }
t0=$(date +%s)
clean() { sed -E 's/[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}/<uuid>/g' | grep -v -i -E 'serial'; }
look() {
	local n=$1 at=$2 now f
	now=$(( $(date +%s) - t0 )); [ $now -lt $at ] && sleep $(( at - now ))
	[ -e $A/STOP ] && return
	f=/private/var/tmp/iceland-dp3-d2-$n.png
	{
		echo "== $(date +%T) look $n"
		echo "-- system_profiler SPDisplaysDataType"; timeout 90 ssh $OPTS iceland@$IP "/usr/sbin/system_profiler SPDisplaysDataType 2>&1 | head -80"
		echo "-- ioreg NativeLegacyDisplay (selected keys)"; timeout 60 ssh $OPTS iceland@$IP "/usr/sbin/ioreg -r -c NativeLegacyDisplay -d 1 -w 0 2>&1 | grep -E 'NativeLegacyDisplay|\"(external|DisplayWidth|DisplayHeight|DPTimingModeId|IOMFBNumLayers)\"' | head -40"
		echo "-- log show WindowServer display lines"; timeout 150 ssh $OPTS iceland@$IP "/usr/bin/log show --last 25m --style compact --predicate 'process == \"WindowServer\" AND eventMessage CONTAINS[c] \"display\"' 2>/dev/null | tail -300"
		echo "-- screencapture -x -D 2 $f"; timeout 60 ssh $OPTS iceland@$IP "/usr/sbin/screencapture -x -D 2 -t png $f 2>&1; echo \"exit \$?\"; /bin/ls -l $f 2>&1"
	} 2>&1 | clean > $O/dp3-$n.txt
	timeout 120 ssh $OPTS iceland@$IP "/bin/cat $f" > $O/dp3-shots/shot-d2-$n.png 2>/dev/null
	[ -s $O/dp3-shots/shot-d2-$n.png ] || rm -f $O/dp3-shots/shot-d2-$n.png
	echo "-- copied: $(ls -l $O/dp3-shots/shot-d2-$n.png 2>&1 | awk '{print $5, $NF}')" >> $O/dp3-$n.txt
}
# final1's two pulls as runs/final1/lines/pulls/final1.sh runs them (the rules keep their ping.txt / wdt-2.txt checks)
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 20 &
look 1 420
look 2 $(( (M - 5) * 60 ))
python3 -I ${ICELAND_ROOT}/build/runs/pbv/scripts/pb-shots.py $O/dp3-shots $O/dp3-shots/shots.txt > /dev/null 2>&1 || echo "pb-shots.py: no shot or failed" >> $O/dp3-shots/shots.txt
echo "done $(date +%T)" >> $O/dp3-2.txt
wait
