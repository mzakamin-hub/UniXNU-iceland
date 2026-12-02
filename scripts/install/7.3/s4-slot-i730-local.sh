#!/bin/bash
# s4-slot-i730-local.sh (INSTALL73 lane, 02 Dec, made by install7-3/scripts/e03-mk-slots73.sh): a NEW COPY of
# install7-2/scripts/s4-slot-i720-local.sh (not edited) with IMG = install-7.3 (macos-boot a294439a; kernel kit2-dpa3 83ad67cd
# kernel-dc d8d64e6b; add-on addon-kit2-g3-1 63de8aab / a70bb083; line install7-3/install-7.3-args-tablet.toml 4d7fa63a = 7.2's
# 98e2e512 + icegpu_uifloor=1000), RIMG ~/iceland-install/i730/macos-boot.img, PREV_SHA = install-7.2 8d206739 (the range must
# hold it), record names -i730, yes word --owner-yes-install-7.3. NOT RUN by the lane. Rollback (new yes):
# install7-3/scripts/s4-slot-i720back-local.sh --owner-yes-rollback-7.2. The s4-slot-i720-local.sh header follows.
# s4-slot-i720-local.sh (INSTALL72 lane, 02 Dec, made by install7-2/scripts/e03-mk-slots72.sh): a NEW COPY of
# install7-1/scripts/s4-slot-i711-local.sh (not edited) with IMG = install-7.2 (macos-boot 8d206739; kernel kit2-dpa3 83ad67cd
# kernel-dc d8d64e6b; add-on nm2-1 817222e9 / 65f5b992; line install7-2/install-7.2-args-tablet.toml 98e2e512 = 7.1's fc041f70
# + icedpa=79), RIMG ~/iceland-install/i720/macos-boot.img, PREV_SHA = install-7.1 kit3-59 0814c58d (the range must hold it),
# record names -i720, yes word --owner-yes-install-7.2. NOT RUN by the lane. Rollback (new yes):
# install7-2/scripts/s4-slot-i711back-local.sh --owner-yes-rollback-7.1. The s4-slot-i711-local.sh header follows.
# s4-slot-i711-local.sh (INSTALL71 lane, 02 Dec, made by install7-1/scripts/e03-mk-slots71.sh): a NEW COPY of
# install7-0/scripts/s4-slot-i702-local.sh (not edited) with IMG = install-7.1 (kit3-59: macos-boot 0814c58d; kernel kit2-g3 e49591f0
# kernel-dc 35bba1d6; add-on nm2-1 817222e9 / 65f5b992; line install-7.1-kit3-59-args-tablet.toml fc041f70 = 7.0b's 0d403e4c + one
# word), RIMG ~/iceland-install/i711/macos-boot.img, PREV_SHA = install-7.0b 6f16f18a (the range must hold it), record names
# -i711, yes word --owner-yes-install-7.1. NOT RUN by the lane. Rollback (new yes): install7-1/scripts/s4-slot-i701back-local.sh
# --owner-yes-rollback-7.0b. The s4-slot-i702-local.sh header follows.
# s4-slot-i702-local.sh (orchestrator 01 Dec 22:40): s4-slot-i701-local.sh with PREV_SHA = install-6.10 b94b14b9 (the slot holds 6.10, written 30 Nov 21:27, not 6.9) and the rollback to 6.10.
# s4-slot-i701-local.sh (orchestrator 01 Dec 22:35): s4-slot-i70b-local.sh with RIMG ~/iceland-install/i701 (step1 accepts only iNNN); nothing else changed.
# s4-slot-i70b-local.sh (INSTALL70 lane, 01 Dec): a NEW COPY of install7-0/scripts/s4-slot-i70-local.sh (not edited) with IMG =
# install-7.0b (macos-boot 6f16f18a = 7.0 with icedp_rate_try=hbr2 for icedp_rate=2700; line install-7.0b-args-tablet.toml 0d403e4c;
# built by install7-0/scripts/ip70b-payload.sh, log install7-0/logs/build-ip70b.out), RIMG ~/iceland-install/i701/macos-boot.img,
# record names -i700b. The yes word (--owner-yes-install-7.0) and PREV_SHA (6.9 eb15fc8c) are unchanged. NOT RUN by the lane.
# Rollback: the same s4-slot-i690back-local.sh, but its PREV_SHA guard names 7.0 42c42481: see READY70.md section 7.0b.
# The s4-slot-i70-local.sh header follows.
# s4-slot-i70-local.sh (INSTALL70 lane, 01 Dec): a NEW COPY of install6-9/scripts/s4-slot-i690-local.sh (not edited) with IMG =
# install-7.0 (macos-boot 42c42481; kernel kit2-all b5294060 kernel-dc e0c4f1e3; add-on addon-kit2-nm2-1 817222e9 / 65f5b992;
# line install7-0/install-7.0-args-tablet.toml f9e0d830; ADT = 6.9's (CHK syscfg); built by install7-0/scripts/ip70-payload.sh,
# log install7-0/logs/build-ip70.out), RIMG = the tablet copy ~/iceland-install/i700/macos-boot.img (the orchestrator copies
# private/install-s0/install-7.0/macos-boot.img.zst there and checks 42c42481 first), PREV_SHA = install-6.9 eb15fc8c (the range
# must hold it), record names -i700 and the yes word --owner-yes-install-7.0. NOT RUN by the lane.
# Rollback (a new owner yes): bash install-s0/install7-0/scripts/s4-slot-i690back-local.sh --owner-yes-rollback-6.9
# (writes 6.9's eb15fc8c back from ~/iceland-install/i690/macos-boot.img; the range must hold 42c42481).
# The s4-slot-i690-local.sh header follows.
# s4-slot-i690-local.sh (INST69 lane, 30 Nov): a NEW COPY of install-s0/s4/s4-slot-i689-local.sh (not edited) with IMG =
# install-6.9 (macos-boot eb15fc8c; kernel kit2-all1 642f4b87 (pin: see the build's inputs-sha256.txt); add-on addon-kit2-all1-1 ee79ed2a / 13553da5;
# line install6-9/install-6.9-args-tablet.toml de1b286a; ADT 6.8.9's + CHK X1 syscfg-v2-data; built by install6-9/scripts/ip69-payload.sh, log
# install6-9/logs/build-ip69.out), RIMG = the tablet copy ~/iceland-install/i690/macos-boot.img, record names -i690 and the
# yes word --owner-yes-install-6.9. Same steps, guards and helpers as the 6.8.9 write of 28 Nov (s4-slot-20261128-085503.log).
# NOT RUN by the lane. Only after (1) the pinned head's QEMU bars all1off / all1on2 PASS, (2) the i690r tablet RAM test PASS
# (install6-9/lines/q7-cases-i690.txt), (3) the tablet copy is made and checked, and (4) the owner's yes for THIS write.
# Rollback (a new owner yes): bash install-s0/s4/s4-slot-i689-local.sh --owner-yes-install-6.8.9 (writes 6.8.9's e2e7fcdc back
# from ~/iceland-install/i689/macos-boot.img; re-copy it from private/install-s0/install-6.8.9/macos-boot.img.zst if gone).
# The s4-slot-i689-local.sh header follows.
# s4-slot-i689-local.sh (INTEG-689 lane, 28 Nov): s4-slot-i688-local.sh with IMG = install-6.8.9 (macos-boot e2e7fcdc; kernel kit2-fix9
# 6befa87 drv2 a6fba8b6 (kit2-fix8 8a37770a GAINS-28: B macOS keystore answer + C QcaBluetooth #6 LE mask on by default, D icepon / E
# iceappleid / F iceswap off; merged with kit2-usbh3 278e3c0b: the USB host lanes, inert at the line's iceusbh=3); add-on
# addon-kit2-cikl1 102ef5e0 / 2c7663f3 (Photo Booth CIKL); line install-6.8.7-args-tablet.toml 62721de3 as 6.8.8; ADT unchanged),
# RIMG = the tablet copy ~/iceland-install/i689/macos-boot.img (step1-macos-boot-local683.sh reads RIMG from the env; BATT_MIN 40),
# record names -i689 and the yes word --owner-yes-install-6.8.9.
# NOT RUN: only with the owner's yes after the i689r RAM test; the tablet copy must be made and checked first (not done by the lane).
# s4-slot-i688-local.sh (INTEG-688 lane, 27 Nov): s4-slot-i687-local.sh with IMG = install-6.8.8 (macos-boot 01991690; kernel kit2-fix7
# c15bf22 drv2 0077b846 (kit2-fix6 9bc8efac Wi-Fi join gaps icewifi_menu_gaps=0xf + progress-meter stop in NativeLegacyDisplay, merged
# with kit2-camfix 965d813d camera SMMU one ldr / str per register); addon-kit2-cam2 3c53b758 / 7a9d4f97 and line
# install-6.8.7-args-tablet.toml 62721de3 as 6.8.7; ADT unchanged), RIMG = the tablet copy ~/iceland-install/i688/macos-boot.img
# (step1-macos-boot-local683.sh reads RIMG from the env; BATT_MIN 40), record names -i688 and the yes word --owner-yes-install-6.8.8.
# NOT RUN: only with the owner's yes; the tablet copy must be made and checked first (not done by the lane).
# s4-slot-i687-local.sh (INTEG-687 lane, 27 Nov): s4-slot-i686-local.sh with IMG = install-6.8.7 (macos-boot c3c85152; kernel kit2-fix5
# 18a330b drv2 9ef827c9 (kit2-fix4 2ea5ff5d quick fixes + Wi-Fi menu + SMR read-back, merged with kit2-bt 8cd7789a BT gains + icecs_mac +
# icegpu_rpfault + icecpu_irqstat); addon-kit2-cam2 3c53b758 / 7a9d4f97 (cam1 + CI 45922335480 Turnip tile skip); line
# install-6.8.7-args-tablet.toml 62721de3 (fa7df7b8's words); ADT unchanged), RIMG = the tablet copy ~/iceland-install/i687/macos-boot.img
# (step1-macos-boot-local683.sh reads RIMG from the env; BATT_MIN 40), record names -i687 and the yes word --owner-yes-install-6.8.7.
# NOT RUN: only with the owner's yes; the tablet copy must be made and checked first (not done by the lane).
# s4-slot-i686-local.sh (MERGE-686 lane, 26 Nov): s4-slot-i685-local.sh with IMG = install-6.8.6 (macos-boot 950c0bff; kernel kit2-fix3
# 53bf23f drv2 b49318d9 (kit2-fix2 f6370bf6 wire limits + apfs_stats, merged with kit2-cam d8d445c9 camera slot picker + AE); addon-kit2-cam1
# 91501f33 / 193a5c75; line install-6.8.6-args-tablet.toml fa7df7b8 (0154e54e + icecam=5); ADT unchanged), RIMG = the tablet copy
# ~/iceland-install/i686/macos-boot.img (step1-macos-boot-local683.sh reads RIMG from the env; BATT_MIN 40), record names -i686 and the
# yes word --owner-yes-install-6.8.6. NOT RUN: only with the owner's yes; the tablet copy must be made and checked first (not done by the lane).
# s4-slot-i685-local.sh (FIX-685 lane, 26 Nov): s4-slot-i684-local.sh with IMG = install-6.8.5 (macos-boot 32a7b908; = 6.8.4 with
# the kernel kit2-fix2 f6370bf drv2 9d99aab1 (83441ac + the user wire limits recomputed after the outside-span adoption + the sysctl fix);
# addon-kit2-2 274c8271 / 03d667c5, line 0154e54e, ADT unchanged), RIMG = the tablet copy ~/iceland-install/i685/macos-boot.img
# (step1-macos-boot-local683.sh reads RIMG from the env; BATT_MIN 40), record names -i685 and the yes word --owner-yes-install-6.8.5.
# NOT RUN: only with the owner's yes; the tablet copy must be made and checked first (not done by the lane).
# s4-slot-i684-local.sh (BUILD-684 lane, 26 Nov): s4-slot-i683-local.sh with IMG = install-6.8.4 (macos-boot 24ae4872; = 6.8.2 with
# the kernel kit2-fix 83441ac drv2 25a8fe1e (AGX Query flag 2 owned-coherent for GPU runtime v2); addon-kit2-2 274c8271 / 03d667c5,
# line 0154e54e, ADT unchanged), RIMG = the tablet copy ~/iceland-install/i684/macos-boot.img (step1-macos-boot-local683.sh reads
# RIMG from the env), record names -i684 and the yes word --owner-yes-install-6.8.4.
# NOT RUN until i684t passes and the owner says yes; the tablet copy must be made and checked first (not done by the lane).
# s4-slot-i683-local.sh (BUILD-683 lane, 26 Nov): s4-slot-i682-local.sh with IMG = install-6.8.3 (macos-boot 10fb46e9; = 6.8.2 with
# addon-kit2-3 only: the GPU userland back to addon-k1-1's v1; kernel 8b33900e, line 0154e54e, ADT unchanged), RIMG = the tablet copy
# ~/iceland-install/i683/macos-boot.img (step1-macos-boot-local683.sh), record names -i683 and the yes word --owner-yes-install-6.8.3.
# NOT RUN until i683t passes and the owner says yes; the tablet copy must be made and checked first (not done by the lane).
# s4-slot-i682-local.sh (orchestrator, 26 Nov, STATE 0z289): s4-slot-i682.sh calling step1-macos-boot-local.sh (no PC backup,
# image from the tablet's verified copy ~/iceland-install/i682/macos-boot.img).
# install-6.8.2 (FIX-682 lane, 26 Nov, STATE 0z285): s4-slot-i681.sh with IMG = install-6.8.2 (macos-boot d99dda49; = 6.8.1 + the kit2-fix kernel
# (ADSP SMMU slot picker) + addon-kit2-2 (vtsmoke/bootlog out, lwquiet in); line 0154e54e unchanged), its own record names and the yes word
# --owner-yes-install-6.8.2. NOT RUN until i682t passes and the owner says yes. Undo: the step's own backup of what is installed then.
# install-6.8.1 (orchestrator, 26 Nov, STATE 0z283): s4-slot-i68.sh with IMG = install-6.8.1 (macos-boot dcf3aff5; = 6.8 with the line minus
# gpu-bundle-system=1), its own record names, and the yes word --owner-yes-install-6.8.1. NOT RUN until i681t passes and the owner says yes.
# install-6.8 (the install-6.8 lane, 26 Nov; PREPARED, NOT RUN by the lane): s4-slot-i67.sh with IMG = install-6.8 (xnu kit2
# 57af4d10 + QcomIris drv2 fe102779, kernel-dc d86c9ad1 (k2t, 0z275); addon-kit2-1 82d7b704 / 03d667c5; line
# install-6.8-args-tablet.toml 2efbd378 (872 B); ADT vm_compressor 4; built by install6-2/ip6-payload-v11.sh, out
# build-ip68.out) and its own record names (outside-*-install-s4-i688.txt, ro-baseline-after-s4-i688.txt). Writes ONLY the
# macos-boot range (as 6.7; no boot_b / ESP / U-Boot). Runs ONLY after the ONE i68t tablet test (q7 case i68t,
# install68-test-1; owner 26 Nov: one test boot, no i68u) PASSES the criteria of runs/install6-8/REPORT.md, and only with the
# owner's yes for THIS write, given as the first argument:  bash s4-slot-i68.sh --owner-yes-install-6.8
# The step backs up the installed 6.7 range (8d54da79) first: private/install-s0/s4-backup/<ts>-step1-write/macos-boot-before.img.
# Undo afterwards (a NEW owner yes): IMG=<that backup> IMG_SHA256=<its sha256> bash $I/s4/step1-macos-boot.sh
# --i-have-the-owners-yes --host tablet (see below). The s4-slot-i67.sh header follows.
# install-6.7 (the install-6.7 lane, 23 Nov; PREPARED, NOT RUN by the lane): s4-slot-i66.sh with IMG = install-6.7 (xnu install67
# e5fc84e3 kernel-dc 15e2e5c9 = install66 + lane C icess_ufswait=0 built in + lanes B/D/A off by default; addon-install67-1 = addon-install66-1
# f81f815a / 422312eb byte for byte; line install-6.4-args ff9a5734, unchanged; built by install6-2/ip6-payload-v10.sh) and its
# own record names (outside-*-install-s4-i67.txt, ro-baseline-after-s4-i67.txt). Runs ONLY after the i67t tablet test (q7 case
# i67t, install67-test-1; and i67u, the second boot) PASSES the criteria of runs/install6-7/REPORT.md, and only with the owner's
# yes for THIS write, given as the first argument:  bash s4-slot-i67.sh --owner-yes-install-6.7
# Undo afterwards (a NEW owner yes): the step's own backup, as for 6.6 (see below). The s4-slot-i66.sh header follows.
# install-6.6 (the install-6.6 lane, 23 Nov; PREPARED, NOT RUN by the lane): s4-slot-i65.sh with IMG = install-6.6 (xnu install66
# a5eef17f kernel-dc 7ee5002c + addon-install66-1 f81f815a / 422312eb + line install-6.4-args ff9a5734, unchanged; built by
# install6-2/ip6-payload-v9.sh, out build-ip66.out) and its own record names (outside-*-install-s4-i66.txt,
# ro-baseline-after-s4-i66.txt). Runs ONLY after the i66t tablet test (q7 case i66t, install66-test-1; and i66u, the second
# boot) PASSES the criteria of runs/install6-6/REPORT.md, and only with the owner's yes for THIS write, given as the first
# argument:  bash s4-slot-i66.sh --owner-yes-install-6.6
# Undo afterwards (a NEW owner yes): the step's own backup, as for 6.5 (see below). The s4-slot-i65.sh header follows.
# install-6.5 (the install-6.5 lane, 23 Nov; PREPARED, NOT RUN by the lane): s4-slot-i64.sh with IMG = install-6.5 (xnu install65
# bc37eae0 kernel-dc c103c079 + addon-install65-1 5a444919 / 422312eb + line install-6.4-args ff9a5734, unchanged; built by
# install6-2/ip6-payload-v8.sh, out build-ip65.out) and its own record names (outside-*-install-s4-i65.txt,
# ro-baseline-after-s4-i65.txt). Runs ONLY after the i65t tablet test (q7 case i65t, install65-test-1; and i65u, the second
# boot) PASSES the criteria of runs/install6-5/REPORT.md section 8, and only with the owner's yes for THIS write, given as the
# first argument:  bash s4-slot-i65.sh --owner-yes-install-6.5
# Undo afterwards (a NEW owner yes): the step's own backup, as for 6.4 (see below). The s4-slot-i64.sh header follows.
# install-6.4 (the install-6.4 lane, 23 Nov; PREPARED, NOT RUN by the lane): s4-slot-i63.sh with IMG = install-6.4 (xnu install64
# dbf0efb6 kernel-dc 574189d9 + addon-install64-1 1a857ee5 / 422312eb + line install-6.4-args ff9a5734; built by
# install6-2/ip6-payload-v7.sh, out build-ip64.out) and its own record names (outside-*-install-s4-i64.txt,
# ro-baseline-after-s4-i64.txt). Runs ONLY after the i64t tablet test (q7 case i64t, install64-test-1) PASSES and only with
# the owner's yes for THIS write, given as the first argument:  bash s4-slot-i64.sh --owner-yes-install-6.4
# Undo afterwards (a NEW owner yes): the step's own backup, as for 6.3 (see below).
# install-6.3 (Claude orchestrator, 21 Nov): s4-slot-i62e.sh with IMG = install-6.3 (gains1 95e95759 kernel-dc 39a2b0f8 + addon-gains1-1 2f9a6979, line install-6.3-args 4f3caca6); runs ONLY after the gk1 tablet test PASSES (D0 standing approval; owner "test and install all").
# install-6.2d (orchestrator cycle 4, 20 Nov; the D0 standing approval APPLIES: the m10i10 tablet test PASSED —
# the amplifier quiet (0 watermarks, 0 ReportCrashService lines), 0 WS kills, 0 PAC, the desktop held): copy of
# s4-slot-i62.sh with IMG = install-6.2d (the kernel c0d2b98 strong-pmk 13b53959 = dd1f865a + the cycle-4
# commit "bsd: deny-exec's default also stands in for reportcrashservice (install6)" + the 960-B line 1cdd8af2 +
# the TESTED add-on addon-install6-4 f9941c8a/25d39fe3) and its own record names
# (outside-*-install-s4-i64.txt, ro-baseline-after-s4-i64.txt).
# install lane S4: THE macos-boot write, in one tablet slot.
#   lock install-s4-1 -> outside v2 before (must be 5c286e82) -> step1 --dry-run -> step1 --i-have-the-owners-yes
#   -> outside v2 after (must still be 5c286e82) -> ro-baseline.sh (read only) -> unlock.
# Any failure before the write: unlock and stop. A failure at or after the write: the lock is KEPT and the slot stops.
# The step itself reads and backs up the current range to private/install-s0/s4-backup/<ts>-step1-write/macos-boot-before.img
# before writing; the undo (a NEW owner yes) is:
#   IMG=<that backup> IMG_SHA256=<its sha256> bash $I/s4/step1-macos-boot.sh --i-have-the-owners-yes --host tablet
set -u
[ "${1:-}" = --owner-yes-install-7.3 ] || { echo "REFUSED: the install-7.3 write needs the owner's yes for it as the first argument (--owner-yes-install-7.3)"; exit 9; }
S=${LEAD_DIR}
I=${ICELAND_ROOT}/build/install-s0
O=${ICELAND_ROOT}/build/runs/s8p/tablet
export IMG=${ICELAND_ROOT}/build/private/install-s0/install-7.3/macos-boot.img
export IMG_SHA256=a294439a18f7bb146421c22a062579eb3dcc2ecb930314545639748a53caf5ce
export RIMG='~/iceland-install/i730/macos-boot.img'   # the tablet's verified copy (put there by the orchestrator; sha checked by the writer)
PREV_SHA=8d206739d7dc92844703222bc6258e74499fa3248a613c31a68a46879be5d8b8   # install-7.2: what the range must hold now (the rollback image)
LOG=$I/s4/s4-slot-$(date +%Y%m%d-%H%M%S)-i730.log
exec > >(tee -a $LOG) 2>&1
echo "== S4 slot (install-7.3: macos-boot $IMG_SHA256 (see the build's inputs-sha256.txt for the kernel / add-on pins); line 4d7fa63a) $(date '+%F %T')"
[ -e ${ICELAND_ROOT}/build/runs/auto/TABLET-FIRST ] && pgrep -f 'auto-next|run-one' >/dev/null && { echo "the automated tablet queue runs: not now"; exit 8; }
touch $I/qemu/PAUSE
pgrep -f qemu-system-aarch64 >/dev/null && { echo "a QEMU guest runs: not now"; exit 8; }
bash $S/lead7/q7-s2.sh lock s4 || { echo "no tablet lock"; exit 6; }
stop_unlock() { echo "STOP before the write: $*"; bash $S/lead7/q7-s2.sh unlock s4; exit 1; }
[ "$(sha256sum $IMG | cut -d' ' -f1)" = $IMG_SHA256 ] || stop_unlock "the image is not the recorded sha256"
bash $S/s8p_outside_v2.sh before-install-s4-i730 | grep -E '^(outside|exit)'
grep -q '^outside: 5c286e82' $O/outside-before-install-s4-i730.txt || stop_unlock "outside v2 before is not 5c286e82"
echo "== dry run"
DRYLOG=$(mktemp /tmp/s4-i730-dry.XXXXXX)
bash $I/s4/step1-macos-boot-local683.sh --dry-run 2>&1 | tee $DRYLOG; rc=${PIPESTATUS[0]}
[ $rc = 0 ] || { rm -f $DRYLOG; stop_unlock "dry run exit $rc"; }
# install-7.0: the range must hold install-6.9 now, so the rollback image is the known one (a new guard; it only stops)
grep -q "^pre-write sha256 $PREV_SHA " $DRYLOG || { rm -f $DRYLOG; stop_unlock "the range does not hold install-7.2's $PREV_SHA: tell the owner"; }
rm -f $DRYLOG
echo "pre-write: install-7.2 $PREV_SHA (the rollback image)"
echo "== THE WRITE"
bash $I/s4/step1-macos-boot-local683.sh --i-have-the-owners-yes; rc=$?
echo "== write exit $rc"
[ $rc = 0 ] || { echo "STOP AFTER/AT THE WRITE (exit $rc): the lock stays; tell the orchestrator"; exit 2; }
bash $S/s8p_outside_v2.sh after-install-s4-i730 | grep -E '^(outside|exit)'
grep -q '^outside: 5c286e82' $O/outside-after-install-s4-i730.txt || { echo "STOP: outside v2 changed by the write: the lock stays"; exit 3; }
echo "== ro-baseline (read only)"
timeout 1500 ssh -o BatchMode=yes -o ConnectTimeout=8 tablet 'bash -s' < $S/install-fable/ro-baseline.sh > $I/s4/ro-baseline-after-s4-i730.txt 2>&1
grep -E '^(sha256 A|outside|boot_b|writable|STOP)' $I/s4/ro-baseline-after-s4-i730.txt | cut -c1-160
bash $S/lead7/q7-s2.sh unlock s4
rm -f $I/qemu/PAUSE
echo "== S4 done (install-7.3: macos-boot $IMG_SHA256 (see the build's inputs-sha256.txt for the kernel / add-on pins); line 4d7fa63a; macos-boot $IMG_SHA256) $(date '+%F %T')"
echo "ROLLBACK (a new owner yes): bash ${ICELAND_ROOT}/build/install-s0/install7-3/scripts/s4-slot-i720back-local.sh --owner-yes-rollback-7.2 (7.2 $PREV_SHA from ~/iceland-install/i720/macos-boot.img)"
