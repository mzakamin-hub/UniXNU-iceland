#!/bin/bash
# Build the source storage archive for the macOS kernel, from pinned sources.
#
# Stage S5 / D10 (BRINGUP-PLAN-UNIXNU-WAY.md): the source storage runtime is an external archive
# linked by path like the private pthread archive, not in-tree code. XNU does not compile these
# files, so their objects are made here with the kernel's own recorded flags: the exact clang
# command line of one kernel object of the same language, from the build's .cpo.json (C++) or
# .o.json (C) records. That is UniXNU's scripts/build-sheng-source-storage.py (de46854, BSD-2-
# Clause-Patent) and its scripts/build-sheng-source-drivers.py compile_command(), whose replay this
# implements.
#
# Members (q23b's four, then q24's three):
#   VerifiedRoot/src/verified_root.c      the envelope and block verifier   (974f043)
#   VerifiedRoot/adapters/xnu_crypto.c    SHA-256 and RSA-3072 through libkern's KPIs (974f043)
#   RootAnchor.c                          the owner's compiled-in public anchor (D15, private)
#   base/storage/verified_root_policies.cpp  the policy handoff and the probe (this fork)
#   UniXNUBlockStorageDevice.cpp          Apple's IOBlockStorageDevice.cpp, compiled unmodified
#                                         apart from TARGET_OS_OSX=1 and the UniXNUBlockStorageDevice
#                                         metaclass (IOStorageFamily 337.100.1, APSL-2.0)
#   NativeRamBlock.cpp                    the RAM-backed Data seed disk        (UniXNU RamBlock 737f6da + iceland ice2)
#   base/storage/SourceStorage.cpp        the late start after vfsinit        (UniXNU-sheng c5ffb46)
# and S8-1's:
#   base/storage/NativeVirtioBlock.cpp    VirtioMmioBlock 4e1013e in the tree, with the root-window hooks
#   base/storage/RootWindows.cpp          iceland's verified root windows inside userdata
#   base/storage/NativeIcelandUfs.cpp     their UFS transport (xnu bsd/dev/hakios_iceland_ufs.c beneath it)
#
# The five late members keep no __DATA,__mod_init_func: their metaclass constructors run between
# OSMetaClass::preModLoad() and postModLoad(), and llvm-objcopy-22 globalises
# __GLOBAL__sub_I_<file> so SourceStorage.cpp can call them by name.
#
# The archive is private: it contains the owner's public anchor, and it is written under
# ${ICELAND_ROOT}/build/, never into a repository. Nothing here reads the private key.
#
# usage: build-source-storage.sh [--out DIR] [--xnu DIR] [--verified-root DIR] [--anchor PATH]
#                                [--storage-source DIR] [--virtio DIR] [--ramblock DIR] [--check]
#   --out DIR            archive directory (default ${ICELAND_ROOT}/build/source-storage)
#   --xnu DIR            the xnu-macos worktree with the last kernel build (records and objects)
#   --verified-root DIR  the VerifiedRoot checkout (default ${ICELAND_ROOT}/build/unixnu-org/VerifiedRoot)
#   --anchor PATH        the public anchor source (default ${ICELAND_ROOT}/build/verified-root/RootAnchor.c)
#   --storage-source DIR the pinned IOStorageFamily source (default <out>/src)
#   --virtio DIR         the pinned VirtioMmioBlock component (default ${ICELAND_ROOT}/build/unixnu-org/VirtioMmioBlock)
#   --ramblock DIR       the pinned RamBlock component (default ${ICELAND_ROOT}/build/runs/stor/RamBlock-737f6da-ice3)
#   --check              verify the inputs, the pins and the existing archive, compile nothing
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BASE="$(cd "$HERE/.." && pwd)"
OUT="${HOME}/mainline/build/source-storage"
XNU="${XNU_SRC:-${ICELAND_ROOT}/research/xnu-macos}"
VERIFIED_ROOT="${VERIFIED_ROOT:-${ICELAND_ROOT}/build/unixnu-org/VerifiedRoot}"
ANCHOR="${ANCHOR:-${ICELAND_ROOT}/build/verified-root/RootAnchor.c}"
STORAGE_SOURCE=""
VIRTIO="${VIRTIO:-${ICELAND_ROOT}/build/unixnu-org/VirtioMmioBlock}"
RAMBLOCK="${RAMBLOCK:-${ICELAND_ROOT}/build/runs/stor/RamBlock-737f6da-ice3}"
CHECK=0
# The IOStorageFamily revision sheng's scripts/build-sheng-source-storage.py pins (c5ffb46:
# prepare-storage-headers.py call, IOStorageFamily-337.100.1) and the VirtioMmioBlock commit.
IOSTORAGE_PIN=7edb88fbae296fb7c8ce2f64e115e116e566d51c
VIRTIO_PIN=4e1013eb8c45077b57f8d38d61b389fe899ea1c3
# UniXNU's RamBlock: k1 (25 Nov 2026) takes sheng's RamBlock 737f6da (origin/feat/macos; UniXNU's components.toml
# still pins 4be2d7e, its ancestor): write back (aad2a16, data-fua=1 opts out), concurrent direct requests (525abe5),
# the reset in one bitmap write (60a54ce), solid state (8732b3e), the words without sheng- (8c83f51). Unpacked from the
# local refs/ramblock-2026-11-16b clone at that commit into a work copy, never modified apart from the patch below.
RAMBLOCK_PIN=737f6dae119ef11990e77dc06bcead945098865e
# The pin's files, by content (the work copy is not a git checkout): NativeRamBlock.cpp and the four
# headers it includes, as `git show 737f6da:<file>` has them in the UniXNU/RamBlock clone, except
# NativeRamBlock.cpp, which is 737f6da's (772d47a0...) with iceland's ice2 patch applied
# (RamBlock-737f6da-ice2/iceland-ice2.patch: ice1's sparse pages from 1 MiB kmem runs, w2-stack-2's
# "zone map exhausted ... kalloc.type.var4.4096"; data-ssd=0; the old sheng-data-reset name; no
# boot-payload-release, whose ml_static_mfree_prepare our kernels lack).
# STOR (6 Dec 2026): the work copy is RamBlock-737f6da-ice3 = ice2 + iceland-ice3.patch (NativeRamBlock.cpp: icestor_lim's
# transfer limits, icestor_wave's 1 MiB stages, and with iceufs_trim=1 the direct disk's doUnmap) + DirectUnmap.h, the
# extent-to-page-run mapping of yzddmr6/onepluspad-2pro-macos c7c8bc3 (BSD-2-Clause-Patent), as that commit has it.
RAMBLOCK_FILES="
0f35350c7ce5bb9078cce16509c458290b9f2374af9ebdcfc7fc1a130bbcaee8 NativeRamBlock.cpp
ef05ad1c4106544b65efceb14af53ebb803fd0a8df988ad0fe3a7bc9ef28631c DirectUnmap.h
5ab6516488b7daaef88e788fffef17195e7d2f74746da2206c6d9ed3a63c8c74 SparseDisk.h
d8a654529b5d56703bcf491c3834b407590995eebcb7a26004448990c200e4a0 SeedDisk.h
c6c8b18abc2c9db7a247da8178f7d43d4c21e6333cdcb40086734f2419273ff2 DirectDisk.h
090b8e97cfc056619ab8621d8f4b5e7e20025753d29f958a42a4cdaf0b832b2d PersistOverlay.h
"
OBJCOPY=llvm-objcopy-22

