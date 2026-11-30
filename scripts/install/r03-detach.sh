#!/bin/bash
# INST69 r03: re-launch the rehearsal (r02) DETACHED from the lane's session so it outlives it: stop only this lane's own
# waiting r02 (by PID: its driver and its heavy-lane child that runs r-v9wq_run.sh; nothing has started a guest yet), then
# setsid nohup r02 again. Refuses if a guest of this lane already runs.
H=${ICELAND_ROOT}/build/install-s0/install6-9
pgrep -f 'qemu-system.*install6-9/rehearsal' >/dev/null && { echo "a rehearsal guest runs: not touched"; exit 3; }
for p in $(pgrep -f "$H/scripts/r02-rehearse.sh") $(pgrep -f "heavy-lane.sh qemu bash $H/scripts/r-v9wq_run.sh"); do
	echo "stopping own PID $p: $(ps -o args= -p $p | cut -c1-120)"; kill $p
done
sleep 2
pgrep -af "$H/scripts/r" | grep -v r03-detach || echo "none left"
echo "$(date '+%F %T') == r03: re-launched detached (setsid nohup)" >> $H/rehearsal/PROGRESS.txt
setsid nohup bash $H/scripts/r02-rehearse.sh >> $H/rehearsal/r02.out 2>&1 < /dev/null &
sleep 1; pgrep -af "$H/scripts/r02-rehearse.sh" | cut -c1-150
