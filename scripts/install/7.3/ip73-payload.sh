#!/bin/bash
# install-6.9 (INST69 lane, 30 Nov; BUILT ONLY: no install, no tablet): a NEW COPY of install6-2/ip6-payload-v20.sh (that file
# is not edited) with: kernel kit2-all1 c7fb7c5f strong-pmk kernel-dc 89340288 (kit2-fix9 + kit2-ld + kit2-cam3 + kit2-stab2 (K2)
# + kit2-pud + kit2-uh11 + kit2-chk + the iceset sets, all words off by default); add-on addon-kit2-all1-1 ee79ed2a / 13553da5
# (GPU2 main + CAM3's camera kit); line install6-9/install-6.9-args-tablet.toml (62721de3 + the tablet-PASS words; v2 f53bdbea: iceusbh=469237687);
# OUT private/install-s0/install-6.9; ADT = 6.8.9's + CHK X1's /chosen syscfg-v2-data (runs/chk/lines/adt-variant-chk-syscfg.toml
# 8c677f83; chkor PASS 30 Nov, owner: apps open quickly). The kernel pin is env-swappable (KHEAD / KERNEL / KSHA, see below).
# Checks changed: (a) the kernel's built-in string now ends "text-fixup0=... icepon=1" (STAB C-S9 built in) and must carry no
# lane word (+ icedsp_stopfirst, iceset, icechk, the K2 / PUD / LD words); c7fb7c5's own pieces are asked for; (b) the line:
# the tablet-PASS words are required, icedsp_stopfirst / iceset / agx-cbwait / agx-wsbudget / keep_words / icecam_test /
# reset-after / reenter-uboot refused, len + 18 <= 970 (952 B, the boot line limit of STATE 0z421); (c) THE W1 BLOCKER:
# runs/s8/20261113-234556-s8-3-userdata/userdata.json (42c3333a) is gone (runs/restore1/REPORT.md); step 1's pre-check and
# step 9 now compare against install-6.8.9's own manifest private/install-s0/install-6.8.9/userdata/userdata.json, pinned
# 58549137 (6.8.9's SHA256SUMS), which build-ip689.out proved = W1 in every range except macos-boot and the data store header,
# AND against the W1 sha prefixes that build-ip689.out recorded; only macos-boot may differ now (same seed: the data store
# header must be the SAME). (d) the ADT dump must also equal 6.8.9's dump except boot-epoch. (e) the tool sha256s are recorded.
# Run: bash ${ICELAND_ROOT}/build/runs/heavy-lane.sh build bash <this file> (the build lane; TABLET-FIRST holds QEMU only).
# The v20 header follows.
# install-6.8.9 (INTEG-689 lane, 28 Nov): v19 with the kernel + add-on pins changed only + one kernel-string check block: kernel kit2-fix9 6befa87 drv2 strong-pmk a6fba8b6 (kit2-fix8 8a37770a: GAINS-28 B keystore + C BT LE mask on, D/E/F off; merged with kit2-usbh3 278e3c0b: USB host lanes, inert at the line's iceusbh=3), add-on addon-kit2-cikl1 102ef5e0 / 2c7663f3 (Photo Booth CIKL), line 62721de3 as 6.8.8, OUT install-6.8.9; ADT = 6.8.8's.
# install-6.8.8 (INTEG-688 lane, 27 Nov): v18 with the kernel pins changed only + one kernel-string check block: kernel kit2-fix7 c15bf22 drv2 strong-pmk 0077b846 (kit2-fix6 9bc8efac: the Wi-Fi join gaps + the progress-meter stop in NativeLegacyDisplay, merged with kit2-camfix 965d813d: camera SMMU accesses one ldr / str each), add-on addon-kit2-cam2 3c53b758 / 7a9d4f97 and line 62721de3 as 6.8.7, OUT install-6.8.8; ADT = 6.8.7's.
# install-6.8.7 (INTEG-687 lane, 27 Nov): v17 with the pins changed only: kernel kit2-fix5 18a330b drv2 strong-pmk 9ef827c9 (kit2-fix4 2ea5ff5d: 6 quick fixes + Wi-Fi menu + SMR read-back, merged with kit2-bt 8cd7789a: BT gains G1-G8, icecs_mac, icegpu_rpfault, icecpu_irqstat), add-on addon-kit2-cam2 3c53b758 / 7a9d4f97 (cam1 + CI 45922335480 tile skip), line install-6.8.7-args-tablet.toml 62721de3 (fa7df7b8's words), OUT install-6.8.7; ADT = 6.8.6's. No check changed.
# install-6.8.6 (MERGE-686 lane, 26 Nov): v16 with the pins changed only: kernel kit2-fix3 53bf23f drv2 strong-pmk b49318d9 (kit2-fix2 f6370bf6 wire limits + apfs_stats, merged with kit2-cam d8d445c9 camera slot picker + AE), add-on addon-kit2-cam1 91501f33 / 193a5c75, line install-6.8.6-args-tablet.toml fa7df7b8 (0154e54e + icecam=5), OUT install-6.8.6; ADT = 6.8.5's. No check changed.
# install-6.8.5 (FIX-685 lane, 26 Nov): v15 with the kernel pins only: kit2-fix2 f6370bf drv2 strong-pmk 9d99aab1 (83441ac + the user wire limits recomputed after the outside-span adoption: sound; + the sysctl fix), OUT install-6.8.5; add-on addon-kit2-2 274c8271 / 03d667c5 (runtime v2), line 0154e54e and ADT = 6.8.4's. No check changed.
# install-6.8.4 (BUILD-684 lane, 26 Nov): v13 with the kernel pins only: kit2-fix 83441ac drv2 strong-pmk 25a8fe1e (d470afe + AGX Query flag 2 owned-coherent, so Turnip offers the HOST_CACHED type GPU runtime v2's floor needs; CPU views stay write-combined), OUT install-6.8.4; add-on addon-kit2-2 274c8271 / 03d667c5 (runtime v2), line 0154e54e and ADT = 6.8.2's. No check changed.
# install-6.8.2 (FIX-682 lane, 26 Nov, STATE 0z285): v12 with the pins changed only: kernel kit2-fix d470afe drv2 strong-pmk 8b33900e (F2 ADSP SMMU slot picker), addon-kit2-2 274c8271 / 03d667c5 (vtsmoke + clips + bootlog out, lwquiet in), OUT install-6.8.2; the line stays install-6.8.1's 0154e54e.
# install-6.8.1 (orchestrator, 26 Nov, STATE 0z283): v11 with the line install-6.8.1-args-tablet.toml (6.8's minus gpu-bundle-system=1, now refused), OUT install-6.8.1.
# install-6.8 (the install-6.8 lane, 26 Nov; BUILT ONLY - the write is s4-slot-i68.sh, run only after the i68t and i68u tablet
# tests PASS the criteria of runs/install6-8/REPORT.md, under the owner's yes for this write): ip6-payload-v10.sh with the
# kernel, the line, the add-on defaults, OUT and the ADT variant changed (runs/install6-8/scripts/mk-payload-v11.py):
# xnu kit2 57af4d10 (kit1 a571f8c2 + g-mem + g-gpu + g-hw + icepac_check + text-fixup0 built in + psci any-core reset) linked
# with the QcomIris drv-2 object fe102779, strong-pmk kernel-dc d86c9ad1 (k2t, STATE 0z275); the line
# install-6.8-args-tablet.toml (2efbd378, 872 B: the kit2 test line - run control / diagnostics + the installed cpus=8
# icebatt=6 disp-sleep=1); addon-kit2-1 (82d7b704 / trust 03d667c5); OUT install-6.8; the ADT variant = the boot-epoch
# fallback + /defaults kern.vm_compressor = 4 (swap; k1-coll's adt-variant-k1-swap.toml, as k1v/k2t booted). The kernel
# check asks for kit2's built-in string (6.7's + the seven GOP words + acm_fastsim + text-fixup0 last) and kit2's pieces;
# the line check refuses diagnostic / lane A / watchdog words and asks for the owner-approved kit2 words. The v10 header follows.
# install-6.7 (the install-6.7 lane, 23 Nov; BUILT ONLY - the write is s4-slot-i67.sh, run only after the i67t (and i67u) tablet
# test PASSES the written criteria, under the owner's yes for this write): ip6-payload-v9.sh with ONLY the kernel and the add-on
# default dir changed - xnu install67 e5fc84e3 (install66 a5eef17f + lane C icess_ufswait=0 built in (the 4.1 s IOMedia wait back
# since install-6.4) + lane B native UFS, lane D gains, lane A diagnostics, all OFF by default; strong-pmk kernel-dc 15e2e5c9),
# addon-install67-1 (= addon-install66-1 byte for byte: f81f815a / trust 422312eb) - and OUT install-6.7. The line is
# install-6.4's, unchanged (ff9a5734). The kernel-strings check also asks for the built-in string's new end and refuses a
# built-in laneB/laneD/laneA word. The v9 header follows.
# install-6.6 (the install-6.6 lane, 23 Nov; BUILT ONLY - the write is s4-slot-i66.sh, run only after the i66t (and i66u) tablet
# test PASSES the written criteria, under the owner's yes for this write): ip6-payload-v8.sh with ONLY the kernel and the add-on
# defaults changed - xnu install66 a5eef17f (install65 bc37eae0 + MiniAppleKeyStore's keybag grace period answered as never
# (INT_MAX; aks_gp= on a line to change it): no screen lock after display sleep; strong-pmk kernel-dc 7ee5002c),
# addon-install66-1 (f81f815a / trust 422312eb: nolock v2 + memdiag v3.1 gated by icememdiag=1) - and OUT install-6.6. The
# line is install-6.4's, unchanged (ff9a5734). The kernel-strings check also asks for the install66 AKS grace line.
# The v8 header follows.
# install-6.5 (the install-6.5 lane, 23 Nov; BUILT ONLY - the write is s4-slot-i65.sh, run only after the i65t (and i65u) tablet
# test PASSES the written criteria, under the owner's yes for this write): ip6-payload-v7.sh with ONLY the kernel and the add-on
# defaults changed - xnu install65 bc37eae0 (install64 dbf0efb6 + native brightness icebl_ui=1 icebl_native=1 and the diagnostic
# loggers icedtr/icerender/icemem/iceiowl_log no longer built in; strong-pmk kernel-dc c103c079), addon-install65-1 (5a444919 /
# trust 422312eb: autofix v2.2 + transp v1) - and OUT install-6.5. The line is install-6.4's, unchanged (ff9a5734). The
# kernel-strings check also asks for the install65 built-in words and REFUSES a built-in string that still carries a logger.
# The v7 header follows.
# install-6.4 (the install-6.4 lane, 23 Nov; BUILT ONLY - the write is s4-slot-i64.sh, run only after the i64t tablet test
# PASSES and with the owner's yes for this write): ip6-payload-v6.sh with ONLY the kernel, the line and the add-on defaults
# changed - xnu install64 dbf0efb6 (render1 6188f576 = r8g's kernel + icewi_any=1 icesched=1 icehid_power=2 built in;
# strong-pmk kernel-dc 574189d9), the line install-6.4-args-tablet.toml (ff9a5734, 967 B), addon-install64-1 (1a857ee5 /
# trust 422312eb) - and OUT install-6.4. The kernel-strings check also asks for the install64 built-in words. The v6 header follows.
# install-6.3 (Claude orchestrator, 21 Nov; the all-gains kit; written only after the gk1 tablet test PASSES - D0 standing
# approval + the owner "test and install all"): ip6-payload-v5.sh with ONLY the kernel changed - xnu gains1 95e95759 (strong-pmk
# kernel-dc 39a2b0f8) - and OUT install-6.3. The add-on is a parameter: addon-gains1-1. The v5 header follows.
# install-6.2e (Claude orchestrator, 20 Nov; written only after the e62t tablet test PASSES - the D0 standing approval): a copy of
# ip6-payload-v4.sh with ONLY the kernel changed - xnu install6 7d548777 (c0d2b98 + "icenet: ask again for the radio address while
# en0 is still attaching": the DHCP race of macos-diag-1) - and OUT install-6.2e. The add-on is a parameter: addon-install6-8
# (0c61d01b = install6-4 + the PC key job + the password-job prune). The original v4 header follows.
# install-6.2d (orchestrator cycle 4, 20 Nov; the tablet test PASSED - m10i10/install6-a3-10: the amplifier
# QUIET, 0 watermarks, 0 ReportCrashService lines; the D0 standing approval's write condition met): a copy of
# ip6-payload-v3.sh with ONLY the kernel changed - the c0d2b98 kernel (dd1f865a + the cycle-4 commit:
# "bsd: deny-exec's default also stands in for reportcrashservice (install6)" - ReportCrashService joins the
# compiled NATIVE_DENY_EXEC_DEFAULT, the exec chokepoint + the unixnu-absentd stand-in, proven on hardware).
# The add-on of record stays addon-install6-4 (the TESTED config, the m10i10 A/B: the store already carries the
# static wallpaper so the v1 job takes its 'already' branch; the sshd v2.1, autofix v2, audioprune jobs as
# staged). The kernel-strings check EXTENDED with the deny-exec default's new tail.
# OUT private/install-s0/install-6.2d.
# usage: [OUT=DIR] [DRY=1] bash ip6-payload-v4.sh
# Run it through `bash ${ICELAND_ROOT}/build/runs/heavy-lane.sh build <cmd>`: mk-userdata.py hashes ~17 GB.
set -euo pipefail
export MTOOLS_SKIP_CHECK=1 TZ=UTC
HERE=$(cd "$(dirname "$0")" && pwd)
B=${ICELAND_ROOT}/build
# install-7.0 (INSTALL70 lane, 01 Dec): a NEW COPY of install6-9/scripts/ip69-payload.sh (not edited). Changes: line
# install7-0/install-7.0-args-tablet.toml (allg1 / all1dp tested line minus run-only words, e01-mk-line70.py); kernel kit2-all
# b5294060 kernel-dc e0c4f1e3; add-on nm2-1 817222e9 / 65f5b992; PREV = install-6.9 (installed 30 Nov, eb15fc8c); the kernel's
# built-in / set checks read through runs/size1/patches/iceset-words.py (the built-in string moved into PE_builtin_boot_args);
# the line checks follow the tested allg1 line (iceset=10, agx-set=1, icedsp_stopfirst=1, iceusbh=469237683 are tested words).
TOMLNAME=install-7.3-args-tablet.toml   # install-7.3: 7.2 98e2e512 + icegpu_uifloor=1000
ARGSF=$B/install-s0/install7-3/$TOMLNAME   # install-7.3 (e01-mk-line73.py)
ARGSSHA=${ARGSSHA:?}
OUT=${OUT:-$B/private/install-s0/install-7.3}
PREV=$B/private/install-s0/install-7.2                            # install-7.3: the installed kit (7.2)
PREVJSONSHA=01ea1fd68a28c49e6f4a548b8a56d9e4bf90a6efa0bac0e55c7a8ec8896283c8   # 7.2 userdata.json
PREVMBSHA=8d206739d7dc92844703222bc6258e74499fa3248a613c31a68a46879be5d8b8     # 7.2 macos-boot.img = what the tablet holds
ICESETW=$B/runs/size1/patches/iceset-words.py
# install-6.9 (coordinator, 30 Nov: chkor PASS, apps open quickly): CHK X1's variant = the k1 swap variant + /chosen
# syscfg-v2-data (an empty SysCfg v2 header, 24 B), the tablet route's form of the loader's adt-syscfg=1. It replaces the
# plain k1 swap variant (eeebc0ad) of 6.8.x.
SWAPVAR=$B/runs/chk/lines/adt-variant-chk-syscfg.toml
SWAPVARSHA=8c677f831a183402a9b96c8234d6805e4f0b5c0423e84cf5d8b4b22055cd027a
K2TDUMP=$B/private/w2-kits/kit-k2-kit-1/adt-dump.txt             # install-6.8: k2t's kit ADT dump (the reference)
VARF=$HERE/install73-adt-variant.toml  # install-6.9: its own generated variant file (boot-epoch + swap), as 6.8's
DRY=${DRY:-0}
D=$B/runs/merge8/kit/device                                    # today's tablet kit device dir (merge8)
C1=$B/c1; C1B=$B/c1b
T=$C1B/tools; U=$C1B/unixnu-dff2765; SRC=$C1B/work/src
UNIXNU_EFI=$C1/out/package-log/Build/UniXNU/DEBUG_CLANGPDB/AARCH64/UniXNU.efi
UNIXNU_EFI_REF=04382dbfd05a6ec4fe6c6e0745e61fea0f3dae34d9c0ac2331d529aeeaf8af9e   # install-1's (recorded, not pinned)
# install-6.9: THE KERNEL PIN (swap it for a later kit2-all1 head, e.g. with CHX folded, once that head passes its QEMU bars):
#   KHEAD=<8 hex> KERNEL=<its build-<head>-drv2-strong-pmk/kernel-dc/kernel.macho> KSHA=<its sha256> REBUILD=1 bash b01-build.sh
# then e03-pin-slot.sh puts the new macos-boot sha256 into s4-slot-i690-local.sh. Default: 642f4b87 (coordinator, 30 Nov:
# c7fb7c5f + kit2-chx 47905bdf folded, all CHX words off; iceset set 1 without icedsp_stopfirst; built 30 Nov 00:42).
# Earlier pin: c7fb7c5f build-c7fb7c5-drv2-strong-pmk 89340288f37b587c892f02766b419c88967dbb7345dcb824138a60854e4d42f9.
KHEAD=${KHEAD:-83ad67cd}
KERNEL=${KERNEL:-$B/private/kit2-gpu/build-83ad67c-lxpwr-drv2-strong-pmk/kernel-dc/kernel.macho}   # xnu kit2-dpa3 (kit2-g3 + DPA1-3), lxpwr drv2 strong-pmk
KSHA=${KSHA:-d8d64e6b09410df91e56c042a9b1853ff311c3e4e6c108334df01abafbdc265f}
# THE ADD-ON PIN is swappable the same way (lane PBV's Photo Booth add-on, when READ-BACK PASS and tablet-tested):
#   ADDON_DIR=<private/install6-gpu/addon-...> ADDON_SHA256=<gpu.addon sha256> TRUST_SHA256=<trustcache.bin sha256> (+ KHEAD/...)
[[ "$KHEAD" =~ ^[0-9a-f]{8}$ ]] && [[ "$KSHA" =~ ^[0-9a-f]{64}$ ]] || { echo "KHEAD (8 hex) / KSHA (64 hex) malformed"; exit 3; }
SEED=$B/private/install-s0/seeds/seed-install-61g-cam/data-seed.dbr
SEEDSHA=c8badfb1ab540da842ca5b64e744cd72a641a3794678966b06b212de491ee5a1
DB=$B/install-s0/c1tree/build/DarwinBoot/DEBUG_CLANGPDB/AARCH64/DarwinBoot.efi
DBSHA=82497874ee2d18aac8bc21b8b8e6faf7018d0d4bbdb259c7232282ac53f12864
POLICIES=$(ls -d $B/runs/s8/2026*-s8-1-userdata | tail -1)/root-policies-header-only.bin
POLSHA=71e15031dc861a4f4b17823fd235e06e552b5feb311cfa23351734cb301f277c
DBRTOOLS=$B/install-s0/qemu/scripts/dbr-tools.py
CHECKLINE=$B/install-s0/seed/check-line-storage.py
MKU=${ICELAND_ROOT}/research/hakios-macos/base/tools/iceland/mk-userdata.py
SEED2G=$B/private/install-s0/qemu-img/seed-2g.raw                 # a 2 GiB raw seed: mk-userdata.py's only identity
# install-6.9: W1's manifest (runs/s8/20261113-234556-s8-3-userdata/userdata.json, 42c3333a) is GONE (runs/restore1/REPORT.md
# "Still missing" 1). Its stand-in: install-6.8.9's own manifest (PREV above), pinned by sha256, whose ranges build-ip689.out
# compared with W1 ("SAME as W1" for every range but macos-boot and data:store-header+bitmap). W1 is no longer read.
PREVJSON=$PREV/userdata/userdata.json
ADDON_DIR=${ADDON_DIR:-$B/private/install6-gpu/addon-kit2-g3-1}   # install-7.3: G3 add-on (7.2 had the NM2 add-on)
ADDON_SHA256=${ADDON_SHA256:-63de8aab1787fd01b0ce24ea596aebe2751ae8fc296bb972594a57164b30e360}
TRUST_SHA256=${TRUST_SHA256:-a70bb0834f84e727ba660bf3f36c50545c7a1ba580e5ef46cdcc29763903e369}
# the two write roots (mode 700 for the private one); nothing is written elsewhere
case "$OUT" in "$B/install-s0/"*|"$B/private/install-s0/"*) ;; *) echo "OUT must be under install-s0/ or private/install-s0/"; exit 3;; esac

