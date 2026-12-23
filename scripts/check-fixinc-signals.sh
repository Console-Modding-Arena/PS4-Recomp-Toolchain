#!/bin/sh
# SPDX-License-Identifier: MIT
# Run on FreeBSD: every numeric SIG* value our PS4 header fixes define (toolchain/fixinc) must equal
# the system's, since the PS4 kernel is FreeBSD-derived. One list of values: the fixinc headers.
#   scripts/check-fixinc-signals.sh <toolchain/fixinc> [compiler]
set -eu
fixinc="$1"; cc="${2:-cc}"
probe="$(mktemp -t fixinc).c"
{
  echo '#include <signal.h>'
  cat "$fixinc/bits/signal.h" "$fixinc/signal.h" \
    | sed -nE 's/^[[:space:]]*#[[:space:]]*define[[:space:]]+(SIG[A-Z0-9_]+)[[:space:]]+([0-9]+)[[:space:]]*$/\1 \2/p' \
    | sort -u | while read -r name value; do
        echo "#ifndef $name"
        echo "#error $name is not defined on this system"
        echo "#endif"
        echo "_Static_assert($name == $value, \"$name: fixinc says $value\");"
      done
} > "$probe"
n="$(grep -c _Static_assert "$probe")"
[ "$n" -gt 10 ] || { echo "check-fixinc-signals: only $n values found in $fixinc" >&2; exit 1; }
"$cc" -fsyntax-only "$probe"
echo "fixinc signal values match this system: $n checked"
