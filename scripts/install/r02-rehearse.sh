#!/bin/bash
# INST69 r02: the QEMU install rehearsal of install-6.9 on the LUN 0 stand-in (runs/s8/lun0-fixture: the owner's 8b
# sfdisk -d, 137c1fde), one QEMU guest at a time, each through runs/heavy-lane.sh qemu (it waits while TABLET-FIRST exists).
#   case A blank: blank-userdata (no inner GPT): U-Boot's tablet menu must offer NO macOS entry and go on to the Linux path.
#   case B macos: the twin (private/install-s0/install-6.9-qemu/twin = install-6.9's userdata in every range but macos-boot,
#           with QEMU's payload there): U-Boot menu -> macos-boot -> UniXNU (macos-boot's unixnu.toml, not the decoy) ->
#           DarwinBoot -> xnu (642f4b87 weak) with the native UFS root on LUN 0 -> userland; then the journal: no block
#           written OUTSIDE the data and log windows (what the S4 install leaves on LUN 0 must boot and stay inside).
# What it does NOT rehearse: the S4 write itself (Arch-side, iw-range-write.py on /dev/sda15); its dry run needs the tablet.
set -u
B=${ICELAND_ROOT}/build
H=$B/install-s0/install6-9
L=$B/runs/heavy-lane.sh
RUNNER=$H/scripts/r-v9wq_run.sh
NBD=${ICELAND_ROOT}/research/hakios-macos/base/tools/iceland/lun0-standin.py
L0=$B/runs/s8/lun0-fixture/lun0-sfdisk.txt
BLANK=$B/runs/s8/lun0-fixture/blank-userdata
TWIN=$B/private/install-s0/install-6.9-qemu/twin/userdata
K=$B/runs/kit2/integ/build-642f4b8-drv2-weak/kernel-dc/kernel.macho
J=$H/rehearsal/journals; mkdir -p $J
P=$H/rehearsal/PROGRESS.txt
say() { echo "$(date '+%F %T') $*" | tee -a $P; }
outside() { [ -s "$2" ] || { echo "journal empty: nothing written"; return; }; python3 -I $NBD report "$1" --lun0 $L0 --journal "$2" 2>&1 | grep -i outside | head -3 | tr "\n" " "; }
run() {  # run NAME MODE USERDATA JOURNAL RESET_AFTER [env...]
	local name=$1 mode=$2 ud=$3 jf=$4 ra=$5; shift 5
	local log=$H/rehearsal/$name.out
	say "== $name ($mode): queued for the QEMU lane"
	env USERDATA=$ud JOURNAL=$jf "$@" bash $L qemu bash $RUNNER "$name" "$mode" $ra > $log 2>&1
	local rc=$?
	local dir=$(grep -o 'RUN DIR: .*' $log | tail -1 | cut -d' ' -f3)
	say "== $name ($mode): exit $rc, run dir ${dir:-NONE}"
	[ -n "${dir:-}" ] && { python3 -I $B/install-s0/qemu/scripts/summarize.py "$name" "$dir" > $dir/summary.txt 2>&1; cp $log $dir/driver.out; }
}
[ "$(sha256sum $L0 | cut -c1-8)" = 137c1fde ] || { say "the fixture dump is not 137c1fde: stop"; exit 1; }
for x in $BLANK/userdata.json $TWIN/userdata.json $K $RUNNER; do [ -e $x ] || { say "missing $x: stop"; exit 1; }; done
case_a() {
	rm -f $J/a-blank.journal
	run i69-a-blank blank $BLANK $J/a-blank.journal 300
	local d=$(ls -1dt $H/rehearsal/*-i69-a-blank 2>/dev/null | head -1)
	if [ -n "$d" ] && grep -aq 'bootmenu_1=macOS' $d/serial-clean.txt; then say "== A: FAIL: blank userdata got a macOS menu entry"
	elif [ -n "$d" ] && grep -aq '=== v9wq: the menu as built ===' $d/serial-clean.txt; then say "== A: PASS: the menu was built with no macOS entry ($(grep -a -o 'bootmenu_[0-9]=[^ ]*' $d/serial-clean.txt | tr '\n' ' '))"
	else say "== A: INCOMPLETE: no menu in the serial log"; fi
	say "== A: outside: $(outside $BLANK $J/a-blank.journal)"
}
case_b() {
	rm -f $J/b-macos.journal
	say "== B: outside before: $(outside $TWIN $J/b-macos.journal)"
	run i69-b-macos macos $TWIN $J/b-macos.journal 600 KERNEL_FILE=$K
	say "== B: outside after: $(outside $TWIN $J/b-macos.journal)"
	local d=$(ls -1dt $H/rehearsal/*-i69-b-macos 2>/dev/null | head -1)
	[ -n "$d" ] && for p in 'bootmenu_1=macOS' 'DECOY' 'hand-off to the kernel' 'Darwin Kernel Version' 'BSD root' 'loginwindow' 'panic'; do
		say "== B: '$p': serial $(grep -ac "$p" $d/serial-clean.txt 2>/dev/null), kernel lines $(cat $d/kernel-log-last.txt $d/log-stream.txt 2>/dev/null | grep -ac "$p")"
	done
}
say "== r02 start: cases ${*:-a b}"
for c in ${*:-a b}; do case $c in a) case_a ;; b) case_b ;; *) say "unknown case $c";; esac; done
say "== r02 done"