echo "== 0 the add-on parameters (the add-on of record: addon-install6-4, the sshd v2.1 + autofix v2 + prune + wallpaper jobs are IN it)"
[ -n "${ADDON_DIR:-}" ] && [ -n "${ADDON_SHA256:-}" ] && [ -n "${TRUST_SHA256:-}" ] || {
	echo "REFUSED: set ADDON_DIR, ADDON_SHA256 and TRUST_SHA256 (the GPU add-on is a parameter)"; exit 3; }
ADDON=$ADDON_DIR/gpu.addon; TRUST=$ADDON_DIR/trustcache.bin
for f in "$ADDON" "$TRUST"; do [ -f "$f" ] || { echo "REFUSED: no $f"; exit 3; }; done
for h in "$ADDON_SHA256" "$TRUST_SHA256"; do [[ "$h" =~ ^[0-9a-f]{64}$ ]] || { echo "REFUSED: '$h' is not a full sha256"; exit 3; }; done
[ "$(sha256sum "$ADDON" | cut -d' ' -f1)" = "$ADDON_SHA256" ] || { echo "REFUSED: $ADDON is not $ADDON_SHA256"; exit 3; }
[ "$(sha256sum "$TRUST" | cut -d' ' -f1)" = "$TRUST_SHA256" ] || { echo "REFUSED: $TRUST is not $TRUST_SHA256"; exit 3; }
[ "$(head -c8 "$ADDON")" = NGPUADD2 ] || { echo "REFUSED: $ADDON does not start with NGPUADD2"; exit 3; }
echo "variant: install-6.2 (line $TOMLNAME, OUT $OUT)"
echo "add-on: $ADDON $ADDON_SHA256 ($(stat -c %s "$ADDON") B)"
echo "trust:  $TRUST $TRUST_SHA256 ($(stat -c %s "$TRUST") B)"

