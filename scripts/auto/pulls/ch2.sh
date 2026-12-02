#!/bin/bash
# ch2's extra pull (CH2, 30 Nov; the orchestrator copies this to runs/auto/pulls/ch2.sh): the read-only watchdog check.
exec bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "${1:-ch2}" 20
