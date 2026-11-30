#!/bin/bash
# One iPadOS (XNU) test armed from Fedora over the network: no USB cable, the tablet may charge on its own charger.
# Needs U-Boot v8z (patches 0023-0025: armed by the ESP flag file \EFI\iceland-xnu\arm.bin) in boot_b. Driven from the PC (WSL) over SSH: over the LAN when
# ~/.config/iceland-xnu/tablet.env says how (Tailscale may be down), else `ssh tablet`. Based on xnu-ram-test.sh /
# capture.sh.
#
#   xnu-wifi-test.sh NAME IMAGE-PACK MODE
#     IMAGE-PACK  the ESP files of a test image: OUT-esp/ from `ESP=1 mk-xnu-image.sh OUT ...` (loader-iceland.efi,
#                 payload.bin, SHA256SUMS), or OUT-pack.bin (then OUT-esp/ next to it is used)
#     MODE        once | root | rootdsp (the flag file's mode 1 / 2 / 3; must match the image's MODE)
#
#   STEP=run  (default) baseline -> check that the tablet already holds exactly these files -> arm -> reboot ->
#             wait for Fedora (RUN_WAIT s, default 1200) -> capture.sh after -> report
#   STEP=esp  only WRITE B: copy the files + the tablet helper to ~/iceland-xnu-test/esp-NAME/ and install them
#             (iceland-xnu-test install: the pair on the ESP, or in /var/lib/iceland-xnu with WHERE=var, and a fresh
#             xnulog.bin, the flag file arm.bin if missing); nothing armed, no reboot
#   STEP=all  WRITE B, then the run
#
# Writes on the tablet: WRITE B (STEP=esp/all, shown above) and, for the run, the flag file's own block (arm; U-Boot
# clears it in place before it starts anything, and drops it 300 s after the arm by the RTC). The undo of WRITE B: `ssh tablet sudo -n ~/iceland-xnu-test/iceland-xnu-test
# remove` (removes \EFI\iceland-xnu\ and the pair in /var/lib/iceland-xnu; keeps a copy of the last xnulog.bin).
set -u
NAME=${1:?usage: xnu-wifi-test.sh NAME IMAGE-PACK MODE}
SRC=${2:?usage: xnu-wifi-test.sh NAME IMAGE-PACK MODE}
MODE=${3:?usage: xnu-wifi-test.sh NAME IMAGE-PACK MODE}
STEP=${STEP:-run}
WHERE=${WHERE:-esp}
RUN_WAIT=${RUN_WAIT:-1200}
BASE=$(cd "$(dirname "$0")/../.." && pwd)
CAP=$BASE/tools/iceland/capture.sh
HELPER=$BASE/tools/iceland/tablet/iceland-xnu-test
# the LAN route (Tailscale may be down): TABLET_IP and TABLET_SSH_OPTS ("-o HostName=<LAN address> -o
# HostKeyAlias=<the tablet's tailnet name>") from ~/.config/iceland-xnu/tablet.env, outside the repository
TENV=${TENV:-$HOME/.config/iceland-xnu/tablet.env}
# shellcheck source=/dev/null
[ -f "$TENV" ] && . "$TENV"
export TABLET_IP=${TABLET_IP:-}                 # (empty: capture.sh's default)
export TABLET_SSH_OPTS=${TABLET_SSH_OPTS:-}
# shellcheck disable=SC2086
t() { ssh $TABLET_SSH_OPTS -o ConnectTimeout=8 -o BatchMode=yes tablet "$@"; }
die() { echo "xnu-wifi-test: STOP: $*" >&2; exit 1; }

case "$MODE" in once|root|rootdsp) ;; *) die "MODE is once, root or rootdsp";; esac
case "$STEP" in run|esp|all) ;; *) die "STEP is run, esp or all";; esac
case "$WHERE" in esp|var) ;; *) die "WHERE is esp or var";; esac
[ -f "$SRC" ] && SRC=${SRC%-pack.bin}-esp
[ -d "$SRC" ] || die "no ESP files directory $SRC (make it with ESP=1 mk-xnu-image.sh)"
(cd "$SRC" && sha256sum -c --quiet SHA256SUMS) || die "$SRC: files do not match its SHA256SUMS"
[ -f "$SRC/MODE" ] && [ "$(cat "$SRC/MODE")" != "$MODE" ] && die "$SRC was made for mode $(cat "$SRC/MODE"), not $MODE"
LSHA=$(sha256sum "$SRC/loader-iceland.efi" | cut -d' ' -f1)
PSHA=$(sha256sum "$SRC/payload.bin" | cut -d' ' -f1)
HSHA=$(sha256sum "$HELPER" | cut -d' ' -f1)
# shellcheck disable=SC2088
RH='~/iceland-xnu-test/iceland-xnu-test'        # (expanded by the tablet's shell: the login user's home)

