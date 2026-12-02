#!/bin/bash
# nxb3a extra pull (NXB, 30 Nov; STAGED: the orchestrator copies it to runs/auto/pulls/nxb3a.sh when the case is queued): READ ONLY.
# = FINAL1 pull (ping.txt, wdt-*.txt) + the upload A/B (upload.txt), side by side.
C=${1:-nxb3a}
bash ${ICELAND_ROOT}/build/runs/nxb/lines/pulls/nxb3.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/final1/lines/pulls/final1.sh "$C"
wait
