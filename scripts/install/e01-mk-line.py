#!/usr/bin/env python3
# INST69 e01 (v2, 30 Nov ~02:00): make the install-6.9 line from install-6.8.9's 62721de3 (read only) and print its word table.
# Writes ONLY build/install-s0/install6-9/install-6.9-args-tablet.toml (refuses to overwrite a different file unless REMAKE=1).
#   GPUWORD=agx-usecount=cb (default) | agx-set=1   (lane GPU3's one add-on word, once addon-kit2-set-1 is the pinned add-on)
# v2 (owner 4b): iceusbh = uh11d's exact tested 469237687 (0x1bf7ffb7), no longer the reduced 138837943.
import hashlib, os, sys, tomllib
B = '${ICELAND_ROOT}/build'
BASE = B + '/install-s0/device/install-6.8.7-args-tablet.toml'
BASESHA = '62721de300dffd1b42dde21fe8f95820bb8252eeeb983fb26ec195c87f294f06'
OUT = B + '/install-s0/install6-9/install-6.9-args-tablet.toml'
GPUWORD = os.environ.get('GPUWORD', 'agx-usecount=cb')
assert GPUWORD in ('agx-usecount=cb', 'agx-set=1'), GPUWORD
raw = open(BASE, 'rb').read()
assert hashlib.sha256(raw).hexdigest() == BASESHA, 'the base line is not 62721de3'
base = tomllib.loads(raw.decode())['payload']['kernel_args']
assert len(base) == 63 and base.count('iceusbh=3') == 1
USBH = 0x1bf7ffb7                       # owner 4b: uh11d's exact word (USB host PASS, owner present, 30 Nov 00:02)
assert USBH == 469237687
words = []
for w in base:
    if w == 'iceusbh=3':
        words += ['iceusbh=%d' % USBH, 'iceusbh_ma=2000']
    else:
        words.append(w)
ADD = ['icepcie_force=1', 'icegpu_eco25=1', 'icecam_cam3=63', GPUWORD]
words += ADD
line = ' '.join(words)
n = len(line)
assert n + 18 <= 970, 'the line is %d B: len + 18 = %d > 970' % (n, n + 18)
gpu = ('agx-usecount=cb: gpa1s / cam3o PASS (GPUADD form); in addon-kit2-all1-1 it is GPU2\'s alias of m2v-surface-use-cmdbuf=1\n'
       '#     (gpb1s PASS): the same code (runs/gpu2/ci/patches/adrenometal-gpu2-bundle.patch :191-199). Owner 1a: lane GPU3\'s\n'
       '#     agx-set=1 replaces it once its add-on (addon-kit2-set-1) is pinned (scripts/s02-swap-agxset.sh).'
       if GPUWORD == 'agx-usecount=cb' else
       'agx-set=1 (owner 1a): lane GPU3\'s one add-on word = agx-usecount=cb + agx-present-sync=1 + agx-bindcache=1 +\n'
       '#     agx-cbsched=1 + agx-cbwait=1 (kit2-pbv, runs/gpu3), in the pinned add-on addon-kit2-set-1.')
head = '''# INST69 lane (30 Nov 2026, v2): the install-6.9 line. = install-6.8.9's line (install-6.8.7-args-tablet.toml 62721de3, 63 words,
# 861 B) with, as install defaults, only words whose tablet run PASSED (build/runs/auto/LOG.md; STATE 0z425-0z435):
#   iceusbh=3 -> iceusbh=%d (%#x): uh11d's exact word (USB host PASS, owner present, 30 Nov 00:02; owner 4b), no RESUME.
#     Host role only with the cable rule (TC + OTG + APPLE: an OTG adapter with a device, we source VBUS); a PC cable or
#     nothing keeps the device console.
#   iceusbh_ma=2000: uh11 / uh11d's VBUS boost limit (the owner's Linux asks 2000; default 500 never powered a device).
#   icepcie_force=1 icegpu_eco25=1: stabr PASS (3 of 4 STAB words; icedsp_stopfirst FAILED and stays OFF).
#   icecam_cam3=63: cam3t PASS + cam3o (QuickTime live preview + recording, owner).
#   %s
# OFF: agx-wsbudget (chgbs FAIL), icedsp_stopfirst, icegpu_restart (stabhr FAIL), agx-cishaderwrite (owner 6b), K2 / PUD / CHK /
# GAINS-LD / CHX words, iceset. %d B (%d with the NUL; len + 18 = %d). Made by build/install-s0/install6-9/scripts/e01-mk-line.py.
''' % (USBH, USBH, gpu, n, n + 1, n + 18)
body = '[payload]\nsize_mib = 240\nkernel_args = [%s]\n' % ', '.join('"%s"' % w for w in words)
text = (head + body).encode()
if os.path.exists(OUT) and open(OUT, 'rb').read() != text and os.environ.get('REMAKE') != '1':
    sys.exit('REFUSED: %s exists with other content (REMAKE=1 replaces this lane\'s own file)' % OUT)
open(OUT, 'wb').write(text)
chk = tomllib.loads(open(OUT, 'rb').read().decode())['payload']['kernel_args']
assert chk == words
sha = hashlib.sha256(text).hexdigest()
print('line: %d words, %d B, len + 18 = %d (<= 970); sha256 %s' % (len(words), n, n + 18, sha))
print('changed vs 62721de3: iceusbh=3 -> iceusbh=%d; + iceusbh_ma=2000 %s' % (USBH, ' '.join(ADD)))
print('room left: %d B' % (952 - n))
print('ARGSSHA=%s' % sha)
