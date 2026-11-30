#!/bin/bash
# Dry runs of p4-run.sh against stubs — no tablet, no USB, no real fastboot or ssh.
#
#   base/tools/iceland/p4-run-test.sh [scenario ...]
#
# For each scenario this builds a stub directory (ssh, fastboot, powershell.exe, usbipd) under the scenario's run
# folder, puts it first in PATH, and runs the real p4-run.sh there with --dry-run. Every stub call is logged; a stub
# that is asked something it does not know fails the harness. The stub directory is deleted afterwards; the stub
# call log, console.txt, summary.txt and the p4-run.sh output stay in the scenario folder.
#
#   happy    the whole loop: ABL, U-Boot, stage, continue, the loader's return at 180 s, console, reboot, after
#            (console.txt: the real QEMU U-Boot-route log, platform lines adapted — see the fixture header)
#   noreturn U-Boot never comes back: the NO RETURN message, the power hold, SSH, the after capture, INCOMPLETE
#   ubootabl ABL's fastboot answers as U-Boot: p4-run.sh must refuse before `fastboot boot`
#   panic    a console with a kernel panic: the verdict must FAIL and print the panic with its next 20 lines
#   guard    the negative test: with the stub directory missing ssh, `command -v ssh` resolves to the real
#            /usr/bin/ssh and p4-run.sh must refuse to run at all
#   reboot255  the reboot command's ssh exits 255 (the reboot drops the session, as in P4-2): p4-run.sh must
#            log it and go on to ABL's fastboot; the whole loop as in happy, PASS
#   rebootfail the reboot command's ssh exits 1 (sudo refused) after `ssh tablet true` worked: a stop, nothing booted
#   sshdown  Fedora drops off SSH after the baseline: `ssh tablet true` fails and no reboot is sent
#   name     --name t3a without --run-dir: the run is filed as runs/t3a/<timestamp>-dryrun/t3a.log (P4_RUNS_BASE
#            stands in for ${ICELAND_ROOT}/build/runs), and P4_RUNS_ROOT still overrides runs/t3a
#   p43      the whole loop with P4-3's real console.txt from the tablet, verbatim (fastboot's "(bootloader) "
#            lines, 59-byte chunks): every loader and kernel row must PASS, the root wait on its real line; then
#            `p4-run.sh --verdict` on that run folder must give the same verdict and leave the folder as it was
#   esplog*  with a kit whose pack line has esplog=1 (P4_TEST_ESPLOG_KIT, default runs/esplog-prep/kit-esplog) and a
#            real-format xnulog.bin from the stub (header block, the text, a NUL, an earlier run's end after it):
#              esplog       only xnulog.bin changes: the ESP diff and the loader's read-back row PASS, the run PASS
#              esplogother  xnulog.bin and another ESP file change: FAIL, naming the other
#              esplogfeed   the console has the loader's lines only: the kernel's rows come from this run's file, PASS
#              esplognone   xnulog.bin did not change: an earlier run's file, never read; FAIL
#              esplognoret  no return: INCOMPLETE, and the loader's own log up to the jump, read from the file
#   espchange  a kit without esplog: xnulog.bin changing is a change like any other, FAIL
#   i2b      the tablet's i2b run (cpus=2 secentry=0), its console.txt and xnulog.bin as they came: the timer's marker
#            followed by the kept lines the return appends (icecpu's): the return is the timer's, PASS
#   ipanic*  return_panic=1 psci-panic-reset=10 (the tablet's ipanic kit and xnulog.bin, the new boot's real PON line):
#              ipanic       U-Boot never back, Fedora by itself within 180 + 10 + 120 s: no power hold asked, PASS
#              ipanicuboot  U-Boot comes back (no panic): FAIL
#              ipaniclate   Fedora only after the limit, the power hold asked for in the end: FAIL
#   psciwait psci-panic-reset=20 without return_panic (i2b's kit), no return: the script waits for the kernel's panic
#            reset before asking for a power hold, Fedora comes back, no power hold: INCOMPLETE (no console)
#
# P4_KIT=DIR runs the scenarios against another kit (p4-run.sh reads it); P4_TEST_NAME=NAME is the --name the
# scenarios pass (default p4-1). Scenario folders: ${ICELAND_ROOT}/build/runs/p4-1/<timestamp>-dryrun/<scenario>/
# (P4_TEST_RUNS=DIR replaces runs/p4-1)
# Nothing here touches the tablet, and nothing real is reachable: the stubs are the only ssh, fastboot,
# powershell.exe and usbipd on PATH.
set -u
LC_ALL=C; export LC_ALL

SELF=$(cd -- "$(dirname -- "$0")" && pwd)
RUNNER=$SELF/p4-run.sh
SCRATCH=${P4_TEST_RUNS:-${ICELAND_ROOT}/build/runs/p4-1}/$(date +%Y%m%d-%H%M%S)-dryrun
SCALE=0.02
POLL=0.2
TEST_NAME=${P4_TEST_NAME:-p4-1}

# the real logs the console fixtures are built from
HAPPY_LOG=${P4_TEST_HAPPY_LOG:-${ICELAND_ROOT}/build/runs/p4-prep-fixes/qemu-uboot/serial.log}
PANIC_LOG=${P4_TEST_PANIC_LOG:-${ICELAND_ROOT}/build/runs/p4-prep/qemu-uboot-test-noprogress-prev/serial.log}
P43_LOG=${P4_TEST_P43_LOG:-${ICELAND_ROOT}/build/runs/p4-3/20261113-104442/console.txt}   # the tablet's (P4-3)
# a kit whose pack line has esplog=1 (the esplog* scenarios use it; the others P4_KIT or p4-run.sh's default)
ESPLOG_KIT=${P4_TEST_ESPLOG_KIT:-${ICELAND_ROOT}/build/runs/esplog-prep/kit-esplog}
# the integration's tablet runs and kits (13 Nov): i2b (cpus=2 secentry=0 esplog=1 psci-panic-reset=20, the timed
# return with icecpu's kept lines after the marker) and ipanic (cpus=1 esplog=1 psci-panic-reset=10 return_panic=1:
# the panic at the return and the PSCI reset, intended); their console.txt and the xnulog.bin read back after them
I2B_KIT=${P4_TEST_I2B_KIT:-${ICELAND_ROOT}/build/runs/integ/kit-i2b}
IPANIC_KIT=${P4_TEST_IPANIC_KIT:-${ICELAND_ROOT}/build/runs/integ/kit-ipanic}
I2B_LOG=${P4_TEST_I2B_LOG:-${ICELAND_ROOT}/build/runs/i2b/20261113-125257/console.txt}
I2B_XNULOG=${P4_TEST_I2B_XNULOG:-${HOME}/iceland-xnu-logs/20261113-125300-i2b/after/xnulog.bin}
IPANIC_XNULOG=${P4_TEST_IPANIC_XNULOG:-${HOME}/iceland-xnu-logs/20261113-125842-ipanic/after/xnulog.bin}
IPANIC_DMESG=${P4_TEST_IPANIC_DMESG:-${HOME}/iceland-xnu-logs/20261113-125842-ipanic/after/dmesg.txt}
UBOOT_V7_SHA=8ef94a08d7eabac35c8bc97173fa818f13c2d1e53ff14375bcf1207c614f68a3

FAILED=0
RESULTS=
mkdir -p "$SCRATCH" || { echo "cannot create $SCRATCH" >&2; exit 1; }

say()  { printf '%s\n' "$*"; }
head2() { printf '\n=== %s\n' "$*"; }
bad()  { printf '  ** %s\n' "$*"; FAILED=1; }

