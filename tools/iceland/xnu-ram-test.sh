#!/bin/bash
# One iPadOS (XNU) test with U-Boot v8 started from RAM (boot_b keeps v7), driven from the PC (WSL).
# Needs: the tablet in Fedora, on SSH, and on USB to the PC (usbipd AutoBind for 18d1:d00d).
#   xnu-ram-test.sh NAME [u-boot image]
# 1. capture.sh baseline NAME (read only)
# 2. on the tablet: iceland-xnu-test arm-ram  (reboot-reason field = 0x58, then reboot into ABL's fastboot)
# 3. `fastboot boot` the v8 image when ABL's fastboot shows up (ABL, not U-Boot: version-bootloader is not U-Boot)
# 4. v8 takes the field (cleared), "iPadOS test" is the menu's default, XNU runs, the loader returns,
#    U-Boot's fastboot appears: its console (U-Boot + loader + kernel log) is saved, then `fastboot reboot`
# 5. capture.sh after (Fedora back): plus the field's state (must be 0)
set -u
NAME=${1:?usage: xnu-ram-test.sh NAME [image]}
BASE=$(cd "$(dirname "$0")/../.." && pwd)
IMG=${2:-$BASE/out/iceland-test/iceland-xnu-test.img}   # armed (iceland.xnu=once), loader + payload in its ramdisk: tools/iceland/mk-xnu-image.sh
CAP=$BASE/tools/iceland/capture.sh
PS=/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe
USBIPD='& "C:\Program Files\usbipd-win\usbipd.exe"'
[ -f "$IMG" ] || { echo "no $IMG"; exit 1; }
bash "$CAP" baseline "$NAME" || exit 1
OUT=$(ls -1d "$HOME"/iceland-xnu-logs/*-"$NAME" | tail -1)
log() { echo "[$(date +%T)] $*" | tee -a "$OUT/capture.txt"; }
sha256sum "$IMG" > "$OUT/u-boot-image.sha256"
attach() {	# attach any 18d1:d00d not yet in WSL
	local b
	b=$(cd /mnt/c && "$PS" -NoProfile -Command "$USBIPD list" 2>/dev/null | tr -d '\r' |
		awk '$2 ~ /^18d1:/ && $0 !~ /Attached/ {print $1; exit}')   # fastboot of ABL or U-Boot (Google's vendor ID)
	[ -n "$b" ] && (cd /mnt/c && "$PS" -NoProfile -Command "$USBIPD attach --wsl --busid $b" >/dev/null 2>&1)
}
wait_fastboot() {	# wait_fastboot SECONDS: until a fastboot device answers
	local t=0
	until fastboot devices 2>/dev/null | grep -qi fastboot; do
		attach; sleep 2; t=$((t + 2)); [ $t -ge "$1" ] && return 1
	done
	return 0	# (until's own status is the body's last command: the false test above)
}
is_uboot() { fastboot getvar version-bootloader 2>&1 | grep -qi "u-boot"; }

# ABL clears the PMIC reboot-reason byte on its way to fastboot (v8 RAM test 1): the armed boot image carries the
# one-shot instead (nothing is written on the tablet; the next start runs boot_b's U-Boot)
log "rebooting the tablet into the boot loader's fastboot"
ssh tablet 'sudo -n systemctl reboot --reboot-argument=bootloader' 2>&1 | tee -a "$OUT/capture.txt"
wait_fastboot 180 || { log "no fastboot after 3 minutes: stop (the tablet is wherever ABL took it)"; exit 1; }
fastboot getvar all > "$OUT/abl-getvar.txt" 2>&1
if is_uboot; then log "this is U-Boot's fastboot, not ABL's: stop"; exit 1; fi
log "ABL fastboot: fastboot boot $(basename "$IMG") (RAM only)"
fastboot boot "$IMG" 2>&1 | tee -a "$OUT/capture.txt"
PACK=${IMG%.img}-pack.bin
sleep 10
log "waiting for U-Boot v8's fastboot (the menu picks the iPadOS test after 5 s), to send $(basename "$PACK")"
t=0; until wait_fastboot 10 && is_uboot; do
	t=$((t + 12)); [ $t -ge 180 ] && { log "U-Boot's fastboot did not come for the pack: stop"; exit 1; }
	sleep 2
done
fastboot stage "$PACK" 2>&1 | tee -a "$OUT/capture.txt"
fastboot continue 2>&1 | tee -a "$OUT/capture.txt"
log "pack sent, U-Boot continues with the iPadOS test"
until ! fastboot devices 2>/dev/null | grep -qi fastboot; do sleep 2; done
# RUN_WAIT (s): the root image's load, the run (loader_return_after) and the kernel log onto U-Boot's console
RUN_WAIT=${RUN_WAIT:-600}
log "waiting for U-Boot v8's fastboot after the iPadOS run (up to $RUN_WAIT s)"
t=0; until wait_fastboot 10 && is_uboot; do
	t=$((t + 12)); [ $t -ge "$RUN_WAIT" ] && { log "U-Boot's fastboot did not come in $RUN_WAIT s: photos are the record"; exit 1; }
	sleep 2
done
fastboot getvar all > "$OUT/uboot-getvar.txt" 2>&1
fastboot oem console > "$OUT/uboot-console.txt" 2>&1
log "U-Boot console: $(wc -c < "$OUT/uboot-console.txt") bytes (loader + kernel log)"
grep -aq "the loader is back" "$OUT/uboot-console.txt" && log "the iPadOS run finished and returned to U-Boot"
fastboot reboot 2>&1 | tee -a "$OUT/capture.txt"
log "rebooted: waiting for Fedora"
until ssh -o ConnectTimeout=5 -o BatchMode=yes tablet true 2>/dev/null; do sleep 5; done
OUT=$OUT bash "$CAP" after
ssh tablet 'sudo -n ~/iceland-xnu-test/iceland-xnu-test status' 2>&1 | tee -a "$OUT/capture.txt"
