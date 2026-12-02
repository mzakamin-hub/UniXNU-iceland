#!/bin/bash
# dpa2s's extra pull (DPA2, 02 Dec; the orchestrator copies this to runs/auto/pulls/dpa2s.sh) = runs/dpa1/lines/pulls/dpa1s.sh
# with its default case name dpa2s, + at its end (the run over: the tablet driver's capture written) the DP / DSP lines of
# runs/dpa2-dpa2s-1/<time>/kernel-log.txt (the PC's whole-boot USB console; dpa1s's kmsg-all.txt missed the last unplug)
# as results/<case>/usbcap-kernel-log.txt: only icedp / icedpo / dpout / dpfake / iceusbh pan / the DSP's DP and snd lines
# (no MAC, serial or UUID: the grep keeps none of those lines; UUIDs redacted as above). READ ONLY.
# dpa1s's extra pull (DPA1, 01 Dec; the orchestrator copies this to runs/auto/pulls/dpa1s.sh) = runs/all/lines/pulls/all1dp2.sh
# with its default case name dpa1s; nothing else changed (the "icedp: dpa" lines match its icedp grep).
# all1dp2's extra pull (MERGE, 01 Dec; the orchestrator copies this to runs/auto/pulls/all1dp2.sh) = runs/dp11/lines/pulls/dp11s2.sh
# 2eb91c64 with its default case name all1dp2; the file names stay dp11-live.txt / dp11-disp-1/2.txt (the rules read them).
# dp11s2's extra pull (DP11, 1 Dec; the orchestrator copies this to runs/auto/pulls/dp11s2.sh): runs/dp9/lines/pulls/dp9s2.sh
# with its file names dp9 -> dp11 and DP10's "dpout: " lines kept too (icedpo lines match icedp already); nothing else
# changed. READ ONLY on the tablet (no sudo, never sysctl -a).
# (DP9) dp9s2's extra pull: runs/dp8/lines/pulls/dp8s2.sh with its file names dp8 -> dp9. DP8's header follows.
# (DP8) dp8s2's extra pull: runs/dp7/lines/pulls/dp7s2.sh with its file names dp7 -> dp8. DP7's header follows.
# (DP7) dp7s2's extra pull: runs/dp6/lines/pulls/dp6s2.sh with its file names dp6 -> dp7. DP6's header follows.
# (DP6) dp6s2's extra pull: runs/dp4/lines/pulls/dp4s2.sh with its
# file names dp4 -> dp6 and M 20 -> 17 (the short standard); nothing else changed. READ ONLY on the tablet (no sudo, never sysctl -a). DP4's header follows.
# (DP4) dp4s2's extra pull: READ ONLY on the tablet, nothing
# written there, no sudo, never sysctl -a. With the dock in the tablet's only USB-C port there is NO PC USB console: this pull
# and auto-collect.sh's own (Wi-Fi SSH: the kmsg mirror boot.txt / last.txt and `log show --last boot`) are the evidence.
#   dp11-live.txt  every 30 s for (M - 3) min: the DP4 / Type-C / charger lines of the kmsg mirror's last.txt (Apple dmesg every
#                 15 s) and of `log show --last 2m` (the kernel's unified-log lines), new lines only, each with the PC's time
#   dp11-disp-<n>.txt  twice (+9 min, +(M - 4) min): system_profiler SPDisplaysDataType (how many displays macOS lists: S2 does
#                 no link training, so one is expected), serial-number lines dropped, UUIDs redacted
# Beside it final1's pulls (PWR's ping bursts, CH2's watchdog look), as runs/final1/lines/pulls/final1.sh runs them.
C=${1:-dpa2s}; M=${2:-17}   # (DP6: the short standard, watch 17 min)
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
[ -n "$IP" ] || { echo "no last-ip" > $O/dp11-live.txt; exit 0; }
P='icedp|dpout: |iceusbh: (tc|pan|ucsi|ss|gate|host)|icetypec|charger: '
clean() { sed -E 's/[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}/<uuid>/g' | grep -v -i -E 'serial'; }
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" "$M" &
t0=$(date +%s); : > $O/.dp11seen; d1=0; d2=0
while [ $(( $(date +%s) - t0 )) -lt $(( (M - 3) * 60 )) ] && [ ! -e $A/STOP ]; do
	{
		timeout 40 ssh $OPTS iceland@$IP "cat /private/var/tmp/iceland-kmsg/last.txt 2>/dev/null" 2>/dev/null
		timeout 60 ssh $OPTS iceland@$IP "/usr/bin/log show --last 2m --style compact --predicate 'process BEGINSWITH \"kernel\"' 2>/dev/null" 2>/dev/null
	} | grep -a -E "$P" | cut -c1-600 | clean > $O/.dp11new
	awk 'NR==FNR {s[$0]=1; next} !s[$0]' $O/.dp11seen $O/.dp11new > $O/.dp11add
	if [ -s $O/.dp11add ]; then
		sed "s/^/$(date +%T) /" $O/.dp11add >> $O/dp11-live.txt
		cat $O/.dp11add >> $O/.dp11seen
	fi
	el=$(( $(date +%s) - t0 ))
	for n in 1 2; do
		at=$([ $n = 1 ] && echo 540 || echo $(( (M - 4) * 60 ))); eval "dn=\$d$n"
		if [ "$dn" = 0 ] && [ $el -ge $at ]; then
			eval "d$n=1"
			timeout 90 ssh $OPTS iceland@$IP "/usr/sbin/system_profiler SPDisplaysDataType 2>&1 | head -60" 2>&1 | clean > $O/dp11-disp-$n.txt
		fi
	done
	sleep 30
done
rm -f $O/.dp11new $O/.dp11add
# DPA2 (A): the PC's whole-boot capture of this run, once written (up to 5 min after the loop), DP / DSP lines only
U=${ICELAND_ROOT}/build/runs/dpa2-$C-1
for i in $(seq 1 30); do
	k=$(ls -t $U/*/kernel-log.txt 2>/dev/null | head -1)
	if [ -n "$k" ] && [ "$(stat -c %Y "$k")" -ge "$t0" ]; then
		sleep 15
		grep -a -E 'icedp(o)?: |dpout: |dpfake: .*(plugged|hot plug)|iceusbh: pan |icedsp: (DP tone|audio: DP|snd: icedpa)' "$k" | cut -c1-600 | clean > $O/usbcap-kernel-log.txt
		echo "usbcap $(date +%T): $(wc -l < $O/usbcap-kernel-log.txt) lines from $k" >> $O/dp11-live.txt
		break
	fi
	sleep 10
done
[ -s $O/usbcap-kernel-log.txt ] || echo "usbcap $(date +%T): no capture newer than the pull's start under $U" >> $O/dp11-live.txt
echo "done $(date +%T): $(wc -l < $O/dp11-live.txt 2>/dev/null || echo 0) lines" >> $O/dp11-live.txt
wait
