#!/bin/bash
# dpa3s's extra pull (DPA3, 02 Dec; the orchestrator copies this to runs/auto/pulls/dpa3s.sh) = runs/dpa2/lines/pulls/dpa2s.sh
# with its default case name dpa3s and the capture dir dpa3-<case>-1; the DP grep also keeps the DSP's "DP dev" / "snd: "
# lines and IcelandAudio's "icesnddev: " lines; + inside the loop (every 2nd pass, read only): dpa3-audio.txt =
# system_profiler SPAudioDataType (serial / UUID lines dropped) + the DP device's ioreg description, dpa3-hal.txt =
# coreaudiod's unified-log lines naming DisplayPort; + ONE ACTION (DPA3_SAY=0 turns it off): ~60 s after the DP device
# first shows in ioreg, 20 s of speech through it: /usr/bin/say -a <its name> as the ssh user (stock binary; the
# default output is NOT changed; nothing written on the tablet) -> dpa3-say.txt with its exit code.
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
C=${1:-dpa3s}; M=${2:-17}   # (DP6: the short standard, watch 17 min)
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
[ -n "$IP" ] || { echo "no last-ip" > $O/dp11-live.txt; exit 0; }
P='icedp|dpout: |iceusbh: (tc|pan|ucsi|ss|gate|host)|icetypec|charger: |icesnddev: |icedsp: (DP dev|audio: DP|snd: )|PRM: |THE DSP WENT FATAL|THE ADSP HAS GIVEN UP'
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
	# DPA3: the audio side, read only, every 2nd pass (60 s): what macOS lists, the DP device's description, coreaudiod on it
	pass=$((${pass:-0} + 1))
	if [ $((pass % 2)) = 0 ]; then
		{
			echo "== $(date +%T) system_profiler SPAudioDataType"
			timeout 60 ssh $OPTS iceland@$IP "/usr/sbin/system_profiler SPAudioDataType 2>&1 | head -80" 2>&1 | clean
			echo "== $(date +%T) ioreg iceland-audio-dp"
			timeout 30 ssh $OPTS iceland@$IP "/usr/sbin/ioreg -r -n iceland-audio-dp -l -d 2 2>&1 | grep -E 'device (UID|name)|transport type|is running|output latency|class Iceland|\"controls\"' | head -12" 2>&1 | cut -c1-300 | clean
		} >> $O/dpa3-audio.txt
		timeout 60 ssh $OPTS iceland@$IP "/usr/bin/log show --last 70s --style compact --predicate 'process == \"coreaudiod\" AND eventMessage CONTAINS[c] \"DisplayPort\"' 2>/dev/null | tail -40" 2>/dev/null | cut -c1-400 | clean >> $O/dpa3-hal.txt
	fi
	# DPA3: the one action: ~60 s after the DP device first appears, 20 s of speech through it (say -a), once
	if [ "${DPA3_SAY:-1}" = 1 ] && [ -z "${said:-}" ]; then
		nm=$(timeout 30 ssh $OPTS iceland@$IP "/usr/sbin/ioreg -r -n iceland-audio-dp -l -d 2 2>/dev/null | sed -n 's/.*\"device name\" = \"\\([A-Za-z0-9 ._-]*\\)\".*/\\1/p' | head -1" 2>/dev/null)
		if [ -n "$nm" ] && [ -z "${seen:-}" ]; then seen=$(date +%s); echo "$(date +%T) the DP device is listed in ioreg as \"$nm\"" >> $O/dpa3-say.txt; fi
		if [ -n "$nm" ] && [ -n "${seen:-}" ] && [ $(( $(date +%s) - seen )) -ge 60 ]; then
			said=1
			{
				echo "$(date +%T) say -a \"$nm\" (20 s of speech through the TV; the default output unchanged)"
				timeout 40 ssh $OPTS iceland@$IP "/usr/bin/say -a '?' 2>&1 | grep -i -E 'displayport|$nm' | head -3; /usr/bin/say -a \"$nm\" -r 150 'This is the DisplayPort output of the tablet. One, two, three, four, five, six, seven, eight, nine, ten. The quick brown fox jumps over the lazy dog. This sound comes from mac O S through the DisplayPort device, to the television. Test complete.'; echo \"say exit \$?\"" 2>&1 | cut -c1-200
				echo "$(date +%T) done"
			} >> $O/dpa3-say.txt
		fi
	fi
	sleep 30
done
rm -f $O/.dp11new $O/.dp11add
# DPA2 (A): the PC's whole-boot capture of this run, once written (up to 5 min after the loop), DP / DSP lines only
U=${ICELAND_ROOT}/build/runs/dpa3-$C-1
for i in $(seq 1 30); do
	k=$(ls -t $U/*/kernel-log.txt 2>/dev/null | head -1)
	if [ -n "$k" ] && [ "$(stat -c %Y "$k")" -ge "$t0" ]; then
		sleep 15
		grep -a -E 'icedp(o)?: |dpout: |dpfake: .*(plugged|hot plug)|iceusbh: pan |icedsp: (DP tone|DP dev|audio: DP|snd: )|icesnddev: ' "$k" | cut -c1-600 | clean > $O/usbcap-kernel-log.txt
		echo "usbcap $(date +%T): $(wc -l < $O/usbcap-kernel-log.txt) lines from $k" >> $O/dp11-live.txt
		break
	fi
	sleep 10
done
[ -s $O/usbcap-kernel-log.txt ] || echo "usbcap $(date +%T): no capture newer than the pull's start under $U" >> $O/dp11-live.txt
# DPA3: the rules' evidence, dpa3-k.txt: this pull's live capture (all run long) + the whole-boot capture's lines + the
# collector's kmsg / klog pulls (a, b; c comes after reset-after), the DP / DSP / IcelandAudio / ADSP-fault lines only
cat $O/dp11-live.txt $O/usbcap-kernel-log.txt $O/klog.txt $O/kmsg.txt $O/kmsg-last.txt 2>/dev/null | grep -a -E 'icedp|dpout: |icedsp: |icesnddev: |PRM: |THE DSP WENT FATAL|THE ADSP HAS GIVEN UP' | cut -c1-600 | clean | awk '!seen[$0]++' > $O/dpa3-k.txt
echo "dpa3-k $(date +%T): $(wc -l < $O/dpa3-k.txt) lines" >> $O/dp11-live.txt
echo "done $(date +%T): $(wc -l < $O/dp11-live.txt 2>/dev/null || echo 0) lines" >> $O/dp11-live.txt
wait
