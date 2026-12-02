#!/bin/bash
# KIT3's extra pull (02 Dec) = runs/all/lines/pulls/all1.sh (allg1's; the orchestrator copies this to runs/auto/pulls/g3.sh): READ ONLY.
# final1's pulls (PWR's ping bursts, CH2's watchdog look) with the short standard's 17 min (dp6t's form, without its icedp grep).
C=${1:?case}
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 17
wait