die() { echo "build-source-storage: $*" >&2; exit 1; }
note() { echo "build-source-storage: $*"; }

while [ $# -gt 0 ]; do
	case "$1" in
	--out) OUT="${2:?--out needs a directory}"; shift 2;;
	--xnu) XNU="${2:?--xnu needs a directory}"; shift 2;;
	--verified-root) VERIFIED_ROOT="${2:?--verified-root needs a directory}"; shift 2;;
	--anchor) ANCHOR="${2:?--anchor needs a path}"; shift 2;;
	--storage-source) STORAGE_SOURCE="${2:?--storage-source needs a directory}"; shift 2;;
	--virtio) VIRTIO="${2:?--virtio needs a directory}"; shift 2;;
	--ramblock) RAMBLOCK="${2:?--ramblock needs a directory}"; shift 2;;
	--check) CHECK=1; shift;;
	-h|--help) sed -n '2,45p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0;;
	*) die "unknown argument $1 (see --help)";;
	esac
done
[ -n "$STORAGE_SOURCE" ] || STORAGE_SOURCE="$OUT/src"

OBJ="$XNU/BUILD/obj/DEVELOPMENT_ARM64_BCM2837"
STORAGE="$BASE/storage"
CPP_RECORD="$OBJ/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json"
C_RECORD="$OBJ/bsd/DEVELOPMENT/kern_exec.o.json"

