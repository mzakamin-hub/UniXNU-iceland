#!/bin/bash
# Evidence collection for tablet tests of the XNU loader/kernel, run on the PC (WSL). One directory per test:
# ~/iceland-xnu-logs/<timestamp>-<name>/.  READ-ONLY towards the tablet: it never flashes, never `fastboot boot`s,
# never writes a partition. Only our own U-Boot (v7 in boot_b) is used; `baseline` verifies boot_b's hash.
#
#   capture.sh baseline [name]   while Fedora runs, before the test: build identity, tablet state, boot_b check
#   capture.sh watch             during the test (start it before rebooting the tablet): USB + network timeline,
#                                grabs U-Boot's console whenever its fastboot gadget appears; ends when SSH is back
#   capture.sh after             once Fedora is back: the loader/kernel log file, reset reason, diffs vs baseline
#   capture.sh all [name]        baseline, then watch, then after (the usual way)
#
# The screen is the one channel that always works: photos of it go into the test directory (photos/).
set -u
ROOT=~/iceland-xnu-logs
BASE=$(cd "$(dirname "$0")/../.." && pwd)            # .../hakios-arm64e-iceland/base
PS=/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe
USBIPD='& "C:\Program Files\usbipd-win\usbipd.exe"'
TABLET_IP=${TABLET_IP:?set TABLET_IP to the tablet address}
# TABLET_SSH_OPTS: extra ssh options, e.g. the LAN route when Tailscale is down (values: ~/.config/iceland-xnu/tablet.env,
# kept out of the repository):  TABLET_SSH_OPTS="-o HostName=<LAN address> -o HostKeyAlias=<tailnet name>" TABLET_IP=...
TABLET_SSH_OPTS=${TABLET_SSH_OPTS:-}
UBOOT_V7_SHA=8ef94a08d7eabac35c8bc97173fa818f13c2d1e53ff14375bcf1207c614f68a3   # u-boot-iceland-v7-footered.img
UBOOT_V8W_SHA=98392d413ecc3111b801009602265b5648fb4a4383e9a46a0547e127801ffdcf  # u-boot-iceland-v8w-footered.img (0022)
UBOOT_V8Z_SHA=eacafb5ff86ba3f252f5b75fcc289e52ccf79850c57ac66e9f17878ec03c0765  # u-boot-iceland-v8z-footered.img (0023-0025)
LOADER=${LOADER:-$BASE/xnuloader/loader-iceland.efi}
PAYLOAD=${PAYLOAD:-$BASE/out/iceland-test/payload.bin}
KERNEL=${KERNEL:-$BASE/xnu-src/xnu-12377.121.6/BUILD/obj/mach.development.bcm2837}

