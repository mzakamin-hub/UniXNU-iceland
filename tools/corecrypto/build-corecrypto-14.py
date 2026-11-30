#!/usr/bin/env python3
"""From UniXNU (github.com/UniXNU/UniXNU, d830d23), scripts/build-corecrypto-14.py, BSD-2-Clause-Patent; adapted
for iceland: the source/out paths (Apple corecrypto lives outside every git repo, under
${ICELAND_ROOT}/build/corecrypto-2023), the toolchain hooks (the xnu-deps host tools instead of UniXNU's
prefix), Kernel.framework from the fakeroot make-fakeroot.py builds instead of UniXNU's .cache, the kernel
symbol survey reads this tree's linked macOS kernel, the default target is the macOS kernel's triple, and the
kernel frame's -DPRIVATE is added (makedefs/MakeInc.def:1473, KPINCFRAME_UNIFDEF); the compile flags are
otherwise UniXNU's.

Compile the pinned 2023 crypto provider for the macOS kernel. Apple source, generated headers and objects
remain outside every repository. This does not register the provider, produce a certified module or
demonstrate a kernel boot.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import platform
import struct
import subprocess
import sys

KERNEL_TREE = Path('${ICELAND_ROOT}/research/xnu-macos')
sys.path.insert(0, str(Path(__file__).resolve().parent))
import pbxproj
from kernel_target import TRIPLE, check_object
from xnu_symbols import kernel_names

SOURCE = Path('${ICELAND_ROOT}/build/corecrypto-2023/src')
REVISION = '11fba65b12d8830630e248dfa8344caf8b065f26'
OUT = Path('${ICELAND_ROOT}/build/corecrypto-2023/out')
XNUDEPS = Path(os.environ.get('XNUDEPS',
                              '${ICELAND_ROOT}/research/hakios-arm64e-iceland/base/xnu-deps'))
HOSTBIN = XNUDEPS / 'host/bin'
SDK = XNUDEPS / 'sdk/iPhoneOS16.5.xnu.sdk'
FRAMEWORK = SDK / 'System/Library/Frameworks/Kernel.framework/Versions/A'
AR = str(Path('${ICELAND_ROOT}/build/cctools-956/install/bin/ar'))
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--namespace', action='store_true', help='Isolate provider globals from XNU crypto wrappers')
args = parser.parse_args()


def names(path, mode):
    text = subprocess.check_output([AR.replace('ar', 'nm'), '-g', mode, '-j', str(path)], text=True)
    return {line.strip() for line in text.splitlines() if line.startswith('_')}


if subprocess.check_output(['git', '-C', SOURCE, 'rev-parse', 'HEAD'], text=True).strip() != REVISION:
    raise SystemExit('Unexpected corecrypto source revision')
if subprocess.check_output(['git', '-C', SOURCE, 'status', '--porcelain'], text=True):
    raise SystemExit('The crypto reference must stay immutable')
OUT.mkdir(parents=True, exist_ok=True)
if platform.system() == 'Darwin':
    subprocess.run(['plutil', '-convert', 'json', '-o', OUT / 'project.json',
                    SOURCE / 'corecrypto.xcodeproj/project.pbxproj'], check=True)
else:
    (OUT / 'project.json').write_text(json.dumps(pbxproj.load(SOURCE / 'corecrypto.xcodeproj/project.pbxproj')))
project = json.loads((OUT / 'project.json').read_text())
objects = project['objects']
parents = {child: key for key, value in objects.items() for child in value.get('children', [])}


def resolve(key):
    entry = objects[key]
    path = entry.get('path', '')
    if entry.get('sourceTree') == 'SOURCE_ROOT' or key not in parents:
        return SOURCE / path
    if entry.get('sourceTree') != '<group>':
        raise ValueError(f'Unsupported source tree: {entry}')
    return resolve(parents[key]) / path


target = next(value for value in objects.values() if value.get('isa') == 'PBXNativeTarget'
              and value.get('name') == 'corecrypto_kext')
phase = next(objects[key] for key in target['buildPhases'] if objects[key]['isa'] == 'PBXSourcesBuildPhase')
sources = [resolve(objects[key]['fileRef']) for key in phase['files']
           if objects[objects[key]['fileRef']].get('path', '').endswith('.c')]
for source in sources:
    if not source.is_file() or not source.resolve().is_relative_to(SOURCE.resolve()):
        raise SystemExit(f'Missing or unexpected source path: {source}')
include = OUT / 'include/corecrypto'
include.mkdir(parents=True, exist_ok=True)
for header in SOURCE.glob('*/corecrypto/*.h'):
    link = include / header.name
    if link.exists() and link.resolve() != header.resolve():
        raise SystemExit(f'Conflicting header: {header.name}')
    if not link.exists():
        link.symlink_to(header)
# Deviation from UniXNU: iceland's macOS kernel has less __TEXT room than UniXNU's, and the provider's
# read-only data overflows it while __DATA_CONST still has room. Move the provider's own data sections
# there in its objects, before archiving: an MH_OBJECT keeps each section's destination segment in the
# section header alone (the one LC_SEGMENT_64 carries no name), the linker keys sections by that name, and
# relocations name sections by index, so only the name changes. Code and __fips_hmacs stay in __TEXT.
MOVED_SECTIONS = {'__const', '__cstring', '__literal4', '__literal8', '__literal16'}


def move_rodata(path):
    """Rename the provider object's __TEXT read-only data sections to __DATA_CONST, in place."""
    data = bytearray(path.read_bytes())
    commands, offset, moved = struct.unpack_from('<I', data, 16)[0], 32, 0
    for _ in range(commands):
        command, size = struct.unpack_from('<II', data, offset)
        if (command & 0x7fffffff) == 0x19:
            for index in range(struct.unpack_from('<I', data, offset + 64)[0]):
                at = offset + 72 + index * 80
                segment = bytes(data[at + 16:at + 32]).split(b'\0')[0]
                section = bytes(data[at:at + 16]).split(b'\0')[0].decode()
                if segment == b'__TEXT' and section in MOVED_SECTIONS:
                    data[at + 16:at + 32] = b'__DATA_CONST' + b'\0' * (16 - len('__DATA_CONST'))
                    moved += 1
        offset += size
    if moved:
        path.write_bytes(data)
    return moved
