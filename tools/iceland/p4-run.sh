#!/bin/bash
# P4-1 (plan S6): the tablet's first macOS boot, RAM only — the whole run unattended from the PC.
#
#   base/tools/iceland/p4-run.sh [--name NAME] [--dry-run STUBDIR] [--run-dir DIR]
#   base/tools/iceland/p4-run.sh --verdict RUNDIR [--run-dir OUT]
#
# --verdict RUNDIR: the verdict alone, again, from RUNDIR's console.txt, timings.txt and manifest.env (the capture
# folder, for the ESP diff). Nothing runs and nothing is reached; RUNDIR is left as it is: the new summary.txt, with
# its console.clean and console-kernel.txt, goes to OUT (default RUNDIR/verdict-<timestamp>/). Exit: as a run's.
#
# NAME (default p4-1; letters, digits, '.', '_', '-') files the run: runs/NAME/<timestamp>/NAME.log, and capture.sh's
# ~/iceland-xnu-logs/<timestamp>-NAME. P4_RUNS_ROOT=DIR puts the timestamped folder in DIR instead of runs/NAME
# (P4_RUNS_BASE=DIR replaces only the runs/ part); --run-dir names the folder outright. P4_KIT=DIR is the kit
# (default runs/p4-prep/kit): p4-macos-pack.bin, p4-u-boot-once.img, SHA256SUMS, p4-kit.info.
#
# The owner says go once; this does the rest:
#   preflight (PC only)  the kit's sha256sum -c, 20 GB free on /mnt/d, fastboot + usbipd, the run folder and its
#                        manifest.json, capture.sh's read-only audit, the KERNEL that the pack really holds
#   baseline             capture.sh baseline (read only towards the tablet); boot_b must be our v7 or v8z
#   the loop             `ssh tablet true` (Fedora answers), then the reboot to ABL's fastboot over ssh (exit 0 or
#                        255: the reboot drops the session; ABL's fastboot is the real check), refuse U-Boot's
#                        fastboot there, `fastboot boot` the armed image, wait for U-Boot, `fastboot stage` the pack,
#                        `fastboot continue`
#   the wait             up to 270 s for U-Boot's fastboot to come back (loader_return_after=180); on a timeout the
#                        owner holds power ~15 s and this still waits 10 min for SSH and captures 'after' anyway
#   the return           getvar all, `fastboot oem console` -> console.txt, `fastboot reboot`, ssh back,
#                        capture.sh after (the ESP diff must be empty)
#   the verdict          every row of runs/p4-prep/RUN-SHEET-P4-1.md's pass/fail table, parsed from console.txt,
#                        plus the ESP diff: PASS / FAIL / INCOMPLETE per row and overall -> summary.txt. A pack whose
#                        line has esplog=1 (the owner's one allowed write): EFI/iceland-xnu/xnulog.bin, and only it,
#                        must change, and this run's file (capture.sh's xnulog.txt) fills the rows the console lacks
#
# The tablet side is READ ONLY apart from two normal system reboots and the USB transactions. Nothing is written
# to storage: no fastboot flash, no ESP write, no iceland-xnu-test (not even `status`, which drops caches and
# writes /tmp on the tablet). The U-Boot this boots is the kit's RAM image; boot_b is never touched. Every step
# has a timeout, every stop message says where the tablet is and what the owner should do, and no tablet step is
# ever retried.
#
# Owner's duties: cable in; say go; watch the panel; hold the power key only if told.
#
# Exit: 0 PASS, 3 FAIL, 4 INCOMPLETE, 1 stopped before a verdict, 130 interrupted.
#
# --dry-run STUBDIR runs this same script against stub ssh/fastboot/powershell.exe/usbipd in STUBDIR (built by
# base/tools/iceland/p4-run-test.sh). It refuses to start unless `command -v ssh` and `command -v fastboot` both
# resolve inside STUBDIR, so no real ssh or fastboot can be reached.
set -u
LC_ALL=C; export LC_ALL

PROG=$(basename -- "$0")
SELF=$(cd -- "$(dirname -- "$0")" && pwd)
CAP=${P4_CAPTURE_SH:-$SELF/capture.sh}      # overridable so the read-only audit itself can be tested
XNULOG=$SELF/xnulog.py
KIT=${P4_KIT:-${ICELAND_ROOT}/build/runs/p4-prep/kit}
RUNS_BASE=${P4_RUNS_BASE:-${ICELAND_ROOT}/build/runs}
RUNS_ROOT=                                  # runs/NAME, or P4_RUNS_ROOT: set after the arguments (NAME)
REAL_HOME=${HOME:-/root}
KSEARCH=${P4_KSEARCH:-"$REAL_HOME/mainline/build/xnuprelink/out $REAL_HOME/mainline/build/m3"}
PS_WIN=/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe
USBIPD_WIN_EXE="/mnt/c/Program Files/usbipd-win/usbipd.exe"
USBIPD='& "C:\Program Files\usbipd-win\usbipd.exe"'
LOADER=                                     # the pack's own 'loader' entry (U-Boot starts that one): see pick_kernel
PACK=$KIT/p4-macos-pack.bin
IMG=$KIT/p4-u-boot-once.img

NAME=p4-1
ESPLOG=0                                    # 1: the pack's line has esplog=1 (see parse_pack_line)
PANIC_RESET_S=                              # N of psci-panic-reset=N in the pack's line (the kernel's own reset)
EXPECT_PANIC=0                              # 1: return_panic=1 and psci-panic-reset=: a panic + reset is the plan
RET_AFTER=180                               # loader_return_after= in the pack's line
T_CONT=0                                    # when `fastboot continue` went (epoch s)
WHO=
VERDICT_DIR=
TEST_STUBS=
RUN=
KERNEL=
CAPOUT=
ESP_DIFF=
RETURNED=0
LEFTOVER=0

# timeouts (s): every tablet or USB step has one; the waits are the run sheet's numbers
T_SSH_CHECK=30       # ssh tablet true, just before the reboot
T_REBOOT_SSH=60      # the ssh reboot command
T_ABL_WAIT=180       # ABL's fastboot after the reboot
T_GETVAR=60
T_BOOT=120           # fastboot boot (the 594 KB image)
T_UBOOT_WAIT=120     # U-Boot's fastboot after boot
T_STAGE=300          # 304 MB into the fastboot buffer
T_CONTINUE=60
T_LEAVE=60           # the gadget must go away after `continue`
T_RETURN=270         # loader_return_after=180 + 90 s of slack
T_POWERHOLD=600      # no return: the power hold, Fedora, then an 'after' capture anyway
T_CONSOLE=300        # fastboot oem console (the 16 MB record)
T_REBOOT=60
T_SSH_BACK=300       # Fedora back on SSH after `fastboot reboot`
T_AFTER=900          # capture.sh after

SCALE=${P4_TIME_SCALE:-1}
POLL=${P4_POLL:-2}
RUNLOG=/dev/null

WHERE="on the PC (preflight)"
OWNER="nothing: the script stops here and prints why"
SUMMARY_DONE=0

# ---------------------------------------------------------------- arguments
usage() {	# the header comment block of this file
	awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"
}
while [ $# -gt 0 ]; do
	case "$1" in
	--name)    NAME=${2:?--name needs a value}; shift 2 ;;
	--dry-run) TEST_STUBS=${2:?--dry-run needs the stub directory}; shift 2 ;;
	--run-dir) RUN=${2:?--run-dir needs a value}; shift 2 ;;
	--verdict) VERDICT_DIR=${2:?--verdict needs the run folder}; shift 2 ;;
	-h|--help) usage; exit 0 ;;
	*) printf '%s: unknown argument: %s (try --help)\n' "$PROG" "$1" >&2; exit 2 ;;
	esac
done
case "$NAME" in	# NAME is a folder and a file name: runs/NAME/<timestamp>/NAME.log
''|.*|*[!A-Za-z0-9._-]*) printf '%s: --name %s: use letters, digits, ., _ and - only (not first .)\n' "$PROG" "$NAME" >&2; exit 2 ;;
esac
RUNS_ROOT=${P4_RUNS_ROOT:-$RUNS_BASE/$NAME}
if [ -n "$TEST_STUBS" ]; then
	SCALE=${P4_TIME_SCALE:-0.02}
	POLL=${P4_POLL:-0.2}
fi
PS=$PS_WIN
ACD=/mnt/c
[ -n "$TEST_STUBS" ] && { PS=$TEST_STUBS/powershell.exe; ACD=/; }

# ---------------------------------------------------------------- helpers
say()  { printf '%s\n' "$*"; }
log()  { printf '[%s] %s\n' "$(date +%T)" "$*" | tee -a "$RUNLOG"; }
fatal() { printf '%s: %s\n' "$PROG" "$*" >&2; exit 1; }

scaled_int() { awk -v v="$1" -v s="$SCALE" 'BEGIN{ n = int(v*s + 0.5); if (n < 1) n = 1; print n }'; }
scaled_f()   { awk -v v="$1" -v s="$SCALE" 'BEGIN{ r = v*s; if (r < 0.2) r = 0.2; printf "%.1f", r }'; }
to() {	# to SECONDS cmd...: every external step goes through here
	local s=$1; shift
	timeout "$(scaled_f "$s")" "$@"
}
nap() { sleep "$(scaled_f "$1")"; }

mkey() {	# mkey KEY VALUE...: one fact in manifest.env, re-rendered as manifest.json
	local k=$1; shift
	grep -v "^$k=" "$RUN/manifest.env" > "$RUN/manifest.env.new" 2>/dev/null || :
	printf '%s=%s\n' "$k" "$*" >> "$RUN/manifest.env.new"
	mv -f "$RUN/manifest.env.new" "$RUN/manifest.env"
	python3 - "$RUN/manifest.env" "$RUN/manifest.json" <<'PY'
import json, sys
d = {}
for line in open(sys.argv[1]):
    line = line.rstrip("\n")
    if "=" in line:
        k, v = line.split("=", 1)
        d[k] = v
d["run"] = "P4-1 (plan S6): the OnePlus Pad 4's first macOS boot, RAM only"
d["script"] = "base/tools/iceland/p4-run.sh"
d["run_sheet"] = "${ICELAND_ROOT}/build/runs/p4-prep/RUN-SHEET-P4-1.md"
with open(sys.argv[2], "w") as f:
    json.dump(d, f, indent=1, sort_keys=True)
    f.write("\n")
PY
}
stamp() {	# stamp NAME: a timestamp for the record, and the elapsed seconds since T0
	printf '%-24s %s (t+%s s)\n' "$1" "$(date '+%Y-%m-%d %H:%M:%S')" "$(( $(date +%s) - T0 ))" >> "$RUN/timings.txt"
	mkey "t_$1" "$(date -Iseconds)"
	log "step $1 (t+$(( $(date +%s) - T0 )) s)"
}

