#!/bin/bash
# final1's extra pull (FINAL1, 30 Nov; the orchestrator copies this to runs/auto/pulls/final1.sh): READ ONLY.
#   PWR's ping bursts (ping.txt: lit at once; dark1 / dark2 are INFO, the panel stays lit through the gesture series) and
#   CH2's watchdog look (wdt-1.txt / wdt-2.txt: ioreg -r -c IOWatchdog, launchctl print system/com.apple.watchdogd, named
#   queries only, never sysctl -a), side by side.
C=${1:-final1}
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 20
wait
