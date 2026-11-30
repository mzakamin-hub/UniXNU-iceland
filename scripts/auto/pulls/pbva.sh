#!/bin/bash
# pbva's extra pull (orchestrator, 30 Nov): pbcap v2's folder (summary, shots, logs) via PBV's read-only pull script.
exec bash ${ICELAND_ROOT}/build/runs/pbv/scripts/pbva-pull.sh "${1:-pbva}"
