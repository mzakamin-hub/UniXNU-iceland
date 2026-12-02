#!/bin/bash
# dp4s2's extra pull (DP4, 30 Nov; the orchestrator copies this to runs/auto/pulls/dp4s2.sh): READ ONLY on the tablet, nothing
# written there, no sudo, never sysctl -a. With the dock in the tablet's only USB-C port there is NO PC USB console: this pull
# and auto-collect.sh's own (Wi-Fi SSH: the kmsg mirror boot.txt / last.txt and `log show --last boot`) are the evidence.
#   dp4-live.txt  every 30 s for (M - 3) min: the DP4 / Type-C / charger lines of the kmsg mirror's last.txt (Apple dmesg every
#                 15 s) and of `log show --last 2m` (the kernel's unified-log lines), new lines only, each with the PC's time
#   dp4-disp-<n>.txt  twice (+9 min, +(M - 4) min): system_profiler SPDisplaysDataType (how many displays macOS lists: S2 does
#                 no link training, so one is expected), serial-number lines dropped, UUIDs redacted
# Beside it final1's pulls (PWR's ping bursts, CH2's watchdog look), as runs/final1/lines/pulls/final1.sh runs them.
C=${1:-dp4s2}; M=${2:-20}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
[ -n "$IP" ] || { echo "no last-ip" > $O/dp4-live.txt; exit 0; }
P='icedp|iceusbh: (tc|pan|ucsi|ss|gate|host)|icetypec|charger: '
clean() { sed -E 's/[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}/<uuid>/g' | grep -v -i -E 'serial'; }
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" "$M" &
t0=$(date +%s); : > $O/.dp4seen; d1=0; d2=0
while [ $(( $(date +%s) - t0 )) -lt $(( (M - 3) * 60 )) ] && [ ! -e $A/STOP ]; do
	{
		timeout 40 ssh $OPTS iceland@$IP "cat /private/var/tmp/iceland-kmsg/last.txt 2>/dev/null" 2>/dev/null
		timeout 60 ssh $OPTS iceland@$IP "/usr/bin/log show --last 2m --style compact --predicate 'process BEGINSWITH \"kernel\"' 2>/dev/null" 2>/dev/null
	} | grep -a -E "$P" | cut -c1-600 | clean > $O/.dp4new
	awk 'NR==FNR {s[$0]=1; next} !s[$0]' $O/.dp4seen $O/.dp4new > $O/.dp4add
	if [ -s $O/.dp4add ]; then
		sed "s/^/$(date +%T) /" $O/.dp4add >> $O/dp4-live.txt
		cat $O/.dp4add >> $O/.dp4seen
	fi
	el=$(( $(date +%s) - t0 ))
	for n in 1 2; do
		at=$([ $n = 1 ] && echo 540 || echo $(( (M - 4) * 60 ))); eval "dn=\$d$n"
		if [ "$dn" = 0 ] && [ $el -ge $at ]; then
			eval "d$n=1"
			timeout 90 ssh $OPTS iceland@$IP "/usr/sbin/system_profiler SPDisplaysDataType 2>&1 | head -60" 2>&1 | clean > $O/dp4-disp-$n.txt
		fi
	done
	sleep 30
done
rm -f $O/.dp4new $O/.dp4add
echo "done $(date +%T): $(wc -l < $O/dp4-live.txt 2>/dev/null || echo 0) lines" >> $O/dp4-live.txt
wait