# ---------------------------------------------------------------- pinned inputs, checked before anything runs
command -v llvm-ar > /dev/null || die "llvm-ar is missing"
command -v llvm-nm > /dev/null || die "llvm-nm is missing"
command -v "$OBJCOPY" > /dev/null || die "$OBJCOPY is missing"
for f in "$CPP_RECORD" "$C_RECORD" "$STORAGE/verified_root_policies.cpp" "$STORAGE/SourceStorage.cpp" \
         "$STORAGE/native_verified_policy.h" "$VERIFIED_ROOT/include/verified_root.h" \
         "$VERIFIED_ROOT/src/verified_root.c" "$VERIFIED_ROOT/adapters/xnu_crypto.c" "$ANCHOR" \
         "$STORAGE_SOURCE/IOBlockStorageDevice.cpp" "$STORAGE_SOURCE/IOBlockStorageDevice.h" \
         "$STORAGE/NativeVirtioBlock.cpp" "$STORAGE/RootWindows.cpp" "$STORAGE/RootWindows.h" \
         "$STORAGE/NativeIcelandUfs.cpp" "$VIRTIO/VerifiedBlockPolicy.h" \
         "$RAMBLOCK/NativeRamBlock.cpp" "$RAMBLOCK/SparseDisk.h" "$RAMBLOCK/SeedDisk.h" \
         "$RAMBLOCK/DirectDisk.h" "$RAMBLOCK/PersistOverlay.h" "$RAMBLOCK/DirectUnmap.h"; do
	[ -f "$f" ] || die "missing input: $f (run the kernel build first for the records, or fix the path)"
done
# VerifiedRoot is pinned (the brief's 974f043); an unpinned checkout is not a build input.
VR_HEAD="$(git -C "$VERIFIED_ROOT" rev-parse HEAD 2>/dev/null)" || die "$VERIFIED_ROOT is not a git checkout"
[ "$VR_HEAD" = "974f043" ] || case "$VR_HEAD" in
	974f043*) note "VerifiedRoot HEAD $VR_HEAD (974f043...)";;
	*) die "VerifiedRoot HEAD is $VR_HEAD, the pin is 974f043";;
esac
# Apple's IOStorageFamily source: the exact revision sheng's script pins, unmodified (the TARGET_OS_OSX
# define and the metaclass rename are applied to a copy under --out, never here).
IO_HEAD="$(git -C "$STORAGE_SOURCE" rev-parse HEAD 2>/dev/null)" || die "$STORAGE_SOURCE is not a git checkout"
[ "$IO_HEAD" = "$IOSTORAGE_PIN" ] || die "IOStorageFamily HEAD is $IO_HEAD, the pin is $IOSTORAGE_PIN"
IO_DIRTY="$(git -C "$STORAGE_SOURCE" status --porcelain --untracked-files=all 2>/dev/null)" || die "$STORAGE_SOURCE: git status failed"
[ -z "$IO_DIRTY" ] || die "$STORAGE_SOURCE has local changes; the pin describes unmodified sources"
# The transport component.
VI_HEAD="$(git -C "$VIRTIO" rev-parse HEAD 2>/dev/null)" || die "$VIRTIO is not a git checkout"
case "$VI_HEAD" in
	"$VIRTIO_PIN"|"${VIRTIO_PIN:0:7}"*) ;;
	*) die "VirtioMmioBlock HEAD is $VI_HEAD, the pin is $VIRTIO_PIN";;
esac
# The RamBlock pin, by content of the five files the driver is made of.
while read -r want name; do
	[ -n "$want" ] || continue
	got="$(sha256sum "$RAMBLOCK/$name" | cut -d' ' -f1)"
	[ "$got" = "$want" ] || die "$RAMBLOCK/$name hashes $got, the pin $RAMBLOCK_PIN has $want"