# ---------------------------------------------------------------- the stop message: where the tablet is, what the owner does
said_stop() {	# said_stop REASON [EXITCODE]
	STOP_REASON=$1
	log ""
	log "================ STOP: $1 ================"
	log "the tablet: $WHERE"
	log "the owner:  $OWNER"
	log "nothing was written to the tablet by this script; the record is $RUN/"
	mkey stop_reason "$1"
	summary > "$RUN/summary.txt" 2>/dev/null
	cat "$RUN/summary.txt" 2>/dev/null
	exit "${2:-1}"
}
trap 'said_stop "interrupted (Ctrl-C): no further tablet step was attempted" 130' INT TERM

# ---------------------------------------------------------------- waiting, with a countdown
wait_for() {	# wait_for LIMIT_S LABEL CHECK...: poll CHECK until it succeeds or the (scaled) limit passes
	local limit=$1 label=$2; shift 2
	local lim start el tick last=-1 left
	lim=$(scaled_int "$limit"); start=$SECONDS
	while :; do
		if "$@"; then
			log "  $label: yes at t+$(( $(date +%s) - T0 )) s"
			return 0
		fi
		el=$(( SECONDS - start ))
		[ "$el" -ge "$lim" ] && return 1
		tick=$(awk -v e="$el" -v s="$SCALE" 'BEGIN{ printf "%d", (e/s)/10 }')
		if [ "$tick" != "$last" ]; then
			last=$tick
			left=$(awk -v e="$el" -v s="$SCALE" -v L="$limit" 'BEGIN{ printf "%d", L - e/s }')
			log "  $label: ${left}s left (of ${limit} s)"
		fi
		sleep "$POLL"
	done
}

# ---------------------------------------------------------------- USB / fastboot plumbing (read-only queries only)
attach() {	# attach a 18d1:d00d fastboot device into WSL, if usbipd has one that is not attached yet
	local b
	b=$(cd "$ACD" && "$PS" -NoProfile -Command "$USBIPD list" 2>/dev/null | tr -d '\r' |
		awk '$2 ~ /^18d1:/ && $0 !~ /Attached/ {print $1; exit}')
	[ -n "$b" ] && (cd "$ACD" && "$PS" -NoProfile -Command "$USBIPD attach --wsl --busid $b" >/dev/null 2>&1)
	return 0
}
fb_present() { to 20 fastboot devices 2>/dev/null | grep -qi fastboot; }
fb_absent()  { ! fb_present; }
fb_uboot()   { to 20 fastboot getvar version-bootloader 2>&1 | grep -qi 'u-boot'; }
abl_ready()  { attach; fb_present; }
uboot_ready(){ attach; fb_present && fb_uboot; }
ssh_ok()     { to 20 ssh -o ConnectTimeout=5 -o BatchMode=yes tablet true 2>/dev/null; }

boot_b_sha() {	# read-only: boot_b's hash, as capture.sh recorded it
	sed -n 's/^boot_b sha256 \([0-9a-f]\{64\}\).*/\1/p' "$CAPOUT/before/boot_b.txt" 2>/dev/null | head -1
}

# ---------------------------------------------------------------- 1. preflight (PC only)
check_test_stubs() {	# no real ssh/fastboot may be reachable in test mode
	local b p
	[ -d "$TEST_STUBS" ] || fatal "--dry-run: no stub directory $TEST_STUBS"
	case "$PATH" in
	"$TEST_STUBS":*) : ;;
	*) fatal "--dry-run: $TEST_STUBS is not the first entry of PATH (PATH=$PATH)" ;;
	esac
	for b in ssh fastboot powershell.exe usbipd; do
		p=$(command -v "$b" 2>/dev/null || :)
		case "$p" in
		"$TEST_STUBS/$b") : ;;
		*) fatal "--dry-run: '$b' resolves to '${p:-<nothing>}', not to the stub $TEST_STUBS/$b: refusing (a real one must stay unreachable)" ;;
		esac
		[ -x "$TEST_STUBS/$b" ] || fatal "--dry-run: $TEST_STUBS/$b is not executable"
	done
	say "test mode: ssh -> $TEST_STUBS/ssh, fastboot -> $TEST_STUBS/fastboot,"
	say "           powershell.exe -> $TEST_STUBS/powershell.exe, usbipd -> $TEST_STUBS/usbipd"
}

preflight() {
	local bad=0 avail="" rc=0 line
	say "== P4-1 preflight (PC only: no tablet access in this part) =="

	[ -n "$TEST_STUBS" ] && check_test_stubs

	# the kit
	if (cd "$KIT" && sha256sum -c SHA256SUMS) > "$RUN/kit-sha256.txt" 2>&1; then
		say "  kit: sha256sum -c SHA256SUMS: all OK ($KIT)"
	else
		say "  kit: sha256sum -c SHA256SUMS FAILED:"; sed 's/^/        /' "$RUN/kit-sha256.txt"; return 1
	fi
	cp -f "$KIT/SHA256SUMS" "$KIT/p4-kit.info" "$RUN/" 2>/dev/null

	# disk
	avail=$(df -Pk /mnt/d 2>/dev/null | awk 'NR==2{print $4}')
	case "$avail" in ''|*[!0-9]*) say "  df: /mnt/d is not there or not readable"; bad=1 ;; esac
	if [ -n "$avail" ] && [ "$avail" -lt 20971520 ]; then
		say "  df: /mnt/d has $(( avail / 1048576 )) GB free: the run needs at least 20 GB"; bad=1
	elif [ -n "$avail" ]; then
		say "  df: /mnt/d has $(( avail / 1048576 )) GB free (at least 20 GB needed)"
	fi
	printf '/mnt/d avail_kb %s\n' "${avail:-?}" > "$RUN/df.txt"

	# the tools
	command -v fastboot >/dev/null || { say "  fastboot: not in PATH"; bad=1; }
	command -v timeout  >/dev/null || { say "  timeout: not in PATH"; bad=1; }
	if [ -n "$TEST_STUBS" ]; then
		say "  usbipd: the stub $PS (no powershell.exe or usbipd.exe of Windows is used)"
	else
		[ -x "$PS" ] || { say "  powershell.exe: not at $PS"; bad=1; }
		[ -f "$USBIPD_WIN_EXE" ] || { say "  usbipd: not at $USBIPD_WIN_EXE"; bad=1; }
		say "  fastboot: $(command -v fastboot 2>/dev/null)"
		say "  powershell: $PS"
		say "  usbipd: $USBIPD_WIN_EXE"
	fi
	[ "$bad" = 1 ] && return 1

	# capture.sh must be strictly read-only towards the tablet: no iceland-xnu-test, no tee, no dd of=, no flash
	{
		grep -nE "(^|[^[:alnum:]_])t[[:space:]]+(['\"]|true)" "$CAP"
		grep -nE "ssh[[:space:]].*tablet" "$CAP" 2>/dev/null
	} | grep -vE '^[0-9]+:[[:space:]]*#' | sort -u > "$RUN/capture-remote-commands.txt"
	printf 'the tablet commands capture.sh runs (%s lines: t ... and ssh ... tablet):\n' \
		"$(wc -l < "$RUN/capture-remote-commands.txt")" | tee -a "$RUN/capture-remote-commands.txt"
	while IFS= read -r line; do
		case "$line" in
		*iceland-xnu-test*|*"| tee"*|*" tee "*|*"dd of="*|*" mkfs"*|*"flash "*|*" wipe"*|*"rm -"*|*"mv -"*)
			say "  capture.sh: NOT read-only: $line"; rc=1 ;;
		esac
	done < "$RUN/capture-remote-commands.txt"
	if [ "$rc" = 1 ]; then
		say "  capture.sh: refusing to run it: it would write on the tablet (see capture-remote-commands.txt)"
		return 1
	fi
	say "  capture.sh: read-only audit OK (no iceland-xnu-test, no tee, no dd of=, no flash)"
	say "  its tablet commands are listed in $RUN/capture-remote-commands.txt"

	# the KERNEL the pack really contains
	pick_kernel || return 1
	return 0
}

pack_kernel_sha()  { sed -n 's/^kernel: \([0-9a-f]\{64\}\).*/\1/p' "$KIT/p4-kit.info" | head -1; }
pack_kernel_size() { sed -n 's/^kernel: [0-9a-f]\{64\}[[:space:]]\+\([0-9]\+\).*/\1/p' "$KIT/p4-kit.info" | head -1; }
kit_loader_sha()   { sed -n 's/^loader: \([0-9a-f]\{64\}\).*/\1/p' "$KIT/p4-kit.info" | head -1; }

pack_entry() {	# pack_entry NAME OUT: one entry of the XNUP container, into the file OUT
	python3 - "$PACK" "$1" "$2" <<'PY' || return 1
import struct, sys
src, want, dst = sys.argv[1], sys.argv[2], sys.argv[3]
d = open(src, "rb").read()
magic, size = struct.unpack_from("<4sI", d, 0)
if magic != b"XNUP" or size > len(d) - 8:
    sys.exit("not an XNUP container (%r, %d)" % (magic, size))
off, end = 8, 8 + size
while off + 24 <= end:
    name = d[off:off + 16].split(b"\0")[0].decode()
    n, _ = struct.unpack_from("<II", d, off + 16)
    if not name or n == 0:
        break
    off += 24
    if name == want:
        open(dst, "wb").write(d[off:off + n])
        print("%s: %s %d bytes -> %s" % (src, want, n, dst))
        sys.exit(0)
    off += (n + 15) & ~15
sys.exit("no %s entry in %s" % (want, src))
PY
}
extract_kernel_from_pack() { pack_entry kernel "$RUN/kernel-from-pack.macho"; }	# fallback for pick_kernel

parse_pack_line() {	# parse_pack_line "LINE": the pack line's words this script acts on (the pack is what boots)
	local line=" $1 " v
	ESPLOG=0; PANIC_RESET_S=; EXPECT_PANIC=0; RET_AFTER=180
	case "$line" in *" esplog=1 "*) ESPLOG=1 ;; esac
	v=$(printf '%s' "$line" | grep -oE ' psci-panic-reset=[0-9]+ ' | head -1 | tr -dc '0-9')
	[ -n "$v" ] && PANIC_RESET_S=$v
	v=$(printf '%s' "$line" | grep -oE ' loader_return_after=[0-9]+ ' | head -1 | tr -dc '0-9')
	[ -n "$v" ] && RET_AFTER=$v
	case "$line" in *" return_panic=1 "*) [ -n "$PANIC_RESET_S" ] && EXPECT_PANIC=1 ;; esac
	return 0
}