# ---------------------------------------------------------------- the stubs
make_stubs() {	# make_stubs DIR
	local d=$1
	mkdir -p "$d" || exit 1

	cat > "$d/_state" <<'STUB'
# shared by the stubs: is a fastboot device present, and whose bootloader is it?
fb_dev() {
	local ph
	ph=$(cat "$STUB_STATE/phase" 2>/dev/null || echo fedora0)
	case "$ph" in
	abl)     printf '%s\n' "${STUB_ABL_VERSION:-canoe-1.0-20260901-canoe ABL}" ;;
	uboot)   printf 'u-boot\n' ;;
	running)
		if [ -s "$STUB_STATE/return_at" ] && [ "$(date +%s)" -ge "$(cat "$STUB_STATE/return_at")" ]; then
			echo returned > "$STUB_STATE/phase"
			printf 'u-boot\n'
		fi ;;
	returned) printf 'u-boot\n' ;;
	fedora0|fedora1) : ;;
	*) : ;;
	esac
}
stub_log()  { printf '%s %s\n' "$(basename "$0")" "$*" >> "$STUB_CALLS"; }
stub_bad()  { printf '%s: UNEXPECTED: %s\n' "$(basename "$0")" "$*" >> "$STUB_UNEXPECTED";
	      printf '%s: unexpected command: %s\n' "$(basename "$0")" "$*" >&2; exit 127; }
STUB

	# ---- ssh: the tablet, read only, commands as capture.sh and p4-run.sh send them
	cat > "$d/ssh" <<'STUB'
#!/bin/bash
. "$(dirname "$0")/_state"
stub_log "$@"
cmd="$*"
ph=$(cat "$STUB_STATE/phase" 2>/dev/null || echo fedora0)

case "$cmd" in
*"systemctl reboot --reboot-argument=bootloader"*)
	[ "$ph" = fedora0 ] || stub_bad "$cmd (reboot in phase $ph)"
	[ -f "$STUB_STATE/ssh_down" ] && stub_bad "$cmd (a reboot sent while SSH was down)"
	case "${STUB_REBOOT_RC:-0}" in
	0)   echo abl > "$STUB_STATE/phase"; exit 0 ;;
	255) echo abl > "$STUB_STATE/phase"	# the reboot happens and takes the session with it
	     echo "Connection to tablet closed by remote host." >&2; exit 255 ;;
	*)   echo "sudo: a password is required" >&2; exit "$STUB_REBOOT_RC" ;;	# no reboot
	esac ;;
esac

# reachability: Fedora only, or the power hold brought it back (STUB_SSH_AFTER_CONTINUE)
up=0
case "$ph" in fedora0|fedora1) up=1 ;; esac
[ -f "$STUB_STATE/ssh_down" ] && up=0	# STUB_SSH_DOWN_AFTER_BASELINE: Fedora went off the network
if [ "$up" = 0 ] && [ -s "$STUB_STATE/ssh_after" ] &&
   [ "$(date +%s)" -ge "$(cat "$STUB_STATE/ssh_after")" ]; then
	up=1
	echo fedora1 > "$STUB_STATE/phase"
fi
if [ "$up" = 0 ]; then
	echo "ssh: connect to host tablet port 22: Connection timed out" >&2
	exit 255
fi

case "$cmd" in
*"dd if=/dev/disk/by-partlabel/boot_b"*)	printf '%s  -\n' "${STUB_BOOTB_SHA:-$UBOOT_V7_SHA}" ;;
*"uname -a"*)				printf 'Linux iceland 7.3.0-next-20261020-iceland-00572 aarch64 GNU/Linux\nBOOT_IMAGE=/vmlinuz root=UUID=x ro\n 12:00:00 up 3 min, 1 user, load average: 0.10, 0.20, 0.15\n' ;;
*"grub2-editenv list"*)			printf 'saved_entry=fedora\n' ;;
*"cat /proc/iomem"*)			printf '80000000-ffffffff : System RAM\n' ;;
*"dmesg"*)				printf '[    0.000000] Booting Linux on physical CPU 0x0000000000\n'
	# STUB_PON_LINE: the new boot's PMIC PON line after the run (fedora1), as iceland-charging-detect prints it
	if [ -n "${STUB_PON_LINE:-}" ] && [ "$(cat "$STUB_STATE/phase" 2>/dev/null)" = fedora1 ]; then
		printf '%s\n' "$STUB_PON_LINE"
	fi ;;
*"find . -type f -exec sha256sum"*)	# the ESP's hashes; after the run (fedora1) as STUB_ESP_CHANGE says
	case "$(cat "$STUB_STATE/phase" 2>/dev/null):${STUB_ESP_CHANGE:-none}" in
	fedora1:xnulog)	printf 'aaaa1111  ./EFI/BOOT/BOOTAA64.EFI\ncccc3333  ./EFI/iceland-xnu/xnulog.bin\n' ;;
	fedora1:other)	printf 'dddd4444  ./EFI/BOOT/BOOTAA64.EFI\ncccc3333  ./EFI/iceland-xnu/xnulog.bin\n' ;;
	*)		printf 'aaaa1111  ./EFI/BOOT/BOOTAA64.EFI\nbbbb2222  ./EFI/iceland-xnu/xnulog.bin\n' ;;
	esac ;;
*"filefrag -v"*)			printf '/boot/efi/EFI/iceland-xnu/: total 0\n-rwxr-xr-x 1 root root 67108864 Jan  1 00:00 xnulog.bin\n' ;;
*"tar -C /sys/firmware/devicetree"*)	printf 'fake-devicetree-tarball\n' ;;
*"power_supply"*)			printf '== /sys/class/power_supply/qcom-battmgr-bat\nPOWER_SUPPLY_STATUS=Discharging\n' ;;
*"journalctl -b 0"*)			printf ' 0.000000 iceland kernel: boot\n' ;;
*"journalctl --list-boots"*)		printf ' 0 0000-00-00 00:00:00 0000-00-00 00:00:00\n'
	# (the baseline's last command: from here on, with STUB_SSH_DOWN_AFTER_BASELINE=1, SSH is down)
	[ "${STUB_SSH_DOWN_AFTER_BASELINE:-0}" = 1 ] && [ "$ph" = fedora0 ] && touch "$STUB_STATE/ssh_down" ;;
*"watchdog0/bootstatus"*)		printf '0\n' ;;
*"pstore"*)				printf 'total 0\n' ;;
*"cat /boot/efi/EFI/iceland-xnu/xnulog.bin"*)	# STUB_XNULOG: a real-format xnulog.bin (header block + text)
	if [ -s "${STUB_XNULOG:-}" ]; then cat "$STUB_XNULOG"; else printf 'ICELAND-XNULOG01-stub\n'; fi ;;
"true"|*" tablet true")		: ;;
*)					stub_bad "$cmd" ;;
esac
exit 0
STUB

	# ---- fastboot: ABL, U-Boot, the run, the return
	cat > "$d/fastboot" <<'STUB'
#!/bin/bash
. "$(dirname "$0")/_state"
stub_log "$@"
ph=$(cat "$STUB_STATE/phase" 2>/dev/null || echo fedora0)
dev=$(fb_dev)

case "$1" in
devices)
	[ -n "$dev" ] && printf 'canoe\tfastboot\n'
	exit 0 ;;
getvar)
	[ -n "$dev" ] || { echo "no devices/emulators found" >&2; exit 1; }
	case "${2:-}" in
	version-bootloader) printf '(bootloader) version-bootloader: %s\nall: Done!!\n' "$dev"; exit 0 ;;
	all)	printf '(bootloader) version-bootloader: %s\n(bootloader) product: canoe\n(bootloader) slot-count: 2\nall: Done!!\n' "$dev"; exit 0 ;;
	*)	stub_bad "getvar ${2:-}" ;;
	esac ;;
boot)
	[ -f "${2:-}" ] || stub_bad "boot ${2:-<no file>}"
	[ "$ph" = abl ] || stub_bad "boot in phase $ph"
	echo uboot > "$STUB_STATE/phase"
	printf 'Sending %s (593920 KB) OKAY\nBooting OKAY\n' "$(basename "${2:-}")"
	exit 0 ;;
stage)
	[ -f "${2:-}" ] || stub_bad "stage ${2:-<no file>}"
	[ "$ph" = uboot ] || stub_bad "stage in phase $ph"
	printf 'Staging: OKAY\n'
	exit 0 ;;