done <<EOF
$RAMBLOCK_FILES
EOF
# The owner's public anchor only (the brief's 4531ec72... is the 395-byte key blob, so the array is
# hashed rather than the C file). The private key is never read.
ANCHOR_KEY_SHA="$(python3 - "$ANCHOR" <<'PY'
import hashlib, re, sys
text = open(sys.argv[1]).read()
match = re.search(r'verified_root_key\[395\]\s*=\s*\{([^}]*)\}', text)
if not match:
    raise SystemExit(f'{sys.argv[1]}: no verified_root_key[395] initializer')
print(hashlib.sha256(bytes(int(v) for v in match.group(1).split(','))).hexdigest())
PY
)"
case "$ANCHOR_KEY_SHA" in
	4531ec7296e74482f8c70069118a9c2c750c26ae9fd76c7710dde6d0bdbbfd93) ;;
	*) die "the anchor key is $ANCHOR_KEY_SHA, the recorded public anchor is 4531ec72...";;
esac
# The recipe is only usable if the object it came from is still there (a stale recipe compiles
# against headers that the tree no longer has).
for f in "$OBJ/iokit/DEVELOPMENT/IOPlatformExpert.cpo" "$OBJ/bsd/DEVELOPMENT/kern_exec.o"; do
	[ -f "$f" ] || die "the compilation record's own object is missing: $f"
done

if [ "$CHECK" = 1 ]; then
	ARCHIVE="$OUT/libsourcestorage.a"
	[ -f "$ARCHIVE" ] || die "no archive at $ARCHIVE (run without --check first)"
	[ -f "$OUT/report.json" ] || die "no report at $OUT/report.json"
	sha256sum "$ARCHIVE"
	python3 - "$OUT/report.json" "$ARCHIVE" "$VERIFIED_ROOT" "$ANCHOR" "$STORAGE_SOURCE" "$VIRTIO" "$OBJCOPY" <<'PY'
import hashlib, json, re, subprocess, sys
from pathlib import Path
report, archive, verified_root, anchor, storage_source, virtio, objcopy = (
    Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4]),
    Path(sys.argv[5]), Path(sys.argv[6]), sys.argv[7])
record = json.loads(report.read_text())
sha = hashlib.sha256(archive.read_bytes()).hexdigest()
problems = []
if record.get("archive_sha256") != sha:
    problems.append(f"the archive hashes {sha}, report.json says {record.get('archive_sha256')}")
head = subprocess.check_output(["git", "-C", str(verified_root), "rev-parse", "HEAD"], text=True).strip()
if record.get("verified_root", {}).get("head") != head:
    problems.append(f"VerifiedRoot is at {head}, report.json says {record.get('verified_root', {}).get('head')}")
pins = record.get("pins") or {}
ram = pins.get("RamBlock") or {}
for name in ram.get("files") or {}:
    got = hashlib.sha256((Path(ram["path"]) / name).read_bytes()).hexdigest()
    if got != ram["files"][name]:
        problems.append(f"RamBlock {name} hashes {got}, report.json says {ram['files'][name]}")
for name, path in (("IOStorageFamily", storage_source), ("VirtioMmioBlock", virtio)):
    actual = subprocess.check_output(["git", "-C", str(path), "rev-parse", "HEAD"], text=True).strip()
    if (pins.get(name) or {}).get("head") != actual:
        problems.append(f"{name} is at {actual}, report.json says {(pins.get(name) or {}).get('head')}")
    if (pins.get(name) or {}).get("head") != (pins.get(name) or {}).get("pin"):
        problems.append(f"{name} report pin is not the pinned commit")
anchor_sha = hashlib.sha256(anchor.read_bytes()).hexdigest()
if record.get("anchor", {}).get("sha256") != anchor_sha:
    problems.append(f"the anchor hashes {anchor_sha}, report.json says {record.get('anchor', {}).get('sha256')}")
match = re.search(rb'verified_root_key\[395\]\s*=\s*\{([^}]*)\}', anchor.read_bytes())
key_sha = hashlib.sha256(bytes(int(v) for v in match.group(1).split(b','))).hexdigest()
if record.get("anchor", {}).get("key_sha256") != key_sha:
    problems.append(f"the anchor key hashes {key_sha}, report.json says {record.get('anchor', {}).get('key_sha256')}")