current() { ls -1d "$ROOT"/*/ 2>/dev/null | tail -1; }
log() { echo "[$(date +%T)] $*" | tee -a "$OUT/capture.txt"; }
# shellcheck disable=SC2086
t() { ssh $TABLET_SSH_OPTS -o ConnectTimeout=8 -o BatchMode=yes tablet "$@"; }

baseline() {
	OUT=$ROOT/$(date +%Y%m%d-%H%M%S)-${1:-test}
	mkdir -p "$OUT/before" "$OUT/photos"
	log "baseline into $OUT"
	# what is being tested
	{ for f in "$LOADER" "$PAYLOAD" "$KERNEL"; do [ -e "$f" ] && sha256sum "$(readlink -f "$f")"; done
	  git -C "$BASE/.." rev-parse HEAD; git -C "$BASE/.." status --short | head -50
	  git -C "$BASE/xnu-src/xnu-12377.121.6" diff --stat | tail -1; } > "$OUT/build-identity.txt" 2>&1
	git -C "$BASE/.." diff > "$OUT/fork.diff" 2>/dev/null
	# the tablet, read-only
	t true || { log "tablet not reachable on SSH: baseline needs Fedora running"; return 1; }
	local bsha
	bsha=$(t 'sudo -n dd if=/dev/disk/by-partlabel/boot_b bs=4M status=none | sha256sum' | cut -d' ' -f1)
	echo "boot_b sha256 $bsha" > "$OUT/before/boot_b.txt"
	if [ "$bsha" = "$UBOOT_V7_SHA" ]; then log "boot_b = our U-Boot v7 (hash matches the release)"
	elif [ "$bsha" = "$UBOOT_V8W_SHA" ]; then log "boot_b = our U-Boot v8w (patch 0022: armed from Fedora)"
	elif [ "$bsha" = "$UBOOT_V8Z_SHA" ]; then log "boot_b = our U-Boot v8z (patches 0023-0025: armed by the ESP flag file)"
	else log "WARNING: boot_b hash $bsha is NOT the v7 release nor v8w / v8z: stop and check before testing"; fi
	t 'uname -a; cat /proc/cmdline; uptime' > "$OUT/before/system.txt" 2>&1
	t 'sudo -n grub2-editenv list' > "$OUT/before/grubenv.txt" 2>&1
	t 'sudo -n cat /proc/iomem' > "$OUT/before/iomem.txt" 2>&1
	t 'sudo -n dmesg' > "$OUT/before/dmesg.txt" 2>&1
	t 'sudo -n sh -c "cd /boot/efi && find . -type f -exec sha256sum {} +"' | sort -k2 > "$OUT/before/esp-sha256.txt" 2>&1
	t 'sudo -n ls -la /boot/efi/EFI/iceland-xnu/ 2>&1; sudo -n filefrag -v /boot/efi/EFI/iceland-xnu/xnulog.bin 2>&1' \
		> "$OUT/before/xnu-esp.txt"
	t 'sudo -n tar -C /sys/firmware/devicetree -czf - base' > "$OUT/before/device-tree.tgz" 2>/dev/null
	t 'for p in /sys/class/power_supply/*; do echo "== $p"; cat $p/uevent; done' > "$OUT/before/power.txt" 2>&1
	t 'sudo -n journalctl --list-boots --no-pager | tail -5' > "$OUT/before/boots.txt" 2>&1
	log "baseline done"
}

grab_uboot() {	# U-Boot's fastboot gadget is on the bus: attach, read, never write
	local busid=$1 n=$2
	(cd /mnt/c && "$PS" -NoProfile -Command "$USBIPD attach --wsl --busid $busid" >/dev/null 2>&1)
	for _ in $(seq 15); do fastboot devices 2>/dev/null | grep -qi fastboot && break; sleep 1; done
	fastboot getvar all > "$OUT/uboot-$n-getvar.txt" 2>&1
	fastboot oem console > "$OUT/uboot-$n-console.txt" 2>&1
	log "U-Boot #$n: saved getvar + console ($(wc -c < "$OUT/uboot-$n-console.txt") bytes)"
}

watch() {
	OUT=${OUT:-$(current)}; OUT=${OUT%/}
	[ -d "$OUT" ] || { echo "no test directory: run baseline first"; return 1; }
	log "watch: start it, then reboot the tablet into the test. Ends when the tablet is back on SSH."
	local prev_usb="" prev_net="" usb net n=0 seen_down=0
	while :; do
		usb=$(cd /mnt/c && "$PS" -NoProfile -Command "$USBIPD list" 2>/dev/null | tr -d '\r' |
			awk '/^[0-9]+-[0-9]+ /{print $2}' | grep -E '^(18d1|05c6|22d9|2a70):' | sort | tr '\n' ' ')
		if [ "$usb" != "$prev_usb" ]; then
			log "USB: ${usb:-<no tablet device>}"
			case "$usb" in *05c6:9008*|*05c6:900e*)
				log "QUALCOMM EDL/CRASHDUMP MODE seen: do not touch it; hold power ~15 s to reboot";; esac
			case "$usb" in *18d1:d00d*)
				n=$((n + 1))
				grab_uboot "$(cd /mnt/c && "$PS" -NoProfile -Command "$USBIPD list" | tr -d '\r' |
					awk '$2 == "18d1:d00d" {print $1; exit}')" "$n";; esac
			prev_usb=$usb
		fi
		if ping -c1 -W1 $TABLET_IP >/dev/null 2>&1; then net=up; else net=down; seen_down=1; fi
		[ "$net" != "$prev_net" ] && { log "network: tablet $net"; prev_net=$net; }
		if [ "$seen_down" = 1 ] && [ "$net" = up ] && t true 2>/dev/null; then
			log "tablet back on SSH"; break
		fi
		sleep 2
	done
}

after() {
	OUT=${OUT:-$(current)}; OUT=${OUT%/}
	mkdir -p "$OUT/after"
	until t true 2>/dev/null; do sleep 5; done
	log "after: collecting"
	t 'sudo -n cat /boot/efi/EFI/iceland-xnu/xnulog.bin' > "$OUT/after/xnulog.bin" 2>/dev/null
	python3 "$BASE/tools/iceland/xnulog.py" text "$OUT/after/xnulog.bin" > "$OUT/xnulog.txt"
	t 'uname -a; cat /proc/cmdline; uptime' > "$OUT/after/system.txt" 2>&1
	t 'sudo -n dmesg' > "$OUT/after/dmesg.txt" 2>&1
	grep -iE "PON log|power-on was triggered|watchdog|reset" "$OUT/after/dmesg.txt" > "$OUT/reset-reason.txt"
	# qcom_wdt's boot status (WDT_STS bit 0 at its probe): 32 = WDIOF_CARDRESET = the last reset was a watchdog bite
	t 'cat /sys/class/watchdog/watchdog0/bootstatus 2>/dev/null' | sed 's/^/watchdog0 bootstatus /' >> "$OUT/reset-reason.txt"
	t 'sudo -n grub2-editenv list' > "$OUT/after/grubenv.txt" 2>&1
	t 'sudo -n journalctl --list-boots --no-pager | tail -5' > "$OUT/after/boots.txt" 2>&1
	t 'sudo -n journalctl -b 0 -o short-monotonic --no-pager | head -400' > "$OUT/after/journal-boot.txt" 2>&1
	t 'sudo -n sh -c "ls -la /sys/fs/pstore; for f in /sys/fs/pstore/*; do [ -f \"\$f\" ] && { echo \"== \$f\"; cat \"\$f\"; }; done"' \
		> "$OUT/after/pstore.txt" 2>&1
	t 'sudo -n sh -c "cd /boot/efi && find . -type f -exec sha256sum {} +"' | sort -k2 > "$OUT/after/esp-sha256.txt" 2>&1
	diff "$OUT/before/esp-sha256.txt" "$OUT/after/esp-sha256.txt" > "$OUT/esp-changes.txt" 2>&1
	t 'sudo -n dd if=/dev/disk/by-partlabel/boot_b bs=4M status=none | sha256sum' > "$OUT/after/boot_b.txt"
	if grep -q "$UBOOT_V7_SHA" "$OUT/after/boot_b.txt"; then log "boot_b: our U-Boot v7"
	elif grep -q "$UBOOT_V8W_SHA" "$OUT/after/boot_b.txt"; then log "boot_b: our U-Boot v8w"
	elif grep -q "$UBOOT_V8Z_SHA" "$OUT/after/boot_b.txt"; then log "boot_b: our U-Boot v8z"
	else log "WARNING: boot_b is neither v7 nor v8w / v8z"; fi
	grep -q "$(cut -d' ' -f3 "$OUT/before/boot_b.txt" 2>/dev/null)" "$OUT/after/boot_b.txt" 2>/dev/null ||
		log "WARNING: boot_b changed since the baseline"
	t 'for p in /sys/class/power_supply/*; do echo "== $p"; cat $p/uevent; done' > "$OUT/after/power.txt" 2>&1
	log "reset reason: $(grep -m1 -o 'triggered by [A-Z_]*([0-9a-fx]*)' "$OUT/reset-reason.txt")"
	log "ESP files changed: $(grep -c '^[<>]' "$OUT/esp-changes.txt") lines (only EFI/iceland-xnu/xnulog.bin expected)"
	log "loader/kernel log: $(wc -c < "$OUT/xnulog.txt") bytes -> $OUT/xnulog.txt"
	log "done. Put screen photos in $OUT/photos/"
}

case "${1:-}" in
	baseline) baseline "${2:-}";;
	watch) watch;;
	after) after;;
	all) baseline "${2:-}" && watch && after;;
	*) sed -n '2,13p' "$0"; exit 1;;
esac