continue)
	[ "$ph" = uboot ] || stub_bad "continue in phase $ph"
	echo running > "$STUB_STATE/phase"
	if [ "${STUB_RETURN_AFTER:-0}" -gt 0 ] 2>/dev/null; then
		echo $(( $(date +%s) + STUB_RETURN_AFTER )) > "$STUB_STATE/return_at"
	fi
	if [ "${STUB_SSH_AFTER_CONTINUE:-0}" -gt 0 ] 2>/dev/null; then
		echo $(( $(date +%s) + STUB_SSH_AFTER_CONTINUE )) > "$STUB_STATE/ssh_after"
	fi
	printf 'Resuming boot OKAY\n'
	exit 0 ;;
oem)
	[ "${2:-}" = console ] || stub_bad "oem ${2:-}"
	[ -n "$dev" ] || { echo "no devices/emulators found" >&2; exit 1; }
	[ -s "${STUB_CONSOLE:-/nonexistent}" ] || stub_bad "oem console with no console fixture"
	cat "$STUB_CONSOLE"
	exit 0 ;;
reboot)
	[ -n "$dev" ] || stub_bad "reboot with no device"
	echo fedora1 > "$STUB_STATE/phase"
	printf 'Rebooting OKAY\n'
	exit 0 ;;
*)	stub_bad "fastboot $*" ;;
esac
STUB

	# ---- powershell.exe: only the usbipd calls xnu-ram-test.sh's attach() makes
	cat > "$d/powershell.exe" <<'STUB'
#!/bin/bash
. "$(dirname "$0")/_state"
stub_log "$@"
cmd=""
while [ $# -gt 0 ]; do
	case "$1" in
	-Command) cmd=${2:-}; shift 2 ;;
	*) shift ;;
	esac
done
case "$cmd" in
*'usbipd.exe" list'*)		exec "$(dirname "$0")/usbipd" list ;;
*'usbipd.exe" attach --wsl --busid '*)	exec "$(dirname "$0")/usbipd" attach --wsl --busid "$(printf '%s' "$cmd" | sed -n 's/.*--busid \([0-9.-]*\).*/\1/p')" ;;
*)				stub_bad "powershell: $cmd" ;;
esac
STUB

	# ---- usbipd
	cat > "$d/usbipd" <<'STUB'
#!/bin/bash
. "$(dirname "$0")/_state"
stub_log "$@"
case "$1" in
list)
	dev=$(fb_dev)
	printf 'BUSID  VID:PID    DEVICE                          STATE\n'
	printf '1-3    0bda:8153  Realtek USB GbE                 Not attached\n'
	if [ -n "$dev" ]; then
		st="Not attached"; [ -f "$STUB_STATE/attached" ] && st="Attached"
		printf '4-1    18d1:d00d  Android                         %s\n' "$st"
	fi
	exit 0 ;;
attach)
	touch "$STUB_STATE/attached"
	printf 'usbipd: Attached\n'
	exit 0 ;;
*)	stub_bad "usbipd $*" ;;
esac
STUB

	chmod +x "$d/ssh" "$d/fastboot" "$d/powershell.exe" "$d/usbipd"
}

# ---------------------------------------------------------------- the console fixtures
make_console() {	# make_console KIND SRC DST
	local kind=$1 src=$2 dst=$3
	[ -f "$src" ] || { echo "no $src (the log the fixture comes from)" >&2; return 1; }
	python3 - "$kind" "$src" "$dst" <<'PY' || return 1
import re, sys

kind, src, dst = sys.argv[1:4]
if kind in ("p43", "i2b"):
    # a tablet log as `fastboot oem console` wrote it, byte for byte: its 59-byte chunks are what is tested
    data = open(src, "rb").read()
    open(dst, "wb").write(data)
    open(dst + ".notes.txt", "w").write(
        "console.txt fixture for base/tools/iceland/p4-run-test.sh: a REAL tablet log, run %s (13 Nov 2026),\n"
        "copied byte for byte from %s (%d bytes): `fastboot oem console` output, every line\n"
        "'(bootloader) ' and a chunk of at most 59 bytes. Nothing adapted.\n" % (kind, src, len(data)))
    print("fixture: %s -> %s (%d bytes, verbatim)" % (src, dst, len(data)))
    sys.exit(0)
lines = open(src, errors="replace").read().replace("\r", "").split("\n")
header = [
    "console.txt fixture for base/tools/iceland/p4-run-test.sh — NOT a tablet log.",
    "Built from %s" % src,
    "(the real QEMU U-Boot route: the loader loaded the kit's pack, the kernel ran, the timed return fired).",
    "Adapted, and only this:",
    "  platform qemu-virt                  -> platform iceland            (the Pad's fingerprint)",
    "  (QEMU's U-Boot build has no ramfb)  -> display 3392 x 2400 at fc800000, inserted after CurrentEL",
    "  phys window 58000000 size 162000000 -> phys window 80000000 size 1d8000000  (the run sheet's ~7.4 GB)",
    "  dram: base 40000000 size 180000000  -> dram: base 80000000 size 2d8000000   (the Pad's 11.4 GiB)",
    "  loader_return_after=60              -> 180, and the byte count after that",
]
extra = {
    "happy": [
        "  (none)                              -> icecpu and two icebatt lines, in the kernel's own formats",
        "                                          (hakios_iceland_cpu.c/_battery.c)",
        "  (no 'cannot mount root' is added: on this route the root wait is IOFindBSDRoot's 'Waiting on <dict",
        "  ...IOMedia...>', which is in the log, and bsd_init.c:945 cannot print while it waits)",
        "  dropped: 'PE_init: no room for the boot progress (display 0x0)' — the Pad has a GOP",
        "Everything else is verbatim from that log.",
    ],
    "panic": [
        "  inserted: 'PE_init: no room for the boot progress (display 0x0)', the line dc07597 now prints where",
        "  this run asserted (so the 0x0-GOP row is exercised). The panic is the real one.",
        "Everything else is verbatim from that log.",
    ],
}
esplog = kind.startswith("esplog")     # esplog, esplog-loaderonly, esplog-prejump: the happy fixture, and more
happy = kind == "happy" or esplog
extra["esplog"] = extra["happy"][:-1] + [
    "  esplog=1 in the pack's line (loader.c pack_esplog): three lines, verbatim from the QEMU run",
    "  runs/esplog-prep/qemu-esplog-ram/serial.log - 'esplog=1 in the payload's line ...' and 'esp log: xnulog.bin",
    "  verified ...' after the payload's line, 'esp log: 6 blocks written ... read back the same (0)' after the jump",
    "  esplog-loaderonly: only the loader's lines (up to the jump, from 'kernel returned' to the kernel log, after it)",
    "  esplog-prejump: up to and including 'jumping to' (what a run that never comes back leaves in xnulog.bin)",
    "Everything else is verbatim from that log.",
]
notes = header + extra.get("esplog" if esplog else kind, [])
out = []

icecpu = ('icecpu: governor: started (domains at level 0, caps 20/26, every 20 ms; '
          'thermal 850/900/1100 tenths C, one level up a second)')
batt = {
    "r0": "icebatt: round 0: gauge (32 bytes): 87.42 %, 4381 mV, -412 mA (charging > 0), 27.4 C, full 13380 mAh, cycles 12, "
          "status 2, usb 0",
    "r1": "icebatt: round 1: gauge (32 bytes): 87.31 %, 4374 mV, -455 mA (charging > 0), 28.1 C, full 13380 mAh, cycles 12, "
          "status 2, usb 0",
}

def fix(s):
    s = s.replace("platform qemu-virt", "platform iceland")
    s = re.sub(r"phys window [0-9a-f]+ size [0-9a-f]+", "phys window 80000000 size 1d8000000", s)
    s = re.sub(r"dram: base [0-9a-f]+ size [0-9a-f]+", "dram: base 80000000 size 2d8000000", s)
    s = s.replace("loader_return_after=60", "loader_return_after=180")
    s = re.sub(r"(kernel returned: log at [0-9a-f]+, )[0-9]+( bytes)", r"\g<1>42380\g<2>", s)
    return s

display_done = False
for ln in lines:
    s = fix(ln)
    if happy and s.startswith("PE_init: no room for the boot progress"):
        continue
    if kind == "panic" and s.startswith("PE_init: no room for the boot progress"):
        out.append(s)
        continue
    out.append(s)
    if s.startswith("CurrentEL=") and not display_done:
        out.append("display 3392 x 2400 at fc800000")
        display_done = True
    if esplog and s.startswith("u-boot: payload loaded by U-Boot at "):
        out.append("esplog=1 in the payload's line: the log goes into \\EFI\\iceland-xnu\\xnulog.bin too")
        out.append("esp log: xnulog.bin verified at byte 9f000 of the ESP (8188 KB for the log, 512-byte blocks)")
    if esplog and s.startswith("jumping to "):
        if kind == "esplog-prejump":
            break
        out.append("esp log: 6 blocks written into xnulog.bin, first block read back the same (0)")
    if happy:
        if s.startswith('GenericARMPE: platform "K114cAP"'):
            out.append(icecpu)
        if "handleEphDM" in s:
            out.append(batt["r0"])
        if s.startswith("Waiting on <dict ID="):
            out.append(batt["r1"])

# the panic fixture: add the 0x0-GOP line before the version line, where the assert used to be
if kind == "panic":
    at = next((i for i, s in enumerate(out) if s.startswith("Darwin Kernel Version")), None)
    if at is not None:
        out.insert(at, "PE_init: no room for the boot progress (display 0x0), progress off")

# the loader's lines only, as on the tablet (no serial: the kernel's text comes back only in its returned log)
if kind == "esplog-loaderonly":
    j = next(i for i, s in enumerate(out) if s.startswith("jumping to "))
    r = next(i for i, s in enumerate(out) if s.startswith("kernel returned: "))
    a = next(i for i, s in enumerate(out) if s.startswith("== KERNEL LOG =="))
    b = next(i for i, s in enumerate(out) if s.startswith("== END OF LOG =="))
    out = out[:j + 2] + out[r:a] + out[b + 1:]
    assert not any(s.startswith("Darwin Kernel Version") for s in out), "kernel text left in a loader-only fixture"

open(dst, "w").write("\n".join(out) + "\n")
open(dst + ".notes.txt", "w").write("\n".join(notes) + "\n")
print("fixture: %s -> %s (%d lines; the adaptations are in %s.notes.txt)" % (src, dst, len(out), dst))
PY
}