pick_kernel() {
	local want_sha want_size want_loader f p n=0 best=""
	want_sha=$(pack_kernel_sha); want_size=$(pack_kernel_size)
	[ -n "$want_sha" ] || { say "  kernel: p4-kit.info has no kernel line"; return 1; }
	say "  kernel: the pack's collection is $want_sha ($want_size B): looking for a file that matches"
	while IFS= read -r f; do
		[ -n "$f" ] || continue
		n=$((n + 1))
		p=$(sha256sum "$f" | cut -d' ' -f1)
		if [ "$p" = "$want_sha" ]; then best=$f; break; fi
	done <<-EOF
	$(find $KSEARCH -name kernel.macho -type f -size "${want_size}c" -printf '%T@ %p\n' 2>/dev/null |
		sort -rn | cut -d' ' -f2-)
	EOF
	if [ -n "$best" ]; then
		KERNEL=$best
		say "  kernel: $KERNEL (hashed $n candidate(s); its sha256 matches the pack)"
		mkey kernel_source "found by sha256 under \$HOME/mainline/build/xnuprelink"
	elif extract_kernel_from_pack >/dev/null; then
		KERNEL=$RUN/kernel-from-pack.macho
		say "  kernel: no file matched; extracted the pack's own collection -> $KERNEL"
		mkey kernel_source "extracted from p4-macos-pack.bin into the run folder"
	else
		say "  kernel: no file with the pack's collection ($want_sha), and extracting it from the pack failed"
		return 1
	fi
	[ "$(sha256sum "$KERNEL" | cut -d' ' -f1)" = "$want_sha" ] ||
		{ say "  kernel: $KERNEL does not hash to $want_sha"; return 1; }
	export KERNEL
	[ -f "$PACK" ]   || { say "  pack: no $PACK"; return 1; }
	# The loader that runs is the pack's own entry (U-Boot's qcom_xnu_unpack copies it to kernel_addr_r), not
	# whatever base/xnuloader/loader-iceland.efi was built last: record that one, and it must be p4-kit.info's.
	want_loader=$(kit_loader_sha)
	[ -n "$want_loader" ] || { say "  loader: p4-kit.info has no loader line"; return 1; }
	pack_entry loader "$RUN/loader-from-pack.efi" >/dev/null ||
		{ say "  loader: the pack has no loader entry"; return 1; }
	LOADER=$RUN/loader-from-pack.efi
	p=$(sha256sum "$LOADER" | cut -d' ' -f1)
	if [ "$p" != "$want_loader" ]; then
		say "  loader: the pack's loader is $p, but p4-kit.info says $want_loader"; return 1
	fi
	say "  loader: the pack's own, $p ($(stat -c %s "$LOADER") B, matches p4-kit.info) -> $LOADER"
	mkey loader_source "the pack's loader entry, extracted into the run folder (matches p4-kit.info)"
	# esplog=1 in the pack's own line (loader.c pack_esplog, hakios-macos ad323f4): the loader also writes the run's log
	# into the ESP's pre-made \EFI\iceland-xnu\xnulog.bin, the one storage write the owner allowed. The ESP diff must
	# then show that file changed and no other one; the verdict reads this run's file for what the console lacks.
	pack_entry cmdline "$RUN/pack-cmdline.txt" >/dev/null || : > "$RUN/pack-cmdline.txt"
	parse_pack_line "$(tr -d '\000' < "$RUN/pack-cmdline.txt")"
	if [ "$ESPLOG" = 1 ]; then
		say "  esplog=1 in the pack's line: the loader writes \\EFI\\iceland-xnu\\xnulog.bin, and only that file may change on the ESP"
	fi
	if [ "$EXPECT_PANIC" = 1 ]; then
		say "  return_panic=1 psci-panic-reset=${PANIC_RESET_S}: expected: a panic at the return (${RET_AFTER} s) and a PSCI reset ${PANIC_RESET_S} s later; U-Boot must not come back, Fedora must, within $((RET_AFTER + PANIC_RESET_S + 120)) s of fastboot continue"
	elif [ -n "$PANIC_RESET_S" ]; then
		say "  psci-panic-reset=${PANIC_RESET_S}: a panic resets the tablet by itself; with no return this waits $((PANIC_RESET_S + 120)) s more before asking for a power hold"
	fi
	mkey esplog "$ESPLOG"
	mkey psci_panic_reset "${PANIC_RESET_S:-none}"
	mkey expect_panic_reset "$EXPECT_PANIC"
	mkey loader_return_after "$RET_AFTER"
	export LOADER PAYLOAD="$PACK"
	mkey kernel "$KERNEL"
	mkey kernel_sha256 "$want_sha"
	mkey kernel_bytes "$(stat -c %s "$KERNEL")"
	mkey loader "$LOADER"
	mkey loader_sha256 "$(sha256sum "$LOADER" | cut -d' ' -f1)"
	mkey payload "$PACK"
	mkey payload_sha256 "$(sha256sum "$PACK" | cut -d' ' -f1)"
	mkey image "$IMG"
	mkey image_sha256 "$(sha256sum "$IMG" | cut -d' ' -f1)"
	return 0
}

