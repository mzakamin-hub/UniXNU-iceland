#!/bin/bash
# stop-collect.sh <case>: stop this case's collector + memory probe (and its extra pull) by PID; used when its boot never started
c=${1:?case}
for p in $(pgrep -f "auto-collect.sh $c( |$)|mem-probe.sh $c( |$)|pulls/$c.sh"); do kill "$p" 2>/dev/null && echo "stopped $p"; done
