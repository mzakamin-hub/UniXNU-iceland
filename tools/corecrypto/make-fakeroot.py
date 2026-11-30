#!/usr/bin/env python3
"""From UniXNU (github.com/UniXNU/UniXNU, d830d23), .cache/fakeroot layout (scripts/build-corecrypto-14.py:76,
docs/xnu/source-and-patches.md:125), BSD-2-Clause-Patent; this script is ours, not UniXNU's, and is adapted for
iceland: the framework is a real directory under ${ICELAND_ROOT}/build/corecrypto-2023/fakeroot, outside
every repository, its PrivateHeaders are merged from this tree's BUILD/obj/EXPORT_HDRS and source headers
because the iPhoneOS16.5 xnu SDK has no Kernel.framework, and the SDK is only ever read: it is symlinked next to
our System tree, never written through.
"""
import shutil
import subprocess
import sys
from pathlib import Path

TREE = Path('${ICELAND_ROOT}/research/xnu-macos')
OUT = Path('${ICELAND_ROOT}/build/corecrypto-2023/fakeroot')
SDK = Path('${ICELAND_ROOT}/research/hakios-arm64e-iceland/base/xnu-deps/sdk/iPhoneOS16.5.xnu.sdk')
EXPORTS = TREE / 'BUILD/obj/EXPORT_HDRS'
BUILD = TREE / 'BUILD/obj/DEVELOPMENT_ARM64_BCM2837'
FRAMEWORK = OUT / 'System/Library/Frameworks/Kernel.framework/Versions/A'
PRIVATE = FRAMEWORK / 'PrivateHeaders'
HEADERS = FRAMEWORK / 'Headers'

# First writer wins: the curated exports, then the source tree's headers, then the generated ones. Each source's
# CONTENTS are copied into PrivateHeaders, so EXPORT_HDRS/libkern/libkern/*.h becomes PrivateHeaders/libkern/*.h.
SOURCES = [
    (EXPORTS / 'osfmk', 'exported osfmk headers'),
    (EXPORTS / 'libkern', 'exported libkern headers'),
    (EXPORTS / 'iokit', 'exported iokit headers'),
    (EXPORTS / 'pexpert', 'exported pexpert headers'),
    (EXPORTS / 'security', 'exported security headers'),
    (EXPORTS / 'san', 'exported san headers'),
    (TREE / 'libkern', 'libkern sources'),
    (TREE / 'osfmk', 'osfmk sources'),
    (TREE / 'EXTERNAL_HEADERS', 'external headers'),
    (BUILD / 'osfmk/DEVELOPMENT', 'generated mach_assert.h and meta_features.h'),
    (BUILD / 'iokit/DEVELOPMENT', 'generated mach_assert.h and meta_features.h'),
    (BUILD / 'libkern/DEVELOPMENT', 'generated meta_features.h'),
    (BUILD / 'pexpert/DEVELOPMENT', 'generated meta_features.h'),
    (BUILD / 'security/DEVELOPMENT', 'generated headers'),
    (BUILD / 'san/DEVELOPMENT', 'generated meta_features.h'),
]
# This tree keeps the kernel's libkern.h in bsd/libkern; its exported form belongs at libkern/libkern.h, the gap
# EXPORT_HDRS/libkern leaves (that directory carries only libkern/*.h). A flat copy of bsd/libkern would land at
# PrivateHeaders/libkern.h, so these few files are placed by name, before any other source.
FILES = [(EXPORTS / 'bsd/libkern/libkern.h', 'libkern/libkern.h'),
         (EXPORTS / 'bsd/libkern/copyio.h', 'libkern/copyio.h'),
         # The SDK has no sys/random.h, and its time.h asks for a machine/_limits.h it does not ship; both
         # exist in this tree's bsd/ and are laid over the SDK's sysroot.
         (EXPORTS / 'bsd/sys/random.h', 'sys/random.h'),
         (EXPORTS / 'bsd/machine/_limits.h', 'machine/_limits.h'),
         # corecrypto_kext.c's SYSCTL_NODE/SYSCTL_QUAD are the kernel's KPI; the SDK's sys/sysctl.h is the
         # user-space one and has no such macros.
         (EXPORTS / 'bsd/sys/sysctl.h', 'sys/sysctl.h')]