# ---------------------------------------------------------------- 2. baseline
baseline() {
	local sha
	WHERE="in Fedora, on SSH (the baseline is read only)"
	OWNER="nothing: the script stops here if the baseline cannot be taken"
	say "== baseline: capture.sh baseline $NAME (read only; it hashes the kit and records the tablet state) =="
	if ! LOADER=$LOADER PAYLOAD=$PACK KERNEL=$KERNEL timeout "$(scaled_f 600)" bash "$CAP" baseline "$NAME" \
		> "$RUN/baseline.log" 2>&1; then
		tail -20 "$RUN/baseline.log" 2>/dev/null | sed 's/^/        /'
		said_stop "capture.sh baseline failed (see baseline.log): the tablet is not on SSH, or Fedora is not running"
	fi
	CAPOUT=$(ls -1dt "$HOME"/iceland-xnu-logs/*-"$NAME" 2>/dev/null | head -1)
	if [ -z "$CAPOUT" ] || [ ! -d "$CAPOUT/before" ]; then
		said_stop "the baseline wrote no capture directory (*-$NAME under ~/iceland-xnu-logs)"
	fi
	CAPOUT=${CAPOUT%/}
	mkey capture_dir "$CAPOUT"
	say "  capture: $CAPOUT"

	sha=$(boot_b_sha)
	mkey boot_b_sha256 "${sha:-unknown}"
	case "$sha" in
	8ef94a08d7eabac35c8bc97173fa818f13c2d1e53ff14375bcf1207c614f68a3)
		say "  boot_b: our U-Boot v7 (8ef94a08...): OK"; mkey boot_b "u-boot v7" ;;
	eacafb5ff86ba3f252f5b75fcc289e52ccf79850c57ac66e9f17878ec03c0765)
		say "  boot_b: our U-Boot v8z (eacafb5f...): OK"; mkey boot_b "u-boot v8z" ;;
	*)
		say "  boot_b: '${sha:-<none>}' is neither v7 (8ef94a08...) nor v8z (eacafb5f...)"
		WHERE="in Fedora, untouched"
		OWNER="nothing to do; tell the orchestrator: boot_b is not our U-Boot v7 or v8z, so P4-1 must not run"
		said_stop "boot_b is not v7 8ef94a08... or v8z eacafb5f..." ;;
	esac
}

# ---------------------------------------------------------------- 3-4. the loop
loop() {
	local vers rc

	say "== the loop 1/6: reboot to ABL's fastboot (a normal reboot; only the PMIC reason byte is set) =="
	# SSH on its own first: the reboot command's exit status cannot tell a dead link from the session the reboot
	# itself drops (ssh's 255 either way), so the link is proven here, before anything is sent.
	WHERE="in Fedora, on SSH (nothing sent yet)"
	OWNER="nothing: the script stops here if Fedora does not answer on SSH"
	to "$T_SSH_CHECK" ssh -o ConnectTimeout=8 -o BatchMode=yes tablet true >> "$RUNLOG" 2>&1
	rc=$?
	case "$rc" in
	0)   log "  ssh tablet true: exit 0 (Fedora answers; the reboot command goes next)"; mkey ssh_check_exit 0 ;;
	124) mkey ssh_check_exit 124
	     said_stop "ssh tablet true did not answer in ${T_SSH_CHECK} s: no reboot was sent" ;;
	*)   mkey ssh_check_exit "$rc"
	     said_stop "ssh tablet true failed (exit $rc): Fedora is not reachable on SSH, no reboot was sent" ;;
	esac
	WHERE="rebooting to ABL's fastboot"
	OWNER="leave it alone; if the screen stays dark for more than 2 minutes, hold the power key ~15 s"
	stamp reboot_to_bootloader
	to "$T_REBOOT_SSH" ssh -o ConnectTimeout=8 -o BatchMode=yes tablet \
		'sudo -n systemctl reboot --reboot-argument=bootloader' >> "$RUNLOG" 2>&1
	rc=$?
	case "$rc" in
	0)   log "  reboot command: ssh exit 0 (it returned before the link went down)"
	     mkey reboot_ssh_exit "0" ;;
	255) log "  reboot command: ssh exit 255 (the reboot dropped the session: normal; ABL's fastboot is the check)"
	     mkey reboot_ssh_exit "255 (the session dropped with the reboot)" ;;
	124) mkey reboot_ssh_exit 124
	     said_stop "the ssh reboot command did not answer in ${T_REBOOT_SSH} s" ;;
	*)   mkey reboot_ssh_exit "$rc"
	     WHERE="most likely still in Fedora: SSH answered a moment ago, and the reboot command itself failed"
	     OWNER="nothing; tell the orchestrator the exit code (sudo -n refused, or systemctl failed: see the run log)"
	     said_stop "the ssh reboot command failed (exit $rc) after ssh tablet true had worked" ;;
	esac

	say "== 2/6: wait for ABL's fastboot (up to ${T_ABL_WAIT} s; usbipd auto-attach of 18d1:d00d) =="
	WHERE="booting; nothing is loaded yet"
	OWNER="leave it alone; if ABL's fastboot never shows, hold the power key ~15 s and tell the orchestrator"
	wait_for "$T_ABL_WAIT" "ABL fastboot" abl_ready ||
		said_stop "no fastboot device after ${T_ABL_WAIT} s: the tablet did not reach ABL's fastboot (the screen shows where it stopped)"
	stamp abl_fastboot
	to "$T_GETVAR" fastboot getvar all > "$RUN/abl-getvar.txt" 2>&1
	vers=$(sed -n 's/.*version-bootloader:[[:space:]]*//p' "$RUN/abl-getvar.txt" | head -1 | tr -d '\r')
	mkey abl_version_bootloader "${vers:-unknown}"
	say "  version-bootloader: ${vers:-<not reported>}  (saved: abl-getvar.txt)"

	if printf '%s' "$vers" | grep -qi 'u-boot' || fb_uboot; then
		WHERE="in U-Boot's fastboot (not ABL's)"
		OWNER="hold the power key ~15 s until the screen goes dark; it then starts Fedora. Tell the orchestrator: ABL came up as U-Boot"
		said_stop "version-bootloader says U-Boot: that is U-Boot's fastboot, not ABL's. Refusing to boot the image"
	fi
	say "  this is ABL's fastboot (not U-Boot): OK"

	say "== 3/6: fastboot boot $(basename "$IMG") (ABL loads U-Boot into RAM; nothing is written) =="
	WHERE="loading U-Boot into RAM"
	OWNER="leave it alone"
	stamp fastboot_boot
	if ! to "$T_BOOT" fastboot boot "$IMG" > "$RUN/fastboot-boot.txt" 2>&1; then
		sed 's/^/        /' "$RUN/fastboot-boot.txt" 2>/dev/null
		said_stop "fastboot boot failed (see fastboot-boot.txt): U-Boot is not running, nothing has started"
	fi
	nap 10

	say "== 4/6: wait for U-Boot's fastboot (up to ${T_UBOOT_WAIT} s) =="
	WHERE="running U-Boot from RAM"
	OWNER="watch the panel: U-Boot's text, then '=== iPadOS test: waiting 2 minutes for the PC'"
	wait_for "$T_UBOOT_WAIT" "U-Boot fastboot" uboot_ready ||
		said_stop "U-Boot's fastboot did not come in ${T_UBOOT_WAIT} s: the panel shows whether U-Boot started"
	stamp uboot_fastboot
	to "$T_GETVAR" fastboot getvar all > "$RUN/uboot-pre-getvar.txt" 2>&1

	say "== 5/6: fastboot stage $(basename "$PACK") (304 MB into the fastboot buffer, RAM) =="
	WHERE="staging the pack into U-Boot's fastboot buffer (RAM)"
	OWNER="leave it alone"
	stamp fastboot_stage
	if ! to "$T_STAGE" fastboot stage "$PACK" > "$RUN/fastboot-stage.txt" 2>&1; then
		tail -5 "$RUN/fastboot-stage.txt" 2>/dev/null | sed 's/^/        /'
		said_stop "fastboot stage failed (see fastboot-stage.txt); U-Boot is still waiting and its 2-minute window will run out"
	fi
	say "  staged: $(grep -a . "$RUN/fastboot-stage.txt" | tail -1)"

	say "== 6/6: fastboot continue: the loader starts =="
	WHERE="running the loader and the macOS kernel (RAM only); the panel is the console"
	OWNER="watch the panel; photograph any panic. Hold the power key only if this script says NO RETURN"
	stamp fastboot_continue
	T_CONT=$(date +%s)
	if ! to "$T_CONTINUE" fastboot continue > "$RUN/fastboot-continue.txt" 2>&1; then
		tail -5 "$RUN/fastboot-continue.txt" 2>/dev/null | sed 's/^/        /'
		said_stop "fastboot continue failed (see fastboot-continue.txt): the payload may not have started"
	fi
	return 0
}

# ---------------------------------------------------------------- 4. the wait for the return
uboot_or_fedora() {	# (expected panic + reset) U-Boot's fastboot back, or Fedora on SSH: which one in WHO
	if uboot_ready; then WHO=uboot; return 0; fi
	if ssh_ok; then WHO=fedora; return 0; fi
	return 1
}

# return_panic=1 and psci-panic-reset=N in the pack's line: the kernel is to panic at its timed return and reset
# itself by PSCI after N s, so U-Boot does not come back and Fedora starts on its own. Within loader_return_after + N +
# 120 s of `fastboot continue` Fedora must answer on SSH; U-Boot's fastboot coming back means there was no panic.
wait_panic_reset() {
	local limit=$((RET_AFTER + PANIC_RESET_S + 120)) rem
	cat <<-EOF
	--- owner: expected: panic + PSCI reset -----------------------------------------
	  the kernel panics on purpose at its return (${RET_AFTER} s, return_panic=1) and resets the tablet by
	  PSCI ${PANIC_RESET_S} s later (psci-panic-reset); then Fedora starts by itself. PHOTOGRAPH THE PANIC.
	  Do not touch the tablet: no power hold unless this script asks for one.
	-----------------------------------------------------------------------------
	EOF
	rem=$(awk -v L="$limit" -v e="$(( $(date +%s) - T_CONT ))" -v s="$SCALE" 'BEGIN{ r = int(L - e/s); if (r < 1) r = 1; print r }')
	say "== expected: panic + PSCI reset: up to ${limit} s from fastboot continue (${rem} s left) for Fedora on SSH; U-Boot's fastboot must NOT come back =="
	WHO=
	if wait_for "$rem" "Fedora on SSH after the panic reset (or U-Boot back: no panic)" uboot_or_fedora; then
		if [ "$WHO" = uboot ]; then
			RETURNED=1
			mkey return "yes (no panic: the kernel came back to the loader)"
			mkey panic_reset "no: U-Boot's fastboot came back"
			stamp uboot_fastboot_back
			say "  U-Boot's fastboot came back: the kernel returned, there was no panic + reset (the verdict will say FAIL)"
			return 0
		fi
		RETURNED=0
		mkey return "no (expected: panic + PSCI reset)"
		mkey panic_reset "yes: U-Boot never came back, Fedora on SSH at t+$(( $(date +%s) - T0 )) s"
		mkey power_hold "no (the kernel's own reset)"
		stamp ssh_after_panic_reset
		WHERE="in Fedora after the kernel's panic reset"
		OWNER="nothing: the script takes the after capture (the new boot's reset reason) and prints the summary"
		after_capture
		return 0
	fi
	RETURNED=0
	mkey return "no (timeout)"
	mkey panic_reset "no: neither U-Boot nor Fedora within ${limit} s of fastboot continue"
	stamp panic_reset_timeout
	no_return_power_hold
}

no_return_power_hold() {	# the NO RETURN message, the power hold, Fedora, the after capture anyway
	say ""
	say "##############################  N O   R E T U R N  ##############################"
	if [ -n "$PANIC_RESET_S" ]; then
		say "# The U-Boot fastboot did not come back, and no panic reset (psci-panic-reset=$PANIC_RESET_S) brought Fedora back."
	else
		say "# The U-Boot fastboot did not come back in ${T_RETURN} s."
	fi
	say "# NO RETURN: hold the power key ~15 s until the screen goes dark; the tablet then starts Fedora."
	say "# Nothing was written. The RAM log goes with the reset: your photos of the panel are the log."
	say "###############################################################################"
	WHERE="hung (the kernel is still running, or the loader did not return); RAM only"
	OWNER="hold the power key ~15 s until the screen goes dark; the tablet then starts Fedora"
	say "== still waiting up to 10 min for SSH (Fedora back), then the after capture anyway =="
	if wait_for "$T_POWERHOLD" "Fedora on SSH" ssh_ok; then
		stamp ssh_after_powerhold
		mkey power_hold "yes (there was no return)"
		WHERE="in Fedora after the power hold"
		OWNER="nothing: the script takes the after capture and prints the summary"
		after_capture
	else
		said_stop "no SSH within 10 min after the NO RETURN: the tablet may be off or still hung. Hold the power key ~15 s (or longer, until the screen goes dark)"
	fi
	return 0
}

wait_return() {
	say "== the run: the loader and the kernel are running (loader_return_after=${RET_AFTER}) =="
	if ! wait_for "$T_LEAVE" "the fastboot gadget left (the run started)" fb_absent; then
		LEFTOVER=1
		log "  WARNING: the fastboot gadget did not leave after continue: the payload may not have started"
		mkey gadget_left "no"
	else
		mkey gadget_left "yes"
	fi
	if [ "$EXPECT_PANIC" = 1 ]; then
		wait_panic_reset
		return 0
	fi
	cat <<-'EOF'
	--- owner: watch the panel now ------------------------------------------------
	  1. the loader's lines: CurrentEL=1, display 3392 x 2400 at fc800000, platform iceland
	  2. the kernel's: Darwin Kernel Version 12377.121.6 ..., GenericARMPE: platform "K114cAP"
	  3. then either the root wait (Waiting on <dict ...IOMedia...>) or a panic:
	     PHOTOGRAPH ANY PANIC.
	EOF
	if [ -n "$PANIC_RESET_S" ]; then
		say "  Do not touch the tablet: a panic resets it by itself (psci-panic-reset=${PANIC_RESET_S}). Hold the power"
		say "  key only if this script prints NO RETURN; it first waits for that reset and Fedora."
	else
		say "  Do not touch the tablet. If this script prints NO RETURN, hold the power key ~15 s"
		say "  until the screen goes dark; the tablet then starts Fedora."
	fi
	say "-----------------------------------------------------------------------------"
	say "== waiting up to ${T_RETURN} s for U-Boot's fastboot to come back (countdown every 10 s) =="
	if wait_for "$T_RETURN" "U-Boot fastboot back" uboot_ready; then
		RETURNED=1
		mkey return "yes"
		stamp uboot_fastboot_back
		return 0
	fi
	RETURNED=0
	mkey return "no (timeout)"
	stamp uboot_fastboot_timeout
	if [ -n "$PANIC_RESET_S" ]; then
		# psci-panic-reset=N: a kernel that panicked resets the tablet by itself N s later; give it that and Fedora
		# its 120 s before anyone holds the power key
		say "== no U-Boot fastboot in ${T_RETURN} s: waiting for the kernel's panic reset (${PANIC_RESET_S} s) before asking for a power hold (up to $((PANIC_RESET_S + 120)) s for Fedora on SSH) =="
		WHERE="perhaps panicked: psci-panic-reset=${PANIC_RESET_S} resets it by itself"
		OWNER="do not touch it yet: this script asks for a power hold if Fedora does not come back"
		if wait_for "$((PANIC_RESET_S + 120))" "Fedora on SSH (the kernel's panic reset)" ssh_ok; then
			stamp ssh_after_panic_reset
			mkey power_hold "no (the kernel's panic reset brought Fedora back)"
			WHERE="in Fedora after the kernel's panic reset"
			OWNER="nothing: the script takes the after capture and prints the summary"
			after_capture
			return 0
		fi
	fi
	no_return_power_hold
}

# ---------------------------------------------------------------- 5. the return
return_path() {
	local rc
	say "== the return: getvar all, the console record, reboot =="
	WHERE="in U-Boot's fastboot after the run"
	OWNER="nothing: the script reads the console and reboots to Fedora"
	to "$T_GETVAR" fastboot getvar all > "$RUN/uboot-getvar.txt" 2>&1
	stamp uboot_getvar
	to "$T_CONSOLE" fastboot oem console > "$RUN/console.txt" 2>&1
	rc=$?
	stamp console
	if [ "$rc" = 0 ]; then
		say "  console: $(wc -c < "$RUN/console.txt") bytes -> console.txt"
	else
		say "  console: fastboot oem console exited $rc (see console.txt)"
	fi
	mkey console_bytes "$(wc -c < "$RUN/console.txt" 2>/dev/null || echo 0)"
	WHERE="rebooting to Fedora"
	OWNER="nothing: Fedora starts by itself"
	to "$T_REBOOT" fastboot reboot >> "$RUNLOG" 2>&1 || :
	stamp fastboot_reboot
	say "== waiting up to ${T_SSH_BACK} s for Fedora on SSH =="
	wait_for "$T_SSH_BACK" "Fedora on SSH" ssh_ok ||
		said_stop "no SSH within ${T_SSH_BACK} s after fastboot reboot: the tablet may be showing a panic, or Fedora is not starting"
	stamp ssh_back
	WHERE="in Fedora"
	OWNER="nothing: the script takes the after capture and prints the summary"
	after_capture
	return 0
}

after_capture() {
	local rc n
	say "== capture.sh after $NAME (read only; the ESP diff must be empty) =="
	if OUT=$CAPOUT timeout "$(scaled_f "$T_AFTER")" bash "$CAP" after > "$RUN/after.log" 2>&1; then
		stamp after
	else
		rc=$?
		stamp after
		say "  capture.sh after exited $rc (see after.log): the ESP diff will be INCOMPLETE"
	fi
	grep -a '^\[.*\]' "$RUN/after.log" 2>/dev/null | tail -6 | sed 's/^/        /'
	ESP_DIFF=$CAPOUT/esp-changes.txt
	if [ -f "$ESP_DIFF" ]; then
		n=$(grep -c '^[<>]' "$ESP_DIFF" 2>/dev/null || true)
		mkey esp_diff_lines "${n:-0}"
		mkey esp_diff_file "$ESP_DIFF"
	else
		mkey esp_diff_lines "unknown (no esp-changes.txt)"
	fi
	return 0
}

# ---------------------------------------------------------------- 6. the verdict
row() { printf '%-31s %-11s %s\n' "$1" "$2" "${3:-}"; }
hexdec() { printf '%d' "$(( 16#$1 ))"; }

esp_state() {
	local n
	if [ -z "$ESP_DIFF" ] || [ ! -f "$ESP_DIFF" ] || [ ! -f "$CAPOUT/after/esp-sha256.txt" ]; then
		echo INCOMPLETE; return
	fi
	if [ "$ESPLOG" = 1 ]; then	# esplog=1: xnulog.bin must change, and nothing else
		if esp_changed | grep -qxF "$XNULOG_PATH" && [ -z "$(esp_changed | grep -vxF "$XNULOG_PATH")" ]; then
			echo PASS
		else
			echo FAIL
		fi
		return
	fi
	n=$(grep -c '^[<>]' "$ESP_DIFF" 2>/dev/null || true)
	[ "${n:-0}" = 0 ] && echo PASS || echo FAIL
}
# the ESP's paths whose sha256 differ before/after (esp-changes.txt: a diff of capture.sh's "sha256  ./path" lists)
XNULOG_PATH=./EFI/iceland-xnu/xnulog.bin
esp_changed() { sed -n 's/^[<>] [0-9a-f]\{1,\}  \(.*\)$/\1/p' "$ESP_DIFF" 2>/dev/null | sort -u; }
esp_text() {
	local others
	others=$(esp_changed | grep -vxF "$XNULOG_PATH" | tr '\n' ' ')
	case "$(esp_state)" in
	PASS) if [ "$ESPLOG" = 1 ]; then echo "only EFI/iceland-xnu/xnulog.bin changed (esplog=1: the loader's log file, the one allowed write)"
	      else echo "no change: the RAM route did not touch the ESP"; fi ;;
	FAIL) if [ "$ESPLOG" != 1 ]; then echo "$(grep -c '^[<>]' "$ESP_DIFF" 2>/dev/null) line(s) changed: $ESP_DIFF"
	      elif [ -n "$others" ]; then echo "changed besides xnulog.bin: ${others}(esplog=1 allows that file alone): $ESP_DIFF"
	      else echo "esplog=1, but xnulog.bin did not change: the loader wrote nothing"; fi ;;
	*)    if [ -z "$ESP_DIFF" ]; then echo "none taken: the script stopped before the after capture"
	      else echo "no after-capture to compare (missing $ESP_DIFF)"; fi ;;
	esac
}

