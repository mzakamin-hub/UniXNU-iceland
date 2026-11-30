#!/usr/bin/env python3
# INST69 e02 (v2): the i690r RAM-test line and its q7 case, as a .cases file ready for runs/auto/inserts/ (q7-oc.sh is NOT
# edited here; the orchestrator copies the file in). Made from the CURRENT install-6.9 line (its sha256 printed and written).
# The q7 route needs reset-after= + reenter-uboot=1 (+33 B), the install line is 947 B (941 with agx-set=1), the limit
# len + 18 <= 970: two words an unattended run cannot see are left out (owner 5: yes): iceusbh_ma=2000 (the VBUS boost limit;
# the boost needs an OTG device and USB online 0, and the PC cable is a computer) and icesnd_loud=1 (the speaker volume cap).
# env: CASE (default i690r; a changed line needs a NEW case name: apply-inserts.sh skips a name q7 already has),
#      KDIR (build dir name, default build-642f4b8-drv2-pmk-strong), W (8 hex kernel-dc pin, default 687f0f19),
#      ADDON (dir name, default addon-kit2-all1-1), ADPIN / TCPIN (8 hex, default ee79ed2a / 13553da5), REMAKE=1.
import hashlib, os, sys, tomllib
H = '${ICELAND_ROOT}/build/install-s0/install6-9'
SRC = H + '/install-6.9-args-tablet.toml'
E = os.environ.get
CASE, KDIR, W = E('CASE', 'i690r'), E('KDIR', 'build-642f4b8-drv2-pmk-strong'), E('W', '687f0f19')
ADDON, ADPIN, TCPIN = E('ADDON', 'addon-kit2-all1-1'), E('ADPIN', 'ee79ed2a'), E('TCPIN', '13553da5')
OUT = H + '/lines/s1-%s-args-tablet.toml' % CASE
CASES = H + '/lines/95-%s.cases' % CASE
raw = open(SRC, 'rb').read()
SRCSHA = hashlib.sha256(raw).hexdigest()
words = tomllib.loads(raw.decode())['payload']['kernel_args']
DROP = ['iceusbh_ma=2000', 'icesnd_loud=1']
for d in DROP:
    assert d in words
gpu = [w for w in words if w in ('agx-usecount=cb', 'agx-set=1')]
assert len(gpu) == 1, gpu
t = [w for w in words if w not in DROP] + ['reset-after=600', 'reenter-uboot=1']
n = len(' '.join(t))
assert n + 18 <= 970, n
head = ('# q7 %s (30 Nov 2026, INST69 v2): UNATTENDED RAM boot test of install-6.9 = the install line\n'
        '# install-6.9-args-tablet.toml %s (%d words) - iceusbh_ma=2000 - icesnd_loud=1 + reset-after=600 reenter-uboot=1.\n'
        '# Dropped (unseen unattended; owner 5 yes): iceusbh_ma (VBUS needs an OTG device; the PC cable is a computer), icesnd_loud.\n'
        '# %d B, len + 18 = %d. Made by install6-9/scripts/e02-mk-i690r.py. HELD (nothing fires; q7-oc.sh not edited).\n'
        % (CASE, SRCSHA[:8], len(words), n, n + 18))
text = (head + '[payload]\nsize_mib = 240\nkernel_args = [%s]\n' % ', '.join('"%s"' % w for w in t)).encode()
os.makedirs(H + '/lines', exist_ok=True)
if os.path.exists(OUT) and open(OUT, 'rb').read() != text and E('REMAKE') != '1':
    sys.exit('REFUSED: %s exists with other content (REMAKE=1 replaces this lane\'s own file)' % OUT)
open(OUT, 'wb').write(text)
sha = hashlib.sha256(text).hexdigest()
gpupass = ('"native-metal: compiler-extra-args-v1 forwarded"; INFO: the add-on\'s agx-usecount=cb line in WindowServer'
           if gpu == ['agx-usecount=cb'] else
           '"native-metal: compiler-extra-args-v1 forwarded"; the add-on\'s agx-set=1 line(s) in WindowServer (GPU3\'s pass lines: '
           'use count, present sync, bind cache, cb sched, cb wait), no OUT_OF_DEVICE_MEMORY, CI probe incl. CIKL OK')
