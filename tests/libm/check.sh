#!/usr/bin/env bash
# usage: tests/libm/check.sh <PS4 SDK libc.a> <patched ReXGlue source dir> [random cases]
# Lifts the SDK's fma/fmaf objects (plain x86-64 code) into a host test, links fma the way the PS4
# does (-Wl,--wrap=fma over ReXGlue's fma_ps4.cpp) and checks both against this CPU's FMA3.
set -euo pipefail
libc=$1; rex=$2; n=${3:-2000000}
here=$(cd "$(dirname "$0")" && pwd)
grep -qw fma /proc/cpuinfo || { echo "!! this CPU has no FMA3: nothing to check against" >&2; exit 1; }
[ -f "$rex/src/core/fma_ps4.cpp" ] || { echo "!! no src/core/fma_ps4.cpp in $rex (patches applied?)" >&2; exit 1; }
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT; cd "$w"
for m in fma fmaf scalbn; do llvm-ar p "$libc" $m.lo > $m.lo; done
# The SDK's fma is what --wrap calls __real_fma; scalbn renamed so the host libm's is not used.
llvm-objcopy --redefine-sym fma=__real_fma --redefine-sym scalbn=sdk_scalbn fma.lo fma.o
llvm-objcopy --redefine-sym scalbn=sdk_scalbn scalbn.lo scalbn.o
llvm-objcopy --redefine-sym fmaf=sdk_fmaf fmaf.lo fmaf.o
clang++ -std=c++20 -O2 -mfma -ffp-contract=off "$here/fma_check.cpp" "$rex/src/core/fma_ps4.cpp" \
  fma.o fmaf.o scalbn.o -o fma_check
./fma_check "$n"