# `fastboot oem console` (P4-3, runs/p4-3/20261113-104442/console.txt) is not the console's own lines: U-Boot sends
# it as INFO responses of console_record_readline(buf, FASTBOOT_RESPONSE_LEN - 5) - at most 59 bytes, the newline
# that ends a line consumed and not sent (drivers/fastboot/fb_command.c fastboot_multiresponse, lib/membuf.c
# membuf_readline) - and the fastboot client prints each as "(bootloader) <chunk>". So a chunk of exactly 59 bytes
# goes on in the next one (a line of exactly 59 bytes is followed by an empty chunk, its newline), anything shorter
# ends its line, and a line with no prefix is fastboot's own (OKAY, Finished). Bytes, not characters: CRs and escapes
# are in the 59, so this comes before the cleaning. (A byte >= 0x80 also ends a chunk, membuf_readline's minch: such
# a line stays split.) A console that is not fastboot's (the QEMU fixtures) passes through as it is.
FB_CHUNK=59
unwrap_fastboot() {	# unwrap_fastboot FILE
	awk -v P='(bootloader) ' -v W="$FB_CHUNK" '
	BEGIN { pl = length(P) }
	substr($0, 1, pl) == P {
		s = substr($0, pl + 1); buf = buf s
		if (length(s) == W) { cont = 1; next }
		print buf; buf = ""; cont = 0; next
	}
	{ if (cont) { print buf; buf = ""; cont = 0 } print }
	END { if (cont) print buf }' "$1"
}

# The verdict of an expected panic + PSCI reset (return_panic=1 and psci-panic-reset=N in the pack's line): U-Boot must
# not come back (that is the kernel returning: no panic), Fedora must answer on SSH within loader_return_after + N + 120 s
# of `fastboot continue`, the new boot's PMIC PON reason is the record of the reset, and with esplog=1 the ESP holds
# xnulog.bin's change alone and the file ends at the loader's jump (the loader never got control back).
summary_panic_reset() {	# summary_panic_reset THIS_RUNS_XNULOG_TEXT_OR_EMPTY
	local x=$1 m=${VERDICT_DIR:-$RUN}/manifest.env c=$RUN/console.clean
	local pass_n=0 fail_n=0 inc_n=0 code ret tc ts key el lim line late=""
	local limit=$((RET_AFTER + PANIC_RESET_S + 120))

	printf 'expected: panic + PSCI reset (return_panic=1 at the %s s return, psci-panic-reset=%s): U-Boot must not come back;\nFedora must, within %s s of fastboot continue (%s + %s + 120 s to boot)\n\n' \
		"$RET_AFTER" "$PANIC_RESET_S" "$limit" "$RET_AFTER" "$PANIC_RESET_S"
	ret=$(sed -n 's/^return=//p' "$m" 2>/dev/null | tail -1)
	tc=$(sed -n 's/^t_fastboot_continue=//p' "$m" 2>/dev/null | tail -1)
	key=ssh_after_panic_reset
	ts=$(sed -n "s/^t_$key=//p" "$m" 2>/dev/null | tail -1)
	if [ -z "$ts" ]; then	# (found only after the U-Boot wait: an upper bound of when Fedora came)
		key=ssh_after_powerhold
		ts=$(sed -n "s/^t_$key=//p" "$m" 2>/dev/null | tail -1)
		late=" (at the latest: SSH was looked for only after the U-Boot wait)"
	fi
	if [ "${ret#yes}" != "$ret" ] || { [ -s "$c" ] && grep -qa 'kernel returned: ' "$c"; }; then
		row "panic + PSCI reset" "FAIL" "U-Boot's fastboot came back: the kernel returned to the loader (no panic, or no reset)"
		fail_n=$((fail_n+1))
	elif [ -z "$tc" ] || [ -z "$ts" ]; then
		row "panic + PSCI reset" "FAIL" "Fedora never answered on SSH after fastboot continue: no reset came"
		fail_n=$((fail_n+1))
	else
		el=$(( $(date -d "$ts" +%s) - $(date -d "$tc" +%s) ))
		lim=$(awk -v L="$limit" -v s="$SCALE" 'BEGIN{ printf "%d", L*s + 0.5 }')
		if [ "$el" -le "$lim" ]; then
			row "panic + PSCI reset" "PASS" "U-Boot never came back; Fedora on SSH ${el} s after fastboot continue${late} (limit ${lim} s)"
			pass_n=$((pass_n+1))
		else
			row "panic + PSCI reset" "FAIL" "Fedora on SSH only ${el} s after fastboot continue (limit ${lim} s): the reset did not come in time (a power hold?)"
			fail_n=$((fail_n+1))
		fi
	fi
	if [ -s "$CAPOUT/reset-reason.txt" ]; then
		line=$(grep -a -m1 -o 'the last power-on was triggered by [^[]*' "$CAPOUT/reset-reason.txt" | sed 's/[[:space:]]*$//')
		if [ -n "$line" ]; then row "reset reason (PON log)" "PASS" "the new boot's PMIC PON log: $line"; pass_n=$((pass_n+1))
		else row "reset reason (PON log)" "FAIL" "no PMIC PON line in the new boot's dmesg ($CAPOUT/reset-reason.txt)"; fail_n=$((fail_n+1)); fi
	else
		row "reset reason (PON log)" "INCOMPLETE" "no after capture: the new boot's reset reason was not read"; inc_n=$((inc_n+1))
	fi
	row "ESP diff (before/after)" "$(esp_state)" "$(esp_text)"
	case "$(esp_state)" in
	PASS) pass_n=$((pass_n+1)) ;;
	FAIL) fail_n=$((fail_n+1)) ;;
	*)    inc_n=$((inc_n+1)) ;;
	esac
	line=$( [ -n "$x" ] && grep -av '^[[:space:]]*$' "$x" | tail -1 | cut -c1-120)
	if [ "$ESPLOG" != 1 ]; then
		row "ESP log ends at the jump" "INCOMPLETE" "no esplog=1 in the pack: the loader's log is not kept on the ESP"; inc_n=$((inc_n+1))
	elif [ -z "$x" ]; then
		row "ESP log ends at the jump" "FAIL" "this run's xnulog.bin did not change (or was not read): the loader wrote nothing"; fail_n=$((fail_n+1))
	elif grep -qa '== KERNEL LOG ==' "$x"; then
		row "ESP log ends at the jump" "FAIL" "the file has a kernel log: the loader got control back (no reset)"; fail_n=$((fail_n+1))
	elif [ "${line#jumping to }" != "$line" ]; then
		row "ESP log ends at the jump" "PASS" "this run's file ends at '$line': the loader never got control back"; pass_n=$((pass_n+1))
	else
		row "ESP log ends at the jump" "FAIL" "this run's file ends at '$line', not at the jump"; fail_n=$((fail_n+1))
	fi
	if [ -n "$x" ]; then
		printf '\nthe loader'"'"'s log in this run'"'"'s xnulog.bin (%s):\n' "$x"
		grep -a -E '^(CurrentEL=|display |platform |dram: |phys window |cores for the kernel|secentry=|cmdline: |pre-jump clean|jumping to |esp log: )' "$x" |
			cut -c1-160 | sed 's/^/  | /'
	fi
	printf '\n'
	if [ "$fail_n" -gt 0 ]; then
		printf 'OVERALL: FAIL — %d failed, %d passed, %d incomplete (expected: panic + PSCI reset)\n' "$fail_n" "$pass_n" "$inc_n"; code=3
	elif [ "$inc_n" -gt 0 ]; then
		printf 'OVERALL: INCOMPLETE — %d incomplete, %d passed (expected: panic + PSCI reset)\n' "$inc_n" "$pass_n"; code=4
	else
		printf 'OVERALL: PASS — %d passed: the expected panic + PSCI reset (no return, Fedora back by itself in time)\n' "$pass_n"; code=0
	fi
	echo "$code" > "$RUN/.verdict"
	return 0
}

