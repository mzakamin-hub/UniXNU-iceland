#!/bin/bash
# pwrb's extra pull (PWR, 30 Nov; the orchestrator copies this to runs/auto/pulls/pwrb.sh): read-only ping bursts lit / dark.
exec bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "${1:-pwrb}"