echo "== 1 the inputs (every sha256 verified; any mismatch stops here)"
[ -f "$KERNEL" ] && [ "$(sha256sum "$KERNEL" | cut -d' ' -f1)" = "$KSHA" ] || { echo "the kernel is not $KSHA"; exit 1; }
[ -f "$SEED" ] && [ "$(sha256sum "$SEED" | cut -d' ' -f1)" = "$SEEDSHA" ] || { echo "the data seed is not $SEEDSHA"; exit 1; }
[ -f "$DB" ] && [ "$(sha256sum "$DB" | cut -d' ' -f1)" = "$DBSHA" ] || { echo "DarwinBoot.efi is not $DBSHA"; exit 1; }
[ -f "$UNIXNU_EFI" ] || { echo "no $UNIXNU_EFI"; exit 1; }
UNIEFI_SHA=$(sha256sum "$UNIXNU_EFI" | cut -d' ' -f1)
[ -f "$ARGSF" ] && [ "$(sha256sum "$ARGSF" | cut -d' ' -f1)" = "$ARGSSHA" ] || { echo "the args line is not $ARGSSHA"; exit 1; }
[ -f "$POLICIES" ] && [ "$(sha256sum "$POLICIES" | cut -d' ' -f1)" = "$POLSHA" ] || { echo "the policies are not $POLSHA"; exit 1; }
[ -f "$SWAPVAR" ] && [ "$(sha256sum "$SWAPVAR" | cut -d' ' -f1)" = "$SWAPVARSHA" ] || { echo "the k1 swap ADT variant is not $SWAPVARSHA"; exit 1; }
python3 -I - "$POLICIES" <<'PY' || exit 1                          # UniXNU payload.py's checks, as mk-login-kit.sh
import struct, sys
b = open(sys.argv[1], 'rb').read()
magic, version, count, total = struct.unpack_from('<8sQQQ', b)
if magic != b'VROOTB01' or version != 1 or not 1 <= count <= 16 or total != len(b):
    raise SystemExit('%s: not a VROOTB01 version 1 bundle of its own size' % sys.argv[1])
print('policies: VROOTB01, %d envelopes, %d B' % (count, total))
PY
[ -f "$SEED2G" ] && [ "$(stat -c %s "$SEED2G")" = 2147483648 ] || { echo "no 2 GiB $SEED2G (mk-userdata.py's raw seed)"; exit 1; }
[ -f "$D/board.toml" ] && [ -d "$D/dts" ] || { echo "no device dir $D"; exit 1; }
# install-6.9: the pre-check of the W1 manifest becomes the pinned install-6.9 manifest + its macos-boot (the rollback image)
[ -f "$PREVJSON" ] && [ "$(sha256sum "$PREVJSON" | cut -d' ' -f1)" = "$PREVJSONSHA" ] || {
	echo "no install-7.2 manifest $PREVJSON with sha256 $PREVJSONSHA (the W1 stand-in)"; exit 1; }
[ -f "$PREV/macos-boot.img" ] && [ "$(sha256sum "$PREV/macos-boot.img" | cut -d' ' -f1)" = "$PREVMBSHA" ] || {
	echo "install-7.2's macos-boot.img is not $PREVMBSHA (the rollback image must be intact)"; exit 1; }
python3 -I - "$PREVJSON" "$PREVMBSHA" <<'PY' || exit 1
import json, sys
m = json.load(open(sys.argv[1]))
r = {x['name']: x for x in m['ranges']}
if r['macos-boot']['sha256'] != sys.argv[2]:
    raise SystemExit('install-7.2 manifest: its macos-boot range is not its macos-boot.img')
print('install-7.2 manifest: %d ranges, macos-boot %s = the installed image (the W1 stand-in)' % (len(r), sys.argv[2][:16]))
PY
echo "W1 stand-in: $PREVJSON $PREVJSONSHA"
for f in "$T/mk_adt.py" "$T/mk_payload.py" "$T/adt_tool.py" "$T/db_parse_kernel.py" "$DBRTOOLS" "$CHECKLINE" "$MKU"; do
	[ -f "$f" ] || { echo "no tool $f"; exit 1; }
