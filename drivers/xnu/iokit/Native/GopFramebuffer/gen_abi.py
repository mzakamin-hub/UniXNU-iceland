#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""iceland disp-1: bind UniXNU GopFramebuffer's NativeLegacyDisplay to the 26C5035r collection's IOMobileFramebufferLegacy.

From UniXNU-sheng 6880068 scripts/build-gop-legacy-display-27.py:1-280 (the header it generates and the bindings it writes), here
on its own, for macOS 27.3 (26C5035r) only, with the kernel's own build doing the compiling (iokit/conf/files):

  gen_abi.py header   FIXTURE.json OUT.h
      OriginalLegacyFramebufferABI.h: the original class as opaque storage of the fixture's instance size, every original slot
      declared under a name whose pointer-authentication discriminator is that slot's diversity (the fixture's "names" are
      checked here), the fixture's field offsets as constants.
  gen_abi.py bindings FIXTURE.json NativeLegacyDisplay.cpo OUT_STUBS.s OUT_ADDRESSES.s KERNELCACHE "provenance"
      checks the compiled object's __ZTV19NativeLegacyDisplay: exactly the fixture's slots, each signed IA with address
      diversity and the original diversity; every abstract original slot implemented by us; any inherited slot below the
      family's either the kernel's IOService entry or the original family's; then writes the bindings: a metaclass or vtable
      as an absolute address, a function through a "bti c; b <name>.original" stub (XnuPrelink re-aims the branch after it
      moves our code), as iokit/Native/NullEthernet/gen_bindings.py does. The fixture's "checks" (the bound IOSurface
      accessors' instruction words) are compared with the kernelcache file first.