make_xnulog() {	# make_xnulog TEXT BIN: TEXT as the loader leaves it in xnulog.bin (loader.c esp_log_write)
	python3 - "$1" "$2" <<'PY' || return 1
import os, struct, sys
text = open(sys.argv[1], "rb").read()
hdr = b"ICELAND-XNULOG01" + struct.pack("<QQII", 159, 2048, 4096, 0) + os.urandom(32)
hdr += b"\0" * (4096 - len(hdr))
# the file is overwritten in place, never cleared: an earlier run's end is still there after this run's NUL
stale = b"\n== KERNEL LOG ==\nAN EARLIER RUN: Darwin Kernel Version 0.0.0 - must not be read\n== END OF LOG ==\n"
open(sys.argv[2], "wb").write(hdr + text + b"\0" + stale)
PY
}

# ---------------------------------------------------------------- one scenario
run_scenario() {	# run_scenario NAME KIND EXPECT_EXIT
	local name=$1 kind=$2 want=$3
	local dir=$SCRATCH/$name stubs=$SCRATCH/$name/stubs state=$SCRATCH/$name/state run=$SCRATCH/$name/run
	local rc verdict ok=1 kv info got
	local kit=${P4_KIT:-${ICELAND_ROOT}/build/runs/p4-prep/kit}
	case "$name" in
	esplog*) kit=$ESPLOG_KIT ;;
	i2b|psciwait) kit=$I2B_KIT ;;
	ipanic*) kit=$IPANIC_KIT ;;
	esac

	head2 "scenario: $name"
	mkdir -p "$dir" "$state" "$run"
	: > "$dir/stub-calls.log"; : > "$dir/unexpected.txt"
	echo fedora0 > "$state/phase"
	make_stubs "$stubs"

	case "$name" in
	happy|reboot255|espchange) make_console happy "$HAPPY_LOG" "$dir/console.txt" || return 1 ;;
	panic)  make_console panic "$PANIC_LOG" "$dir/console.txt" || return 1 ;;
	p43)    make_console p43 "$P43_LOG" "$dir/console.txt" || return 1 ;;
	esplog|esplogother)
		make_console esplog "$HAPPY_LOG" "$dir/console.txt" || return 1
		make_console esplog "$HAPPY_LOG" "$dir/xnulog.txt" > /dev/null || return 1 ;;
	esplogfeed|esplognone)
		make_console esplog-loaderonly "$HAPPY_LOG" "$dir/console.txt" || return 1
		make_console esplog "$HAPPY_LOG" "$dir/xnulog.txt" > /dev/null || return 1 ;;
	esplognoret)
		make_console esplog-prejump "$HAPPY_LOG" "$dir/xnulog.txt" > /dev/null || return 1 ;;
	i2b)	make_console i2b "$I2B_LOG" "$dir/console.txt" || return 1
		cp "$I2B_XNULOG" "$dir/xnulog.bin" || return 1 ;;
	ipanic|ipaniclate|psciwait)
		cp "$IPANIC_XNULOG" "$dir/xnulog.bin" || return 1 ;;
	ipanicuboot)
		make_console happy "$HAPPY_LOG" "$dir/console.txt" || return 1
		cp "$IPANIC_XNULOG" "$dir/xnulog.bin" || return 1 ;;
	esac
	if [ -f "$dir/xnulog.txt" ]; then make_xnulog "$dir/xnulog.txt" "$dir/xnulog.bin" || return 1; fi

	# what the stubs should do
	export STUB_STATE=$state STUB_CALLS=$dir/stub-calls.log STUB_UNEXPECTED=$dir/unexpected.txt
	export STUB_CONSOLE=$dir/console.txt STUB_SCENARIO=$name
	export STUB_RETURN_AFTER=0 STUB_SSH_AFTER_CONTINUE=0
	export STUB_ABL_VERSION="canoe-1.0-20260901-canoe ABL"
	export STUB_BOOTB_SHA=$UBOOT_V7_SHA
	export STUB_REBOOT_RC=0 STUB_SSH_DOWN_AFTER_BASELINE=0
	export STUB_ESP_CHANGE=none STUB_XNULOG=
	[ -f "$dir/xnulog.bin" ] && STUB_XNULOG=$dir/xnulog.bin
	case "$name" in
	esplog|esplogfeed|espchange) STUB_RETURN_AFTER=2; STUB_ESP_CHANGE=xnulog ;;
	esplogother) STUB_RETURN_AFTER=2; STUB_ESP_CHANGE=other ;;
	esplognone)  STUB_RETURN_AFTER=2; STUB_ESP_CHANGE=none ;;
	esplognoret) STUB_RETURN_AFTER=0; STUB_SSH_AFTER_CONTINUE=3; STUB_ESP_CHANGE=xnulog ;;
	i2b)         STUB_RETURN_AFTER=2; STUB_ESP_CHANGE=xnulog ;;
	# (time scale 0.02: the panic-reset limit, 180 + 10 + 120 s, is 6 s; the U-Boot wait 5 s, its +20+120 s 3 s more)
	ipanic)      STUB_RETURN_AFTER=0; STUB_SSH_AFTER_CONTINUE=2; STUB_ESP_CHANGE=xnulog ;;
	ipanicuboot) STUB_RETURN_AFTER=2; STUB_ESP_CHANGE=xnulog ;;
	ipaniclate)  STUB_RETURN_AFTER=0; STUB_SSH_AFTER_CONTINUE=11; STUB_ESP_CHANGE=xnulog ;;
	psciwait)    STUB_RETURN_AFTER=0; STUB_SSH_AFTER_CONTINUE=7; STUB_ESP_CHANGE=xnulog ;;
	esac
	export STUB_PON_LINE=
	case "$name" in ipanic*|psciwait)
		STUB_PON_LINE=$(grep -m1 'PON log' "$IPANIC_DMESG" 2>/dev/null)
		STUB_PON_LINE=${STUB_PON_LINE:-[    6.513833] iceland-charging-detect: PMIC PON log: normal the last power-on was triggered by HARD_RESET(0x0085)} ;;
	esac
	case "$name" in
	happy)  STUB_RETURN_AFTER=2 ;;
	noreturn) STUB_RETURN_AFTER=0; STUB_SSH_AFTER_CONTINUE=3 ;;
	ubootabl) STUB_ABL_VERSION=x-u-boot-2026.10 ;;
	panic)  STUB_RETURN_AFTER=2 ;;
	reboot255) STUB_RETURN_AFTER=2; STUB_REBOOT_RC=255 ;;
	rebootfail) STUB_REBOOT_RC=1 ;;
	sshdown) STUB_SSH_DOWN_AFTER_BASELINE=1 ;;
	p43)    STUB_RETURN_AFTER=2 ;;
	esac
	export STUB_RETURN_AFTER STUB_SSH_AFTER_CONTINUE STUB_ABL_VERSION STUB_REBOOT_RC STUB_SSH_DOWN_AFTER_BASELINE
	export STUB_ESP_CHANGE STUB_XNULOG

	PATH=$stubs:$PATH P4_KIT=$kit P4_TIME_SCALE=$SCALE P4_POLL=$POLL \
		bash "$RUNNER" --dry-run "$stubs" --name "$TEST_NAME" --run-dir "$run" \
		> "$dir/p4-run.out" 2>&1
	rc=$?
	mkdir -p "$dir/run"; [ -d "$run" ] || bad "$name: p4-run.sh made no run folder"

	# every stub call accounted for
	if [ -s "$dir/unexpected.txt" ]; then
		bad "$name: a stub saw an unexpected command:"; sed 's/^/     /' "$dir/unexpected.txt"; ok=0
	fi
	if [ ! -s "$dir/stub-calls.log" ]; then bad "$name: no stub was called at all"; ok=0; fi

	# the exit code
	if [ "$rc" != "$want" ]; then bad "$name: exit $rc, expected $want"; ok=0; fi

	# the verdict and the checks that matter for this scenario
	verdict=$(sed -n 's/^OVERALL: \([A-Z]*\).*/\1/p' "$run/summary.txt" 2>/dev/null | head -1)
	# wherever the reboot was sent, the ssh call just before it is p4-run.sh's own `ssh tablet true`
	if grep -q 'systemctl reboot' "$dir/stub-calls.log"; then
		grep '^ssh ' "$dir/stub-calls.log" | grep -B1 'systemctl reboot' | head -1 | grep -q ' tablet true$' ||
			{ bad "$name: the reboot was not preceded by ssh tablet true"; ok=0; }
		grep -q 'ssh tablet true: exit 0' "$dir/p4-run.out" ||
			{ bad "$name: no 'ssh tablet true: exit 0' line before the reboot"; ok=0; }
	fi
	[ -f "$run/$TEST_NAME.log" ] || { bad "$name: no run log $run/$TEST_NAME.log"; ok=0; }
	# the manifest's hashes are the kit's: the kernel and the loader lines of p4-kit.info, the pack and the image
	for kv in kernel_sha256:kernel loader_sha256:loader; do
		info=$(sed -n "s/^${kv#*:}: \([0-9a-f]\{64\}\).*/\1/p" "$run/p4-kit.info" 2>/dev/null | head -1)
		got=$(sed -n "s/^${kv%%:*}=//p" "$run/manifest.env" 2>/dev/null | head -1)
		if [ -z "$got" ] || [ "$got" != "$info" ]; then bad "$name: manifest ${kv%%:*} '${got}', p4-kit.info '${info}'"; ok=0; fi
	done
	for kv in payload_sha256:p4-macos-pack.bin image_sha256:p4-u-boot-once.img; do
		info=$(sed -n "s/^\([0-9a-f]\{64\}\)  ${kv#*:}$/\1/p" "$run/SHA256SUMS" 2>/dev/null | head -1)
		got=$(sed -n "s/^${kv%%:*}=//p" "$run/manifest.env" 2>/dev/null | head -1)
		if [ -z "$got" ] || [ "$got" != "$info" ]; then bad "$name: manifest ${kv%%:*} '${got}', SHA256SUMS '${info}'"; ok=0; fi
	done
	case "$name" in
	reboot255)
		[ "$verdict" = PASS ] || { bad "$name: verdict '${verdict:-<none>}', expected PASS"; ok=0; }
		grep -q 'reboot command: ssh exit 255 (the reboot dropped the session' "$dir/p4-run.out" ||
			{ bad "$name: the 255 was not logged as the dropped session"; ok=0; }
		grep -q '^reboot_ssh_exit=255' "$run/manifest.env" || { bad "$name: manifest has no reboot_ssh_exit=255"; ok=0; }
		grep -q 'STOP' "$dir/p4-run.out" && { bad "$name: stopped on the 255"; ok=0; }
		grep -q '^fastboot boot ' "$dir/stub-calls.log" || { bad "$name: fastboot boot was never called"; ok=0; }
		grep -q '^fastboot oem console' "$dir/stub-calls.log" || { bad "$name: no console was read"; ok=0; }
		;;
	rebootfail)
		grep -q 'the ssh reboot command failed (exit 1) after ssh tablet true had worked' "$dir/p4-run.out" ||
			{ bad "$name: no stop for exit 1"; ok=0; }
		grep -q '^reboot_ssh_exit=1$' "$run/manifest.env" || { bad "$name: manifest has no reboot_ssh_exit=1"; ok=0; }
		grep -q '^fastboot ' "$dir/stub-calls.log" && { bad "$name: fastboot was used after the failed reboot"; ok=0; }
		;;
	sshdown)
		grep -q 'ssh tablet true failed (exit 255): Fedora is not reachable on SSH, no reboot was sent' "$dir/p4-run.out" ||
			{ bad "$name: no stop on the failed ssh tablet true"; ok=0; }
		grep -q 'systemctl reboot' "$dir/stub-calls.log" && { bad "$name: the reboot WAS sent"; ok=0; }
		grep -q '^fastboot ' "$dir/stub-calls.log" && { bad "$name: fastboot was used"; ok=0; }
		;;
	happy)
		[ "$verdict" = PASS ] || { bad "$name: verdict '${verdict:-<none>}', expected PASS"; ok=0; }
		grep -q 'reboot command: ssh exit 0' "$dir/p4-run.out" || { bad "$name: the reboot's exit 0 was not logged"; ok=0; }
		grep -q "loader: the pack's own, .*matches p4-kit.info" "$dir/p4-run.out" ||
			{ bad "$name: the loader was not taken from the pack"; ok=0; }
		grep -q 'is ABL.s fastboot (not U-Boot): OK' "$dir/p4-run.out" || { bad "$name: no ABL check"; ok=0; }
		grep -q 'NO RETURN: hold the power key' "$dir/p4-run.out" && { bad "$name: said NO RETURN on the happy path"; ok=0; }
		for c in "fastboot boot" "fastboot stage" "fastboot continue" "oem console" "fastboot reboot"; do
			grep -q "^fastboot .*${c#fastboot }" "$dir/stub-calls.log" || true
		done
		grep -q '^fastboot boot ' "$dir/stub-calls.log" || { bad "$name: fastboot boot was never called"; ok=0; }
		grep -q '^fastboot stage ' "$dir/stub-calls.log" || { bad "$name: fastboot stage was never called"; ok=0; }
		grep -q '^fastboot oem console' "$dir/stub-calls.log" || { bad "$name: no console was read"; ok=0; }
		grep -q '^fastboot reboot' "$dir/stub-calls.log" || { bad "$name: no reboot back to Fedora"; ok=0; }
		grep -q "^root wait  *PASS  *'Waiting on <dict" "$run/summary.txt" ||
			{ bad "$name: the root wait did not pass on its real line (Waiting on <dict ...IOMedia...>)"; ok=0; }
		;;
	p43)
		# the tablet's own console (fastboot's 59-byte chunks): every row of the run sheet passes
		[ "$verdict" = PASS ] || { bad "$name: verdict '${verdict:-<none>}', expected PASS"; ok=0; }
		if grep -E '^[A-Za-z_"(].{30} (FAIL|INCOMPLETE) ' "$run/summary.txt"; then bad "$name: a FAIL or INCOMPLETE row (above)"; ok=0; fi
		for r in 'CurrentEL' 'display 3392 x 2400' 'platform iceland' 'dram line' 'outside' 'phys window' 'Darwin version line' \
		    'GenericARMPE "K114cAP"' 'root wait' 'kernel returned (with log)' 'loader_return_after expired' 'panic' \
		    'ESP diff (before/after)'; do
			grep -qF "$(printf '%-31s %-11s' "$r" PASS)" "$run/summary.txt" || { bad "$name: row '$r' did not PASS"; ok=0; }
		done
		grep -qF "$(printf '%-31s %-11s %s' 'dram line' PASS 'base 81960000 size a7e6a0000 (41.98 GiB, 40/40 descriptors)')" \
			"$run/summary.txt" || { bad "$name: the wrapped dram line was not joined"; ok=0; }
		grep -q "^root wait  *PASS  *'Waiting on <dict ...IOMedia... UUID 84581E99-85BE-4957-AC53-2947E887B3E4>'" \
			"$run/summary.txt" || { bad "$name: the root wait is not the real IOFindBSDRoot line"; ok=0; }
		grep -qF -- '--- loader_return_after expired ---' <(grep -v '^[[:space:]]*$' "$run/console-kernel.txt" | tail -1) ||
			{ bad "$name: the kernel log's last line is not the timer's"; ok=0; }
		# the verdict alone, again, on that run folder: the same verdict, the folder left as it was
		local before after vrc
		before=$(cd "$run" && find . -type f -exec sha256sum {} + | sort | sha256sum)
		bash "$RUNNER" --verdict "$run" --run-dir "$dir/verdict" > "$dir/verdict.out" 2>&1
		vrc=$?
		after=$(cd "$run" && find . -type f -exec sha256sum {} + | sort | sha256sum)
		[ "$vrc" = 0 ] || { bad "$name: --verdict exit $vrc, expected 0"; ok=0; }
		[ "$before" = "$after" ] || { bad "$name: --verdict changed the run folder"; ok=0; }
		diff <(sed -n '/^CurrentEL/,$p' "$run/summary.txt") <(sed -n '/^CurrentEL/,$p' "$dir/verdict/summary.txt") > /dev/null ||
			{ bad "$name: --verdict's rows differ from the run's"; ok=0; }
		;;
	esplog|esplogother|esplogfeed|esplognone|esplognoret)
		# the esplog kit: the pack's line says esplog=1, and p4-run.sh saw it there
		grep -q "esplog=1 in the pack's line" "$dir/p4-run.out" || { bad "$name: esplog=1 in the pack was not seen"; ok=0; }
		grep -q '^esplog=1$' "$run/manifest.env" || { bad "$name: manifest has no esplog=1"; ok=0; }
		case "$name" in
		esplog)	# xnulog.bin alone changed: PASS, and the loader's read-back line passes its row
			[ "$verdict" = PASS ] || { bad "$name: verdict '${verdict:-<none>}', expected PASS"; ok=0; }
			grep -q '^ESP diff (before/after)  *PASS  *only EFI/iceland-xnu/xnulog.bin changed' "$run/summary.txt" ||
				{ bad "$name: the ESP diff did not pass on xnulog.bin alone"; ok=0; }
			grep -q '^ESP log (xnulog.bin)  *PASS  *esp log: 6 blocks written into xnulog.bin, first block read back the same' \
				"$run/summary.txt" || { bad "$name: no PASS on the loader's read-back line"; ok=0; }
			grep -q "AN EARLIER RUN" "$run/xnulog-run.txt" && { bad "$name: the stale part after the NUL was read"; ok=0; } ;;
		esplogother)	# xnulog.bin and another file changed: FAIL, naming the other
			[ "$verdict" = FAIL ] || { bad "$name: verdict '${verdict:-<none>}', expected FAIL"; ok=0; }
			grep -q '^ESP diff (before/after)  *FAIL  *changed besides xnulog.bin: ./EFI/BOOT/BOOTAA64.EFI' "$run/summary.txt" ||
				{ bad "$name: the ESP diff did not fail on the other file"; ok=0; } ;;
		esplogfeed)	# the console has the loader's lines only: the kernel's rows come from this run's xnulog.bin
			[ "$verdict" = PASS ] || { bad "$name: verdict '${verdict:-<none>}', expected PASS"; ok=0; }
			grep -q '^Darwin Kernel Version' "$dir/console.txt" && { bad "$name: the fixture still has kernel text"; ok=0; }
			grep -q 'the kernel log (from xnulog.bin)' "$run/summary.txt" || { bad "$name: the kernel log was not read from the file"; ok=0; }
			for r in 'Darwin version line' 'GenericARMPE "K114cAP"' 'root wait' 'loader_return_after expired'; do
				grep -qF "$(printf '%-31s %-11s' "$r" PASS)" "$run/summary.txt" || { bad "$name: row '$r' did not PASS from the file"; ok=0; }
			done ;;
		esplognone)	# the file did not change: it is an earlier run's and must not be read; FAIL
			[ "$verdict" = FAIL ] || { bad "$name: verdict '${verdict:-<none>}', expected FAIL"; ok=0; }
			grep -q '^ESP diff (before/after)  *FAIL  *esplog=1, but xnulog.bin did not change' "$run/summary.txt" ||
				{ bad "$name: the ESP diff did not fail on an unchanged xnulog.bin"; ok=0; }
			grep -q "this run's xnulog.bin" "$run/summary.txt" && { bad "$name: an unchanged xnulog.bin was read as this run's"; ok=0; }
			grep -qF "$(printf '%-31s %-11s' 'Darwin version line' FAIL)" "$run/summary.txt" ||
				{ bad "$name: the kernel rows did not fail without a kernel log"; ok=0; } ;;
		esplognoret)	# no return: INCOMPLETE, with the loader's own log from the file, up to the jump
			[ "$verdict" = INCOMPLETE ] || { bad "$name: verdict '${verdict:-<none>}', expected INCOMPLETE"; ok=0; }
			grep -q '^ESP log (xnulog.bin)  *INCOMPLETE  *this run.s file: .* no kernel log; its last line: jumping to ' "$run/summary.txt" ||
				{ bad "$name: no INCOMPLETE ESP log row ending at the jump"; ok=0; }
			grep -q '^  | jumping to ' "$run/summary.txt" || { bad "$name: the loader's lines from the file were not shown"; ok=0; }
			grep -q '^ESP diff (before/after)  *PASS' "$run/summary.txt" || { bad "$name: the ESP diff did not pass"; ok=0; } ;;
		esac
		;;
	i2b)	# the tablet's i2b console: the timer's marker, then the kept lines the return appends: PASS
		[ "$verdict" = PASS ] || { bad "$name: verdict '${verdict:-<none>}', expected PASS"; ok=0; }
		grep -q '^loader_return_after expired  *PASS  *the timer.s marker (kernel log line [0-9]*), then [0-9]* lines the return appends (--- kept lines' \
			"$run/summary.txt" || { bad "$name: the timer's marker with the kept lines after it did not pass"; ok=0; }
		grep -q '^ESP diff (before/after)  *PASS' "$run/summary.txt" || { bad "$name: the ESP diff did not pass"; ok=0; }
		grep -q 'waiting for the kernel.s panic reset' "$dir/p4-run.out" && { bad "$name: waited for a panic reset after a return"; ok=0; }
		;;
	ipanic|ipanicuboot|ipaniclate)
		grep -q '^expect_panic_reset=1$' "$run/manifest.env" || { bad "$name: manifest has no expect_panic_reset=1"; ok=0; }
		grep -q 'expected: panic + PSCI reset' "$dir/p4-run.out" || { bad "$name: the expected panic + reset was not announced"; ok=0; }
		case "$name" in
		ipanic)	# no U-Boot, Fedora by itself in time, the PON reason, xnulog.bin alone, its last line the jump: PASS
			[ "$verdict" = PASS ] || { bad "$name: verdict '${verdict:-<none>}', expected PASS"; ok=0; }
			grep -q 'NO RETURN: hold the power key\|N O   R E T U R N\|hold the power key ~15 s' "$dir/p4-run.out" &&
				{ bad "$name: asked for a power hold"; ok=0; }
			for r in 'panic + PSCI reset' 'reset reason (PON log)' 'ESP diff (before/after)' 'ESP log ends at the jump'; do
				grep -qF "$(printf '%-31s %-11s' "$r" PASS)" "$run/summary.txt" || { bad "$name: row '$r' did not PASS"; ok=0; }
			done
			grep -q 'the last power-on was triggered by HARD_RESET' "$run/summary.txt" || { bad "$name: the PON reason is not shown"; ok=0; }
			grep -q "this run's file ends at 'jumping to " "$run/summary.txt" || { bad "$name: the file's last line is not the jump"; ok=0; }
			grep -q '^panic_reset=yes' "$run/manifest.env" || { bad "$name: manifest panic_reset is not yes"; ok=0; } ;;
		ipanicuboot)	# U-Boot came back: no panic: FAIL
			[ "$verdict" = FAIL ] || { bad "$name: verdict '${verdict:-<none>}', expected FAIL"; ok=0; }
			grep -q "^panic + PSCI reset  *FAIL  *U-Boot's fastboot came back" "$run/summary.txt" ||
				{ bad "$name: no FAIL for U-Boot coming back"; ok=0; }
			grep -q '^fastboot oem console' "$dir/stub-calls.log" || { bad "$name: the console of the return was not read"; ok=0; } ;;
		ipaniclate)	# Fedora only after the limit (a power hold): FAIL, and the power hold was asked for
			[ "$verdict" = FAIL ] || { bad "$name: verdict '${verdict:-<none>}', expected FAIL"; ok=0; }
			grep -q '^panic + PSCI reset  *FAIL  *Fedora on SSH only [0-9]* s after fastboot continue' "$run/summary.txt" ||
				{ bad "$name: no FAIL for Fedora coming too late"; ok=0; }
			grep -q 'NO RETURN: hold the power key' "$dir/p4-run.out" || { bad "$name: the power hold was not asked for in the end"; ok=0; } ;;
		esac
		;;
	psciwait)	# psci-panic-reset=20, no return_panic: no U-Boot; the script waits for the kernel's reset before a power hold
		[ "$verdict" = INCOMPLETE ] || { bad "$name: verdict '${verdict:-<none>}', expected INCOMPLETE"; ok=0; }
		grep -q "waiting for the kernel's panic reset (20 s) before asking for a power hold" "$dir/p4-run.out" ||
			{ bad "$name: no wait for the kernel's panic reset"; ok=0; }
		grep -q 'NO RETURN: hold the power key\|N O   R E T U R N' "$dir/p4-run.out" && { bad "$name: asked for a power hold although Fedora came back"; ok=0; }
		grep -q "^power_hold=no (the kernel's panic reset brought Fedora back)" "$run/manifest.env" ||
			{ bad "$name: manifest power_hold is not the kernel's reset"; ok=0; }
		;;
	espchange)	# a kit without esplog: any ESP change fails, xnulog.bin's too
		[ "$verdict" = FAIL ] || { bad "$name: verdict '${verdict:-<none>}', expected FAIL"; ok=0; }
		grep -q '^esplog=0$' "$run/manifest.env" || { bad "$name: manifest has no esplog=0"; ok=0; }
		grep -q '^ESP diff (before/after)  *FAIL  *[0-9]* line(s) changed' "$run/summary.txt" ||
			{ bad "$name: the ESP diff did not fail"; ok=0; }
		;;
	noreturn)
		[ "$verdict" = INCOMPLETE ] || { bad "$name: verdict '${verdict:-<none>}', expected INCOMPLETE"; ok=0; }
		grep -q 'NO RETURN: hold the power key ~15 s until the screen goes dark' "$dir/p4-run.out" ||
			{ bad "$name: the NO RETURN instruction is missing"; ok=0; }
		grep -q '^fastboot oem console' "$dir/stub-calls.log" && { bad "$name: read a console with no return"; ok=0; }
		grep -q 'capture.sh after' "$dir/p4-run.out" || { bad "$name: no after capture after the power hold"; ok=0; }
		;;
	ubootabl)
		[ "$rc" = 1 ] || { bad "$name: exit $rc, expected a stop (1)"; ok=0; }
		grep -qi 'version-bootloader says U-Boot' "$dir/p4-run.out" || { bad "$name: no refusal"; ok=0; }
		grep -q '^fastboot boot ' "$dir/stub-calls.log" && { bad "$name: fastboot boot WAS called after the refusal"; ok=0; }
		grep -q '^fastboot stage ' "$dir/stub-calls.log" && { bad "$name: fastboot stage WAS called after the refusal"; ok=0; }
		;;
	panic)
		[ "$verdict" = FAIL ] || { bad "$name: verdict '${verdict:-<none>}', expected FAIL"; ok=0; }
		grep -q 'panic(cpu 0 caller' "$run/summary.txt" || { bad "$name: the panic was not printed"; ok=0; }
		grep -q 'PE_init: no room for the boot progress (display 0x0)' "$run/summary.txt" ||
			{ bad "$name: the 0x0 GOP line was not flagged"; ok=0; }
		;;
	esac

	# the record is in place
	[ -f "$run/manifest.json" ] || { bad "$name: no manifest.json"; ok=0; }
	python3 -c 'import json,sys; json.load(open(sys.argv[1]))' "$run/manifest.json" 2>/dev/null ||
		{ bad "$name: manifest.json is not valid JSON"; ok=0; }
	[ -f "$run/summary.txt" ] || { bad "$name: no summary.txt"; ok=0; }

	# the stub directory goes away, its call log stays (and a kernel extracted from the pack, 143 MB, goes too)
	rm -rf "$stubs"
	[ -d "$stubs" ] && { bad "$name: the stub directory was not deleted"; ok=0; }
	rm -f "$run/kernel-from-pack.macho"

	printf '  exit %s, verdict %s, stub calls %s, unexpected %s\n' "$rc" "${verdict:-<none>}" \
		"$(wc -l < "$dir/stub-calls.log")" "$(wc -l < "$dir/unexpected.txt")"
	[ "$ok" = 1 ] && RESULTS="$RESULTS$name ok
