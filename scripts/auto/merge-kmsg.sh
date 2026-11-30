#!/bin/bash
# merge every kernel-log source of one case into kmsg-all.txt: the PC's USB console capture (whole boot), the unified-log
# kernel lines, and the macOS kmsg mirror (newest 1 MiB, head and tail pulls). The judge reads kmsg-all.txt.
O=${ICELAND_ROOT}/build/runs/auto/results/${1:?case}
cat "$O/console.txt" "$O/klog.txt" "$O/kmsg.txt" "$O/kmsg-last.txt" 2>/dev/null | awk '!seen[$0]++' > "$O/kmsg-all.tmp" && mv -f "$O/kmsg-all.tmp" "$O/kmsg-all.txt"
wc -l < "$O/kmsg-all.txt"
