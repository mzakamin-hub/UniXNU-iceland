#!/bin/bash
# gpu4tex: final1's pull (read only), as the other wrappers (orchestrator, 30 Nov)
exec bash ${ICELAND_ROOT}/build/runs/final1/lines/pulls/final1.sh "${1:-gpu4tex}"