" || RESULTS="$RESULTS$name FAILED
"
	return 0
}

# ---------------------------------------------------------------- the guard: no real ssh or fastboot in test mode
guard_test() {
	local dir=$SCRATCH/guard stubs=$SCRATCH/guard/stubs rc
	head2 "scenario: guard (the stub dir has no ssh: p4-run.sh must refuse)"
	mkdir -p "$dir" "$dir/state" "$dir/run"
	: > "$dir/stub-calls.log"; : > "$dir/unexpected.txt"
	echo fedora0 > "$dir/state/phase"
	make_stubs "$stubs"
	rm -f "$stubs/ssh"                       # now `command -v ssh` is the real /usr/bin/ssh
	export STUB_STATE=$dir/state STUB_CALLS=$dir/stub-calls.log STUB_UNEXPECTED=$dir/unexpected.txt
	export STUB_CONSOLE=$dir/console.txt

	say "  real binaries before the run: ssh -> $(command -v ssh), fastboot -> $(command -v fastboot)"
	PATH=$stubs:$PATH P4_TIME_SCALE=$SCALE P4_POLL=$POLL \
		bash "$RUNNER" --dry-run "$stubs" --run-dir "$dir/run" > "$dir/p4-run.out" 2>&1
	rc=$?
	say "  after PATH=$stubs:...: ssh -> $(PATH=$stubs:$PATH command -v ssh), fastboot -> $(PATH=$stubs:$PATH command -v fastboot)"
	grep -q "resolves to" "$dir/p4-run.out" && grep -q "/usr/bin/ssh" "$dir/p4-run.out" ||
		{ bad "guard: p4-run.sh did not refuse on the real ssh"; }
	grep -q "'ssh' resolves to" "$dir/p4-run.out" || bad "guard: the refusal does not name ssh"
	[ "$rc" = 1 ] || bad "guard: exit $rc, expected 1"
	[ -s "$dir/stub-calls.log" ] && bad "guard: a stub was called although the script refused"
	rm -rf "$stubs"
	RESULTS="$RESULTS$([ -s "$dir/stub-calls.log" ] ||
		grep -q "'ssh' resolves to '/usr/bin/ssh'" "$dir/p4-run.out" && echo "guard ok" || echo "guard FAILED")