done
echo "kernel:     $KSHA ($KERNEL)"
echo "data seed:  $SEEDSHA ($SEED)"
echo "DarwinBoot: $DBSHA ($DB)"
echo "UniXNU.efi: $UNIEFI_SHA ($UNIXNU_EFI)$( [ "$UNIEFI_SHA" = "$UNIXNU_EFI_REF" ] && echo ' = install-1'"'"'s 04382dbf' || echo ' (DIFFERS from install-1'"'"'s 04382dbf)')"
echo "args line:  $ARGSSHA ($ARGSF)"
echo "policies:   $POLSHA ($POLICIES, $(stat -c %s "$POLICIES") B)"
# the kernel's proven pieces (the install-6.2 lineage; the doze strings and the E3 labels prove THIS binary)
python3 -I - "$KERNEL" "$ICESETW" <<'PY' || exit 1
import subprocess, sys
out = subprocess.run(['strings', '-a', sys.argv[1]], capture_output=True).stdout
for p in (b'NativeIcelandUfs: LUN 0', b'LUN 0 open to the kernel', b'owner Data: daemons view %s at %s',
          b'agx: %s opens type %#x', b'NativeIcelandUfs: Data %s',
          b'gpu-addon: ci-headers', b'vroot-page-cache',
          b'com.apple.ReportCrashService', b'com.apple.diagnosticservicesd',
          b'visualintelligence,ReportCrashService',
          b'icetouch_doze', b'asked back into doze',   # install-7.0: icetouch_doze=3 is a line word now (not built in)
          b'icenoaerial=1 icewi_any=1 icesched=1 icehid_power=2',
          b'icehid_power=2 icebl_ui=1 icebl_native=1 icefw_addon=1 icewl_hdr=1 icess_ufswait=0',
          b'icebl: native: kern.hv_vmm_present read by corebrightnessd', b'force-brightness-control',
          b'configuration answered: grace period %u%s', b'never: no screen lock after display sleep', b'aks_gp'):
    if p not in out:
        raise SystemExit('the kernel has no %r' % p)
# install-7.0: the built-in string is read through iceset-words.py (PE_builtin_boot_args; plain strings no longer shows it)
import json as _j
_r = _j.loads(subprocess.run(['python3', '-I', sys.argv[2], sys.argv[1], '--line', 'iceset=10', '--json'],
                             capture_output=True, text=True, check=True).stdout)
words = [w.encode() for w in _r['words'] if _r['from'][w] == 'built-in']
_s2 = sorted(w for w in _r['words'] if _r['from'][w] == 'set2-kern')
if _s2 != sorted(['icedsp_irq=1', 'icewifi_irq=1', 'iceusb_tiers=1', 'iceusb_irq=1', 'icebt_irq=1', 'icetherm_irq=1',
                  'icevideo_park=1', 'icevideo_irq=1', 'icegpu_dcvs_park=1', 'iceramp=1']):
    raise SystemExit('iceset set 2 is not the ten gains: %r' % _s2)
print('iceset set 2 = the ten gains (icedsp_irq ... iceramp); set 4 = %d kernel words' % sum(1 for w in _r['words'] if _r['from'][w] == 'set4-kern'))
# install-7.0: kit2-all's built-in ends ... text-fixup0 icepon=1 icewdt=2 icewdt_bark=20 (the tested allg1 kernel); the
# 6.9 end check below reads the part before the two watchdog words
if words[-2:] == [b'icewdt=2', b'icewdt_bark=20']: words = words[:-2]
else: raise SystemExit('the kit2-all built-in does not end with icewdt=2 icewdt_bark=20')
for w in (b'icedtr=1', b'icerender=10', b'icemem=5', b'iceiowl_log=1'):
    if w in words:
        raise SystemExit('the built-in string still carries %r' % w)
# install67: icess_ufswait=0 is built in; no laneB / laneD / laneA word is built in (all off by default)
# install-6.8 (kit2): the built-in string = 6.7's + the seven GOP words + acm_fastsim=1 + the two debug modes + text-fixup0 LAST,
# so the install line may leave out every one of them (and icefw_addon=1 / icewl_hdr=1, built in since install65)
if b'icess_ufswait=0' not in words:
    raise SystemExit('the built-in string has no icess_ufswait=0')
# install-6.9: kit2-stab's C-S9 puts icepon=1 (read-only PON log, stabr PASS) after text-fixup0
if words[-2:] != [b'text-fixup0=dyld_shared_cache_arm64e.03,5de1134,08060037,1f2003d5', b'icepon=1']:
    raise SystemExit('the built-in string does not end with text-fixup0 + icepon=1 (the kit2-all1 built-in)')
for w in (b'offline-legacy-register=1', b'offline-legacy-validate=1', b'offline-legacy-transfer=1', b'offline-legacy-cpu-present=1',
          b'offline-legacy-pm=1', b'offline-legacy-phase=4', b'offline-legacy-unit-scale=2', b'icefw_addon=1', b'icewl_hdr=1',
          b'acm_fastsim=1', b'gpu-addon=1'):
    if w.decode() not in _r['words']:
        raise SystemExit('the kit2 built-in string / sets lack %r (the install line leaves it out)' % w)
for p in (b'pac: per-core check at %llu s', b'icesdam=1: running written', b'native-ufs-wb=1: wb %u->%u',
          b'icebl: idle: the panel dark after %u min without touch or key (iceidle_panel)',
          b'owner Data: gpu-bundle-system=1', b'icewk_vt=1', b'LEFT OUT (icewk_map=1)', b'icetb24: user timebase type',
          b'icegpu: api: hang restart', b'bootmem: %s', b'NativeAdrenoGpuPublished',
          b'the boot processor does not answer: PSCI SYSTEM_RESET from here'):
    if p not in out:
        raise SystemExit('the kernel has no kit2 piece %r' % p)
for w in words:
    if w.split(b'=')[0] in (b'iceufs_native', b'iceufs_qd', b'iceufs_irq', b'iceufs_ah8', b'iceld', b'icebt4', b'icebt_t0', b'iceadsp_share',
                            b'icetone', b'icevideo', b'aks_peruser', b'icedisp_pace', b'icedtr_scanw', b'icedtr',
                            # install-6.9: kit2-all1's lane words are line words only (the line picks the tablet-PASS ones)
                            b'iceset', b'icechk', b'icedsp_stopfirst', b'icepcie_force', b'icegpu_eco25', b'icegpu_restart',
                            b'icegpu_hangtest', b'icecam_cam3', b'icecam_test', b'iceusbh', b'iceusbh_ma', b'icedpu_ssip',
                            b'icewifi_scanprio', b'iceiris_seek', b'iceiris_buf', b'icebcopy_bounce', b'icefb_finfo',
                            b'icecpu_keyboost', b'icepmap_batch', b'icekdp_usb', b'icecpufeat', b'icertc_pub', b'icecpu_shed',
                            b'icegpu_tlbkeep', b'icegpu_subchk', b'agx-glbundle', b'gpu-bundle-system',
                            b'iceagx_ccprobe', b'iceagx_cc', b'iceagx_rosnoop', b'icesched_2pl'):   # + CHX (642f4b87)
        raise SystemExit('the built-in string carries the lane word %r (must stay off)' % w)
print('install65: built-in string %d words, ends %s; no icedtr / icerender / icemem / iceiowl_log' % (len(words), words[-1].decode()))
print('kernel strings: NativeIcelandUfs (LUN 0, Data), the LUN 0 reader, gpu-addon-daemons, AGXAccelerator present;')
print('                the new routes: gpu-addon: ci-headers (icewl_hdr) + vroot-page-cache (icewl_root) present;')
print('                the E3 labels + the cycle-4 deny-exec default tail (visualintelligence,ReportCrashService);')
print('                the doze: icetouch_doze (the gate) + the ask-back message + the built-in icetouch_doze=3')
print('                install64: the built-in icenoaerial=1 icewi_any=1 icesched=1 icehid_power=2')
print('                install65: the built-in icebl_ui=1 icebl_native=1 icefw_addon=1 icewl_hdr=1 + the icebl: native strings')
print('                install66: the AKS configuration line (grace period never, aks_gp)')
print('                install67: icess_ufswait=0 built in; no iceufs_native / iceld / icebt4 / iceadsp_share / icetone / icevideo / aks_peruser / icedisp_pace / icedtr built in')
print('                install-6.8: kit2 built-in (7 GOP words, icefw_addon, icewl_hdr, acm_fastsim, text-fixup0 last) + per-core PAC, icesdam, WriteBooster, idle panel, gpu-bundle-system, icewk, timebase-user, GPU restart, bootmem, D3 ids, psci any-core reset')
PY

# install-6.8.8: kit2-fix7's pieces (kit2-fix6: the Wi-Fi join gaps, the progress-meter stop in NativeLegacyDisplay; kit2-camfix: the camera's apps SMMU line)
for s in 'associate requested (security %s, auth %u/%#x)' 'icewifi_menu_gaps=%#x: TKIP/WPA card bits %s' "NativeLegacyDisplay: the first picture: the kernel's progress meter stopped (iceprogress_stop=1)" "smmu: apps SMMU %#lx (1 MB, as the ADSP's) at %#lx; ID0 %#x ID1 %#x"; do
	strings -a "$KERNEL" | grep -cF -- "$s" > /dev/null || { echo "the kernel has no '$s': not kit2-fix7"; exit 1; }
done
echo "kernel strings: kit2-fix7 (associate requested, icewifi_menu_gaps, the progress-meter stop in NativeLegacyDisplay, the camera's apps SMMU line)"

# install-6.9: kit2-fix9's pieces (kit2-fix8: GAINS-28 B keystore, C BT LE mask, D icepon, F iceswap; kit2-usbh3: the USB host lanes behind iceusbh)
for s in 'MiniAppleKeyStore: %s answers: state flags 0x%x, lock state %d' ' (QcaBluetooth #6 mask 0x0086fa7f ORed here: icebt_lemask 0x20)' 'icepon: the arbiter is not set up: no ponlog' 'iceswap: every %u s until %u s after boot' "iceusbh: USBH-D (Fedora's host steps): vbus-now %u, repeater tune %u, dwc3 host bits %u, USB3 PHY %u" 'iceusbh: apple: AppleUSBXHCI %s (%d)%s'; do
	strings -a "$KERNEL" | grep -cF -- "$s" > /dev/null || { echo "the kernel has no '$s': not kit2-fix9"; exit 1; }
done
echo "kernel strings: kit2-fix9 (the macOS keystore answer, QcaBluetooth #6 LE mask, icepon, iceswap, USBH-D host steps, AppleUSBXHCI on our DWC3)"

# install-6.9: kit2-all1 c7fb7c5's pieces behind the line's new words (PORTON, STAB, CAM3) + the iceset sets (inert without iceset=)
for s in 'iceusbh: uh10: pm floor %s: desire %u -> %u (driver %u device %u)' 'iceusbh: UH11: devon' \
	'icegpu: icegpu_eco25=1: TPL1_DBG_ECO_CNTL1 gets bit 25' 'pipe cbcr (icepcie_force=1)' \
	'icecam: svc: CAM3 words (icecam_cam3 %#x): bufs %u, re-arm %u ms, trace %u, catch-up %u, bcm %u, phyrst %u' \
	'icepon: ponlog ptr' 'agx-usecount=cb agx-present-sync=1 agx-bindcache=1 agx-cbsched=1 log-gpu=1'; do
	strings -a "$KERNEL" | grep -cF -- "$s" > /dev/null || { echo "the kernel has no '$s': not kit2-all1 c7fb7c5"; exit 1; }
done
echo "kernel strings: kit2-all1 (PORTON pm floor, UH11, icegpu_eco25, icepcie_force, CAM3 words, icepon, the iceset set 1)"

echo "== 2 the line: the pinned args file, its words, and check-line-storage.py"
python3 -I - "$ARGSF" <<'PY' || exit 1
import sys, tomllib
words = tomllib.load(open(sys.argv[1], 'rb'))['payload']['kernel_args']
bad = {'reenter-uboot', 'reset-after', 'outside-memtest', 'iceufs_sha', 'uc-trace', 'soft-gpu', 'sheng-data-reset', 'epoch',
       'icewdt', 'icewdt_test', 'icegpu_hangtest', 'icememdiag', 'icedtr', 'icerender', 'icemem', 'iceiowl_log', 'icegst', 'keep_words',
       'icespot', 'icecrash', 'metal-encode', 'icecpu_hold1', 'tu-cb', 'icedisp_pace', 'icedtr_scanw', 'platform-sleep', 'gpu-bundle-system',
       # install-7.0: test-only / run-only / not on the tested allg1 line (icedsp_stopfirst, iceset, iceufs_ah8 ARE tested now)
       'icechk', 'agx-cbwait', 'agx-wsbudget', 'agx-surface64', 'agx-glbundle', 'agx-scan-deadline',
       'icecam_test', 'icegpu_restart', 'iceusbh_at', 'iceusbh_u3ms', 'icekdp_usb', 'icetone', 'icerec',
       'icedpu_ssip', 'icewifi_scanprio', 'iceiris_seek', 'iceiris_buf', 'icebcopy_bounce', 'icefb_finfo', 'icecpu_keyboost',
       'icepmap_batch', 'icecpufeat', 'icertc_pub', 'icecpu_shed', 'icegpu_tlbkeep', 'icegpu_subchk', 'nvram-sys', 'adt-syscfg',
       'iceagx_ccprobe', 'iceagx_cc', 'iceagx_rosnoop', 'icesched_2pl', 'agx-cishaderwrite',
       'icewilog', 'icedp_census', 'icedp_i2ctest', 'icecallout', 'icewifi_ps', 'dadawifi_pcie'}
hits = [(i, w) for i, w in enumerate(words) if w.split('=', 1)[0] in bad]
if hits:
    raise SystemExit('REFUSED: the args file carries %r' % (hits,))
# install-7.0: the words must be EXACTLY allg1's tested line (0bfcd070) minus the eight run-only words, in its order
import hashlib
_src = '${ICELAND_ROOT}/build/runs/all/lines/s1-all1-args-tablet.toml'
if hashlib.sha256(open(_src, 'rb').read()).hexdigest() != '0bfcd0706aa3be4e08bd146b2e11eae1bdb37c770d68e2f8cacfe6804a2bc30a':
    raise SystemExit('allg1 line is not 0bfcd070')
_t = tomllib.load(open(_src, 'rb'))['payload']['kernel_args']
_ro = ['reset-after=780', 'reenter-uboot=1', 'icegst=240', 'icedtr=1', 'icewilog=2', 'icedp_census=1', 'icedp_i2ctest=1', 'icecallout=3']
if words != ['icedp_rate_try=hbr2' if w == 'icedp_rate=2700' else w for w in _t if w not in _ro] + ['icekit3=59', 'icedpa=79', 'icegpu_uifloor=1000']:   # install-7.3: 7.2 + icegpu_uifloor=1000
    raise SystemExit('REFUSED: the args file is not allg1 0bfcd070 minus the run-only words')
print("args file = allg1 0bfcd070 minus %s, rate word hbr2 (7.0b), + icekit3=59 (7.1) + icedpa=79 (7.2) + icegpu_uifloor=1000 (7.3)" % " ".join(_ro))
need = ['iceidle_lock=0', 'iceufs_part=userdata', 'gpu-addon=1', 'ca-free-wakeup=1', 'ca-triple-buffer=1',
        'exec-log=0', 'stderr-log=0', 'icesnd_loud=1', 'iceusb=1', 'icegpu=6', 'icegpu_persist=1', 'icegpu_metal=1',
        'iceagx_client=1', 'gpu-addon-daemons=1', 'native-source-storage=1', 'icewl_root=8', 'iceautofix=1', 'icetouch_doze=3',
        'iceset=10', 'icedp=191', 'icedp_s3=1', 'icedp_out=3', 'icedp_rate_try=hbr2', 'iceusbh=469237683', 'agx-set=1']
# v2: the GPU word is exactly one of agx-usecount=cb (addon-kit2-all1-1) / agx-set=1 (GPU3's addon-kit2-set-1, owner 1a); with
# agx-set=1 its own parts (agx-usecount, agx-present-sync, agx-bindcache, agx-cbsched, agx-cbwait) must not be on the line too
g = [w for w in words if w in ('agx-usecount=cb', 'agx-set=1')]
if len(g) != 1:
    raise SystemExit('REFUSED: the line needs exactly one of agx-usecount=cb / agx-set=1, has %r' % (g,))
# install-7.0: allg1 / all1dp tested agx-set=1 with agx-bindcache=0 agx-cbsched=0 (add-on nm2-1): kept as tested
print('GPU word: %s (+ agx-bindcache=0 agx-cbsched=0 as tested)' % g[0])
usbh = [int(w.split('=', 1)[1], 0) for w in words if w.split('=', 1)[0] == 'iceusbh']
if len(usbh) != 1:
    raise SystemExit('REFUSED: %d iceusbh words' % len(usbh))
u = usbh[0]
if u & 0x4000000:
    raise SystemExit('REFUSED: iceusbh %#x carries RESUME (0x4000000, a new kind of hardware write)' % u)
if u & ~0x1bf7ffb7:
    raise SystemExit('REFUSED: iceusbh %#x has bits outside uh11d\'s tablet-PASS 0x1bf7ffb7: %#x' % (u, u & ~0x1bf7ffb7))
if u != 469237683:
    raise SystemExit('REFUSED: iceusbh %#x is not the DP-tested 0x1bf7ffb3' % u)
print('iceusbh %#x: = all1dp / allg1 tested (uh11d 0x1bf7ffb7 minus 0x4), no RESUME' % u)
miss = [w for w in need if w not in words]
if miss:
    raise SystemExit('REFUSED: the args file lacks %r' % (miss,))
print('args file: %d words, none of %s; has %s' % (len(words), ', '.join(sorted(bad)), ' '.join(need)))
PY
python3 -I "$CHECKLINE" "$ARGSF" --seed "$SEED" > "$HERE/.check-line-args.txt" || {
	cat "$HERE/.check-line-args.txt"; echo "check-line-storage.py did not say OK for the args file"; exit 1; }
sed 's/^/check-line-storage(args file): /' "$HERE/.check-line-args.txt"; rm -f "$HERE/.check-line-args.txt"

echo "== 3 the Data seed (packed, > 2 GiB logical) and the ADT variant with the boot-epoch fallback"
python3 -I "$DBRTOOLS" identity "$SEED"
EPOCH=$(date +%s)
{ echo "# generated by ip6-payload-v2.sh: the ADT's /chosen boot-epoch fallback (DarwinBoot D-CLK replaces it from EFI GetTime)."
  echo "# NOT the kernel line's epoch= (refused on purpose). epoch $EPOCH = $(date -u -d @$EPOCH '+%F %T UTC')"
  echo '[adt.chosen.u64]'
  echo "\"boot-epoch\" = \"$EPOCH\""
  echo
  echo "# install-7.2: CHK X1 (runs/chk/lines/adt-variant-chk-syscfg.toml $SWAPVARSHA, chkor PASS 30 Nov): an empty SysCfg v2 header"
  echo '[adt.chosen.bytes]'
  echo '"syscfg-v2-data" = "676643531800000018000000000002000000000000000000"'
  echo
  echo "# install-6.8: + k1-coll's /defaults (runs/k1/coll/adt-variant-k1-swap.toml eeebc0ad, k1v/k2t's S8_ADT_VARIANT): swap on"
  echo '[adt.defaults.u32]'
  echo '"kern.vm_compressor" = 4'
} > "$VARF"
python3 -I - "$VARF" "$SWAPVAR" <<'PY' || exit 1
import sys, tomllib
a, b = (tomllib.load(open(p, 'rb')) for p in sys.argv[1:3])
del a['adt']['chosen']['u64']['boot-epoch'], b['adt']['chosen']['u64']['boot-epoch']
if a != b:
    raise SystemExit('the ADT variant differs from the CHK syscfg variant beyond boot-epoch: %r vs %r' % (a, b))
print('ADT variant: = the CHK syscfg variant (syscfg-v2-data 24 B + kern.vm_compressor 4) with this build\'s boot-epoch')
PY
cat "$VARF"

echo "== 4 the outputs dir: $OUT$( [ "$DRY" = 1 ] && echo ' (DRY: NOT THE RELEASE)')"
mkdir -p "$(dirname "$OUT")"
if [ -d "$OUT" ] && [ -n "$(ls -A "$OUT")" ]; then
	[ "${REBUILD:-0}" = 1 ] || { echo "REFUSED: $OUT is not empty (REBUILD=1 to replace it)"; exit 3; }
	rm -rf "$OUT"
fi
mkdir -p "$OUT"; chmod 700 "$OUT"
cp "$ARGSF" "$OUT/$TOMLNAME"
cp "$VARF" "$OUT/adt-variant.toml"
free_mb=$(df --output=avail -B1M "$OUT" | tail -1 | tr -d ' ')
[ "$free_mb" -ge 4096 ] || { echo "only ${free_mb} MiB free on $OUT (need 4096)"; exit 1; }
echo "free space on the outputs filesystem: ${free_mb} MiB"

echo "== 5 the ADT (mk_adt.py --variant: [adt.chosen.u64] boot-epoch) and its dump"
python3 -I $T/db_parse_kernel.py "$KERNEL" | tail -1
python3 -I $T/mk_adt.py --unixnu "$U" --device "$D" --variant "$VARF" --soc $SRC/soc-3072083.toml \
	--overlay $C1B/private/identity-overlay.toml --seed-file $C1B/private/unique-chip-id.txt \
	--data --trust --addon --policies --out "$OUT/kernel.macho.adt" --dtb-out "$OUT/iceland-hw.dtb"
python3 -I $T/adt_tool.py dump "$OUT/kernel.macho.adt" > "$OUT/adt-dump.txt"
grep -n 'RootPolicies' "$OUT/adt-dump.txt" > /dev/null || { echo "the ADT has no RootPolicies entry"; exit 1; }
python3 -I - "$OUT/kernel.macho.adt" "$EPOCH" "$T" <<'PY' || exit 1
import sys
adt, epoch, tools = sys.argv[1], int(sys.argv[2]), sys.argv[3]
sys.path.insert(0, tools)
import adt_tool                                  # C1b's parser: the ADT is Apple's format (name + props + children)
root, _ = adt_tool.parse(open(adt, 'rb').read())
nodes = dict(adt_tool.walk(root))

def prop(node, key, ln, why):
    got = dict(nodes[node]['props']).get(key)
    if got is None:
        raise SystemExit('the ADT has no %s/%s (%s)' % (node, key, why))
    if len(got) != ln:
        raise SystemExit('%s/%s is %d B, not %d (%s)' % (node, key, len(got), ln, why))
    return got

import struct
be = prop('/chosen', 'boot-epoch', 8, 'the GetTime fallback')
if struct.unpack('<Q', be)[0] != epoch:
    raise SystemExit('the ADT boot-epoch is %#x, not %#x' % (struct.unpack('<Q', be)[0], epoch))
prop('/chosen', 'random-seed', 256, 'xnu takes 4 x 64 seed bytes')
prop('/chosen', 'unique-chip-id', 8, 'identity')
prop('/chosen', 'chip-id', 4, 'identity')
for slot in ('PackedRAMDisk', 'TrustCache', 'GpuAddon', 'RootPolicies'):
    if dict(nodes['/chosen/memory-map']['props']).get(slot) != bytes(16):
        raise SystemExit('the ADT memory-map %s is not an empty 16 B slot' % slot)
vmc = dict(nodes['/defaults']['props']).get('kern.vm_compressor')
if vmc is None or int.from_bytes(vmc, 'little') != 4:
    raise SystemExit('the ADT /defaults kern.vm_compressor is %r, not 4 (the k1 swap variant)' % (vmc,))
print('ADT: /defaults kern.vm_compressor = 4 (swap, as k1v/k2t)')
sc = prop('/chosen', 'syscfg-v2-data', 24, 'CHK X1: the empty SysCfg v2 header')
if sc != bytes.fromhex('676643531800000018000000000002000000000000000000'):
    raise SystemExit('the ADT /chosen syscfg-v2-data is %s, not the empty SysCfg v2 header' % sc.hex())
print('ADT: /chosen syscfg-v2-data 24 B = magic SCfg, size 24 / 24, version 0x00020000, 0 entries (CHK X1, chkor PASS)')
print('ADT: /chosen boot-epoch 8 B = %#x (%d), random-seed 256 B, unique-chip-id 8 B / chip-id 4 B, '
      'memory-map PackedRAMDisk/TrustCache/GpuAddon/RootPolicies 16 B each (empty)' % (epoch, epoch))
PY
grep -n "boot-epoch" "$OUT/adt-dump.txt"
# the identity must read exactly as install-1's dump redacted it: same properties, same sizes
for pat in 'unique-chip-id +<8 B, redacted>' 'chip-id +<4 B, redacted>' 'random-seed +<256 B, redacted>'; do
	grep -Eq "    $pat" "$OUT/adt-dump.txt" || { echo "the ADT dump's identity does not read as install-1's ($pat)"; exit 1; }
done
echo "ADT dump identity: unique-chip-id <8 B>, chip-id <4 B>, random-seed <256 B>, all redacted (as install-1)"
# install-6.8: the dump must equal k2t's kit dump (the tablet-proven ADT) except the boot-epoch line
# install-6.9: the dump may differ from k2t's and from install-6.9's (the ADT the tablet boots today) only by boot-epoch and
# by ADDED lines naming syscfg-v2-data (CHK X1); nothing removed or changed
adtdiff() {  # $1 reference dump, $2 its name
	local d; d=$(diff <(grep -v "boot-epoch" "$1") <(grep -v "boot-epoch" "$OUT/adt-dump.txt") | grep '^[<>]' || true)
	if [ -n "$d" ] && { echo "$d" | grep -q '^<' || echo "$d" | grep -v 'syscfg' | grep -q . || [ "$(echo "$d" | wc -l)" -gt 3 ]; }; then
		echo "the ADT dump differs from $2's beyond boot-epoch and the added syscfg-v2-data:"; echo "$d" | head; exit 1
	fi
	echo "ADT dump: = $2's ($1) except boot-epoch$( [ -n "$d" ] && echo " and + $(echo "$d" | wc -l) syscfg line(s): $(echo "$d" | head -1 | cut -c1-80)")"
}
if [ -f "$K2TDUMP" ]; then adtdiff "$K2TDUMP" k2t; else echo "ADT dump: k2t's kit dump $K2TDUMP is gone: not compared"; fi
adtdiff "$PREV/adt-dump.txt" install-7.2
grep -q 'syscfg-v2-data' "$OUT/adt-dump.txt" || { echo "the ADT dump shows no syscfg-v2-data"; exit 1; }

echo "== 6 the payload volume (no --kernel-arg epoch=: the line has no epoch)"
python3 -I $T/mk_payload.py --unixnu "$U" --board "$D/board.toml" --variant "$ARGSF" \
	--kernel "$KERNEL" --adt "$OUT/kernel.macho.adt" --trust "$TRUST" --addon "$ADDON" --data "$SEED" \
	--darwinboot "$DB" --unixnu-efi "$UNIXNU_EFI" --out-dir "$OUT" --name payload.img > "$OUT/build.log"
mcopy -i "$OUT/payload.img" "$POLICIES" ::/EFI/UniXNU/Payloads/kernel.macho.vroot
cmp <(mtype -i "$OUT/payload.img" ::/EFI/UniXNU/Payloads/kernel.macho.vroot) "$POLICIES" || { echo "the .vroot on the volume differs"; exit 1; }
grep -q 'kernel.macho.vroot' <(mdir -/ -i "$OUT/payload.img" :: 2>&1) || { echo "the volume has no .vroot"; exit 1; }
mdir -/ -i "$OUT/payload.img" :: > "$OUT/payload-listing.txt" 2>&1
mtype -i "$OUT/payload.img" ::/EFI/UniXNU/unixnu.toml > "$OUT/payload-unixnu.toml"
echo "$EPOCH" > "$OUT/epoch.txt"
grep -q 'scratch-data.img' "$OUT/payload-listing.txt" || { echo "the payload carries no scratch-data.img"; exit 1; }
[ "$(mtype -i "$OUT/payload.img" ::/EFI/UniXNU/Payloads/scratch-data.img | sha256sum | cut -d' ' -f1)" = "$SEEDSHA" ] || {
	echo "the payload's scratch-data.img is not the pinned seed"; exit 1; }
[ "$(mtype -i "$OUT/payload.img" ::/EFI/UniXNU/Payloads/kernel.macho | sha256sum | cut -d' ' -f1)" = "$KSHA" ] || {
	echo "the payload's kernel.macho is not the pinned kernel"; exit 1; }
LINE=$(sed -n 's/^args = "\(.*\)"$/\1/p' "$OUT/payload-unixnu.toml" | head -1)
[ -n "$LINE" ] || { echo "no args line in the payload's unixnu.toml"; exit 1; }
echo "line (${#LINE} B, $(( ${#LINE} + 1 )) with the NUL): $LINE"
[ "${#LINE}" -le 969 ] || { echo "the line is ${#LINE} B, over the 970-byte owner limit (with the NUL)"; exit 1; }
[ $(( ${#LINE} + 18 )) -le 970 ] || { echo "the line is ${#LINE} B: len + 18 = $(( ${#LINE} + 18 )) > 970 (the boot line limit, STATE 0z421)"; exit 1; }
[ "$LINE" = "$(python3 -I -c 'import sys, tomllib; print(" ".join(tomllib.load(open(sys.argv[1], "rb"))["payload"]["kernel_args"]))' "$ARGSF")" ] || {
	echo "the payload's line is not the args file's words"; exit 1; }
echo "line: = the args file's $(echo "$LINE" | wc -w) words; len + 18 = $(( ${#LINE} + 18 )) <= 970"
case " $LINE " in *" icessh=1 "*) ;; *) echo "REFUSED: the line has no icessh=1 (the sshd enabler's gate word)"; exit 1;; esac
case " $LINE " in *" launchd-disable=2 "*) ;; *) echo "REFUSED: the line has no launchd-disable=2 (the amplifier deny word)"; exit 1;; esac
case " $LINE " in *" icetone=1 "*|*" icerec=1 "*) echo "REFUSED: the line carries a test-only audio word (icetone/icerec are out)"; exit 1;; esac
case " $LINE " in *" epoch="*) echo "REFUSED: the line has epoch= (DarwinBoot D-CLK writes boot-epoch)"; exit 1;; esac
python3 -I - "$LINE" <<'PY' || exit 1
import sys
bad = {'reenter-uboot', 'reset-after', 'outside-memtest', 'iceufs_sha', 'uc-trace', 'soft-gpu', 'sheng-data-reset', 'epoch',
       'icewdt', 'icewdt_test', 'icegpu_hangtest', 'icememdiag', 'icedtr', 'icerender', 'icemem', 'iceiowl_log', 'icegst', 'keep_words',
       'icespot', 'icecrash', 'metal-encode', 'icecpu_hold1', 'tu-cb', 'icedisp_pace', 'icedtr_scanw', 'platform-sleep', 'gpu-bundle-system',
       'icechk', 'agx-cbwait', 'agx-wsbudget', 'agx-surface64', 'agx-glbundle', 'agx-scan-deadline',
       'icecam_test', 'icegpu_restart', 'iceusbh_at', 'iceusbh_u3ms', 'icekdp_usb', 'reset-after', 'reenter-uboot',
       'icewilog', 'icedp_census', 'icedp_i2ctest', 'icecallout', 'icewifi_ps', 'dadawifi_pcie'}   # install-7.0