# The kernel headers of this tree: the same include set the kernel pass uses (its EXPORT_HDRS and SDK dirs),
# in place of UniXNU's fakeroot Kernel.framework.
KERNEL_INCLUDES = []
for folder in ('.', 'osfmk', 'BUILD/obj/EXPORT_HDRS/osfmk', 'BUILD/obj/EXPORT_HDRS/bsd',
               'BUILD/obj/EXPORT_HDRS/libkern', 'BUILD/obj/EXPORT_HDRS/iokit', 'BUILD/obj/EXPORT_HDRS/pexpert',
               'BUILD/obj/EXPORT_HDRS/libsa', 'BUILD/obj/EXPORT_HDRS/security', 'BUILD/obj/EXPORT_HDRS/san',
               'EXTERNAL_HEADERS', 'osfmk/libsa'):
    KERNEL_INCLUDES += ['-I', str(KERNEL_TREE / folder)]
KERNEL_INCLUDES += ['-I', str(KERNEL_TREE / 'BUILD/obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT')]
for folder in ('usr/local/include/kernel', 'usr/local/include/iBoot',
               'System/Library/Frameworks/Kernel.framework/Versions/A/PrivateHeaders/AppleFeatures',
               'System/Library/Frameworks/Kernel.framework/Versions/A/PrivateHeaders/platform'):
    KERNEL_INCLUDES += ['-I', str(SDK / folder)]
# UniXNU's flags (scripts/build-corecrypto-14.py:76-84), against the Kernel.framework root make-fakeroot.py
# builds here in place of UniXNU's .cache/fakeroot.
FAKEROOT = Path('${ICELAND_ROOT}/build/corecrypto-2023/fakeroot')
FRAMEWORK = FAKEROOT / 'System/Library/Frameworks/Kernel.framework/Versions/A'
command = [str(HOSTBIN / 'xnu-clang'), '-target', TRIPLE, '-isysroot', str(FAKEROOT),
           '-mkernel', '-ffreestanding', '-fno-builtin', '-fno-stack-check', '-std=gnu99', '-fblocks', '-O2',
           # Apple clang signs C function pointers with a discriminator derived from the function type under
           # -mkernel, and UniXNU's builder (scripts/build-corecrypto-14.py:77) is Apple's clang with -mkernel;
           # upstream clang needs the flag spelled out, as elsewhere in the macOS kernel build.
           '-fptrauth-function-pointer-type-discrimination',
           # The provider's own statics include signable fields: corecrypto_kext.c:221-419 registers
           # sysctl_oid structures (SYSCTL_NODE chains, whose oid_parent is an OS_PTRAUTH_SIGNED_PTR), and
           # the macOS kernel now authenticates that field (base/xnu-build.sh). The provider has to lay
           # those structures out and sign their DA fields the way the kernel reads them, exactly as the
           # kernel's own objects do.
           '-DXNU_PTRAUTH_SIGNED_DATA_PTRS=1',
           '-fno-vectorize', '-fno-slp-vectorize', '-mno-implicit-float',
           '-DKERNEL=1', '-DKERNEL_PRIVATE=1', '-DPRIVATE=1', '-DBUILDKERNEL=1', '-DCC_USE_ASM=0', '-DNDEBUG=1',
           '-DCC_DISABLE_RSAKEYGEN=1', '-Wno-deprecated-declarations', '-Wno-incompatible-library-redeclaration',
           '-I' + str(include.parent), '-I' + str(FRAMEWORK / 'PrivateHeaders'), '-I' + str(FRAMEWORK / 'Headers')]