"
	return 0
}

# ---------------------------------------------------------------- --name files the run (no --run-dir)
name_test() {
	local dir=$SCRATCH/name rc ok=1 f n
	head2 "scenario: name (--name t3a, no --run-dir: runs/t3a/<timestamp>-dryrun/t3a.log; P4_RUNS_ROOT overrides)"
	mkdir -p "$dir"
	: > "$dir/stub-calls.log"; : > "$dir/unexpected.txt"
	make_console happy "$HAPPY_LOG" "$dir/console.txt" >/dev/null || { bad "name: no console fixture"; return 0; }
	export STUB_CALLS=$dir/stub-calls.log STUB_UNEXPECTED=$dir/unexpected.txt STUB_CONSOLE=$dir/console.txt
	export STUB_SCENARIO=name STUB_RETURN_AFTER=2 STUB_SSH_AFTER_CONTINUE=0 STUB_ABL_VERSION="canoe-1.0-20260901-canoe ABL"
	export STUB_BOOTB_SHA=$UBOOT_V7_SHA STUB_REBOOT_RC=0 STUB_SSH_DOWN_AFTER_BASELINE=0

	# 1. the default: P4_RUNS_BASE stands in for ${ICELAND_ROOT}/build/runs, P4_RUNS_ROOT is not set
	mkdir -p "$dir/state1"; echo fedora0 > "$dir/state1/phase"; export STUB_STATE=$dir/state1
	make_stubs "$dir/stubs"
	env -u P4_RUNS_ROOT PATH="$dir/stubs:$PATH" P4_TIME_SCALE=$SCALE P4_POLL=$POLL P4_RUNS_BASE="$dir/runs" \
		bash "$RUNNER" --dry-run "$dir/stubs" --name t3a > "$dir/p4-run.out" 2>&1
	rc=$?
	rm -rf "$dir/stubs"
	n=$(ls -1d "$dir"/runs/t3a/*-dryrun 2>/dev/null | wc -l)
	f=$(ls -1d "$dir"/runs/t3a/*-dryrun 2>/dev/null | head -1)
	[ "$rc" = 0 ] || { bad "name: exit $rc, expected 0"; ok=0; }
	[ "$n" = 1 ] || { bad "name: $n run folders under $dir/runs/t3a/ (expected 1)"; ok=0; }
	[ "$(ls -1A "$dir/runs")" = t3a ] || { bad "name: $dir/runs holds $(ls -1A "$dir/runs" | tr '\n' ' ')(expected t3a only)"; ok=0; }
	[ -s "$f/t3a.log" ] || { bad "name: no $f/t3a.log"; ok=0; }
	[ -e "$f/p4-1.log" ] && { bad "name: $f/p4-1.log was written too"; ok=0; }
	grep -q '^name=t3a$' "$f/manifest.env" 2>/dev/null || { bad "name: manifest name is not t3a"; ok=0; }
	ls -1d "$f"/home/iceland-xnu-logs/*-t3a >/dev/null 2>&1 || { bad "name: capture.sh's folder is not *-t3a"; ok=0; }
	say "  default: exit $rc, run folder ${f#"$dir"/}, log $(cd "$f" 2>/dev/null && ls -1 -- *.log 2>/dev/null | tr '\n' ' ')"

	# 2. P4_RUNS_ROOT still overrides runs/NAME (the name still names the log)
	mkdir -p "$dir/state2"; echo fedora0 > "$dir/state2/phase"; export STUB_STATE=$dir/state2
	make_stubs "$dir/stubs"
	PATH="$dir/stubs:$PATH" P4_TIME_SCALE=$SCALE P4_POLL=$POLL P4_RUNS_BASE="$dir/runs" P4_RUNS_ROOT="$dir/override" \
		bash "$RUNNER" --dry-run "$dir/stubs" --name t3a > "$dir/p4-run-override.out" 2>&1
	rc=$?
	rm -rf "$dir/stubs"
	f=$(ls -1d "$dir"/override/*-dryrun 2>/dev/null | head -1)
	[ "$rc" = 0 ] || { bad "name: override run exit $rc, expected 0"; ok=0; }
	[ -n "$f" ] && [ -s "$f/t3a.log" ] || { bad "name: P4_RUNS_ROOT did not take the run (no $dir/override/*-dryrun/t3a.log)"; ok=0; }
	[ "$(ls -1d "$dir"/runs/t3a/*-dryrun 2>/dev/null | wc -l)" = 1 ] || { bad "name: the override run went under runs/t3a"; ok=0; }
	say "  P4_RUNS_ROOT: exit $rc, run folder ${f#"$dir"/}"

	# 3. a name that is no file name is refused before anything starts
	PATH="$dir/nostubs:$PATH" bash "$RUNNER" --name '../x' --dry-run "$dir/nostubs" > "$dir/p4-run-badname.out" 2>&1
	rc=$?
	[ "$rc" = 2 ] && grep -q 'use letters, digits' "$dir/p4-run-badname.out" || { bad "name: --name ../x was not refused (exit $rc)"; ok=0; }

	if [ -s "$dir/unexpected.txt" ]; then bad "name: a stub saw an unexpected command:"; sed 's/^/     /' "$dir/unexpected.txt"; ok=0; fi
	printf '  stub calls %s, unexpected %s\n' "$(wc -l < "$dir/stub-calls.log")" "$(wc -l < "$dir/unexpected.txt")"
	[ "$ok" = 1 ] && RESULTS="${RESULTS}name ok
" || RESULTS="${RESULTS}name FAILED
"
	return 0
}

# ---------------------------------------------------------------- main
say "p4-run.sh dry runs: $SCRATCH"
KIT_SHOWN=${P4_KIT:-${ICELAND_ROOT}/build/runs/p4-prep/kit}
say "kit: $KIT_SHOWN; --name $TEST_NAME"
[ -f "$RUNNER" ] || { echo "no $RUNNER" >&2; exit 1; }
[ -f "$HAPPY_LOG" ] || say "warning: no $HAPPY_LOG (the happy fixture needs it)"
[ -f "$PANIC_LOG" ] || say "warning: no $PANIC_LOG (the panic fixture needs it)"

want="${*:-happy noreturn ubootabl panic guard reboot255 rebootfail sshdown name p43 esplog esplogother esplogfeed esplognone esplognoret espchange i2b ipanic ipanicuboot ipaniclate psciwait}"
for s in $want; do
	case "$s" in
	happy)    run_scenario happy happy 0 ;;
	noreturn) run_scenario noreturn "" 4 ;;
	ubootabl) run_scenario ubootabl "" 1 ;;
	panic)    run_scenario panic panic 3 ;;
	guard)    guard_test ;;
	reboot255)  run_scenario reboot255 happy 0 ;;
	rebootfail) run_scenario rebootfail "" 1 ;;
	sshdown)  run_scenario sshdown "" 1 ;;
	name)     name_test ;;
	p43)      run_scenario p43 p43 0 ;;
	esplog)      run_scenario esplog esplog 0 ;;
	esplogother) run_scenario esplogother esplog 3 ;;
	esplogfeed)  run_scenario esplogfeed esplog 0 ;;
	esplognone)  run_scenario esplognone esplog 3 ;;
	esplognoret) run_scenario esplognoret esplog 4 ;;
	espchange)   run_scenario espchange happy 3 ;;
	i2b)         run_scenario i2b i2b 0 ;;
	ipanic)      run_scenario ipanic ipanic 0 ;;
	ipanicuboot) run_scenario ipanicuboot ipanic 3 ;;
	ipaniclate)  run_scenario ipaniclate ipanic 3 ;;
	psciwait)    run_scenario psciwait ipanic 4 ;;
	*) echo "unknown scenario: $s" >&2; FAILED=1 ;;
	esac
done

head2 "result"
printf '%s' "$RESULTS" | sed 's/^/  /'
say ""
if [ "$FAILED" = 0 ]; then
	say "HARNESS: PASS — every scenario behaved as scripted, no stub saw an unexpected command."
	exit 0
fi
say "HARNESS: FAIL"
exit 1