case = (
    '%s) N=inst69-%s-1; SOUND=quiet; K=$M/private/kit2-gpu/%s/kernel-dc/kernel.macho; W=%s; '
    'A=$M/install-s0/install6-9/lines/s1-%s-args-tablet.toml; export L6_AD=$M/private/install6-gpu/%s '
    'L6_ADPIN=%s L6_TCPIN=%s L4_SEED=install61 L4_BOOT=$M/install-s0/s1/tab-boot-s1.sh '
    'S8_ADT_VARIANT=$M/runs/chk/lines/adt-variant-chk-syscfg.toml;;  # INST69 30 Nov: HELD until the kernel\'s QEMU bars all1off / '
    'all1on2 PASS. UNATTENDED (no owner, no adapter, PC cable in) RAM boot test of install-6.9 = i689r\'s shape: line '
    'install6-9/lines/s1-%s-args-tablet.toml %s (the install line %s - iceusbh_ma=2000 - icesnd_loud=1 + reset-after=600 '
    'reenter-uboot=1) with the install kernel pin (K / W) via the -pmk-strong alias; add-on %s %s / %s (the install add-on '
    'pin); ADT = the install\'s: the CHK syscfg variant 8c677f83 (as chkor); RAM boot, USB console (the PC cable: the device '
    'console must stay up all boot); WRITES as i689r + stabr\'s icepcie_force pipe CBCR RMW (undone at pcie_down); the USB host '
    'steps run only on an OTG device (none: unattended); iceusbh 469237687 = uh11d\'s (no RESUME); pass: macOS up, CI probe '
    'OK, 0 crash reports; "icepon: ponlog ptr"; "pipe cbcr (icepcie_force=1)" with Wi-Fi up (link up, DHCP); "icegpu: '
    'icegpu_eco25=1: TPL1_DBG_ECO_CNTL1 gets bit 25"; "iceusbh: apple: macOS host stack (gate rule, smmu 1, sinkhost 0), no '
    'VBUS write"; "iceusbh: UH10: apple write look 1, U3 not passed 1, pm look 1, resume 0" ... "port floor 1"; "iceusbh: '
    'UH11: devon 1"; a "iceusbh: gate closed" line and NO "THE USB CONSOLE GOES AWAY" line (the console capture runs to the '
    'reset); %s; INFO: "icecam: svc: CAM3 words (icecam_cam3 0x3f)" if a camera client starts; MUSTNOT: "icedsp: stop asked '
    'first", any "uh10 ps" / "uh10 db" / "uh11 pm" / "uh11 devon" line (no host entry), "iceusbh: uh10: pm floor" (no host '
    'stack); no panic / no esr 0x96000010 / no smmu FAULT; back to Arch with no SoC reset; then '
    'install6-9/scripts/s4-slot-i690-local.sh needs the tablet copy ~/iceland-install/i690/macos-boot.img and the owner\'s '
    'yes (3: yes after the bars and this boot pass); HELD\n'
    % (CASE, CASE, KDIR, W, CASE, ADDON, ADPIN, TCPIN, CASE, sha[:8], SRCSHA[:8], ADDON, ADPIN, TCPIN, gpupass))
assert '<' not in case.split(';;')[0]
ctext = ('# INST69 (30 Nov 2026, v2): the install-6.9 RAM test %s, one q7 case line, ready for runs/auto/inserts/ '
         '(apply-inserts.sh adds it before gld1)). Line %s %s, install line %s.\n' % (CASE, os.path.basename(OUT), sha[:8], SRCSHA[:8])
         + case).encode()
if os.path.exists(CASES) and open(CASES, 'rb').read() != ctext and E('REMAKE') != '1':
    sys.exit('REFUSED: %s exists with other content (REMAKE=1 replaces this lane\'s own file)' % CASES)
open(CASES, 'wb').write(ctext)
print('%s line: %d words, %d B, len + 18 = %d; sha256 %s (from the install line %s)' % (CASE, len(t), n, n + 18, sha, SRCSHA))
print('cases file: %s sha256 %s' % (CASES, hashlib.sha256(ctext).hexdigest()))
