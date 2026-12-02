#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""CH2 item 2 (30 Nov 2026): bind IcelandWatchdog to the 26C5035r collection's own IOWatchdog (AppleARMWatchdogTimer kext).

iokit/Native/SoftwareAES/gen_bindings.py for this class (its algorithm and checks are UniXNU-sheng 1108068
scripts/build-gop-legacy-display-27.py:828-879), plus the IOService-override check of iokit/Native/IcelandUsbHost/gen_abi.py:
  - the compiled object's __ZTV15IcelandWatchdog has exactly the fixture's slots (276 for 26C5035r), each signed with the
    original diversity (IA key, address diversity);
  - a slot that is not IcelandWatchdog's own and names IOWatchdog is the original entry, never the abstract one
    (pure_target); any other slot is a kernel IOService method (slot < base_slots);
  - every IOService slot the original overrides in its kext (fixture service_overrides: 0, 1, 7, 191, 244) is ours or
    reaches the original's override;
  - every IOWatchdog symbol the object imports or its vtable names is bound: a metaclass or vtable as an absolute
    address, a function through a "bti c; b <name>.original" stub (XnuPrelink re-aims those branches after it moves the
    kernel's code and checks each target is retained kext code).
The fixture is build/runs/ch2/scripts/g01-wdt-fixture.py's (sheng's layout, original kernelcache addresses); collection
addresses are those plus collection_slide. It is read from outside the tree.

  gen_bindings.py FIXTURE.json IcelandWatchdog.cpo OUT_STUBS.s OUT_ADDRESSES.s "provenance line"
"""
import json, struct, sys

fixture_path, obj_path, out_stubs, out_addresses, provenance = sys.argv[1:6]
fx = json.load(open(fixture_path))
d = open(obj_path, 'rb').read()
assert struct.unpack_from('<I', d, 0)[0] == 0xfeedfacf, 'not a 64-bit Mach-O object'
ncmds = struct.unpack_from('<I', d, 16)[0]
p, sections, symtab = 32, [], None
for _ in range(ncmds):
    cmd, size = struct.unpack_from('<II', d, p)
    if cmd == 0x19:
        nsects = struct.unpack_from('<I', d, p + 64)[0]
        for i in range(nsects):
            s = p + 72 + i * 80
            sections.append(dict(name=d[s:s + 16].split(b'\0')[0].decode(), seg=d[s + 16:s + 32].split(b'\0')[0].decode(),
                                 addr=struct.unpack_from('<Q', d, s + 32)[0], size=struct.unpack_from('<Q', d, s + 40)[0],
                                 offset=struct.unpack_from('<I', d, s + 48)[0], reloff=struct.unpack_from('<I', d, s + 56)[0],
                                 nreloc=struct.unpack_from('<I', d, s + 60)[0]))
    elif cmd == 0x2:
        symtab = struct.unpack_from('<4I', d, p + 8)
    p += size
symoff, nsyms, stroff, _ = symtab
syms = []
for i in range(nsyms):
    strx, ntype, nsect, _, value = struct.unpack_from('<IBBHQ', d, symoff + i * 16)
    syms.append((d[stroff + strx:d.index(b'\0', stroff + strx)].decode(), ntype, nsect, value))
by_name = {n: (t, s, v) for n, t, s, v in syms}
vt_name = '__ZTV15IcelandWatchdog'
_, vt_sect, vt_addr = by_name[vt_name]
sect = sections[vt_sect - 1]
relocs = {}
for i in range(sect['nreloc']):
    address, info = struct.unpack_from('<iI', d, sect['reloff'] + i * 8)
    relocs[sect['addr'] + address] = (info & 0xffffff, info >> 27 & 1, info >> 28)


def entry(i):
    at = vt_addr + 16 + 8 * i
    if at + 8 > sect['addr'] + sect['size'] or at not in relocs:
        return None
    index, extern, kind = relocs[at]
    word = struct.unpack_from('<Q', d, sect['offset'] + at - sect['addr'])[0]
    if extern:
        name = syms[index][0]
    else:
        target = word & 0xffffffff
        name = next(n for n, t, s, v in syms if s == index and v == target)
    return name, word, kind


n = len(fx['slots'])
entries = [entry(i) for i in range(n + 1)]
assert all(entries[:n]) and entries[n] is None, f'{vt_name}: not exactly the {n} IOWatchdog entries'
slide = int(fx['collection_slide'], 16)
pure = int(fx['pure_target'], 16)
bindings = {k: int(v, 16) for k, v in fx['bindings'].items()}
family = ('10IOWatchdog',)
own = ('__ZN15IcelandWatchdog', '__ZNK15IcelandWatchdog')
used = set()
for i, (name, word, kind) in enumerate(entries[:n]):
    target, diversity = (int(x, 16) for x in fx['slots'][i])
    assert kind == 11 and word >> 63 and word >> 48 & 1 and word >> 49 & 3 == 0 and (word >> 32) & 0xffff == diversity, \
        f'{vt_name} slot {i} ({name}) is not signed IA, address-diverse, with the original diversity {diversity:#x}'
    original = fx.get('service_overrides', {}).get(str(i))
    if original:
        assert name.startswith(own) or name == original[0], f'slot {i}: {name}, the original overrides it with {original[0]}'
    if name.startswith(own):
        continue
    if any(c in name for c in family):
        assert target != pure, f'slot {i}: the abstract original slot is implemented'
        assert bindings.setdefault(name, target) == target, f'slot {i} ({name}) is not the original entry'
        used.add(name)
    else:
        assert i < fx['base_slots'], f'slot {i} ({name}) is a kernel method beyond the IOService slots'
undefined = {name for name, t, s, v in syms if t & 0x0e == 0 and t & 1 and any(c in name for c in family)}
assert not undefined - set(bindings), f'unbound imports: {sorted(undefined - set(bindings))}'
used |= undefined
data = ('10gMetaClassE', '9metaClassE', '10superClassE')
stubs = [f'/* {provenance} */', '\t.text', '\t.p2align 2']
addresses = [f'/* {provenance} */']
for name in sorted(used):
    va = bindings[name] + slide
    if name.startswith('__ZTV') or name.endswith(data):
        addresses += [f'\t.globl {name}', f'\t.set {name}, {va:#x}']
    else:
        addresses += [f'\t.globl {name}.original', f'\t.set {name}.original, {va:#x}']
        stubs += [f'\t.globl {name}', f'{name}:', '\t.long 0xd503245f\t/* bti c */', f'\tb {name}.original']
open(out_stubs, 'w').write('\n'.join(stubs) + '\n')
open(out_addresses, 'w').write('\n'.join(addresses) + '\n')
print(f'{vt_name}: {n} slots, each with the original diversity; {len(used)} IOWatchdog symbols bound '
      f'({sum(1 for u in used if u.startswith("__ZTV") or u.endswith(data))} data, '
      f'{sum(1 for u in used if not (u.startswith("__ZTV") or u.endswith(data)))} stubs); slide {slide:#x}')
