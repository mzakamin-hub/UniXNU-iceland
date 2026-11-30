"""AUTO (29 Nov, orchestrator): the boot line limit is len(line) + 18 <= 970 (lead5/lead6 checks; gpa1 failed '976 B ...
994 OVER'). Make short copies of over-long held lines and q7 cases <case>s, dropping only words that the test does not judge.
New files only: runs/auto/lines/*.toml and runs/auto/inserts/30-short.cases. The lanes' own files stay as they are."""
import re, json, hashlib, os, sys
B = '${ICELAND_ROOT}/build'
A = B + '/runs/auto'
Q = '${LEAD_DIR}/lead7/q7-oc.sh'
AUDIO = ['icedsp=10', 'iceaudio=1', 'icesnd=1', 'icesnddev=2', 'icesnd_loud=1']
GPU_DROP = AUDIO + ['agx-scan-deadline=500']
CHG_DROP = ['agx-bindcache=1', 'agx-cbsched=1', 'icedtr=1']
JOBS = [  # new case, old case, source file of the old case text, drop list, why
    ('gpa1s', 'gpa1', Q, GPU_DROP, 'audio words (not judged; gesture-run precedent) + agx-scan-deadline (inert on kit2-fix9, GPU2)'),
    ('gpams', 'gpam', Q, GPU_DROP, 'as gpa1s'),
    ('gpb1s', 'gpb1', A + '/inserts/applied/10-gpu2.cases', GPU_DROP, 'as gpa1s'),
    ('gpbms', 'gpbm', A + '/inserts/applied/10-gpu2.cases', GPU_DROP, 'as gpa1s'),
    ('chgas', 'chga', A + '/inserts/applied/20-chga.cases', CHG_DROP, 'agx-bindcache / agx-cbsched (tested in gpb1) + icedtr (info only), the same on both A/B sides'),
    ('chgbs', 'chgb', A + '/inserts/applied/21-chgb.cases', CHG_DROP, 'as chgas'),
]
os.makedirs(A + '/lines', exist_ok=True)
out = []
for new, old, src, drop, why in JOBS:
    if not os.path.exists(src): src = src.replace('/applied/', '/')
    txt = open(src, encoding='utf-8').read()
    m = re.search(r'(?m)^' + re.escape(old) + r'\).*$', txt)
    if not m: print('no case', old, 'in', src); sys.exit(1)
    case = m.group(0).rstrip('\r')
    am = re.search(r'A=(\$M/[^;]+\.toml)', case)
    lf = am.group(1).replace('$M', B)
    t = open(lf).read()
    km = re.search(r'(?ms)^kernel_args\s*=\s*(\[.*?\])', t)
    words = json.loads(km.group(1))
    missing = [d for d in drop if d not in words]
    keep = [w for w in words if w not in drop]
    n = len(' '.join(keep))
    status = 'OK' if n + 18 <= 970 else 'OVER'
    nf = '%s/lines/s1-auto-%s-args-tablet.toml' % (A, new)
    hdr = ('# AUTO short copy (29 Nov 2026, orchestrator) of %s for q7 case %s: the boot line limit is len + 18 <= 970.\n'
           '# Dropped: %s (%s). %d B. Everything else as the source.\n' % (lf.split('/')[-1], new, ' '.join(d for d in drop if d in words), why, n))
    body = t[:km.start(1)] + json.dumps(keep) + t[km.end(1):]
    open(nf, 'w').write(hdr + body)
    sha = hashlib.sha256(open(nf, 'rb').read()).hexdigest()[:8]
    nc = re.sub(r'^' + re.escape(old) + r'\)', new + ')', case)
    nc = re.sub(r'N=([A-Za-z0-9-]+)', lambda mm: 'N=' + mm.group(1) + 's', nc, count=1)
    nc = nc.replace(am.group(0), 'A=' + nf.replace(B, '$M'))
    if any(a in drop for a in AUDIO):
        nc = nc.replace('SOUND=stock;', 'SOUND=;', 1)  # q7 :185 refuses a sound run without sound words
    nc = nc.replace(';;  #', ';;  # AUTO short copy of %s (line %s, %d B; dropped %s).' % (old, sha, n, ' '.join(d for d in drop if d in words)), 1)
    out.append(nc)
    print('%-6s %4d B %s %s  missing-drops: %s' % (new, n, status, sha, missing))
open(A + '/inserts/30-short.cases', 'w', encoding='utf-8').write('\n'.join(out) + '\n')
print('staged', A + '/inserts/30-short.cases')