for folder in sorted({h.parent for h in SOURCE.rglob('*.h') if 'test' not in str(h.relative_to(SOURCE)).lower()}):
    command.extend(['-I', str(folder)])
variant = '-namespaced' if args.namespace else ''
if args.namespace:
    plain = OUT / 'libcorecrypto_kernel_noasm.a'
    if not plain.is_file():
        raise SystemExit('Build the plain provider once before creating its namespace')
    collisions = sorted(names(plain, '-U') & kernel_names(KERNEL_TREE))
    if any(not name[1:].isidentifier() for name in collisions):
        raise SystemExit('A colliding symbol cannot be namespaced with a C identifier')
    header = OUT / 'namespace.h'
    header.write_text(''.join(f'#define {name[1:]} cc14_{name[1:]}\n' for name in collisions))
    command.extend(['-include', str(header)])
(OUT / f'compile-command{variant}.json').write_text(json.dumps(command, indent=2) + '\n')
object_dir = OUT / f'objects{variant}'
object_dir.mkdir(exist_ok=True)


def compile_one(source):
    relative = str(source.relative_to(SOURCE))
    name = hashlib.sha256(relative.encode()).hexdigest()[:12] + '-' + source.stem
    destination = object_dir / (name + '.o')
    result = subprocess.run([*command, '-c', source, '-o', destination], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    (object_dir / (name + '.log')).write_text(result.stdout)
    return {'source': relative, 'object': destination.name, 'exit_code': result.returncode,
            'diagnostic': result.stdout[-2500:] if result.returncode else None}


with concurrent.futures.ThreadPoolExecutor(max_workers=8) as executor:
    results = list(executor.map(compile_one, sources))
failed = [result for result in results if result['exit_code']]
report = {'source_url': 'https://github.com/ONLYA/corecrypto-2023', 'source_revision': REVISION,
          'provenance': 'Third-party source snapshot; not authenticated against an Apple archive',
          'module_version': '14.0', 'target': TRIPLE, 'assembly_enabled': False,
          'compiled_sources': len(results), 'failures': len(failed), 'objects': results,
          'kernel_provider_registered': False, 'crypto_selftests_passed': False}
(OUT / f'build-report{variant}.json').write_text(json.dumps(report, indent=2) + '\n')
print(f'{len(results)} kernel C sources; {len(failed)} failures', flush=True)
for result in failed[:8]:
    print(result['source'], result['diagnostic'], flush=True)
if failed:
    sys.exit(1)
moved = sum(move_rodata(object_dir / result['object']) for result in results)
print(f'{moved} provider read-only data sections moved to __DATA_CONST', flush=True)
for result in results:
    check_object((object_dir / result['object']).read_bytes(), result['object'])
archive = OUT / f'libcorecrypto_kernel_noasm{variant}.a'
archive.unlink(missing_ok=True)
subprocess.run([AR, 'rcs', archive, *[object_dir / result['object'] for result in results]], check=True)
defined = names(archive, '-U')
undefined = names(archive, '-u') - defined
kernel_exports = kernel_names(KERNEL_TREE)
survey = {'unresolved_external_names': sorted(undefined), 'missing_kernel_names': sorted(undefined - kernel_exports),
          'duplicate_kernel_names': sorted(defined & kernel_exports), 'provider_registered': False,
          'abi_compatibility_proven': False}
(OUT / f'link-survey{variant}.json').write_text(json.dumps(survey, indent=2) + '\n')
report['object_architecture_and_deployment_audited'] = len(results)
report['archive_sha256'] = hashlib.sha256(archive.read_bytes()).hexdigest()
report['namespace_isolated'] = args.namespace
(OUT / f'build-report{variant}.json').write_text(json.dumps(report, indent=2) + '\n')
print(f'Internal unregistered provider archive: {archive.name}')
print(f'External names absent from kernel: {survey["missing_kernel_names"]}')
print(f'Globals shared with kernel: {len(survey["duplicate_kernel_names"])}; initialization and intact selftests are still required')
