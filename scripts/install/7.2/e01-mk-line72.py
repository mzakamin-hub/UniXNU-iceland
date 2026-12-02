#!/usr/bin/env python3
"""INSTALL72 e01: the install-7.2 line = install7-1/install-7.1-kit3-59-args-tablet.toml (fc041f70, the installed 7.1 line)
+ ONE added word icedpa=79 (at the end), exactly as the dpa3s tablet run used it. Cross-check: the result must equal the dpa3s
run line (runs/dpa3/lines/s1-dpa3s-args-tablet.toml) minus the 8 run-only words. Writes install7-2/install-7.2-args-tablet.toml."""
import hashlib, os, sys, tomllib
B = '${ICELAND_ROOT}/build'
SRC = B + '/install-s0/install7-1/install-7.1-kit3-59-args-tablet.toml'
SRCSHA = 'fc041f700e7466bb840ae93aebeab34ac7109be93a769416fc1ff8287909c2e2'
RUN = B + '/runs/dpa3/lines/s1-dpa3s-args-tablet.toml'
OUT = B + '/install-s0/install7-2/install-7.2-args-tablet.toml'
WORD = 'icedpa=79'
RUNONLY = ['reset-after=780', 'reenter-uboot=1', 'icegst=240', 'icedtr=1', 'icewilog=2', 'icedp_census=1', 'icedp_i2ctest=1', 'icecallout=3']
raw = open(SRC, 'rb').read()
if hashlib.sha256(raw).hexdigest() != SRCSHA:
    sys.exit('the 7.1 line is not fc041f70')
w = tomllib.loads(raw.decode())['payload']['kernel_args']
if any(x.split('=')[0] == 'icedpa' for x in w):
    sys.exit('the 7.1 line already has icedpa')
out = w + [WORD]
run = tomllib.load(open(RUN, 'rb'))['payload']['kernel_args']
if WORD not in run:
    sys.exit('dpa3s did not run icedpa=79')
runi = [x for x in run if x not in RUNONLY]
print('dpa3s run line minus the run-only words == the 7.2 line:', runi == out)
if sorted(runi) != sorted(out):
    sys.exit('REFUSED: the 7.2 words differ from dpa3s minus run-only: only7.2 %r only dpa3s %r'
             % ([x for x in out if x not in runi], [x for x in runi if x not in out]))
line = ' '.join(out)
if len(line) + 18 > 970:
    sys.exit('REFUSED: len + 18 = %d > 970' % (len(line) + 18))
hdr = ('# INSTALL72 lane (02 Dec 2026): the install-7.2 line = install7-1/install-7.1-kit3-59-args-tablet.toml fc041f70 (the installed\n'
       '# 7.1 line) + ONE added word: icedpa=79 (as the dpa3s tablet run: macOS DisplayPort audio). Nothing else changed.\n'
       '# Same words as runs/dpa3/lines/s1-dpa3s-args-tablet.toml minus its run-only words. Kernel kit2-dpa3 83ad67cd (kernel-dc d8d64e6b).\n'
       '# %d words, %d B (len + 18 = %d). Made by install-s0/install7-2/scripts/e01-mk-line72.py.\n' % (len(out), len(line), len(line) + 18))
body = '[payload]\nsize_mib = 240\nkernel_args = [' + ', '.join('"%s"' % x for x in out) + ']\n'
data = (hdr + body).encode()
if os.path.exists(OUT) and open(OUT, 'rb').read() != data:
    sys.exit('REFUSED: %s exists with other content' % OUT)
open(OUT, 'wb').write(data)
print('ARGSF=' + OUT)
print('ARGSSHA=' + hashlib.sha256(data).hexdigest())
print('words %d, %d B, len+18 = %d; added: %s' % (len(out), len(line), len(line) + 18, WORD))
