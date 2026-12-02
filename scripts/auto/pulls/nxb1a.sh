#!/bin/bash
# nxb1a extra pull (NXB, 30 Nov; STAGED: the orchestrator copies it to runs/auto/pulls/nxb1a.sh when the case is queued): READ ONLY.
# = FINAL1 pull (PWR ping bursts + CH2 watchdog look), which the FINAL1-based rules (ping.txt, wdt-2.txt) need.
exec bash ${ICELAND_ROOT}/build/runs/final1/lines/pulls/final1.sh "${1:-nxb1a}"
