#!/usr/bin/env python3
# iceland: add the xnu-12377 IOExtensiblePaniclog dispatch symbols to the iig stand-in, in
# gen-iig-stubs.py's own format (no full regeneration: that needs qemu/kernel.syms for forwarding).
import os, re
d = os.path.expanduser("${ICELAND_ROOT}/research/hakios-arm64e-iceland/base/xnu-deps/iig-impl")
new = ["__ZN20IOExtensiblePaniclog8DispatchE5IORPC", "__ZN20IOExtensiblePaniclog9MetaClass8DispatchE5IORPC"]

u = os.path.join(d, "undefined-all.txt")
have = set(l.strip() for l in open(u) if l.strip())
with open(u, "a") as f:
    for s in new:
        if s not in have:
            f.write(s + "\n")

p = os.path.join(d, "OSObject.iig.cpp")
s = open(p).read()
idx = [int(n) for n in re.findall(r"__iig_stub_(\d+)\(void\) __asm__", s)]
n = max(idx) + 1 if idx else 0
add = []
for sym in new:
    if '"%s"' % sym in s:
        continue
    add.append('kern_return_t __iig_stub_%d(void) __asm__("%s");' % (n, sym))
    add.append('kern_return_t __iig_stub_%d(void) { return kIOReturnUnsupported; }' % n)
    n += 1
assert s.rstrip().endswith("}"), "unexpected file end"
s = s.rstrip()[:-1] + "\n".join(add) + "\n}\n"
open(p, "w").write(s)
print("added", len(add) // 2, "stubs")
