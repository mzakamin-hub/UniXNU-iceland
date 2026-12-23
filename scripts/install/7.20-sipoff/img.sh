# INST20 (23 Dec 2026): copy of runs/surv10g/inst19/kit/scripts/img.sh for install-7.20-sipoff (kernel-c5-d1 build-65d9e954, add-on INSTALLCAND-720b, trust cache 65b56563); names/paths by exact replacement (runs/surv10g/inst20/tools/mk720.py). Logic: the four sums are fixed and compared (7.19 took the sum of what it found); refuses while a placeholder is in it; refuses when its log exists; gives the exit code of the build back (7.19 always gave 0).
# INST19 (22 Dec 2026): copy of runs/surv10g/inst18/kit/scripts/img.sh for install-7.19-sipoff (kernel C3 W dc092355, add-on INSTALLCAND-36i1 e7c0bbe2 / 65b56563, line abe68e2a); retargeted names/paths only.
# INST18 (18 Dec 2026): copy of runs/surv10g/inst17r8/kit/scripts/img.sh for install-7.18-sipoff (kernel inst18w12b 2972d71e, W a59591f1, add-on allk-27w12 73cfdc0d / trustcache 437f9d97, line 585d06fb unchanged; tablet dir i789); retargeted names/paths/pins only, checks unchanged.
# INST17R8 (17 Dec 2026): copy of runs/surv10g/inst17r7/kit/scripts for install-7.17r8-sipoff (kernel inst17r8f fc71c99b, W 6685c6e8, add-on allk-26f 34e63d21 / trustcache 69d1b430, line 585d06fb unchanged; tablet dir i788); retargeted names/paths/pins only, checks unchanged.
# INST17R7 (17 Dec 2026): copy of runs/surv10g/inst17r6/kit/scripts for install-7.17r8-sipoff (kernel inst17r7d 65616575, W ad53a7e1, add-on allk-26c 286b418c / trustcache 69d1b430, line 585d06fb unchanged); retargeted names/paths/pins only, checks unchanged.
# INST17R6 (17 Dec 2026): copy of runs/surv10g/inst17r5e/kit/scripts for install-7.17r8-sipoff (kernel inst17r7 50b2b347, W 1298792e, add-on allk-25r5, line 585d06fb unchanged, iceucsi_ppmwait + icethermal_iopmhot + icethermal_2read); retargeted names/paths/pins only, checks unchanged.
# INST17R5E (16 Dec 2026): copy of runs/surv10g/inst17r5d/kit/scripts for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5, line 585d06fb unchanged, icewifi_rxbatch default 64); retargeted names/paths/pins only, checks unchanged; slot PREV_SHA install-7.16r3c-sipoff 87f48046; rollback target install-7.15 f9a73a60.
# INST17R5D (16 Dec 2026): copy of runs/surv10g/inst17r4/kit/scripts (the r4 kit) for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, driver object ath12k-r5 fe26fd51, add-on allk-25r5, line 585d06fb unchanged); retargeted names/paths/pins only, checks unchanged; the slot script expects the range to hold install-7.16r3c-sipoff 87f48046 (PREV_SHA); rollback target still install-7.15 f9a73a60.
# INST17R4 (16 Dec 2026): copy of runs/surv10g/inst17r3c/kit/scripts/img-sipoff.sh for install-7.16r5e-sipoff (variant B line 585d06fb unchanged: A + icecsr_fs=1; kernel inst17r5e 0bb87668, W c6d1d7d7, driver object ath12k-r5 fe26fd51, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3C (16 Dec 2026): copy of runs/surv10g/inst17r3b/kit/scripts/img.sh for install-7.16r5e and install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; the OUT allow-list gains the sipoff dir, ARGSF/ARGSSHA come from the env for variant B (default = line 537a4d06); rollback target still install-7.15 f9a73a60.
# INST17R3B (16 Dec 2026): copy of runs/surv10g/inst17r3/kit/scripts/img.sh for install-7.16r5e (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3 (16 Dec 2026): copy of runs/surv10g/inst17r2/kit/scripts/img.sh for install-7.16r5e (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R2 (16 Dec 2026): copy of runs/surv10g/inst17r1/kit/scripts/img.sh: r2 paths, kernel build-0bb87668.
ph=0; grep -qE '@[A-Z0-9]+_SHA256@' "$0" || ph=$?; [ "$ph" = 1 ] || { echo "REFUSED: $0 still has an unfilled sha256 placeholder, or cannot be read (runs/surv10g/inst20/tools/fill720.sh fills them)"; exit 9; }
cd ${ICELAND_ROOT}/build
G=runs/surv10g/inst20/kit
export OUT=${ICELAND_ROOT}/build/private/install-s0/install-7.20-sipoff
export KERNEL=${ICELAND_ROOT}/build/private/p123-int-gpu/build-65d9e954-en2-lxfC3-ssf18c-drv2-pmk-strong/kernel-dc/kernel.macho
export KSHA=5cf096a6dd47ceb40188a224aa9c0d7d4744c087d8a8fbe21506212997367a18
AD=${ICELAND_ROOT}/build/private/install6-gpu/addon-kit2-INSTALLCAND-720b
export ADDON_DIR=$AD
export ADDON_SHA256=c4ff8a37202dd67daf57ff8487d022eb5ec6c94c54b8ae0e45adc61aa58984f7
export TRUST_SHA256=65b5656391c130eed494913615dd877dc30f98940be14a2456f690a845656961
export ADTMODE=gen
export ARGSF=${ICELAND_ROOT}/build/runs/surv10g/inst20/kit/install-7.20-sipoff-args-tablet.toml
export ARGSSHA=96feb8d010f8122d5a22cd3864957348b3fdaf4a5a879b673c4ce2fff9d94b4f
pin() { local got; got=$(sha256sum "$1" | cut -d" " -f1); [ "$got" = "$2" ] || { echo "REFUSED: $1 is '$got', not $2"; exit 1; }; }
pin "$KERNEL" "$KSHA"; pin "$AD/gpu.addon" "$ADDON_SHA256"; pin "$AD/trustcache.bin" "$TRUST_SHA256"; pin "$ARGSF" "$ARGSSHA"
echo $KSHA $ADDON_SHA256 $TRUST_SHA256
LOG=${ICELAND_ROOT}/build/$G/logs/image-720-sipoff.out
( set -o noclobber; : > "$LOG" ) 2>/dev/null || { echo "REFUSED: $LOG exists already (it is never overwritten: move it away first), or cannot be made. Nothing built."; exit 1; }
bash runs/heavy-lane.sh build bash ${ICELAND_ROOT}/build/runs/surv10g/inst20/kit/scripts/ip720-payload.sh >> $LOG 2>&1; rc=$?
echo "exit $rc" >> $LOG
[ $rc = 0 ] && echo "IMAGE BUILD OK: $OUT (log $LOG)" || echo "IMAGE BUILD FAILED, exit $rc: see $LOG"
exit $rc