hits = [w for w in sys.argv[1].split() if w.split('=', 1)[0] in bad]
if hits:
    raise SystemExit('REFUSED: the line carries %r' % (hits,))
print('line words: %d, none of %s' % (len(sys.argv[1].split()), ', '.join(sorted(bad))))
PY
python3 -I "$CHECKLINE" --line "$LINE" --seed "$SEED" | tee "$OUT/check-line-storage.txt"

echo "== 7 mk-userdata.py build (2 GiB raw seed) + dbr-tools.py patch-store (the real 61 GiB seed) + check"
python3 -I "$MKU" build --out "$OUT/userdata" --payload-volume "$OUT/payload.img" --pack-policies --seed-raw "$SEED2G" \
	> "$OUT/mk-userdata-build.txt" 2>&1 || { tail -20 "$OUT/mk-userdata-build.txt"; exit 1; }
tail -3 "$OUT/mk-userdata-build.txt"
python3 -I "$DBRTOOLS" patch-store "$SEED" "$OUT/userdata" | tee "$OUT/store-header.txt"
python3 -I "$MKU" check "$OUT/userdata" > "$OUT/mk-userdata-check.txt" 2>&1 || { tail -20 "$OUT/mk-userdata-check.txt"; exit 1; }
tail -1 "$OUT/mk-userdata-check.txt"
grep -q 'mk-userdata check: PASS' "$OUT/mk-userdata-check.txt" || { echo "mk-userdata check did not PASS"; exit 1; }