summary() {
	local c=$RUN/console.txt k=$RUN/console-kernel.txt
	local pass_n=0 fail_n=0 inc_n=0 flag_n=0 code=0
	local line val base size n m lineno pline dec gb

	printf '== P4-1 verdict (%s) ==\n' "$(date '+%Y-%m-%d %H:%M:%S')"
	printf 'run: %s\n' "$RUN"
	[ -n "$VERDICT_DIR" ] && printf 'the verdict alone, again, of: %s (its console.txt, timings.txt, manifest.env)\n' "$VERDICT_DIR"
	printf 'capture: %s\n' "${CAPOUT:-<none>}"
	[ -n "${STOP_REASON:-}" ] && printf 'stopped: %s\n' "$STOP_REASON"
	if [ -s "$RUN/timings.txt" ]; then sed 's/^/  /' "$RUN/timings.txt"; fi
	printf '\n'

	if [ -f "$c" ]; then	# the console record: fastboot's chunks joined, then NULs, CRs and ANSI escapes out
		unwrap_fastboot "$c" | tr -d '\000' | tr -d '\r' | sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' > "$RUN/console.clean" 2>/dev/null
		c=$RUN/console.clean
	fi
	# esplog=1: this run's \EFI\iceland-xnu\xnulog.bin, as capture.sh after decoded it (xnulog.txt) - only when the ESP
	# diff shows the file changed: it is overwritten in place, never cleared, so an unchanged one is an earlier run's
	local x="" ks="" hasc=0
	if [ "$ESPLOG" = 1 ] && [ -n "$ESP_DIFF" ] && esp_changed | grep -qxF "$XNULOG_PATH" && [ -s "$CAPOUT/xnulog.txt" ]; then
		tr -d '\000' < "$CAPOUT/xnulog.txt" | tr -d '\r' | sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' > "$RUN/xnulog-run.txt"
		x=$RUN/xnulog-run.txt
	fi
	if [ "$EXPECT_PANIC" = 1 ]; then
		summary_panic_reset "$x"
		return 0
	fi
	if [ -s "$c" ] && grep -qa 'CurrentEL\|XNULOADER\|== KERNEL LOG ==' "$c" 2>/dev/null; then hasc=1; fi
	if [ -n "$x" ] && [ "$hasc" = 1 ]; then
		# the rows read the console first, and this run's file only for what the console lacks (first match wins)
		{ cat "$c"; printf '\n== ESP LOG: this run'"'"'s xnulog.bin (for what the console lacks) ==\n'; cat "$x"; } > "$RUN/console+esp.txt"
		c=$RUN/console+esp.txt
	elif [ -n "$x" ] && grep -qa '== KERNEL LOG ==' "$x"; then
		c=$x; hasc=1	# no console record, but the run came back: the file has it all
	fi
	if [ "$hasc" != 1 ]; then
		printf 'console.txt: %s\n\n' "$([ -s "$c" ] && echo "$(wc -c < "$c") bytes, but no loader or kernel text" || echo 'MISSING: the run did not come back')"
		row "the run's log" "INCOMPLETE" "no console record: no U-Boot fastboot came back, or it answered with nothing"
		row "ESP diff (before/after)" "$(esp_state)" "$(esp_text)"
		if [ -n "$x" ]; then
			# esplog=1 and no return: the loader's own log, written before the jump, is what is left besides the panel
			line=$(grep -av '^[[:space:]]*$' "$x" | tail -1 | cut -c1-120)
			row "ESP log (xnulog.bin)" "INCOMPLETE" "this run's file: $(wc -c < "$x") bytes of the loader's log, no kernel log; its last line: $line"
			printf '\nthe loader'"'"'s log in this run'"'"'s xnulog.bin (%s):\n' "$x"
			grep -a -E '^(CurrentEL=|display |platform |dram: |phys window |cores for the kernel|secentry=|cmdline: |pre-jump clean|jumping to |esp log: )' "$x" |
				cut -c1-160 | sed 's/^/  | /'
		elif [ -f "$CAPOUT/after/xnulog.bin" ]; then
			# no esplog (or the file did not change): what it holds is an earlier run's
			python3 "$XNULOG" text "$CAPOUT/after/xnulog.bin" > "$RUN/xnulog.txt" 2>/dev/null
			printf '\nESP log (\\EFI\\iceland-xnu\\xnulog.bin, read back read-only, not this run'"'"'s): %s bytes of text -> %s\n' \
				"$(wc -c < "$RUN/xnulog.txt" 2>/dev/null || echo 0)" "$RUN/xnulog.txt"
		fi
		printf '\nOVERALL: INCOMPLETE — the panel (your photos) is the record of this run\n'
		if [ "$ESPLOG" = 1 ]; then
			printf 'What it means: no evidence about the kernel; the one storage write allowed is xnulog.bin (esplog=1).\n'
		else
			printf 'What it means: no evidence either way; nothing was written to the tablet.\n'
		fi
		echo 4 > "$RUN/.verdict"
		return 0
	fi
	# the kernel's log: the console's, else this run's file's
	if grep -qa '== KERNEL LOG ==' "$RUN/console.clean" 2>/dev/null; then ks=$RUN/console.clean
	elif [ -n "$x" ] && grep -qa '== KERNEL LOG ==' "$x"; then ks=$x; fi
	if [ -n "$ks" ]; then
		awk '/== KERNEL LOG ==/{f=1;next} /== END OF LOG ==/{f=0} f' "$ks" > "$k"
	else
		: > "$k"
	fi
	printf 'console.txt: %s bytes; the kernel log (%s): %s lines (%s)\n' \
		"$(wc -c < "$RUN/console.clean" 2>/dev/null || echo 0)" "$([ "$ks" = "$x" ] && [ -n "$x" ] && echo "from xnulog.bin" || echo "from the console")" \
		"$(wc -l < "$k")" "$k"
	[ -n "$x" ] && printf 'this run'"'"'s xnulog.bin: %s bytes of text (%s): rows the console lacks are read from it\n' "$(wc -c < "$x")" "$x"
	printf '\n'

	# CurrentEL
	val=$(grep -a -m1 -o 'CurrentEL=[0-9]*' "$c" | head -1)
	if [ -z "$val" ]; then row "CurrentEL" "FAIL" "not in the log: the loader's EL check did not run"; fail_n=$((fail_n+1))
	elif [ "${val#CurrentEL=}" = 1 ]; then row "CurrentEL" "PASS" "$val (EL1: the kernel may run)"; pass_n=$((pass_n+1))
	else row "CurrentEL" "FAIL" "$val: not EL1"; fail_n=$((fail_n+1)); fi

	# display (the loader's own line, at the start of a line)
	if grep -qa '^display 3392 x 2400 at ' "$c"; then
		row "display 3392 x 2400" "PASS" "$(grep -a -m1 '^display 3392 x 2400 at ' "$c")"; pass_n=$((pass_n+1))
	else
		line=$(grep -a -m1 -oE '^display [0-9]+ ?x ?[0-9]+ at [0-9a-f]+' "$c" | head -1)
		if [ -n "$line" ]; then row "display 3392 x 2400" "FAIL" "$line (expected 3392 x 2400)"; fail_n=$((fail_n+1))
		else row "display 3392 x 2400" "FAIL" "no display line: the loader found no GOP (the panel would have no text)"; fail_n=$((fail_n+1)); fi
	fi

	# platform
	if grep -qa '^platform iceland' "$c"; then
		row "platform iceland" "PASS" "platform iceland"; pass_n=$((pass_n+1))
	else
		line=$(grep -a -m1 -oE '^platform [A-Za-z0-9_.-]+' "$c" | head -1)
		if [ -n "$line" ]; then row "platform iceland" "FAIL" "$line: the loader picked another platform"; fail_n=$((fail_n+1))
		else row "platform iceland" "FAIL" "no platform line"; fail_n=$((fail_n+1)); fi
	fi

	# dram
	line=$(grep -a -m1 -oE 'dram: base [0-9a-f]+ size [0-9a-f]+ \([0-9]+ RAM descriptors of [0-9]+' "$c" | head -1)
	if [ -z "$line" ]; then row "dram line" "FAIL" "not in the log (D1's span was not written)"; fail_n=$((fail_n+1))
	else
		base=$(printf '%s' "$line" | sed -n 's/.*base \([0-9a-f]*\).*/\1/p')
		size=$(printf '%s' "$line" | sed -n 's/.*size \([0-9a-f]*\).*/\1/p')
		n=$(printf '%s' "$line" | sed -n 's/.*(\([0-9]*\) RAM descriptors.*/\1/p')
		m=$(printf '%s' "$line" | sed -n 's/.*of \([0-9]*\)$/\1/p')
		dec=$(hexdec "$size")
		gb=$(awk -v v="$dec" 'BEGIN{ printf "%.2f", v/1073741824 }')
		if [ "$n" != "$m" ]; then row "dram line" "FAIL" "$line: $n of $m descriptors"; fail_n=$((fail_n+1))
		elif [ "$dec" -lt 8589934592 ]; then row "dram line" "FAIL" "$line: $gb GiB, short of 8 GiB"; fail_n=$((fail_n+1))
		else row "dram line" "PASS" "base $base size $size ($gb GiB, $n/$m descriptors)"; pass_n=$((pass_n+1)); fi
	fi

	# outside
	line=$(grep -a -m1 -oE 'outside: [0-9]+ ranges, [0-9]+ MB' "$c" | head -1)
	if [ -n "$line" ]; then row "outside" "PASS" "$line"; pass_n=$((pass_n+1))
	else row "outside" "FLAG" "no 'outside: N ranges' line (memory-outside=0: nothing is adopted)" ; flag_n=$((flag_n+1)); fi

	# outside-memtest=<s> (xnu-macos k3-memtest): only when the kernel says the test is on ("outside memtest: <s> s, ...").
	# Its summary line, after pass C and the hand-over: PASS with no bad page and no write fault in either pass;
	# FAIL when a page went bad or a store faulted (memory the map calls free is not the kernel's: the kernel kept
	# those pages out), or when pass C never reported before the log ended.
	if grep -qaE 'outside memtest: [0-9]+ s, [0-9]+ runs' "$c"; then
		line=$(grep -a -m1 -oE 'outside memtest: pass B [0-9]+ pages, [0-9]+ bad; pass C after [0-9]+ s: [0-9]+ pages, [0-9]+ bad; handed over [0-9]+ pages, [0-9]+ kept out \([0-9]+ write faults\)' "$c" | head -1)
		if [ -z "$line" ]; then
			row "outside memtest" "FAIL" "the test was on, but no summary line: pass C did not report before the log ended"; fail_n=$((fail_n+1))
		else
			val=$(printf '%s' "$line" | sed -E 's/.*pass B [0-9]+ pages, ([0-9]+) bad; .*: [0-9]+ pages, ([0-9]+) bad; .*\(([0-9]+) write faults\)/\1 \2 \3/')
			if [ "$val" = "0 0 0" ]; then row "outside memtest" "PASS" "${line#outside memtest: }"; pass_n=$((pass_n+1))
			else row "outside memtest" "FAIL" "${line#outside memtest: }: bad pages kept out (bad B, bad C, write faults: $val)"; fail_n=$((fail_n+1)); fi
		fi
	fi

	# phys window
	line=$(grep -a -m1 -oE 'phys window [0-9a-f]+ size [0-9a-f]+' "$c" | head -1)
	if [ -z "$line" ]; then row "phys window" "FAIL" "not in the log"; fail_n=$((fail_n+1))
	else
		size=$(printf '%s' "$line" | sed -n 's/.*size \([0-9a-f]*\)/\1/p')
		dec=$(hexdec "$size")
		gb=$(awk -v v="$dec" 'BEGIN{ printf "%.2f", v/1073741824 }')
		if [ "$dec" -lt 3221225472 ]; then
			row "phys window" "FAIL" "$line = $gb GiB: below 3 GB — stop and report (run sheet)"; fail_n=$((fail_n+1))
		else row "phys window" "PASS" "$line = $gb GiB"; pass_n=$((pass_n+1)); fi
	fi

	# Darwin version
	line=$(grep -a -m1 -oE 'Darwin Kernel Version [0-9][^:]*' "$c" | head -1)
	case "$line" in
	"Darwin Kernel Version 12377.121.6"*) row "Darwin version line" "PASS" "$line (the collection's kernel ran)"; pass_n=$((pass_n+1)) ;;
	"") row "Darwin version line" "FAIL" "not in the log: the kernel did not run, or the log came back empty"; fail_n=$((fail_n+1)) ;;
	*)  row "Darwin version line" "FAIL" "$line (expected 12377.121.6)"; fail_n=$((fail_n+1)) ;;
	esac

	# the platform expert
	if grep -qa 'GenericARMPE: platform "K114cAP"' "$c"; then
		row 'GenericARMPE "K114cAP"' "PASS" "matched the loader's ADT root (the S6 exit)"; pass_n=$((pass_n+1))
	else
		row 'GenericARMPE "K114cAP"' "FAIL" "not in the log: the platform expert did not match the ADT root"; fail_n=$((fail_n+1))
	fi

	# icecpu
	line=$(grep -a -m1 'icecpu: governor: started' "$c" | head -1)
	if [ -n "$line" ]; then
		val=$(printf '%s' "$line" | sed -n 's/.*thermal \([0-9]*\/[0-9]*\/[0-9]*\).*/\1/p')
		n=""
		[ -n "$val" ] && n=", thermal $val tenths C (G3 ceiling)"
		row "icecpu governor" "PASS" "started$n"; pass_n=$((pass_n+1))
	else
		row "icecpu governor" "FLAG" "no 'icecpu: governor: started' line: G3's ceiling is not confirmed"; flag_n=$((flag_n+1))
	fi

	# icebatt, with the sign
	val=$(grep -a -oE '[-0-9]+ mA \(charging > 0\)' "$c" | sed 's/ mA.*//' | tr '\n' ' ')
	n=$(printf '%s' "$val" | wc -w)
	if [ "$n" -ge 2 ]; then
		m=$(printf '%s\n' $val | tail -1)
		if [ "${m#-}" != "$m" ]; then
			row "icebatt (sign)" "PASS" "$n readings, last $m mA: negative while discharging"; pass_n=$((pass_n+1))
		else
			row "icebatt (sign)" "FLAG" "$n readings, last +$m mA: charging, so the sign is not exercised (values below)"; flag_n=$((flag_n+1))
		fi
		printf '%-31s %-11s %s\n' "  icebatt values (mA)" "" "$val"
	else
		row "icebatt (sign)" "FLAG" "fewer than two icebatt readings ($n): G1's before/after is not confirmed"; flag_n=$((flag_n+1))
	fi

	# the root wait. On this route IOFindBSDRoot waits for the root volume's IOMedia for good and says so once, "Waiting
	# on <dict ...IOMedia...UUID...>" (iokit/bsddev/IOKitBSDInit.cpp:1010; its "Still waiting for root device", :1030,
	# is compiled out for macOS on arm64). "cannot mount root, errno = N" (bsd/kern/bsd_init.c:945) only comes if
	# vfs_mountroot() fails, which it does not while IOFindBSDRoot waits: P4-2 and P4-3 have the first and not the
	# second. The returned log is the macOS loader log, 64 KB (16 KB head + 48 KB ring, osfmk/arm64/loader_return.c),
	# and only a wrapped ring drops anything (its "[... was dropped ...]" note): then a missing line proves nothing.
	line=$(grep -a -m1 -oE 'cannot mount root, errno = [0-9]+' "$c" | head -1)
	val=$(grep -a -m1 'Waiting on <dict.*IOMedia' "$c" | head -1)
	if [ -n "$line" ]; then
		row "root wait" "PASS" "$line (vfs_mountroot gave up: no root media on a RAM boot)"; pass_n=$((pass_n+1))
	elif [ -n "$val" ]; then
		n=$(printf '%s' "$val" | sed -n 's/.*<key>UUID<\/key><string[^>]*>\([0-9A-Fa-f-]*\)<.*/\1/p')
		row "root wait" "PASS" "'Waiting on <dict ...IOMedia...${n:+ UUID $n}>': IOFindBSDRoot waits for the root volume (no root media on a RAM boot; 'cannot mount root' cannot come while it waits)"
		pass_n=$((pass_n+1))
	elif grep -qa '\[\.\.\. the log between .* was dropped \.\.\.\]' "$c"; then
		row "root wait" "INCOMPLETE" "neither 'Waiting on <dict ...IOMedia...>' nor 'cannot mount root', but the returned log dropped its middle (the ring wrapped): it may have been there"
		inc_n=$((inc_n+1))
	else
		row "root wait" "FAIL" "neither 'Waiting on <dict ...IOMedia...>' nor 'cannot mount root' in a complete log: the kernel did not reach the root wait"
		fail_n=$((fail_n+1))
	fi

	# the loader's return, with the kernel's log
	line=$(grep -a -m1 -oE 'kernel returned: log at [0-9a-f]+, [0-9]+ bytes' "$c" | head -1)
	if [ -n "$line" ] && [ -s "$k" ]; then row "kernel returned (with log)" "PASS" "$line"; pass_n=$((pass_n+1))
	elif [ -n "$line" ]; then row "kernel returned (with log)" "FAIL" "$line, but no kernel text: the timer worked, the log did not"; fail_n=$((fail_n+1))
	else row "kernel returned (with log)" "FAIL" "no 'kernel returned:' line: the 180 s return did not happen"; fail_n=$((fail_n+1)); fi

	# the timer's return: its marker in the kernel's log and no panic after it. The return appends to the log after the
	# marker what it keeps for the way out (loader_return.c: "--- kept lines (dtouch, redwood26, exec) ---", which with
	# icecpu on more than one CPU holds its start-up lines, i2b): part of the return, not a sign of anything.
	lineno=$(grep -n -- '^--- loader_return_after expired ---' "$k" | tail -1 | cut -d: -f1)
	line=$(grep -v '^[[:space:]]*$' "$k" | tail -1)
	if [ -n "$lineno" ]; then
		n=$(tail -n +"$((lineno + 1))" "$k" | grep -cv '^[[:space:]]*$')
		val=$(tail -n +"$((lineno + 1))" "$k" | grep -a -m1 -E 'panic\(|== PANIC|--- panic buffer ---|Nested panic' | cut -c1-120)
		if [ -n "$val" ]; then
			row "loader_return_after expired" "FAIL" "the timer's marker (kernel log line $lineno), but a panic after it: $val"; fail_n=$((fail_n+1))
		elif [ "$n" = 0 ]; then
			row "loader_return_after expired" "PASS" "the last kernel line: the return was the timer's, not a panic"; pass_n=$((pass_n+1))
		else
			val=$(tail -n +"$((lineno + 1))" "$k" | grep -a -m1 -v '^[[:space:]]*$' | cut -c1-60)
			row "loader_return_after expired" "PASS" "the timer's marker (kernel log line $lineno), then $n lines the return appends ($val ...), no panic"
			pass_n=$((pass_n+1))
		fi
	elif [ -z "$line" ]; then
		row "loader_return_after expired" "FAIL" "no kernel log to check"; fail_n=$((fail_n+1))
	else
		row "loader_return_after expired" "FAIL" "no '--- loader_return_after expired ---' in the kernel log; its last line is: $line"; fail_n=$((fail_n+1))
	fi

	# PE_init: a 0x0 GOP
	if grep -qa '^PE_init: no room for the boot progress' "$c"; then
		row "PE_init / boot progress" "FLAG" "$(grep -a -m1 '^PE_init: no room for the boot progress' "$c"): a 0x0 GOP, so no boot progress (cosmetic)"
		flag_n=$((flag_n+1))
	else
		row "PE_init / boot progress" "PASS" "no 'no room for the boot progress' line"; pass_n=$((pass_n+1))
	fi

	# panic
	lineno=$(grep -a -n 'panic(' "$c" | head -1 | cut -d: -f1)
	if [ -z "$lineno" ]; then
		row "panic" "PASS" "none in the log"; pass_n=$((pass_n+1))
	else
		pline=$(grep -a -n '^Darwin Kernel Version' "$c" | head -1 | cut -d: -f1)
		val=$(sed -n "${lineno}p" "$c" | cut -c1-150)
		if [ -n "$pline" ] && [ "$lineno" -lt "$pline" ]; then
			row "panic" "FAIL" "panicked BEFORE the version line (line $lineno): $val"; fail_n=$((fail_n+1))
		else
			row "panic" "FAIL" "panic at line $lineno — photograph and decode it before any retry: $val"; fail_n=$((fail_n+1))
		fi
		printf '  the panic, with its next 20 lines:\n'
		sed -n "${lineno},$((lineno + 20))p" "$c" | cut -c1-200 | sed 's/^/    | /'
	fi

	# nothing may be mounted or written (the RAM Data seed's own disk is the one exception: it is memory)
	line=$(grep -a -nE '([Mm]ounted|[Mm]ounting|unmount|[Ww]ritten to|[Ww]riting to|[Ff]lush(ed)? to)' "$c" |
		grep -av 'cannot mount root' | grep -av 'PackedRAMDisk\|NativeRamBlock' | head -3)
	if [ -n "$line" ]; then
		row "no storage mount/write" "FAIL" "a line suggests a storage device was mounted or written"; fail_n=$((fail_n+1))
		printf '%s\n' "$line" | cut -c1-200 | sed 's/^/    | /'
	else
		row "no storage mount/write" "PASS" "no line says a storage device was mounted or written"; pass_n=$((pass_n+1))
	fi

	# the ESP diff
	row "ESP diff (before/after)" "$(esp_state)" "$(esp_text)"
	case "$(esp_state)" in
	PASS) pass_n=$((pass_n+1)) ;;
	FAIL) fail_n=$((fail_n+1)) ;;
	*)    inc_n=$((inc_n+1)) ;;
	esac

	# esplog=1: the loader's own word on its write (loader.c esp_log_write: the first block read back once)
	if [ "$ESPLOG" = 1 ]; then
		line=$(grep -a -m1 -oE 'esp log: [0-9]+ blocks written into xnulog.bin, first block read back [A-Za-z]+( same)?' "$c" | head -1)
		case "$line" in
		*"read back the same")
			val=""
			if [ -n "$x" ]; then val="; this run's file read back: $(wc -c < "$x") bytes of text"; fi
			row "ESP log (xnulog.bin)" "PASS" "$line$val"; pass_n=$((pass_n+1)) ;;
		"")	val=$(grep -a -m1 -E '^esp log: ' "$c" | cut -c1-120)
			row "ESP log (xnulog.bin)" "FAIL" "no 'esp log: ... blocks written' line: the loader did not write the file${val:+ ($val)}"
			fail_n=$((fail_n+1)) ;;
		*)	row "ESP log (xnulog.bin)" "FAIL" "$line"; fail_n=$((fail_n+1)) ;;
		esac
	fi

	printf '\n'
	if [ "$fail_n" -gt 0 ]; then
		printf 'OVERALL: FAIL — %d failed, %d passed, %d flagged, %d incomplete\n' "$fail_n" "$pass_n" "$flag_n" "$inc_n"
		printf 'Pass (P4-1) needs all of: the version line and GenericARMPE: platform "K114cAP"; the loader'"'"'s CurrentEL=1,\n'
		printf 'display, platform iceland, dram and phys window lines; no panic; the root wait; the 180 s return with its\n'
		printf 'log and --- loader_return_after expired --- as its last line; and an empty ESP diff.\n'
		code=3
	elif [ "$inc_n" -gt 0 ]; then
		printf 'OVERALL: INCOMPLETE — %d incomplete, %d passed, %d flagged\n' "$inc_n" "$pass_n" "$flag_n"
		code=4
	else
		printf 'OVERALL: PASS — %d passed, %d flagged\n' "$pass_n" "$flag_n"
		printf 'S6 exit reached on the tablet: the kernel version line and the platform expert. The record: console.txt\n'
		printf 'here, your panel photos, and the capture directory above.\n'
		code=0
	fi
	[ "$flag_n" -gt 0 ] && printf 'Flagged rows are outside the run sheet'"'"'s pass definition: read them, they do not decide it.\n'
	echo "$code" > "$RUN/.verdict"
	return 0
}

