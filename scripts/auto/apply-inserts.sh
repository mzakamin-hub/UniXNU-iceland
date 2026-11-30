#!/bin/bash
# AUTO: add staged q7 cases (inserts/*.cases, one q7 case line each) before gld1), only when no q7-oc.sh runs.
A=${ICELAND_ROOT}/build/runs/auto
Q=${LEAD_DIR}/lead7/q7-oc.sh
mkdir -p $A/inserts/applied $A/q7-backups
ls $A/inserts/*.cases >/dev/null 2>&1 || { echo "no staged inserts"; exit 0; }
ps -eo args | grep -q '[q]7-oc.sh' && { echo "q7 running: not editing"; exit 1; }
for f in $A/inserts/*.cases; do
  bk=$A/q7-backups/q7-oc.sh.$(date +%Y%m%d-%H%M%S)
  cp -p "$Q" "$bk"
  python3 -I - "$Q" "$f" <<'PY' || { cp -p "$bk" "$Q"; echo "insert FAILED for $f: restored"; continue; }
import sys, re
q, f = sys.argv[1], sys.argv[2]
b = open(q, 'rb').read().decode('utf-8')
nl = '\r\n' if '\r\n' in b else '\n'
anchor = nl + 'gld1' + chr(41)
assert b.count(anchor) == 1, 'anchor'
add = []
for line in open(f, encoding='utf-8').read().splitlines():
    m = re.match(r'^([A-Za-z0-9_]+)\)', line)
    if not m: continue
    if re.search(r'(?m)^' + re.escape(m.group(1)) + r'\)', b): print('present:', m.group(1)); continue
    if '<' in line.split(';;')[0] and re.search(r'<[A-Z-]+>', line.split(';;')[0]): print('placeholder left, skipped:', m.group(1)); continue
    add.append(line); print('adding:', m.group(1))
if add:
    b = b.replace(anchor, nl + nl.join(add) + anchor, 1)
    open(q, 'wb').write(b.encode('utf-8'))
PY
  if bash -n "$Q"; then mv -f "$f" $A/inserts/applied/; echo "applied $(basename $f); q7 $(sha256sum $Q | cut -c1-8)"
  else cp -p "$bk" "$Q"; echo "bash -n FAILED after $f: restored"; fi
done
