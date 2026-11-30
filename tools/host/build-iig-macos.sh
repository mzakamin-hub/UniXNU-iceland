#!/bin/bash
# Build iig — the DriverKit interface generator XNU's macOS build runs — from Nyktis/iig-port on this Linux host,
# the way UniXNU's scripts/linux/setup-toolchain.py:308-317 (UniXNU 848a97b) does: the pinned tree, UniXNU's
# iig-port-darwin-target.patch, and base/tools/iig-port-member-function-cast.patch (deviation D8) against the
# distribution's libclang-18.
#
#   base/tools/build-iig-macos.sh
#
# The install is gated on a proof: the old and the new iig both generate iokit/DriverKit/IOService.iig, and their
# .iig.cpp files may differ in nothing but the two SimpleMemberFunctionCast lines the patch adds. Anything else and
# nothing is installed.
#
# The old binary is kept as iig.ea6d147-darwin. No sudo: everything is written under ${ICELAND_ROOT}/build/iig-port/.
set -euo pipefail

IIG_PORT_DIR=${ICELAND_ROOT}/build/iig-port
IIG_SRC=$IIG_PORT_DIR/src
IIG_COMMIT=ea6d147d668ca15d490da638012243fcd705f30d
INSTALLED=$IIG_PORT_DIR/iig
OLD=$IIG_PORT_DIR/iig.ea6d147-darwin
UNIXNU_REF=${UNIXNU_REF:-${ICELAND_ROOT}/build/unixnu-ref}
DARWIN_PATCH=$UNIXNU_REF/scripts/linux/iig-port-darwin-target.patch
DARWIN_PATCH_COPY=$IIG_PORT_DIR/iig-port-darwin-target.patch
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
OUR_PATCH=$HERE/iig-port-member-function-cast.patch
# The proof's input is the kernel's own IOService.iig, parsed with the flags iokit/DriverKit/Makefile:6-7,61-62
# gives iig in the macOS build.
XNU_SRC=${XNU_SRC:-${ICELAND_ROOT}/research/xnu-macos}
XNUDEPS=${XNUDEPS:-${ICELAND_ROOT}/research/hakios-arm64e-iceland/base/xnu-deps}
XNU_OBJROOT=${XNU_OBJROOT:-$XNU_SRC/BUILD/obj/DEVELOPMENT_ARM64_BCM2837}
XNU_SDK_PATH=${XNU_SDK_PATH:-$XNUDEPS/sdk/iPhoneOS16.5.xnu.sdk}
LLVM_CONFIG=${LLVM_CONFIG:-llvm-config-18}
CXX=${CXX:-c++}

say() { echo "build-iig-macos: $*" >&2; }
die() { say "error: $*"; exit 1; }

for f in "$DARWIN_PATCH" "$DARWIN_PATCH_COPY" "$OUR_PATCH"; do
	[ -f "$f" ] || die "missing $f"
done
command -v "$LLVM_CONFIG" >/dev/null || die "no $LLVM_CONFIG (install libclang-18-dev and llvm-18)"
[ -d "$IIG_SRC/.git" ] || die "no iig-port clone at $IIG_SRC"

# The tree the binary is built from is the pinned commit, not the checkout's working files (UniXNU's script
# patches a fresh checkout; ours has UniXNU's patch applied in place from the hand-built one).
head=$(git -C "$IIG_SRC" rev-parse HEAD)
[ "$head" = "$IIG_COMMIT" ] || die "iig-port HEAD is $head, expected $IIG_COMMIT"

# UniXNU's patch is the one we think it is: its sha256 is pinned here and by the copy next to the source tree.
want=$(sha256sum "$DARWIN_PATCH_COPY" | cut -d' ' -f1)
got=$(sha256sum "$DARWIN_PATCH" | cut -d' ' -f1)
[ "$want" = "$got" ] || die "$DARWIN_PATCH is $got, $DARWIN_PATCH_COPY is $want (different UniXNU tree?)"

WORK=$(mktemp -d "$IIG_PORT_DIR/build.XXXXXX")
trap 'rm -rf "$WORK"' EXIT

git -C "$IIG_SRC" archive "$IIG_COMMIT" | tar -x -C "$WORK"
patch -d "$WORK" -p1 --batch --forward -i "$DARWIN_PATCH" >/dev/null
patch -d "$WORK" -p1 --batch --forward -i "$OUR_PATCH" >/dev/null
say "sources: iig-port $IIG_COMMIT + iig-port-darwin-target.patch + iig-port-member-function-cast.patch"

