#!/usr/bin/env python3
"""check-addon-noclients2.py (22 Dec 2026, v2 of check-addon-noclients.py): install-kit guard, PC only, reads the add-on only.

  python3 -I check-addon-noclients2.py [--strict-bin] GPU.ADDON

An install add-on must carry no test clients. FAILS (exit 1) and lists the members when gpu.addon holds
  - a test client: bin/nmm5, bin/nmgb, bin/iceland-vm16 (the client names runs/allk/scripts/mk-addon-allk.py ships at
    /private/var/ngpu/bin/<name>), or any LaunchAgent/LaunchDaemon plist labelled org.iceland.nmm5;
  - (v2) a test-only job: any member whose name contains org.iceland.statesnap (e.g. daemons/org.iceland.statesnap.plist,
    Library/LaunchDaemons/org.iceland.statesnap.plist), or any plist whose bytes name the label org.iceland.statesnap;
  - with --strict-bin: ANY member under bin/ (= /private/var/ngpu/bin).
Not forbidden on purpose: org.iceland.assetguard (it may go onto an install).
"""
import struct, sys, zlib

CLIENTS = ('bin/nmm5', 'bin/nmgb', 'bin/iceland-vm16')
TEST_ONLY = ('org.iceland.statesnap',)   # v2: test-only job names an install add-on must never contain


def members(path):
    a = open(path, 'rb').read()
    if a[:8] != b'NGPUADD2':
        sys.exit('FAIL: %s is not NGPUADD2' % path)
    n, _, total = struct.unpack_from('<IIQ', a, 8)
    if total != len(a):
        sys.exit('FAIL: %s length is not its header total' % path)
    out, at = [], 24
    for _ in range(n):
        nb, mode, size, packed = struct.unpack_from('<IIQQ', a, at); at += 24
        name = a[at:at + nb - 1].decode(); at += (nb + 7) & ~7
        data = zlib.decompress(a[at:at + packed]); at += (packed + 7) & ~7
        if len(data) != size:
            sys.exit('FAIL: member %s size' % name)
        out.append((name, data))
    return out


def main():
    args = sys.argv[1:]
    strict = '--strict-bin' in args
    args = [x for x in args if x != '--strict-bin']
    if len(args) != 1:
        sys.exit(__doc__)
    rows = members(args[0])
    bad = []
    for name, data in rows:
        base = name.rsplit('/', 1)[-1]
        if name in CLIENTS:
            bad.append('test client ' + name)
        elif base == 'org.iceland.nmm5.plist' or (name.endswith('.plist') and b'org.iceland.nmm5' in data):
            bad.append('nmm5 agent ' + name)
        elif any(t in name for t in TEST_ONLY):
            bad.append('test-only job ' + name)
        elif name.endswith('.plist') and any(t.encode() in data for t in TEST_ONLY):
            bad.append('test-only label in ' + name)
        elif strict and name.startswith('bin/'):
            bad.append('bin/ member ' + name)
    if bad:
        print('FAIL: install add-on %s carries %d forbidden member(s)%s:' % (args[0], len(bad), ' (--strict-bin)' if strict else ''))
        for b in bad:
            print('  ' + b)
        sys.exit(1)
    print('PASS: %s: %d members, no test client / nmm5 agent / statesnap job%s' % (args[0], len(rows), ', no bin/ member' if strict else ''))


main()