echo "== 8 the macos-boot image: 536870912 B at offset 1048576 of userdata.img"
dd if="$OUT/userdata/userdata.img" of="$OUT/macos-boot.img" bs=1M skip=1 count=512 status=none
[ "$(stat -c %s "$OUT/macos-boot.img")" = 536870912 ] || { echo "macos-boot.img is not 536870912 B"; exit 1; }
MBSHA=$(sha256sum "$OUT/macos-boot.img" | cut -d' ' -f1)
echo "$MBSHA  macos-boot.img" > "$OUT/macos-boot.img.sha256"
python3 -I - "$OUT/macos-boot.img" <<'PY' || exit 1
import struct, sys
b = open(sys.argv[1], 'rb').read(512)
bps, = struct.unpack_from('<H', b, 11)
ok = b[510:512] == b'\x55\xaa' and bps == 4096 and b[82:87] == b'FAT32'
print('macos-boot: bytes/sector %d, %s, 55AA %s' % (bps, b[82:87].decode(), b[510:512] == b'\x55\xaa'))
sys.exit(0 if ok else 1)
PY
mdir -/ -i "$OUT/macos-boot.img" :: > "$OUT/macos-boot-listing.txt" 2>&1
{ echo; echo "== the same files, hashed from the image (sha256 file):"; } >> "$OUT/macos-boot-listing.txt"
mbhash() { mtype -i "$OUT/macos-boot.img" "::/$1" | sha256sum | cut -d' ' -f1; }
mbsize() { mtype -i "$OUT/macos-boot.img" "::/$1" | wc -c; }
for f in EFI/UniXNU/UniXNU.efi EFI/UniXNU/unixnu.toml EFI/UniXNU/Payloads/kernel.macho \
	EFI/UniXNU/Payloads/kernel.macho.adt EFI/UniXNU/Payloads/kernel.macho.vroot \
	EFI/UniXNU/Payloads/DarwinBoot.efi EFI/UniXNU/Payloads/kernel.macho.gpuaddon \
	EFI/UniXNU/Payloads/kernel.macho.trustcache EFI/UniXNU/Payloads/scratch-data.img; do
	sz=$(mbsize "$f")
	[ "$sz" -gt 0 ] || { echo "macos-boot has no /$f"; exit 1; }
	printf '%-50s %12s  %s\n' "$f" "$sz" "$(mbhash "$f")" >> "$OUT/macos-boot-listing.txt"
