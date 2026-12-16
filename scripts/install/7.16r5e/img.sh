# INST17R5E (16 Dec 2026): copy of runs/surv10g/inst17r5d/kit/scripts for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5, line 585d06fb unchanged, icewifi_rxbatch default 64); retargeted names/paths/pins only, checks unchanged; slot PREV_SHA install-7.16r3c-sipoff 87f48046; rollback target install-7.15 f9a73a60.
# INST17R5D (16 Dec 2026): copy of runs/surv10g/inst17r4/kit/scripts (the r4 kit) for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, driver object ath12k-r5 fe26fd51, add-on allk-25r5, line 585d06fb unchanged); retargeted names/paths/pins only, checks unchanged; the slot script expects the range to hold install-7.16r3c-sipoff 87f48046 (PREV_SHA); rollback target still install-7.15 f9a73a60.
# INST17R4 (16 Dec 2026): copy of runs/surv10g/inst17r3c/kit/scripts/img-sipoff.sh for install-7.16r5e-sipoff (variant B line 585d06fb unchanged: A + icecsr_fs=1; kernel inst17r5e 0bb87668, W c6d1d7d7, driver object ath12k-r5 fe26fd51, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3C (16 Dec 2026): copy of runs/surv10g/inst17r3b/kit/scripts/img.sh for install-7.16r5e and install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; the OUT allow-list gains the sipoff dir, ARGSF/ARGSSHA come from the env for variant B (default = line 537a4d06); rollback target still install-7.15 f9a73a60.
# INST17R3B (16 Dec 2026): copy of runs/surv10g/inst17r3/kit/scripts/img.sh for install-7.16r5e (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3 (16 Dec 2026): copy of runs/surv10g/inst17r2/kit/scripts/img.sh for install-7.16r5e (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R2 (16 Dec 2026): copy of runs/surv10g/inst17r1/kit/scripts/img.sh: r2 paths, kernel build-0bb87668.
cd ${ICELAND_ROOT}/build
G=runs/surv10g/inst17r5e
export OUT=${ICELAND_ROOT}/build/private/install-s0/install-7.16r5e-sipoff
export KERNEL=${ICELAND_ROOT}/build/private/surv10g-inst17r5e/build-0bb87668-en2-lxr5-drv2-pmk-strong/kernel-dc/kernel.macho
export KSHA=$(sha256sum $KERNEL | cut -d' ' -f1)
AD=${ICELAND_ROOT}/build/private/install6-gpu/addon-kit2-allk-25r5
export ADDON_DIR=$AD
export ADDON_SHA256=$(sha256sum $AD/gpu.addon | cut -d' ' -f1)
export TRUST_SHA256=$(sha256sum $AD/trustcache.bin | cut -d' ' -f1)
export ADTMODE=gen
export ARGSF=${ICELAND_ROOT}/build/runs/surv10g/inst17r5e/kit/install-7.16r5e-sipoff-args-tablet.toml
export ARGSSHA=$(sha256sum $ARGSF | cut -d" " -f1)
echo $KSHA $ADDON_SHA256 $TRUST_SHA256
bash runs/heavy-lane.sh build bash ${ICELAND_ROOT}/build/runs/surv10g/inst17r5e/kit/scripts/ip716r5e-payload.sh > $G/logs/image-716r5e-sipoff.out 2>&1
echo "exit $?" >> $G/logs/image-716r5e-sipoff.out