# ---------------------------------------------------------------- --verdict RUNDIR: the verdict alone, from a run's record
if [ -n "$VERDICT_DIR" ]; then
	[ -n "$TEST_STUBS" ] && fatal "--verdict reaches nothing: it takes no --dry-run"
	VERDICT_DIR=${VERDICT_DIR%/}
	[ -f "$VERDICT_DIR/console.txt" ] || [ -f "$VERDICT_DIR/manifest.env" ] ||
		fatal "--verdict: $VERDICT_DIR is not a run folder (no console.txt, no manifest.env)"
	[ -n "$RUN" ] || RUN=$VERDICT_DIR/verdict-$(date +%Y%m%d-%H%M%S)
	[ "$(cd "$RUN" 2>/dev/null && pwd)" = "$(cd "$VERDICT_DIR" && pwd)" ] &&
		fatal "--verdict: the output must not be the run folder itself (that record is left as it is)"
	mkdir -p "$RUN" || fatal "cannot create $RUN"
	for f in console.txt timings.txt; do
		if [ -f "$VERDICT_DIR/$f" ]; then cp -p "$VERDICT_DIR/$f" "$RUN/$f"; fi
	done
	CAPOUT=$(sed -n 's/^capture_dir=//p' "$VERDICT_DIR/manifest.env" 2>/dev/null | tail -1)
	if [ -n "$CAPOUT" ] && [ -e "$CAPOUT/esp-changes.txt" ]; then ESP_DIFF=$CAPOUT/esp-changes.txt; fi
	STOP_REASON=$(sed -n 's/^stop_reason=//p' "$VERDICT_DIR/manifest.env" 2>/dev/null | tail -1)
	# the pack's line as the run read it (pack-cmdline.txt), else its kit's line (p4-kit.info)
	if [ -s "$VERDICT_DIR/pack-cmdline.txt" ]; then
		parse_pack_line "$(tr -d '\000' < "$VERDICT_DIR/pack-cmdline.txt")"
	else
		parse_pack_line "$(sed -n 's/^kernel cmdline [^:]*: //p' "$VERDICT_DIR/p4-kit.info" 2>/dev/null | head -1)"
	fi
	SCALE=$(sed -n 's/^time_scale=//p' "$VERDICT_DIR/manifest.env" 2>/dev/null | tail -1)
	SCALE=${SCALE:-1}
	summary > "$RUN/summary.txt"
	cat "$RUN/summary.txt"
	CODE=$(cat "$RUN/.verdict" 2>/dev/null || echo 4)
	case "$CODE" in 0|3) : ;; *) CODE=4 ;; esac
	exit "$CODE"