for path, want in (record.get("inputs") or {}).items():
    got = hashlib.sha256(Path(path).read_bytes()).hexdigest()
    if got != want:
        problems.append(f"{path} hashes {got}, report.json says {want}")
# The late objects carry no static constructor and their __GLOBAL__sub_I_* entry is reachable by name.
for entry in record.get("objects") or []:
    path = Path(entry["path"])
    if hashlib.sha256(path.read_bytes()).hexdigest() != entry["sha256"]:
        problems.append(f"{path} does not match report.json")
    sections = subprocess.run(["llvm-objdump", "--macho", "--section-headers", str(path)],
                              capture_output=True, text=True).stdout
    if entry.get("late"):
        if "__mod_init_func" in sections:
            problems.append(f"{path}: a late object still has __DATA,__mod_init_func")
        nm = subprocess.run(["llvm-nm", "--defined-only", "-g", str(path)],
                            capture_output=True, text=True).stdout
        if entry.get("init_symbol") and entry["init_symbol"] not in nm:
            problems.append(f"{path}: {entry['init_symbol']} is not a global defined symbol")
print(f"archive {sha} ({archive.stat().st_size} B), {len(record.get('inputs') or {})} inputs, "
      f"VerifiedRoot {head}, anchor key {key_sha}, pins "
      + ", ".join(f"{k} {(v.get('head') or '')[:7]}" for k, v in pins.items()))
for problem in problems:
    print(f"FAIL {problem}")
sys.exit(1 if problems else 0)
PY
	exit $?
fi

mkdir -p "$OUT"
note "archive $OUT/libsourcestorage.a; records $CPP_RECORD and $C_RECORD"
python3 - "$OUT" "$XNU" "$VERIFIED_ROOT" "$ANCHOR" "$STORAGE" "$STORAGE_SOURCE" "$VIRTIO" "$IOSTORAGE_PIN" "$VIRTIO_PIN" "$OBJCOPY" "$RAMBLOCK" "$RAMBLOCK_PIN" <<'PY'
import hashlib, json, os, re, shutil, struct, subprocess, sys
from pathlib import Path

(out, xnu, verified_root, anchor, storage, storage_source, virtio) = (
    Path(p) for p in sys.argv[1:8])
iostorage_pin, virtio_pin, objcopy = sys.argv[8:11]
ramblock, ramblock_pin = Path(sys.argv[11]), sys.argv[12]
obj = xnu / "BUILD/obj/DEVELOPMENT_ARM64_BCM2837"


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def anchor_key_sha(path):
    """SHA-256 of the 395-byte public anchor inside RootAnchor.c (what the brief pins at 4531ec72...)."""
    match = re.search(rb'verified_root_key\[395\]\s*=\s*\{([^}]*)\}', Path(path).read_bytes())
    if not match:
        raise SystemExit(f'{path}: no verified_root_key[395] initializer')
    return hashlib.sha256(bytes(int(v) for v in match.group(1).split(b','))).hexdigest()


def record(path):
    # The build writes one JSON object followed by a comma and a newline.
    return json.loads(Path(path).read_text().strip().rstrip(','))


def compile_command(book, source, output, includes, extra):
    """UniXNU scripts/build-sheng-source-drivers.py compile_command() (de46854): replay the kernel's
    own command line, swap in this source and this output, drop the dep-file and warning plumbing,
    and append the flags and includes for this object."""
    arguments = book['arguments']
    command = [arguments[0], *includes]
    index, replaced = 1, False
    while index < len(arguments):
        value = arguments[index]
        if value == book['file']:
            command.append(str(source))
            replaced = True
        elif value == '-o':
            command.extend(['-o', str(output)])
            index += 1
        elif value in ('-MF', '-MT', '-MQ', '-MJ'):
            index += 1
        elif value in ('-MD', '-MMD', '-MP'):
            pass
        elif value == '-Xclang' and arguments[index + 1].startswith('-W'):
            index += 1
        elif not value.startswith('-W'):
            command.append(value)
        index += 1
    if not replaced:
        raise SystemExit(f"{book['file']}: the compilation record does not name its source")
    return command + extra