done
[ "$(mbsize EFI/UniXNU/Payloads/kernel.macho)" = "$(stat -c %s "$KERNEL")" ] && \
[ "$(mbhash EFI/UniXNU/Payloads/kernel.macho)" = "$KSHA" ] || { echo "macos-boot's kernel.macho is not the pinned kernel"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/scratch-data.img)" = "$SEEDSHA" ] || { echo "macos-boot's scratch-data.img is not the pinned seed"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/kernel.macho.gpuaddon)" = "$ADDON_SHA256" ] || { echo "macos-boot's gpuaddon is not ADDON_SHA256"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/kernel.macho.trustcache)" = "$TRUST_SHA256" ] || { echo "macos-boot's trustcache is not TRUST_SHA256"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/kernel.macho.vroot)" = "$POLSHA" ] || { echo "macos-boot's .vroot is not the pinned policies"; exit 1; }
[ "$(mbhash EFI/UniXNU/Payloads/DarwinBoot.efi)" = "$DBSHA" ] || { echo "macos-boot's DarwinBoot.efi is not the pinned one"; exit 1; }
[ "$(mbhash EFI/UniXNU/UniXNU.efi)" = "$UNIEFI_SHA" ] || { echo "macos-boot's UniXNU.efi is not the recorded one"; exit 1; }
fatfree() {  # $1 image, $2 label: the FAT's free space from minfo (free clusters x cluster size)
	python3 -I - "$1" "$2" <<'PY'
import re, subprocess, sys
img, label = sys.argv[1], sys.argv[2]
out = subprocess.run(['minfo', '-i', img, '::'], capture_output=True, text=True,
                     env=dict(__import__('os').environ, MTOOLS_SKIP_CHECK='1')).stdout
sec = int(re.search(r'sector size: (\d+) bytes', out).group(1))
clu = int(re.search(r'cluster size: (\d+) sectors', out).group(1))
free = int(re.search(r'free clusters=(\d+)', out).group(1))
print('%s FAT free space: %d bytes (%d free clusters x %d B)' % (label, free * clu * sec, free, clu * sec))
PY
}
fatfree "$OUT/macos-boot.img" macos-boot | tee -a "$OUT/macos-boot-listing.txt"
fatfree "$OUT/payload.img" payload | tee -a "$OUT/payload-listing.txt"

echo "== 9 the range comparison against install-7.2's manifest ($PREVJSON, the W1 stand-in): only macos-boot may differ"
# install-6.9: W1's userdata.json is gone. 6.9's manifest stands in: its build (build-ip689.out step 9) found every range SAME
# as W1 except macos-boot and data:store-header+bitmap (the seed grew to 61 GiB); 6.9 uses the same seed, GPT, OS, SystemOS,
# vroot and log, so only macos-boot may differ now and the data store header must be the SAME as 6.9's. Second anchor: the
# range sha prefixes 6.9's mk-userdata-check.txt printed (= W1's for the eight ranges build-ip689.out called SAME as W1),
# written here as constants, so a changed or swapped 6.9 file cannot widen what may differ.
python3 -I - "$OUT/userdata/userdata.json" "$PREVJSON" "$EPOCH" "$MBSHA" "$PREVMBSHA" <<'PY' || exit 1
import json, sys
a, b = (json.load(open(p)) for p in sys.argv[1:3])
epoch, mbsha, prevmb = int(sys.argv[3]), sys.argv[4], sys.argv[5]
ra = {r['name']: r for r in a['ranges']}; rb = {r['name']: r for r in b['ranges']}
if set(ra) != set(rb):
    raise SystemExit('the range names differ from install-7.2: %r' % (sorted(set(ra) ^ set(rb)),))
