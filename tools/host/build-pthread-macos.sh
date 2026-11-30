#!/bin/bash
# Build libpthread/kern (the pthread kext, linked into the kernel as a static archive) for the macOS
# target: the same sources and the same flags as xnu-deps/build/pthread/build.sh, but arm64e with the
# type-discrimination ABI and with signed data pointers, out of tree.
#
# Why a copy at all: xnu-deps is the shared, read-only toolchain checkout (its SDK's libpthread_kext.a
# is -mkernel, arm64, discriminator 0), and its build/pthread/build.sh writes into that SDK. So the
# sources and the few headers it needs are copied to $OUT, and the objects and the archive stay
# outside every repository, as Apple-derived material. This script refuses to write anywhere that
# resolves into xnu-deps or into the iPadOS checkout.
#
# Two things differ from xnu-deps' build.sh, and both are needed by the macOS kernel as it is built
# now (base/xnu-build.sh):
#   * -arch arm64e through base/xnu-clang-ld956, which carries
#     -fptrauth-function-pointer-type-discrimination: the kernel's pthread_functions_t table is
#     registered and called with the type discriminator (bsd/pthread/pthread_shims.c:624-634), so the
#     archive calling it with discriminator 0 would be a different table (M3 run-11 panic class).
#   * -DXNU_PTRAUTH_SIGNED_DATA_PTRS=1: the archive's statics include sysctl oids and other fields
#     the kernel qualifies with OS_PTRAUTH_SIGNED_PTR and now authenticates on read; the archive has
#     to lay them out and sign them the same way.
# The kernel links $OUT/libpthread_kext.a by path, so a rebuilt archive relinks the kernel.
#
# Requirements: a kernel tree with exported headers ($XNU_SRC/BUILD/obj/EXPORT_HDRS; run
# `xnu-build.sh exporthdrs` first). Nothing else is installed.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FORK="$(cd "$HERE/../.." && pwd)"
XNUDEPS="${XNUDEPS:-${ICELAND_ROOT}/research/hakios-arm64e-iceland/base/xnu-deps}"
READONLY_TREE="${READONLY_TREE:-${ICELAND_ROOT}/research/hakios-arm64e-iceland}"
XNU_SRC="${XNU_SRC:-${ICELAND_ROOT}/research/xnu-macos}"
OUT="${OUT:-${ICELAND_ROOT}/build/pthread-macos}"
SDK_VERSION="${XNU_SDK_VERSION:-16.5}"
CLANG_INC="${CLANG_INC:-/usr/lib/llvm-22/lib/clang/22/include}"
WRAPPER="$FORK/base/xnu-clang-ld956"
LIBTOOL="$XNUDEPS/host/bin/libtool"
OTOOL="${OTOOL:-${ICELAND_ROOT}/build/cctools-956/install/bin/otool}"

# Refuse to write into either read-only tree, through any symlink or ../ in the paths we were given.
readonly_real=$(realpath -m "$READONLY_TREE")
for target in "$OUT" "$OUT/src" "$OUT/inc" "$OUT/obj" "$OUT/libpthread_kext.a"; do
	resolved=$(realpath -m "$target")
	case "$resolved" in
		"$readonly_real"|"$readonly_real"/*)
			echo "build-pthread-macos.sh: '$resolved' is inside $readonly_real: refusing to write" >&2
			exit 1;;
	esac
done
for tool in "$WRAPPER" "$LIBTOOL" "$OTOOL"; do
	[ -x "$tool" ] || { echo "build-pthread-macos.sh: missing $tool" >&2; exit 1; }
done
[ -d "$CLANG_INC" ] || { echo "build-pthread-macos.sh: no clang headers in $CLANG_INC" >&2; exit 1; }
E="$XNU_SRC/BUILD/obj/EXPORT_HDRS"
[ -d "$E/osfmk" ] || {
	echo "build-pthread-macos.sh: no exported kernel headers in $E (run: base/xnu-build.sh exporthdrs)" >&2
	exit 1
}

# The sources (read-only input) and the one header xnu-deps' build.sh keeps beside the build.
mkdir -p "$OUT/obj" "$OUT/inc"
if [ ! -d "$OUT/src/kern" ]; then
	mkdir -p "$OUT/src"
	cp -a "$XNUDEPS/libpthread/." "$OUT/src/"
fi
cp -a "$XNUDEPS/build/pthread/inc/." "$OUT/inc/"

cd "$OUT"
for f in kern_init kern_support kern_synch; do
	env XNU_SDK_VERSION="$SDK_VERSION" XNUDEPS_HOST="$XNUDEPS/host" "$WRAPPER" \
		-arch arm64e -c -Os -mkernel -nostdinc -isystem "$CLANG_INC" -fno-builtin -fno-common -Wno-int-conversion \
		-DKERNEL=1 -DKERNEL_PRIVATE=1 -DPRIVATE=1 -D__PTHREAD_EXPOSE_INTERNALS__=1 \
		-Dpthread_kern=pthread_kext_kern -Dcurrent_uthread=pthread_kext_current_uthread \
		-D__DARWIN_64_BIT_INO_T=1 -DARM64_BOARD_CONFIG_BCM2837 -DXNU_PTRAUTH_SIGNED_DATA_PTRS=1 \
		-I"$OUT/inc" -I"$OUT/src" -I"$E/osfmk" -I"$E/bsd" -I"$E/libkern" -I"$E/pexpert" -I"$E/iokit" \
		-I"$E/security" -I"$XNU_SRC/EXTERNAL_HEADERS" -I"$OUT/src/include" -I"$OUT/src/private" \
		-o "$OUT/obj/pthread_$f.o" "$OUT/src/kern/$f.c"
	echo "compiled $f"
done

"$LIBTOOL" -static -o "$OUT/libpthread_kext.a" \
	"$OUT/obj/pthread_kern_init.o" "$OUT/obj/pthread_kern_support.o" "$OUT/obj/pthread_kern_synch.o"

# Proof that the data pointers are in the objects rather than only on the command line: a plain
# pointer initialiser is an UNSIGNED relocation, a __ptrauth-qualified one AUTHENTICATED_POINTER
# (otool of the pinned cctools names it AUTH; the archive had none of them while the tree left
# those fields plain).
signed=$(for o in "$OUT"/obj/pthread_kern_init.o "$OUT"/obj/pthread_kern_support.o \
	"$OUT"/obj/pthread_kern_synch.o; do
	"$OTOOL" -rv "$o"
done | grep -c " AUTH " || true)
echo "AUTHENTICATED_POINTER relocations: $signed"
if [ "$signed" -eq 0 ]; then
	echo "build-pthread-macos.sh: the objects carry no signed data pointers" >&2
	exit 1
fi
ls -la "$OUT/libpthread_kext.a"
