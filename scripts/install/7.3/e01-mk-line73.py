#!/usr/bin/env python3
"""INSTALL73 e01: the install-7.3 line = install7-2/install-7.2-args-tablet.toml (98e2e512, the 7.2 line)
+ ONE added word icegpu_uifloor=1000 (at the end; owner 02 Dec 10:16: GPU floor 1000, installed without its own run).
Writes install7-3/install-7.3-args-tablet.toml."""
import hashlib, os, sys, tomllib
B = '${ICELAND_ROOT}/build'
SRC = B + '/install-s0/install7-2/install-7.2-args-tablet.toml'
SRCSHA = '98e2e512da2799d22a9af202cae3e6748e41cc984a41abace3127a6eceb0160a'
OUT = B + '/install-s0/install7-3/install-7.3-args-tablet.toml'
WORD = 'icegpu_uifloor=1000'
RUNONLY = ['reset-after=780', 'reenter-uboot=1', 'icegst=240', 'icedtr=1', 'icewilog=2', 'icedp_census=1', 'icedp_i2ctest=1', 'icecallout=3']
raw = open(SRC, 'rb').read()
if hashlib.sha256(raw).hexdigest() != SRCSHA:
    sys.exit('the 7.2 line is not 98e2e512')
w = tomllib.loads(raw.decode())['payload']['kernel_args']
if any(x.split('=')[0] == 'icegpu_uifloor' for x in w):
    sys.exit('the 7.2 line already has icegpu_uifloor')
out = w + [WORD]
line = ' '.join(out)
if len(line) + 18 > 970:
    sys.exit('REFUSED: len + 18 = %d > 970' % (len(line) + 18))
hdr = ('# INSTALL73 lane (02 Dec 2026): the install-7.3 line = install7-2/install-7.2-args-tablet.toml 98e2e512 + ONE added\n'
       '# word: icegpu_uifloor=1000 (GPU UI floor 1000 MHz; the line wins over the built-in 726; owner 02 Dec, no own run). Nothing\n'
       '# else changed. Kernel kit2-dpa3 83ad67cd (kernel-dc d8d64e6b); add-on addon-kit2-g3-1 63de8aab / a70bb083.\n'
       '# %d words, %d B (len + 18 = %d). Made by install-s0/install7-3/scripts/e01-mk-line73.py.\n' % (len(out), len(line), len(line) + 18))
body = '[payload]\nsize_mib = 240\nkernel_args = [' + ', '.join('"%s"' % x for x in out) + ']\n'
data = (hdr + body).encode()
if os.path.exists(OUT) and open(OUT, 'rb').read() != data:
    sys.exit('REFUSED: %s exists with other content' % OUT)
open(OUT, 'wb').write(data)
print('ARGSF=' + OUT)
print('ARGSSHA=' + hashlib.sha256(data).hexdigest())
print('words %d, %d B, len+18 = %d; added: %s' % (len(out), len(line), len(line) + 18, WORD))