The fixture is sheng's scripts/legacy-display-26C5035r.json (UniXNU-sheng 6880068; kernelcache_sha256 d1003b51..., the
collection this kernel is prelinked into). It is read from outside the tree (it holds a few original instruction words) and
not copied in; its addresses plus collection_slide are the collection's.
"""
import hashlib, json, struct, sys


def discriminator(name):
    """clang ptrauth_string_discriminator: SipHash-2-4 with the fixed key, modulo 0xffff, plus one (sheng :52-75)."""
    mask = (1 << 64) - 1
    rotl = lambda x, b: ((x << b) | (x >> (64 - b))) & mask  # noqa: E731
    key = bytes([0xb5, 0xd4, 0xc9, 0xeb, 0x79, 0x10, 0x4a, 0x79, 0x6f, 0xec, 0x8b, 0x1b, 0x42, 0x87, 0x81, 0xd4])
    k0, k1 = struct.unpack('<2Q', key)
    v = [0x736f6d6570736575 ^ k0, 0x646f72616e646f6d ^ k1, 0x6c7967656e657261 ^ k0, 0x7465646279746573 ^ k1]

    def rounds(n):
        for _ in range(n):
            v[0] = (v[0] + v[1]) & mask; v[1] = rotl(v[1], 13) ^ v[0]; v[0] = rotl(v[0], 32)
            v[2] = (v[2] + v[3]) & mask; v[3] = rotl(v[3], 16) ^ v[2]
            v[0] = (v[0] + v[3]) & mask; v[3] = rotl(v[3], 21) ^ v[0]
            v[2] = (v[2] + v[1]) & mask; v[1] = rotl(v[1], 17) ^ v[2]; v[2] = rotl(v[2], 32)
    data = name.encode()
    full = len(data) & ~7
    for i in range(0, full, 8):
        m = struct.unpack_from('<Q', data, i)[0]
        v[3] ^= m; rounds(2); v[0] ^= m
    b = len(data) << 56 & mask
    for i, c in enumerate(data[full:]):
        b |= c << (8 * i)
    v[3] ^= b; rounds(2); v[0] ^= b; v[2] ^= 0xff; rounds(4)
    return (v[0] ^ v[1] ^ v[2] ^ v[3]) % 0xffff + 1


# iceland w3-power (display sleep, boot-arg disp-sleep): two entries of the same collection that the fixture does not name.
# Each is identified by its slot's diversity, which is the pointer-authentication discriminator of the original method's name:
#   slot 419 = IOMobileFramebufferLegacy::do_power_state_change_gated(), which the family calls at every change of its two power
#     states (its own entry returns 0); the backend overrides it, so the slot gets a prototype;
#   slot 322 = IOMobileFramebuffer::powerstate_notify(bool, bool), the power state notification to the display's clients: its
#     original entry is bound as a C entry (the backend does not override it).
OVERLAY_METHODS = {'doPowerStateChange': (419, 'IOReturn doPowerStateChange()',
                                          '_ZN25IOMobileFramebufferLegacy27do_power_state_change_gatedEv')}
OVERLAY_BINDINGS = {'_native_legacy_powerstate_notify': (322, '_ZN19IOMobileFramebuffer17powerstate_notifyEbb')}

# iceland PERF11A rank8 (10 Dec, boot-arg icetp=1): PR #14's relbufinfo release notification. The family's
# IOMobileFramebufferLegacy::relbufinfo_notify_dispatch(unsigned int, unsigned long long, unsigned long long)
# is not a vtable slot in the fixture, so it cannot go through OVERLAY_BINDINGS' slot check; its entry is
# named here by address. Verified 10 Dec against the m3-g4-prev collection kernelcache (sha d1003b51...):
# llvm-nm gives _ZN25IOMobileFramebufferLegacy26relbufinfo_notify_dispatchEjyy at
# 0xfffffff00ac2e780 (= fixture VA 0xfffffe000ac2e780 + collection_slide), with the same bti/pac prologue
# shape as the bound swap_info_notify_dispatch beside it (0xfffffff00ac2e8a0), and the mangled signature
# Ejyy matches the C entry's (display, uint32 swapID, uint64 time1, uint64 time2).
OVERLAY_C_BINDINGS = {'_native_legacy_relbufinfo_notify_dispatch': '0xfffffe000ac2e780'}


def overlay(abi):
    slots = abi['slots']
    for name, (slot, prototype, original) in OVERLAY_METHODS.items():
        assert discriminator(original) == int(slots[slot][1], 16), f'slot {slot} is not {original}'
        abi['names'][name] = abi['names'].pop(f'opaque{slot}')
        abi['methods'][name] = slot
        abi['prototypes'][name] = prototype
    for name, (slot, original) in OVERLAY_BINDINGS.items():
        assert discriminator(original) == int(slots[slot][1], 16), f'slot {slot} is not {original}'
        assert int(slots[slot][0], 16) in range(*(int(x, 16) for x in abi['family_text'])), f'slot {slot}: not the family\'s entry'
        abi['bindings'][name] = slots[slot][0]
    for name, va_text in OVERLAY_C_BINDINGS.items():
        assert int(va_text, 16) in range(*(int(x, 16) for x in abi['family_text'])), f'{name}: not the family\'s entry'
        abi['bindings'][name] = va_text
    return abi


def load(path):
    abi = json.load(open(path))
    assert abi.get('build') == '26C5035r' and abi.get('abi') == 'macos', 'the macOS 27.3 (26C5035r) fixture'
    return overlay(abi)


def header(abi, fixture_name):
    slots = [(int(t, 16), int(d, 16)) for t, d in abi['slots']]
    base = abi['base_slots']
    D, R, N = abi['display'], abi['request'], abi.get('notify', {})
    by_slot = {slot: name for name, slot in abi['methods'].items()}
    pure_target = int(abi['pure_target'], 16)
    pure = {i for i, (t, _) in enumerate(slots) if t == pure_target}
    renames = []
    for opaque, (name, suffix) in abi['names'].items():
        mangled = f'_ZN25IOMobileFramebufferLegacy{len(name)}{name}{suffix}'
        slot = abi['methods'].get(opaque) or int(opaque[len('opaque'):])
        assert discriminator(mangled) == slots[slot][1], f'name {name} has the diversity of slot {slot}'
        renames.append(f'#define {opaque} {name}\n')
    leaves = ' '.join(f'LEAF({i})' for i in abi['leaves'])
    h = f'''// SPDX-License-Identifier: BSD-2-Clause-Patent
// Generated by gen_abi.py from {fixture_name} (UniXNU-sheng 6880068, macOS 27.3 26C5035r): opaque ABI storage for the
// collection's IOMobileFramebufferLegacy. Each original slot is declared under a name whose pointer-authentication
// discriminator is the original slot's diversity, so original callers authenticate the owned subclass's entries. Only
// qualified base prototypes may be called from source. (The text is sheng's build-gop-legacy-display-27.py:111-188.)
#pragma once
#include <IOKit/IOService.h>
#include <libkern/libkern.h>
extern "C" OSObject *native_legacy_default_surface_create(OSObject *,uint32_t,uint32_t);
struct OriginalLegacySwapRequest;
struct OriginalLegacyStateRequest {{uint32_t skipRequested,requested,skipPowered,powered;uint8_t changed;uint8_t pad[11];}};
static constexpr unsigned kLegacyVsyncClients={D['vsync_clients']};
static constexpr unsigned kRequestRect0={R['rect0']},kRequestRect1={R['rect1']},kRequestMasks={R['masks']},kRequestOptions={R['options']},kRequestDims={R['dims']},kRequestSurfaces={R['surfaces']};
#define NATIVE_LEGACY_LEAVES(LEAF) {leaves}
#define NATIVE_LEGACY_DEFAULT_SURFACE 1
#define NATIVE_LEGACY_CANCEL_SWAPS 1
#define NATIVE_LEGACY_MACOS 1
static constexpr unsigned kLegacyCurrentSwap={D['current']};
static constexpr unsigned kRequestDropReasons={R.get('drop_reasons', 0)},kRequestSwapInfoA={R.get('swap_info_a', 0)},kRequestSwapInfoB={R.get('swap_info_b', 0)};
static constexpr unsigned kLegacySwapInfoTime={D.get('swap_info_time', 0)},kLegacySwapInfoHeld={D.get('swap_info_held', 0)};
static constexpr unsigned kNotifyAsyncReference={N.get('async_reference', 0)},kNotifyMask={N.get('mask', 0)},kNotifyLastTime={N.get('last_time', 0)};
static constexpr unsigned kLegacyDefaultSurface={D['default_surface']};
{''.join(renames)}class IOMobileFramebufferLegacy : public IOService {{
 OSDeclareAbstractStructors(IOMobileFramebufferLegacy)
 unsigned char originalPrivate[{abi['instance_size']}-sizeof(IOService)];
public:
 bool installDefaultSurface(uint32_t width,uint32_t height) {{
  auto self=reinterpret_cast<unsigned char *>(this);
  OSObject *root=nullptr,*surface=nullptr;
  memcpy(&surface,self+kLegacyDefaultSurface,sizeof(surface));
  if(surface)return true;
  memcpy(&root,self+{D['surface_root']},sizeof(root));
  if(!root)return false;
  surface=native_legacy_default_surface_create(root,width,height);
  if(!surface)return false;
  // Transfer the factory reference to the family; its stop path releases this field.
  memcpy(self+kLegacyDefaultSurface,&surface,sizeof(surface));
  return true;
 }}
 void installBootDimensions(uint32_t width,uint32_t height) {{
  memcpy(reinterpret_cast<unsigned char *>(this)+{D['width']},&width,4);memcpy(reinterpret_cast<unsigned char *>(this)+{D['height']},&height,4);
 }}
 const OriginalLegacySwapRequest *pendingSwapRequest() const {{
  const OriginalLegacySwapRequest *request=nullptr;
  memcpy(&request,reinterpret_cast<const unsigned char *>(this)+{D['head']},sizeof(request));return request;
 }}
 // Tail queue: head {D['head']}, tail pointer {D['tail']}, each request's next {R['next']} and previous-link {R['prev']}; the head moves
 // to the current-swap slot {D['current']} for the original completion body.
 bool activateOnlyPendingSwap(const OriginalLegacySwapRequest *request) {{
  auto self=reinterpret_cast<unsigned char *>(this);
  auto bytes=reinterpret_cast<const unsigned char *>(request);
  const void *current=nullptr,*head=nullptr,*tail=nullptr,*next=nullptr,*previous=nullptr;
  memcpy(&current,self+{D['current']},8);memcpy(&head,self+{D['head']},8);memcpy(&tail,self+{D['tail']},8);
  if(!request || current || head!=request)return false;
  memcpy(&next,bytes+{R['next']},8);memcpy(&previous,bytes+{R['prev']},8);
  if(previous!=self+{D['head']})return false;
  if(next) {{
   const void *link=self+{D['head']};
   memcpy(const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(next))+{R['prev']},&link,8);
  }} else if(tail!=bytes+{R['next']})return false;
  memcpy(self+{D['current']},&request,8);
  if(next) {{memcpy(self+{D['head']},&next,8);}}
  else {{const void *empty=nullptr,*emptyTail=self+{D['head']};memcpy(self+{D['head']},&empty,8);memcpy(self+{D['tail']},&emptyTail,8);}}
  return true;
 }}
 void free() override;
 bool init(OSDictionary *properties=nullptr) override;
 IOReturn setProperties(OSObject *) override;
 void systemWillShutdown(IOOptionBits) override;
 IOService *probe(IOService *,SInt32 *) override;
 bool start(IOService *) override;
 void stop(IOService *) override;
 IOWorkLoop *getWorkLoop() const override;
 IOReturn newUserClient(task_t,void *,UInt32,IOUserClient **) override;
 IOReturn setPowerState(unsigned long,IOService *) override;
'''
    for i in range(base, len(slots)):
        if i in by_slot:
            h += f' virtual {abi["prototypes"][by_slot[i]]};\n'
        elif i in pure:
            h += f' virtual __attribute__((noreturn)) void opaque{i}()=0;\n'
        else:
            h += f' virtual __attribute__((deprecated("Unclassified ABI: never call from source"))) void opaque{i}();\n'
    h += f'}};\nstatic_assert(sizeof(IOMobileFramebufferLegacy)=={abi["instance_size"]},"Actual original instance extent");\n'
    return h


def macho_sections(d):
    assert struct.unpack_from('<I', d, 0)[0] == 0xfeedfacf, 'not a 64-bit Mach-O'
    ncmds = struct.unpack_from('<I', d, 16)[0]
    p, sections, segments, symtab = 32, [], [], None
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<II', d, p)
        if cmd == 0x19:
            vmaddr, vmsize, fileoff, filesize = struct.unpack_from('<4Q', d, p + 24)
            segments.append((vmaddr, vmsize, fileoff, filesize))
            for i in range(struct.unpack_from('<I', d, p + 64)[0]):
                s = p + 72 + i * 80
                sections.append(dict(addr=struct.unpack_from('<Q', d, s + 32)[0], size=struct.unpack_from('<Q', d, s + 40)[0],
                                     offset=struct.unpack_from('<I', d, s + 48)[0], reloff=struct.unpack_from('<I', d, s + 56)[0],
                                     nreloc=struct.unpack_from('<I', d, s + 60)[0]))
        elif cmd == 0x2:
            symtab = struct.unpack_from('<4I', d, p + 8)
        p += size
    return sections, segments, symtab


def check_kernelcache(abi, kc_path):
    kc = open(kc_path, 'rb').read()
    assert hashlib.sha256(kc).hexdigest() == abi['kernelcache_sha256'], 'the fixture describes another kernelcache'
    _, segments, _ = macho_sections(kc)
    for va_text, hexbytes in abi['checks']:
        va = int(va_text, 16)
        want = bytes.fromhex(hexbytes)
        off = next((fo + va - vm for vm, vs, fo, fs in segments if vm <= va < vm + min(vs, fs)), None)
        assert off is not None and kc[off:off + len(want)] == want, f'check at {va:#x}: the bound accessor is not what the fixture recorded'
    return len(abi['checks'])


def bindings(abi, obj_path, out_stubs, out_addresses, kc_path, provenance):
    checked = check_kernelcache(abi, kc_path)
    d = open(obj_path, 'rb').read()
    sections, _, symtab = macho_sections(d)
    symoff, nsyms, stroff, _ = symtab
    syms = []
    for i in range(nsyms):
        strx, ntype, nsect, _, value = struct.unpack_from('<IBBHQ', d, symoff + i * 16)
        syms.append((d[stroff + strx:d.index(b'\0', stroff + strx)].decode(), ntype, nsect, value))
    by_name = {n: (t, s, v) for n, t, s, v in syms}
    cls = 'NativeLegacyDisplay'
    vt_name = f'__ZTV{len(cls)}{cls}'
    own = (f'__ZN{len(cls)}{cls}', f'__ZNK{len(cls)}{cls}')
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
        name = syms[index][0] if extern else next(n for n, t, s, v in syms if s == index and v == word & 0xffffffff)
        return name, word, kind

    slots = [(int(t, 16), int(dv, 16)) for t, dv in abi['slots']]
    n = len(slots)
    entries = [entry(i) for i in range(n + 1)]
    assert all(entries[:n]) and entries[n] is None, f'{vt_name}: not exactly the {n} IOMobileFramebufferLegacy entries'
    slide = int(abi['collection_slide'], 16)
    pure_target = int(abi['pure_target'], 16)
    pure = {i for i, (t, _) in enumerate(slots) if t == pure_target}
    family = range(*(int(x, 16) for x in abi['family_text']))
    binds = {k: int(v, 16) for k, v in abi['bindings'].items()}
    owned, native = [], []
    for i, (name, word, kind) in enumerate(entries[:n]):
        target, diversity = slots[i]
        assert kind == 11 and word >> 63 and word >> 48 & 1 and word >> 49 & 3 == 0 and (word >> 32) & 0xffff == diversity, \
            f'{vt_name} slot {i} ({name}) is not signed IA, address-diverse, with the original diversity {diversity:#x}'
        if name.startswith(own):
            owned.append(i)
        elif '25IOMobileFramebufferLegacy' in name:
            assert i not in pure, f'slot {i}: an abstract original slot is not implemented'
            assert binds.setdefault(name, target) == target, f'slot {i} ({name}): one original address per name'
        else:
            assert i < abi['base_slots'] and target not in family, f'slot {i} ({name}) is inherited unchanged by the original family'
            native.append(i)
    assert pure <= set(owned), 'every original abstract slot is implemented by the owned backend'
    undefined = {nm for nm, t, s, v in syms if t & 0x0e == 0 and t & 1}
    used = {nm for nm in undefined if 'IOMobileFramebufferLegacy' in nm or nm in abi['bindings']}
    # the fixture's C entries, all of them: the probe's default surface factory (NativeGopDisplayProbe.cpp) also calls the
    # IOSurface ones the display does not (native_legacy_surface_create, native_legacy_surface_allocate)
    used |= {nm for nm in abi['bindings'] if nm.startswith('_native_legacy_')}
    used |= {e[0] for e in entries[:n] if '25IOMobileFramebufferLegacy' in e[0]}
    # a qualified call of a base method (IOMobileFramebufferLegacy::start) is the original entry of the slot our class
    # overrides with the same method (NullEthernet's gen_bindings.py:89-92)
    override_slot = {entries[i][0][len(own[0]) if entries[i][0].startswith(own[0]) else len(own[1]):]: i for i in owned}
    for name in sorted(used - set(binds)):
        tail = next((name[len(q):] for q in ('__ZN25IOMobileFramebufferLegacy', '__ZNK25IOMobileFramebufferLegacy') if name.startswith(q)), None)
        if tail in override_slot:
            binds[name] = slots[override_slot[tail]][0]
    assert used <= set(binds), 'unbound original symbols: ' + ', '.join(sorted(used - set(binds)))
    data = {'__ZN25IOMobileFramebufferLegacy10gMetaClassE', '__ZTV25IOMobileFramebufferLegacy'}
    stubs = [f'/* {provenance} */', '\t.text', '\t.p2align 2']
    addresses = [f'/* {provenance} */']
    for name in sorted(used):
        va = binds[name] + slide
        if name in data:
            addresses += [f'\t.globl {name}', f'\t.set {name}, {va:#x}']
        else:
            addresses += [f'\t.globl {name}.original', f'\t.set {name}.original, {va:#x}']
            stubs += [f'\t.globl {name}', f'{name}:', '\t.long 0xd503245f\t/* bti c */', f'\tb {name}.original']
    open(out_stubs, 'w').write('\n'.join(stubs) + '\n')
    open(out_addresses, 'w').write('\n'.join(addresses) + '\n')
    nd = sum(1 for u in used if u in data)
    print(f'{vt_name}: {n} slots, each with the original diversity ({len(owned)} ours, {len(native)} the kernel\'s IOService, '
          f'{n - len(owned) - len(native)} the family\'s); {len(used)} original symbols bound ({nd} data, {len(used) - nd} stubs); '
          f'{checked} accessor checks equal; slide {slide:#x}')


if __name__ == '__main__':
    mode = sys.argv[1]
    abi = load(sys.argv[2])
    if mode == 'header':
        open(sys.argv[3], 'w').write(header(abi, sys.argv[2].rsplit('/', 1)[-1]))
        print(f'{sys.argv[3]}: {len(abi["slots"])} slots, {len(abi["names"])} reviewed names checked')
    elif mode == 'bindings':
        bindings(abi, *sys.argv[3:8])
    else:
        raise SystemExit('gen_abi.py header|bindings ...')