CHECKS = ['libkern/libkern.h', 'mach/mach_types.h', 'IOKit/IOTypes.h', 'mach_assert.h', 'meta_features.h']
# osfmk's export carries libsa's own copies (arm/types.h, machine/types.h, string.h) under osfmk's name. The
# kernel never resolves them there: source osfmk/ has no arm/ or machine/types.h, so <machine/types.h> and
# <arm/types.h> come from bsd/ (the kernel .d files show EXPORT_HDRS/bsd/machine/types.h). Taking libsa's
# legacy 32-bit Mach types here shadows the SDK's machine/types.h and leaves int8_t and user_addr_t undefined.
SKIP = (TREE / 'osfmk/libsa',)


def remove(path):
    if path.is_symlink():
        path.unlink()                    # only the fakeroot's link, never its target (the SDK)
    elif path.is_dir():
        shutil.rmtree(path)
    elif path.exists():
        path.unlink()


def symlink_sdk():
    """Expose the read-only SDK as this sysroot, except System, which must be ours (the SDK has no Kernel.framework)."""
    for entry in sorted(SDK.iterdir()):
        target = OUT / entry.name
        if entry.name != 'System' and not target.exists() and not target.is_symlink():
            target.symlink_to(entry)
    remove(OUT / 'System')
    library = OUT / 'System/Library'
    frameworks = library / 'Frameworks'
    frameworks.mkdir(parents=True)
    sdk_library = SDK / 'System/Library'
    for entry in sorted(sdk_library.iterdir()) if sdk_library.is_dir() else ():
        if entry.name == 'Frameworks':
            for framework in sorted(entry.iterdir()):
                if framework.name != 'Kernel.framework':
                    (frameworks / framework.name).symlink_to(framework)
        else:
            (library / entry.name).symlink_to(entry)


def copy_headers(source, target):
    """cp -rL --no-clobber for *.h: real files, first writer wins. Returns (considered, written)."""
    considered = written = 0
    skip = source.is_relative_to(EXPORTS)
    for header in sorted(source.rglob('*.h')):
        if not header.is_file():
            continue
        if skip and any(header.resolve().is_relative_to(root) for root in SKIP):
            continue
        considered += 1
        destination = target / header.relative_to(source)
        if destination.exists() or destination.is_symlink():
            continue
        destination.parent.mkdir(parents=True, exist_ok=True)
        copy_file(header, destination)
        written += 1
    return considered, written


def copy_file(source, destination):
    """cp -L --no-clobber: a real file, and the existing one wins."""
    subprocess.run(['cp', '-L', '--no-clobber', str(source), str(destination)], check=True,
                   stderr=subprocess.DEVNULL)


OUT.mkdir(parents=True, exist_ok=True)
symlink_sdk()
remove(PRIVATE)
remove(HEADERS)
PRIVATE.mkdir(parents=True)
for source, relative in FILES:
    destination = PRIVATE / relative
    destination.parent.mkdir(parents=True, exist_ok=True)
    copy_file(source, destination)
print(f'fakeroot: {len(FILES):5d}/{len(FILES):5d} files placed from {EXPORTS / "bsd/libkern"} (named paths)')
for source, note in SOURCES:
    if not source.is_dir():
        raise SystemExit(f'fakeroot: missing header source {source} ({note})')
    considered, written = copy_headers(source, PRIVATE)
    print(f'fakeroot: {written:5d}/{considered:5d} new headers from {source} ({note})')
total = sum(1 for path in PRIVATE.rglob('*') if path.is_file())
print(f'fakeroot: {total} headers in PrivateHeaders')
considered, written = copy_headers(PRIVATE, HEADERS)
print(f'fakeroot: {written} headers in Headers (copy of PrivateHeaders; UniXNU has no public subset to derive)')

failed = [check for check in CHECKS if not (PRIVATE / check).is_file()]
for check in CHECKS:
    print(f'fakeroot: test -f PrivateHeaders/{check}: {"ok" if (PRIVATE / check).is_file() else "MISSING"}')
print(FRAMEWORK)
if failed:
    sys.exit(f'fakeroot: missing after the merge: {", ".join(failed)}')