# The layout UniXNU's setup-toolchain.py derives from llvm-config: the library directory, and the resource
# directory (<libdir>/clang/N, from the major version) whose headers xnu's #include_next'd stdint.h needs.
libdir=$($LLVM_CONFIG --libdir)
major=$($LLVM_CONFIG --version | cut -d. -f1)
resource=$libdir/clang/$major
[ -f "$resource/include/stdint.h" ] || die "no clang resource headers at $resource"
# shellcheck disable=SC2207 # word splitting is the point: --cxxflags is a flag list
flags=($($LLVM_CONFIG --cxxflags --ldflags))
"$CXX" "${flags[@]}" -std=c++17 -DUNIXNU_CLANG_RESOURCE_DIR="\"$resource\"" "$WORK/iig.cpp" \
	-Wl,-rpath,"$libdir" -lclang -ldl -o "$WORK/iig"
say "built $WORK/iig against $(ldd "$WORK/iig" | awk '/libclang/ {print $1}')"

# The binary that is installed now becomes the reference; on a rerun the saved copy is the reference, so the proof
# is always old (ea6d147) against the candidate.
if [ ! -f "$OLD" ]; then
	[ -f "$INSTALLED" ] || die "no iig at $INSTALLED and no saved copy at $OLD"
	cp -p "$INSTALLED" "$OLD"
	say "kept the installed binary as $OLD"
fi
ldd "$OLD" | grep -q 'libclang-18' || die "$OLD does not link libclang-18; this script mirrors the build that made it"

[ -f "$XNU_SRC/iokit/DriverKit/IOService.iig" ] || die "no $XNU_SRC/iokit/DriverKit/IOService.iig to prove against"
[ -d "$XNU_SDK_PATH" ] || die "no SDK at $XNU_SDK_PATH (set XNUDEPS)"

# One generation with a given iig binary, into a directory of its own, exactly as iokit/DriverKit/Makefile runs it.
generate() {
	local bin=$1 out=$2
	mkdir -p "$out"
	"$bin" --def "$XNU_SRC/iokit/DriverKit/IOService.iig" --header "$out/IOService.h" \
		--impl "$out/IOService.iig.cpp" --framework-name DriverKit -- \
		-I"$XNU_SRC/iokit" -I"$XNU_SRC/osfmk" -I"$XNU_SRC/bsd" -I"$XNU_OBJROOT/bsd" \
		-I"$XNU_SRC/EXTERNAL_HEADERS" -isysroot "$XNU_SDK_PATH" -x c++ -std=gnu++2b \
		-D__IIG=1 -DDRIVERKIT_PRIVATE=1 -DPRIVATE_WIFI_ONLY=1 -DXNU_PLATFORM_iphoneos
}

generate "$OLD" "$WORK/old"
generate "$WORK/iig" "$WORK/new"

diff -u "$WORK/old/IOService.iig.cpp" "$WORK/new/IOService.iig.cpp" > "$WORK/proof.diff" || true
adds=$(grep -c '^+[^+]' "$WORK/proof.diff" || true)
dels=$(grep -c '^-[^-]' "$WORK/proof.diff" || true)
if [ "$adds" != 2 ] || [ "$dels" != 0 ] ||
	! grep -q '^+.*#elif KERNEL && __has_feature(ptrauth_calls)' "$WORK/proof.diff" ||
	! grep -q '^+.*OSMemberFunctionCast(cfnty, &(self), func)' "$WORK/proof.diff"; then
	cp "$WORK/proof.diff" "$IIG_PORT_DIR/iig-proof-failed.diff"
	die "the new iig changes more than the two SimpleMemberFunctionCast lines ($adds added, $dels removed); see $IIG_PORT_DIR/iig-proof-failed.diff"
fi
cp "$WORK/proof.diff" "$IIG_PORT_DIR/iig-proof.diff"
say "proof: IOService.iig.cpp differs in the 2 new macro lines only (added $adds, removed $dels)"

install -m 0755 "$WORK/iig" "$INSTALLED"
say "installed $INSTALLED: $(sha256sum "$INSTALLED" | cut -d' ' -f1)"
say "kept $OLD: $(sha256sum "$OLD" | cut -d' ' -f1)"
