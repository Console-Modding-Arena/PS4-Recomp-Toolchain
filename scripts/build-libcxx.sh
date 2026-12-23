#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build libc++/libc++abi 22 for the PS4 and install them, with the header fixes, into <prefix>.
#
#   scripts/build-libcxx.sh <llvm-project source dir> <prefix>
#
# Needs: clang/clang++/llvm-ar/llvm-nm 22 first on PATH, cmake, ninja, python3, and
# OO_PS4_TOOLCHAIN + ORBIS_COMPAT_DIR (from the setup-orbis action). Result:
#   <prefix>/include/c++/v1     libc++ headers
#   <prefix>/include/orbis-fixinc   signal.h, bits/signal.h, math.h fixes (see toolchain/fixinc)
#   <prefix>/lib/libc++.a       libc++ with libc++abi merged in
set -euo pipefail

die() { echo "build-libcxx: $*" >&2; exit 1; }
[[ $# -eq 2 ]] || die "usage: $0 <llvm-project source dir> <prefix>"
src="$(cd "$1" && pwd)" || die "no source dir $1"
mkdir -p "$2"; prefix="$(cd "$2" && pwd)"
here="$(cd "$(dirname "$0")/.." && pwd)"
want_major=22

: "${OO_PS4_TOOLCHAIN:?not set (run setup-orbis first)}"
: "${ORBIS_COMPAT_DIR:?not set (run setup-orbis first)}"
[[ -f "$src/runtimes/CMakeLists.txt" ]] || die "$src has no runtimes/: not an llvm-project tree"

# libc++ N must be built by clang N: an older clang lacks builtins its headers use.
for t in clang clang++ llvm-ar llvm-nm; do command -v "$t" >/dev/null || die "$t not on PATH"; done
major="$(clang --version | sed -nE 's/.*clang version ([0-9]+)\..*/\1/p' | head -1)"
[[ "$major" == "$want_major" ]] || die "clang is version '${major:-unknown}', need $want_major"

# Patches: check first, so a patch that no longer fits fails here instead of half-applying.
# A stamp makes reruns on the same tree a no-op rather than a failure.
stamp="$src/.ps4-recomp-patched"
if [[ ! -f "$stamp" ]]; then
  for p in "$here"/toolchain/patches/*.patch; do
    (cd "$src" && git apply --check "$p") || die "patch $(basename "$p") does not apply to $src"
    (cd "$src" && git apply "$p")
    echo "applied $(basename "$p")"
  done
  touch "$stamp"
fi

fixinc="$prefix/include/orbis-fixinc"
rm -rf "$fixinc"; mkdir -p "$fixinc"
cp -R "$here/toolchain/fixinc/." "$fixinc/"
python3 -I "$here/scripts/gen-math-h.py" "$OO_PS4_TOOLCHAIN/include/math.h" "$fixinc/math.h"

build="$src/build-libcxx-ps4"
# -D before -C: CMake applies arguments in order, and the cache script reads PS4_FIXINC.
cmake -G Ninja -S "$src/runtimes" -B "$build" \
  -DPS4_FIXINC="$fixinc" \
  -DCMAKE_INSTALL_PREFIX="$prefix" \
  -C "$here/toolchain/libcxx-ps4.cmake"
ninja -C "$build" install-cxx install-cxxabi

# Check the artefact, not the exit code: libc++abi must be inside libc++.a, or every program
# using exceptions fails to link much later with a less obvious error.
lib="$prefix/lib/libc++.a"
[[ -s "$lib" ]] || die "no $lib"
# Symbols to a file first: `llvm-nm | grep -q` fails under pipefail when grep exits early.
syms="$build/libcxx-symbols.txt"
llvm-nm "$lib" > "$syms" 2>/dev/null || true
if ! grep -q ' T __cxa_throw$' "$syms"; then
  grep -m5 '__cxa_throw' "$syms" >&2 || true
  ls -l "$prefix/lib" >&2
  die "$lib lacks __cxa_throw: libc++abi not merged"
fi
grep -q ' T .*__fs10filesystem' "$syms" || die "$lib lacks std::filesystem"
[[ -f "$prefix/include/c++/v1/print" ]] || die "no <print> header: not a C++23 libc++"
echo "build-libcxx: OK $lib ($(du -h "$lib" | cut -f1))"
