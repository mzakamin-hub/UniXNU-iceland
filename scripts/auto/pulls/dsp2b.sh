#!/bin/bash
# dsp2a's extra pull (DSP2, 01 Dec; the orchestrator copies this to runs/auto/pulls/<case>.sh) = dsp1's = final1's
# (runs/final1/lines/pulls/final1.sh): READ ONLY. PWR's ping bursts (ping.txt) and CH2's watchdog look (wdt-1/2.txt: named
# queries only, never sysctl -a), side by side. Everything DSP2 judges is in the kernel log.
C=${1:-dsp2}
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 20
wait