# (offset, bytes, sha256 prefix): install-6.9's mk-userdata-check.txt; W1 = these for all but macos-boot / data store
ANCHOR = {
    'gpt': (0x0, 24576, 'bf8ed809231cba3e'),
    'macos-boot': (0x100000, 536870912, '8d206739d7dc9284'),   # install-7.3: 7.2's range
    'os-a': (0x20100000, 14493417472, '40d8282eb8650da9'),
    'systemos-a': (0x37ff00000, 2917138432, '14330ed990fe7022'),
    'vroot-a:SHNGROOT': (0x42dd00000, 4096, 'bb840c8143e04987'),
    'vroot-a:OS.vroot': (0x42de00000, 113229824, 'f10b77a0b2f0475c'),
    'vroot-a:SystemOS.vroot': (0x434a00000, 22790144, '48402d8eccea26cd'),
    'data:store-header+bitmap': (0x87dd00000, 2002944, '77f0d1cd37cad203'),
    'log:header': (0x17fee00000, 4096, '9d3af6dfc36cbae1'),
    'gpt-backup': (0x1800ef6000, 20480, 'f77186c7be20decd'),
}
W1_DIFFERED = {'macos-boot': '51667089cdf750a0', 'data:store-header+bitmap': '03c5fdbc6b844062'}   # build-ip689.out
if set(ANCHOR) != set(rb):
    raise SystemExit('install-7.2 manifest ranges are not the recorded ten: %r' % (sorted(set(ANCHOR) ^ set(rb)),))
for n, (off, ln, pre) in ANCHOR.items():
    r = rb[n]
    if (r['offset'], r['bytes']) != (off, ln) or not r['sha256'].startswith(pre):
        raise SystemExit('install-7.2 manifest range %s is not its recorded %#x + %d %s' % (n, off, ln, pre))
if rb['macos-boot']['sha256'] != prevmb:
    raise SystemExit('install-7.2 manifest macos-boot is not the installed %s' % prevmb)
diff = []
for n in ANCHOR:
    same = ra[n]['sha256'] == rb[n]['sha256'] and ra[n]['offset'] == rb[n]['offset'] and ra[n]['bytes'] == rb[n]['bytes']
    w1 = 'SAME as W1 (7.2 build)' if n not in W1_DIFFERED else 'W1 was %s' % W1_DIFFERED[n]
    print('range %-26s offset %#x bytes %d: %s  [%s]' % (n, ra[n]['offset'], ra[n]['bytes'],
          'SAME as 7.2' if same else 'DIFFERS from 7.2', w1))
    if not same:
        diff.append(n)
        print('        7.2: offset %#x bytes %d sha %s' % (rb[n]['offset'], rb[n]['bytes'], rb[n]['sha256'][:16]))
        print('        new:                               sha %s' % ra[n]['sha256'][:16])
if set(diff) != {'macos-boot'}:
    raise SystemExit('ranges differ from install-7.2 other than (or without) macos-boot: %r' % (sorted(diff),))
mb = ra['macos-boot']
assert mb['offset'] == 0x100000 and mb['bytes'] == 536870912, 'macos-boot is not at 0x100000 + 536870912'
if mb['sha256'] != mbsha:
    raise SystemExit('the cut macos-boot.img (%s) is not the manifest range (%s)' % (mbsha, mb['sha256']))
ds, dsp = a['data_store'], b['data_store']
if ds != dsp:
    raise SystemExit('the data store differs from install-7.2: %r vs %r' % (ds, dsp))
same_keys = ('userdata', 'gpt', 'partitions', 'windows', 'policies', 'root_policies_header_only', 'vroot_manifest',
             'data_store', 'log', 'write')
for k in same_keys:
    if k not in a or k not in b or a[k] != b[k]:
        raise SystemExit('the manifest %r differs from install-7.2 (or is missing)' % k)
print('manifest: %s = install-7.2; only macos_boot (the payload) and the macos-boot range differ' % ' '.join(same_keys))
print('macos-boot: offset %#x, %d B (512 MiB), manifest sha %s (7.2: %s)' % (mb['offset'], mb['bytes'], mb['sha256'], prevmb))
print('data store: = install-7.2: %d pages (seed %d B), bitmap %d blocks, window %d blocks, identity %s'
      % (ds['pages'], ds['pages'] * 4096, ds['bitmap_blocks'], ds['window_blocks'], ds['seed_identity']))
print('explained: only macos-boot differs: the payload (kernel kit2-dpa3 83ad67cd, add-on 63de8aab, trust a70bb083, line install-7.3-args-tablet.toml, ADT as 7.2) is install-7.3;')
print('           the S4 write replaces only this range on the tablet (7.2 8d206739 there now); every other range is the 7.2 / W1 one.')
PY

echo "== 10 the record"
( cd "$OUT" && sha256sum payload.img kernel.macho.adt macos-boot.img userdata/userdata.json \
	"$TOMLNAME" adt-variant.toml > SHA256SUMS )   # userdata.img: 96 GiB apparent; userdata.json has every range
{
	echo "== install-6.2 inputs ($(date -u '+%F %T UTC'))"
	echo "kernel.macho  $KSHA  $KERNEL"
	echo "data-seed.dbr $SEEDSHA  $SEED"
	echo "DarwinBoot.efi $DBSHA  $DB"
	echo "UniXNU.efi    $UNIEFI_SHA  $UNIXNU_EFI  (install-1: $UNIXNU_EFI_REF)"
	echo "args line     $ARGSSHA  $ARGSF"
	echo "ADT variant   boot-epoch + syscfg-v2-data (CHK X1) + kern.vm_compressor 4 (from $SWAPVAR $SWAPVARSHA)"
	echo "kernel head   kit2-dpa3 $KHEAD (KHEAD; swap: see the KERNEL PIN comment)"
	echo "policies      $POLSHA  $POLICIES"
	echo "gpu.addon     $ADDON_SHA256  $ADDON"
	echo "trustcache.bin $TRUST_SHA256  $TRUST"
	echo "device dir    $D (board.toml $(sha256sum "$D/board.toml" | cut -d' ' -f1))"
	echo "epoch         $EPOCH ($(date -u -d @$EPOCH '+%F %T UTC')): /chosen boot-epoch fallback, NOT on the line"
	echo "line          ${#LINE} B ($(( ${#LINE} + 1 )) with the NUL)"
	echo "mode          $( [ "$DRY" = 1 ] && echo 'DRY BUILD: NOT THE RELEASE (the GPU add-on is a stand-in)' || echo 'release build')"
	echo "W1 stand-in   $PREVJSONSHA  $PREVJSON (install-7.2's manifest; W1's 42c3333a is gone)"
	echo "rollback img  $PREVMBSHA  $PREV/macos-boot.img (install-7.2, the installed kit)"
	echo "tools         $(sha256sum "$MKU" "$DBRTOOLS" "$CHECKLINE" "$T/mk_adt.py" "$T/mk_payload.py" "$T/adt_tool.py" | awk '{printf "%s %s; ", substr($1,1,16), $2}')"
	echo "build script  $(sha256sum "$0" | cut -d' ' -f1)  $0"
} > "$OUT/inputs-sha256.txt"
# install-6.9: the zstd copy for the tablet (as 6.9's macos-boot.img.zst: the slow link takes the compressed image)
zstd -q -19 -T0 -f "$OUT/macos-boot.img" -o "$OUT/macos-boot.img.zst"
[ "$(zstd -dc "$OUT/macos-boot.img.zst" | sha256sum | cut -d' ' -f1)" = "$MBSHA" ] || { echo "the .zst does not give back macos-boot.img"; exit 1; }
( cd "$OUT" && sha256sum macos-boot.img.zst > macos-boot.img.zst.sha256 )
echo "macos-boot.img.zst: $(stat -c %s "$OUT/macos-boot.img.zst") B, decompresses to $MBSHA"
if [ "$DRY" = 1 ]; then
	{ echo "NOT THE RELEASE."
	  echo "This is a DRY build of install-6.2: the add-on dir is a stand-in ($ADDON_DIR), not the decided GPU add-on."
	  echo "Do not write macos-boot.img from this tree to any device. Rebuild with the real ADDON_DIR/hashes."
	} > "$OUT/NOT-THE-RELEASE.txt"
	echo "NOT THE RELEASE (DRY build, stand-in add-on $ADDON_DIR)" >> "$OUT/build.log"
fi
chmod -R go-rwx "$OUT"
cat "$OUT/inputs-sha256.txt"
cat "$OUT/SHA256SUMS"
sed -n '1,12p' "$OUT/build.log"
du -sh "$OUT"
echo "OUT: $OUT"
echo "STAGED ONLY: the S-slot write (install-s0/install7-3/scripts/s4-slot-i730-local.sh) is NOT run by this script; it needs the orchestrator and the owner's yes."
