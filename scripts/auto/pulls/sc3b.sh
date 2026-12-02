#!/bin/bash
# sc3a / sc3b's extra pull (SC3, 1 Dec; the orchestrator copies this to runs/auto/pulls/sc3a.sh and sc3b.sh): READ ONLY.
#   final1's (PWR's ping bursts, CH2's watchdog look) and SC3's Shader Cache look (runs/sc3/scripts/sc3-pull.sh: sc3-1.txt, sc3-2.txt,
#   sc3-prime-log.txt, sc3-refused.txt, sc3-na.txt), side by side.
C=${1:?case}
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/sc3/scripts/sc3-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 20
wait