bash "$CAP" baseline "$NAME" || exit 1
OUT=$(ls -1d "$HOME"/iceland-xnu-logs/*-"$NAME" | tail -1)
log() { echo "[$(date +%T)] $*" | tee -a "$OUT/capture.txt"; }
{ echo "mode $MODE, step $STEP, where $WHERE"; cat "$SRC/SHA256SUMS"; echo "helper $HSHA"; } > "$OUT/wifi-files.txt"

# read-only preflight
BOOTB=$(cut -d' ' -f3 "$OUT/before/boot_b.txt")
grep -q "$BOOTB" <<< "eacafb5ff86ba3f252f5b75fcc289e52ccf79850c57ac66e9f17878ec03c0765" ||
	die "boot_b is $BOOTB, not U-Boot v8z: arming from Fedora needs write A first (see $OUT/capture.txt)"
FIELD=$(t 'sudo -n dd if=/sys/bus/nvmem/devices/spmi_sdam1/nvmem bs=1 skip=72 count=1 status=none | od -An -tu1' | tr -d ' ')
[ -n "$FIELD" ] && [ $((FIELD >> 1)) = 0 ] || die "the reboot-reason field is not empty (byte $FIELD): disarm first"
log "preflight: boot_b v8z, reboot-reason field empty; $(grep -m1 -o 'POWER_SUPPLY_CAPACITY=[0-9]*' "$OUT/before/power.txt")"

if [ "$STEP" != run ]; then
	log "WRITE B: the loader pair ($WHERE) + a fresh xnulog.bin + the tablet helper, from $SRC"
	log "  loader-iceland.efi $(stat -c %s "$SRC/loader-iceland.efi") B $LSHA"
	log "  payload.bin        $(stat -c %s "$SRC/payload.bin") B $PSHA"
	log "  helper             $(stat -c %s "$HELPER") B $HSHA -> ~/iceland-xnu-test/iceland-xnu-test"
	D="iceland-xnu-test/esp-$NAME"
	tar -C "$SRC" -cf - loader-iceland.efi payload.bin SHA256SUMS |
		t "mkdir -p ~/$D && tar -C ~/$D -xf - && cd ~/$D && sha256sum -c --quiet SHA256SUMS" ||
		die "copy to the tablet failed"
	t "cat > ~/iceland-xnu-test/iceland-xnu-test.new && chmod 755 ~/iceland-xnu-test/iceland-xnu-test.new &&
	   mv ~/iceland-xnu-test/iceland-xnu-test.new ~/iceland-xnu-test/iceland-xnu-test" < "$HELPER" || die "helper copy failed"
	t "sudo -n $RH install ~/$D $WHERE" 2>&1 | tee -a "$OUT/capture.txt"
	[ "${PIPESTATUS[0]}" = 0 ] || die "install failed on the tablet (see above)"
fi

# the tablet must hold exactly these files now (read only)
[ "$(t "sha256sum < $RH" | cut -d' ' -f1)" = "$HSHA" ] || die "the tablet's helper is not this one: STEP=esp first"
if [ "$WHERE" = esp ]; then P=/boot/efi/EFI/iceland-xnu; else P=/var/lib/iceland-xnu; fi
GOT=$(t "sudo -n sha256sum $P/loader-iceland.efi $P/payload.bin" 2>/dev/null | cut -d' ' -f1 | tr '\n' ' ')
[ "$GOT" = "$LSHA $PSHA " ] || die "the tablet's $P pair is not this image's ($GOT): STEP=esp first"
t "sudo -n test -f /boot/efi/EFI/iceland-xnu/xnulog.bin" || die "no xnulog.bin on the tablet's ESP: STEP=esp first"
if [ "$WHERE" = var ]; then
	t "sudo -n test ! -e /boot/efi/EFI/iceland-xnu/payload.bin" || die "the ESP still has a pair: it would win over $P"
fi
t "sudo -n $RH status" | grep -q "^arm.bin: mode=none " || die "the flag file arm.bin is missing or armed (status)"
[ "$STEP" = esp ] && { log "WRITE B done; not armed (STEP=esp)"; t "sudo -n $RH status" | tee -a "$OUT/capture.txt"; exit 0; }

# zero the log's data part in place? no: install made it fresh; a run without install keeps the last run's tail
# behind this run's text, which xnulog.py cuts off at this run's end marker or NUL
log "arming ($MODE) and rebooting the tablet"
# (1 Nov, 23f1: a short run went down and came back between two 3-s ssh probes and "did not go down in 2 minutes"
# fired although the kit ran.) The boot id is the proof of a reboot: taken before arming, the run is over when ssh
# answers with ANOTHER boot id - whether or not a probe ever saw the tablet down.
BOOT0=$(t "cat /proc/sys/kernel/random/boot_id" 2>/dev/null | tr -d '\r\n')
[ -n "$BOOT0" ] || die "could not read the tablet's boot id before arming"
STARTED=$(date +%s)
t "sudo -n $RH arm $MODE" 2>&1 | tee -a "$OUT/capture.txt"
seen_down=0
while :; do
	sleep 3
	now=$(t "cat /proc/sys/kernel/random/boot_id" 2>/dev/null | tr -d '\r\n')
	if [ -z "$now" ]; then
		[ $seen_down = 0 ] && log "tablet down: U-Boot v8z's menu (5 s), then the iPadOS test; waiting up to $RUN_WAIT s for Fedora"
		seen_down=1
	elif [ "$now" != "$BOOT0" ]; then
		break           # a new boot: the run is over (seen down or not)
	elif [ $seen_down = 0 ] && [ $(( $(date +%s) - STARTED )) -ge 120 ]; then
		die "the tablet did not reboot in 2 minutes (same boot id $BOOT0)"
	fi
	[ $(( $(date +%s) - STARTED )) -ge "$RUN_WAIT" ] &&
		{ log "Fedora not back in $RUN_WAIT s: the screen is the record; ask the owner (long Power press restarts)"; exit 1; }
done
[ $seen_down = 0 ] && log "the tablet went down and came back between two probes (new boot id): a short run"
log "Fedora back after $(( $(date +%s) - STARTED )) s"
OUT=$OUT bash "$CAP" after
t "sudo -n $RH status" 2>&1 | tee "$OUT/after/xnu-test-status.txt" >> "$OUT/capture.txt"

# report
X=$OUT/xnulog.txt
SIZE=$(stat -c %s "$OUT/after/xnulog.bin" 2>/dev/null || echo 0)
TXT=$(wc -c < "$X")
BITE=$(grep -m1 -o 'watchdog0 bootstatus [0-9]*' "$OUT/reset-reason.txt" | awk '{print $3}')
PON=$(grep -m1 -o 'triggered by [A-Za-z_]*([0-9a-fx]*)[^ ]*' "$OUT/reset-reason.txt")
{
	echo "== $NAME ($MODE) =="
	if grep -q "^arm.bin: mode=none taken=$MODE," "$OUT/after/xnu-test-status.txt"; then
		echo "back cleanly: Fedora up, U-Boot took the flag file ($MODE) and cleared it"
	else echo "NOT CLEAN or not taken: $(grep -m1 '^arm.bin' "$OUT/after/xnu-test-status.txt")"; fi
	if grep -q 'XNULOADER: done, back to U-Boot (A KERNEL CORE' "$X"; then echo "loader: back to U-Boot, a kernel core may still have run -> U-Boot reset once"
	elif grep -q 'XNULOADER: done, back to U-Boot' "$X"; then echo "loader: back to U-Boot, every kernel core off -> UFS flushed, one reset, Fedora through ABL"
	elif [ "$TXT" -gt 0 ]; then echo "loader: did NOT come back (log ends: $(tail -c 120 "$X" | tr '\n' ' '))"
	else echo "loader: no log in xnulog.bin"; fi
	grep -m1 'THE KERNEL HUNG' "$X"
	grep 'wdog: ' "$X"
	case "$BITE" in 32) echo "reset reason: WATCHDOG BITE (qcom_wdt bootstatus 32)";;
		"") echo "reset reason: watchdog bootstatus not readable";;
		*) echo "reset reason: not a watchdog bite (bootstatus $BITE)";; esac
	echo "PMIC power-on reason: ${PON:-?}"
	echo "log: xnulog.bin $SIZE B on the ESP, $TXT B of text -> $X"
	grep -m1 'esp log: .*written into xnulog.bin' "$X"
	echo "undo of WRITE B: ssh tablet sudo -n $RH remove"
} | tee "$OUT/report.txt"
