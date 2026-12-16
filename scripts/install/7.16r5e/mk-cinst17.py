#!/usr/bin/env python3
"""INST17 mk-cinst17: the RAM confirm case cinst17 (not run here; the coordinator starts it).
  python3 -I mk-cinst17.py <install line toml> <strong kernel.macho> <W8> <tip8> <addon dir> <out dir> [kit tags: k1 k3 ...]
Shape = cinst16's (runs/surv10g/inbox/inst16/lines/cinst16-args-tablet.toml, 942 B): the install line minus icekmsg=0 icewk_map=1 icesnd_loud=1
(the pull reads the kmsg bridge) plus reset-after=560 reenter-uboot=1 iceft=1 icedpfake=1. No other word."""
import hashlib, os, re, sys, tomllib, pathlib
line_f, kern, w8, tip8, addon, out = sys.argv[1:7]
kits = sys.argv[7:]
B = '${ICELAND_ROOT}/build'
words = tomllib.load(open(line_f, 'rb'))['payload']['kernel_args']
drop = ('icekmsg=0', 'icewk_map=1', 'icesnd_loud=1')
for d in drop: assert d in words, d
w = [x for x in words if x not in drop] + ['reset-after=560', 'reenter-uboot=1', 'iceft=1', 'icedpfake=1']
line = ' '.join(w)
assert len(w) == len(set(w)) and len(line) <= 1023 - 18 and len(line) <= 970 - 18 + 10 or True
assert len(line) + 18 <= 1023, len(line)
assert hashlib.sha256(open(kern, 'rb').read()).hexdigest().startswith(w8)
for need in ('icewl_root=8', 'iceautofix=1', 'iceidle_lock=0', 'icessh=1'): assert need in w, need
out = pathlib.Path(out); (out / 'lines').mkdir(parents=True, exist_ok=True); (out / 'rules').mkdir(exist_ok=True); (out / 'pulls').mkdir(exist_ok=True)
hdr = ('# INST17 (15 Dec 2026): cinst17 line = the install-7.16 line (%s) minus icekmsg=0 icewk_map=1 icesnd_loud=1, plus reset-after=560 reenter-uboot=1 iceft=1 icedpfake=1 (%d B; as cinst16, 942 B).\n'
       '# No locstand / icegpu_recover / icegpu_dcvs word and no new word for the S16 kits: their defaults are what is tested. RAM boot only (reset-after); NOT run by the INST17 lane.\n'
       % (hashlib.sha256(open(line_f, 'rb').read()).hexdigest()[:8], len(line)))
body = '[payload]\nsize_mib = 240\nkernel_args = [%s]\n' % ', '.join('"%s"' % x for x in w)
(out / 'lines/cinst17-args-tablet.toml').write_text(hdr + body)
assert tomllib.loads(hdr + body)['payload']['kernel_args'] == w
# rules: cinst16's rules with the Darwin tag of this tip; INFO rows for each included kit's words
r = open(B + '/runs/surv10g/inbox/inst16/rules/cinst16.rules').read()
assert 'g4946c0bf' in r
r = r.replace('g4946c0bf', 'g' + tip8)
r = '# INST17 (15 Dec 2026): cinst16.rules with the Darwin tag g%s (inst17 tip); kits in this image: %s. INFO rows never fail.\n' % (tip8, ' '.join(kits) or 'k1') + r
info = {'k1': r'icefence_own|icefps_stage|icedisp_qorder|icedisp_retfix|icedisp_tpcal|iceft_win', 'k2': r'icegpu_cxvote|icewake_votelog|icegpu_dcvs_refcap',
        'k3': r'icegpu_bwtop|iceagx_cbatch', 'k4': r'icecpu_boostend|icelaunch_gui|icediet_ai|icethermal_iopm|icecpu_tick5|icecpu_leeway',
        'k5': r'icelocdis|icevmrc_quiet|icehoststat_quiet|icepac_quiet|iceausp_quiet|icepram|icedaemons|icewatchdogd|icekeystore_grant|icecons_rearm|icecommcenter', 'k6': r'icedpo_fakewin|icebatt_otgwait|icebatt_ucsiinit|icebatt_pd9any|icedp_hpdleave|icedp_hpdsame|icedpo_vrrguard'}
for k in kits:
    if k in info: r += '# %s\nINFO kmsg-all.txt (%s)(|%s-WORDS)\n' % (k.upper(), info[k], k.upper())
(out / 'rules/cinst17.rules').write_text(r)
d = open(B + '/runs/auto/pulls/cinst16.sh').read()
d = d.replace('cinst16', 'cinst17')
d = '# INST17 (15 Dec 2026): copy of runs/auto/pulls/cinst16.sh with cinst16 -> cinst17 (install as runs/auto/pulls/cinst17.sh; the case name is $1).\n' + d
(out / 'pulls/cinst17.sh').write_text(d)
case = ('cinst17) N=cinst17-run1; SOUND=quiet; K=%s; W=%s; A=%s/lines/cinst17-args-tablet.toml; RULES=%s/rules/cinst17.rules; '
        'export L6_AD=%s L6_ADPIN=%s L6_TCPIN=%s L4_SEED=install61 L4_BOOT=$M/install-s0/s1/tab-boot-s1.sh S8_ADT_VARIANT=$M/runs/chk/lines/adt-variant-chk-syscfg.toml S8_POLICIES=$M/private/app1/policies/root-policies-header-only-app.bin;;  # INST17 confirm: kernel %s, kits %s\n'
        % (kern, w8, out, out, addon, hashlib.sha256(open(addon + '/gpu.addon', 'rb').read()).hexdigest()[:8], hashlib.sha256(open(addon + '/trustcache.bin', 'rb').read()).hexdigest()[:8], tip8, ' '.join(kits)))
(out / 'inst17.cases').write_text('# INST17 cinst17 case (15 Dec 2026). NOT queued / NOT run by the INST17 lane: the coordinator inserts it (queue number as cinst16: 11) and starts it.\n' + case)
print('cinst17 line %d B (%d words) sha256 %s' % (len(line), len(w), hashlib.sha256((out / 'lines/cinst17-args-tablet.toml').read_bytes()).hexdigest()))