def macho_target(path):
    """(cputype, cpusubtype) of a Mach-O object or archive member's first header."""
    with open(path, 'rb') as stream:
        magic, _, cputype, cpusubtype = struct.unpack('<IIII', stream.read(16))
    if magic != 0xFEEDFACF:
        raise SystemExit(f'{path}: not a 64-bit Mach-O object (magic {magic:#x})')
    return cputype, cpusubtype


def sdk_target_conditionals():
    """The build's own TargetConditionals.h: the SDK the kernel's include paths name.

    The macOS build records no -isysroot (the SDK comes in as -I entries), so the SDK root is read
    out of the first "...xnu.sdk/usr/local/include/..." include path. sheng's script copies the same
    file from the macOS SDK; here it is the pinned xnu-deps SDK the kernel compiles against.
    """
    book = record(obj / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json')
    for index, value in enumerate(book['arguments']):
        at = value.find('.xnu.sdk/')
        if at < 0:
            continue
        candidate = Path(value[:at + len('.xnu.sdk')]) / 'usr/include/TargetConditionals.h'
        if candidate.is_file():
            return candidate
    raise SystemExit('the kernel compile record names no SDK with usr/include/TargetConditionals.h')


# ---------------------------------------------------------------- the pinned public storage headers
headers = out / 'headers'
include = headers / 'include'
shutil.rmtree(include, ignore_errors=True)
(include / 'IOKit/storage').mkdir(parents=True)
copied = {}
for path in sorted(storage_source.glob('*.h')):
    target = include / 'IOKit/storage' / path.name
    shutil.copyfile(path, target)
    copied[path.name] = sha(target)
if not copied:
    raise SystemExit(f'{storage_source}: no public IOStorageFamily headers')
target_conditionals = sdk_target_conditionals()
shutil.copyfile(target_conditionals, include / 'TargetConditionals.h')
# TARGET_OS_OSX forced, as sheng's script does for the iOS-triple kernel: without it the vtable sits
# three slots early (doLockUnlockMedia, reportLockability, reportPollRequirements, IOStorage.h fields).
macos_target = out / 'macos-target.h'
macos_target.write_text('/* Generated by base/tools/build-source-storage.sh: the macOS IOStorageFamily ABI\n'
                        ' * on the iOS-triple kernel (UniXNU-sheng c5ffb46 build-sheng-source-storage.py). */\n'
                        '#include <TargetConditionals.h>\n'
                        '#undef TARGET_OS_OSX\n'
                        '#define TARGET_OS_OSX 1\n')

# ---------------------------------------------------------------- Apple's base class, renamed metaclass
base = out / 'UniXNUBlockStorageDevice.cpp'
original = (storage_source / 'IOBlockStorageDevice.cpp').read_text()
macro = 'OSDefineMetaClassAndAbstractStructors(IOBlockStorageDevice,IOService)'
if original.count(macro) != 1:
    raise SystemExit('Pinned IOBlockStorageDevice registration macro changed')
base.write_text(original.replace(macro, '''
extern "C" const OSMetaClass *native_source_storage_parent(void);
OSDefineMetaClassWithInit(IOBlockStorageDevice, IOService, )
IOBlockStorageDevice::MetaClass::MetaClass()
    : OSMetaClass("UniXNUBlockStorageDevice", native_source_storage_parent(), sizeof(IOBlockStorageDevice)) {}
OSDefineAbstractStructors(IOBlockStorageDevice, IOService)
OSDefineOperatorMethods(IOBlockStorageDevice)
'''))

# The transport is compiled unchanged; only the environment differs. Our exported vm/vm_map.h and
# vm/vm_map_internal.h do not declare vm_map_protect (the declaration is in the source tree's
# osfmk/vm/vm_map_internal.h, which UniXNU's build reaches with -I .cache/xnu-work/osfmk), and
# vm/vm_kern.h is the legacy one without kma_flags_t. This prelude supplies exactly those two
# declarations, the way the kernel's own bsd/dev/redwood_virtio_blk.c names vm/vm_kern_xnu.h.
virtio_internal = out / 'virtio-internal.h'
virtio_internal.write_text('''/* Generated by base/tools/build-source-storage.sh for NativeVirtioBlock.cpp (UniXNU 4e1013e).
 * The kernel-memory flags and 4-argument kmem_alloc of xnu-12377 are in vm/vm_kern_xnu.h, and
 * vm_map_protect is declared in the source tree's osfmk/vm/vm_map_internal.h; neither is reachable
 * from the exported headers alone. The prototypes are those of osfmk/vm/vm_map_internal.h. */
#include <vm/vm_kern_xnu.h>
#ifdef __cplusplus
extern "C" {
#endif
extern kern_return_t vm_map_protect(vm_map_t map, vm_map_offset_ut start_u, vm_map_offset_ut end_u,
    boolean_t set_max, vm_prot_ut new_prot_u);
#ifdef __cplusplus
}
#endif
''')

members = [
    # (source, language record, extra flags, late)
    (verified_root / 'src/verified_root.c', 'c', [], False),
    (verified_root / 'adapters/xnu_crypto.c', 'c', [], False),
    (anchor, 'c', [], False),
    (storage / 'verified_root_policies.cpp', 'cpp', [], False),
    (base, 'cpp', ['-Wno-error'], True),
    # base/storage/NativeVirtioBlock.cpp: VirtioMmioBlock 4e1013e copied into the tree, with iceland's root windows (S8-1)
    (storage / 'NativeVirtioBlock.cpp', 'cpp', ['-include', str(virtio_internal)], True),
    # base/storage/RootWindows.cpp and NativeIcelandUfs.cpp: iceland's root windows and their UFS transport (S8-1)
    (storage / 'RootWindows.cpp', 'cpp', ['-include', str(virtio_internal)], True),
    (storage / 'NativeIcelandUfs.cpp', 'cpp', [], True),
    # RamBlock declares its six persistent-store hooks `weak_import` (dylib semantics). The kernel is a
    # fileset with no dylib to import from: the prelink (src/kc_image.py, src/fileset_emit.py) refuses
    # chained-fixup imports, and the store is optional anyway. Compiled as a plain weak reference, the
    # hooks bind to the archive's weak stubs here, or to ShengUfs's real ones when S8 links them.
    (ramblock / 'NativeRamBlock.cpp', 'cpp', ['-Dweak_import=weak'], True),
    (storage / 'SourceStorage.cpp', 'cpp', [], False),
]
books = {'c': record(obj / 'bsd/DEVELOPMENT/kern_exec.o.json'),
         'cpp': record(obj / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json')}
# The kernel object the recipe came from: the members must carry its exact target (arm64e, and its
# subtype), or the kernel link would mix ABIs.
kernel_target, kernel_target_suffix = macho_target(obj / 'bsd/DEVELOPMENT/kern_exec.o'), 'kern_exec.o'
includes = ['-I', str(include), '-I', str(verified_root / 'include'), '-I', str(virtio), '-I', str(storage)]
# -mgeneral-regs-only is sheng's addition: no kernel C/C++ may use the FP/SIMD registers. The three
# verified-block defines are UniXNU's for VirtioMmioBlock (4e1013e): verified reads, the
# verified_root_policies[] handoff of q23b and its multi-policy lookup by image size.
extra = ['-mgeneral-regs-only', '-DNATIVE_VERIFIED_BLOCK=1', '-DNATIVE_VERIFIED_BLOCK_MULTI_POLICY=1',
         '-DNATIVE_VERIFIED_POLICY_HANDOFF=1', '-include', str(macos_target)]
objects, inputs, entries = [], {}, []
for source, language, flags, late in members:
    book = books[language]
    output = out / (source.stem + '.o')
    command = compile_command(book, source, output, includes, extra + flags)
    result = subprocess.run(command, cwd=book['directory'], text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (out / (source.stem + '.command.json')).write_text(json.dumps(command, indent=2) + '\n')
    (out / (source.stem + '.log')).write_text(result.stdout)
    if result.returncode:
        raise SystemExit(result.stdout[-6000:])
    if macho_target(output) != kernel_target:
        raise SystemExit(f'{output}: target {macho_target(output)} is not the kernel object\'s {kernel_target}')
    entry = {'path': str(output), 'sha256': sha(output), 'bytes': output.stat().st_size,
             'command': str(output.with_suffix('.command.json')), 'source': str(source), 'late': late}
    if late:
        # The metaclass constructors must not run at Mach-O load time (they need the collection's
        # IOBlockStorageDevice, and the class registration lock), and SourceStorage.cpp calls them
        # by name between preModLoad() and postModLoad().
        late_output = output.with_suffix('.late.o')
        init_symbol = f'__GLOBAL__sub_I_{source.name}'
        subprocess.run([objcopy, '--remove-section=__DATA,__mod_init_func',
                        f'--globalize-symbol={init_symbol}', output, late_output], check=True)
        output = late_output
        entry.update({'path': str(output), 'sha256': sha(output), 'bytes': output.stat().st_size,
                      'late_of': str(out / (source.stem + '.o')), 'init_symbol': init_symbol})
    objects.append(output)
    entries.append(entry)
    inputs[str(source)] = sha(source)
for extra_input in (include / 'TargetConditionals.h', macos_target, virtio_internal):
    inputs[str(extra_input)] = sha(extra_input)

archive = out / 'libsourcestorage.a'
archive.unlink(missing_ok=True)
subprocess.run(['llvm-ar', 'rcs', archive, *[str(o) for o in objects]], check=True)
vr_head = subprocess.check_output(['git', '-C', str(verified_root), 'rev-parse', 'HEAD'], text=True).strip()
io_head = subprocess.check_output(['git', '-C', str(storage_source), 'rev-parse', 'HEAD'], text=True).strip()
vi_head = subprocess.check_output(['git', '-C', str(virtio), 'rev-parse', 'HEAD'], text=True).strip()
report = {
    'archive': str(archive),
    'archive_sha256': sha(archive),
    'archive_bytes': archive.stat().st_size,
    'objects': entries,
    'inputs': inputs,
    'headers': {str(p): sha(p) for p in [include / 'IOKit/storage' / name for name in copied] +
                [storage / 'native_verified_policy.h']},
    'storage_headers': {'source': str(storage_source), 'revision': iostorage_pin, 'count': len(copied),
                        'sha256': copied, 'target_conditionals': str(target_conditionals),
                        'target_conditionals_sha256': sha(include / 'TargetConditionals.h')},
    'records': {str(p): sha(p) for p in (obj / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json',
                                         obj / 'bsd/DEVELOPMENT/kern_exec.o.json')},
    'kernel_object': {'path': str(obj / 'bsd/DEVELOPMENT/kern_exec.o'), 'target': list(kernel_target)},
    'verified_root': {'path': str(verified_root), 'head': vr_head},
    'pins': {'IOStorageFamily': {'path': str(storage_source), 'pin': iostorage_pin, 'head': io_head,
                                 'version': 'IOStorageFamily-337.100.1', 'licence': 'APSL-2.0'},
             'VirtioMmioBlock': {'path': str(virtio), 'pin': virtio_pin, 'head': vi_head,
                                 'licence': 'BSD-2-Clause-Patent'},
             'RamBlock': {'path': str(ramblock), 'pin': ramblock_pin, 'head': ramblock_pin,
                          'licence': 'BSD-2-Clause-Patent',
                          'files': {name: sha(ramblock / name) for name in
                                    ('NativeRamBlock.cpp', 'SparseDisk.h', 'SeedDisk.h', 'DirectDisk.h', 'PersistOverlay.h',
                                     'DirectUnmap.h')}}},
    'anchor': {'path': str(anchor), 'sha256': sha(anchor), 'key_sha256': anchor_key_sha(anchor)},
    'toolchain': {'objcopy': subprocess.run([objcopy, '--version'], capture_output=True, text=True)
                  .stdout.splitlines()[0]},
    'flags': {'replay': 'kernel .cpo.json/.o.json command line (UniXNU build-sheng-source-drivers compile_command)',
              'added': includes + extra},
    'target': 'arm64e, as the kernel object the recipe came from',
    'runtime_qualified': False,
}
(out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
print(f'{archive} ({archive.stat().st_size} B) sha256 {report["archive_sha256"]}')
for entry in entries:
    print(f'  {Path(entry["path"]).name:34s} {entry["bytes"]:8d} B  {entry["sha256"][:16]}…'
          + ('  late' if entry['late'] else ''))
PY
note "to link: base/xnu-build.sh's macOS branch names this archive on LD_KERNEL_ARCHIVES"
