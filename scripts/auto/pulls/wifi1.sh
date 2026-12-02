#!/bin/bash
# wifi1's extra pull (WIFI1, 1 Dec; = runs/irqa/lines/pulls/irqa.sh 927aa9f5; the orchestrator copies this to runs/auto/pulls/wifi1.sh): READ ONLY.
# final1's pulls (PWR's ping bursts, CH2's watchdog look) with the short standard's 17 min (dp6t's form, without its icedp grep).
C=${1:?case}
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 17
wait
