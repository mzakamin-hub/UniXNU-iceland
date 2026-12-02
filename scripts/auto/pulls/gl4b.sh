#!/bin/bash
# gl4b's extra pull (GL4, 01 Dec; the orchestrator copies this to runs/auto/pulls/gl4b.sh) = runs/final1/lines/pulls/final1.sh
# word for word: READ ONLY. PWR's ping bursts (ping.txt) and CH2's watchdog look (wdt-1.txt / wdt-2.txt), side by side.
# No screenshot: a glitch is one or two refreshes of the panel's scan-out, which screencapture never sees (it reads
# WindowServer's composited frame, not the buffer the pipes fetch); the kernel's scan-write check and the gl4 lines are the
# evidence, in kmsg-all.txt.
C=${1:-gl4b}
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 20
wait
