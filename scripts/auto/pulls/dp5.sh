#!/bin/bash
# dp5's extra pull (DP5, 01 Dec; the orchestrator copies this to runs/auto/pulls/<case>.sh) = DP3's runs/dp3/lines/pulls/dp3.sh
# (21051117) with the files named dp5-<n>.txt, plus look 0 at once (the pull starts ~2.5 min after macOS is up; in dp3 the network
# was gone by the second look, so only an early look could have read WindowServer's own abort reason).
# READ ONLY on the tablet but for dp3's screenshot: named queries only (never sysctl -a, never a full ioreg dump). The one thing
# written there is /private/var/tmp/iceland-dp5-d2-<n>.png (screencapture -x -D 2, as the key-login user), read back over the
# same SSH the way auto-collect.sh / pbva-pull.sh read /private/var/tmp files; nothing is removed or changed on the tablet.
# Beside final1's own pull (ping bursts, watchdog).
#   dp5-0.txt, at once:
#     log show (WindowServer, error / fault lines and any "pixel format" line, the last 20 min, the newest 120): SkyLight's
#       "Unimplemented pixel format of <n> used in WSCompositeDestinationCreateWithIOSurface." is logged at error level before
#       its abort, so this names the abort's reason if WindowServer still dies (1647534392 = 'b3a8')
#     grep of WindowServer*.ips in /Library/Logs/DiagnosticReports for the abort message and the faulting frames only
#       (Unimplemented|WSComposite|render_update|asi): no whole report is copied
#     ioreg -r -c NativeLegacyDisplay -d 1 (selected keys, now with IOMFBSupportsICC): DP5's property on the fake display
#   dp5-<n>.txt, n = 1, 2 (+7 min; +(minutes - 5) min), as dp3's looks:
#     system_profiler SPDisplaysDataType      how many displays macOS lists, their resolution, main / mirror / online
#     ioreg -r -c NativeLegacyDisplay -d 1    the two framebuffer instances: hot plug, mode and ICC properties (selected keys)
#     log show (WindowServer, "display" lines, the last 25 min, the newest 300)
#     screencapture -x -D 2                   its exit status and stderr; the PNG copied to dp5-shots/shot-d2-<n>.png
#   dp5-shots/shots.txt: runs/pbv/scripts/pb-shots.py over the copied shots (size, colours, non-black share; NONBLACK lines)
#   UUIDs are replaced by <uuid> and serial-number lines dropped before anything is kept.
C=${1:-dp5}; M=${2:-12}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O/dp5-shots
[ -n "$IP" ] || { echo "no last-ip" > $O/dp5-0.txt; exit 0; }
t0=$(date +%s)
clean() { sed -E 's/[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}/<uuid>/g' | grep -v -i -E 'serial|crashReporterKey|incident|sleepWakeUUID'; }
IOKEYS='NativeLegacyDisplay|"(external|DisplayWidth|DisplayHeight|DPTimingModeId|IOMFBNumLayers|IOMFBSupportsICC)"'
look0() {
	{
		echo "== $(date +%T) look 0"
		echo "-- log show WindowServer errors / faults / pixel format"; timeout 150 ssh $OPTS iceland@$IP "/usr/bin/log show --last 20m --style compact --predicate 'process == \"WindowServer\" AND (messageType == error OR messageType == fault OR eventMessage CONTAINS[c] \"pixel format\")' 2>/dev/null | tail -120"
		echo "-- WindowServer crash reports (matching lines only)"; timeout 60 ssh $OPTS iceland@$IP "/bin/ls -1t /Library/Logs/DiagnosticReports 2>&1 | grep -i -m 8 windowserver; /usr/bin/grep -h -o -E '.{0,40}(Unimplemented pixel format[^\"]{0,80}|WSCompositeDestination[A-Za-z]*|render_update|\"asi\".{0,160})' /Library/Logs/DiagnosticReports/WindowServer*.ips 2>/dev/null | head -20"
		echo "-- ioreg NativeLegacyDisplay (selected keys)"; timeout 60 ssh $OPTS iceland@$IP "/usr/sbin/ioreg -r -c NativeLegacyDisplay -d 1 -w 0 2>&1 | grep -E '$IOKEYS' | head -40"
	} 2>&1 | clean > $O/dp5-0.txt
}
look() {
	local n=$1 at=$2 now f
	now=$(( $(date +%s) - t0 )); [ $now -lt $at ] && sleep $(( at - now ))
	[ -e $A/STOP ] && return
	f=/private/var/tmp/iceland-dp5-d2-$n.png
	{
		echo "== $(date +%T) look $n"
		echo "-- system_profiler SPDisplaysDataType"; timeout 90 ssh $OPTS iceland@$IP "/usr/sbin/system_profiler SPDisplaysDataType 2>&1 | head -80"
		echo "-- ioreg NativeLegacyDisplay (selected keys)"; timeout 60 ssh $OPTS iceland@$IP "/usr/sbin/ioreg -r -c NativeLegacyDisplay -d 1 -w 0 2>&1 | grep -E '$IOKEYS' | head -40"
		echo "-- log show WindowServer display lines"; timeout 150 ssh $OPTS iceland@$IP "/usr/bin/log show --last 25m --style compact --predicate 'process == \"WindowServer\" AND eventMessage CONTAINS[c] \"display\"' 2>/dev/null | tail -300"
		echo "-- screencapture -x -D 2 $f"; timeout 60 ssh $OPTS iceland@$IP "/usr/sbin/screencapture -x -D 2 -t png $f 2>&1; echo \"exit \$?\"; /bin/ls -l $f 2>&1"
	} 2>&1 | clean > $O/dp5-$n.txt
	timeout 120 ssh $OPTS iceland@$IP "/bin/cat $f" > $O/dp5-shots/shot-d2-$n.png 2>/dev/null
	[ -s $O/dp5-shots/shot-d2-$n.png ] || rm -f $O/dp5-shots/shot-d2-$n.png
	echo "-- copied: $(ls -l $O/dp5-shots/shot-d2-$n.png 2>&1 | awk '{print $5, $NF}')" >> $O/dp5-$n.txt
}
# final1's two pulls as runs/final1/lines/pulls/final1.sh runs them (the rules keep their ping.txt / wdt-2.txt checks)
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 20 &
look0
bash ${ICELAND_ROOT}/build/runs/dp5/lines/pulls/dp3-spin-fetch.sh > $O/dp3-spin-fetch.txt 2>&1
look 1 420
look 2 $(( (M - 5) * 60 ))
python3 -I ${ICELAND_ROOT}/build/runs/pbv/scripts/pb-shots.py $O/dp5-shots $O/dp5-shots/shots.txt > /dev/null 2>&1 || echo "pb-shots.py: no shot or failed" >> $O/dp5-shots/shots.txt
echo "done $(date +%T)" >> $O/dp5-2.txt
wait