fi

# ---------------------------------------------------------------- run
T0=$(date +%s)
if [ -z "$RUN" ]; then
	RUN=$RUNS_ROOT/$(date +%Y%m%d-%H%M%S)
	[ -n "$TEST_STUBS" ] && RUN=$RUN-dryrun
fi
mkdir -p "$RUN" || fatal "cannot create the run folder $RUN"
RUNLOG=$RUN/$NAME.log
: > "$RUNLOG"
: > "$RUN/manifest.env"
: > "$RUN/timings.txt"
if [ -n "$TEST_STUBS" ]; then	# the dry run keeps capture.sh's ~/iceland-xnu-logs inside the run folder
	HOME=$RUN/home; export HOME; mkdir -p "$HOME"
fi

mkey started "$(date -Iseconds)"
mkey name "$NAME"
mkey kit "$KIT"
mkey phase preflight
mkey time_scale "$SCALE"
mkey test_mode "$([ -n "$TEST_STUBS" ] && echo "yes ($TEST_STUBS)" || echo no)"
mkey never_used "${IPSW_DIR}/macos-27.3-26C5035r/prelink/kernel.macho (g5 may have replaced it)"

say "$PROG: $NAME (the P4 route, plan S6). Run folder: $RUN"
say "kit: $KIT"
[ -n "$TEST_STUBS" ] && say "TEST MODE: stub ssh/fastboot/powershell.exe/usbipd from $TEST_STUBS; no real one can be reached"

if ! preflight; then
	WHERE="on the PC (preflight)"
	OWNER="nothing: nothing was started, the tablet was not touched"
	said_stop "preflight failed: the run does not start"
fi

mkey phase baseline
baseline
mkey phase loop
loop
wait_return
if [ "$RETURNED" = 1 ]; then
	mkey phase return
	return_path
fi
stamp end
mkey ended "$(date -Iseconds)"
summary > "$RUN/summary.txt"
cat "$RUN/summary.txt"
CODE=$(cat "$RUN/.verdict" 2>/dev/null || echo 4)
case "$CODE" in
0) VERDICT=PASS ;;
3) VERDICT=FAIL ;;
*) VERDICT=INCOMPLETE; CODE=4 ;;
esac
mkey verdict "$VERDICT"
mkey summary "$RUN/summary.txt"
mkey phase "finished"
exit "$CODE"
