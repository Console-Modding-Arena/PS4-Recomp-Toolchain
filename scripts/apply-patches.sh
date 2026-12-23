#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Apply every *.patch in <patch dir>, in name order, to <source dir>. Each patch is checked first,
# so one that no longer fits fails here instead of half-applying. A stamp file makes a rerun on the
# same tree a no-op, not a failure.
#
#   scripts/apply-patches.sh <source dir> <patch dir>
set -euo pipefail

die() { echo "apply-patches: $*" >&2; exit 1; }
[[ $# -eq 2 ]] || die "usage: $0 <source dir> <patch dir>"
src="$(cd "$1" && pwd)" || die "no source dir $1"
pdir="$(cd "$2" && pwd)" || die "no patch dir $2"

shopt -s nullglob
patches=("$pdir"/*.patch)
[[ ${#patches[@]} -gt 0 ]] || die "no .patch files in $pdir"

stamp="$src/.ps4-recomp-patched-$(basename "$pdir")"
if [[ -f "$stamp" ]]; then
  echo "apply-patches: already applied ($stamp)"
  exit 0
fi
for p in "${patches[@]}"; do
  (cd "$src" && git apply --check "$p") || die "$(basename "$p") does not apply to $src"
  (cd "$src" && git apply "$p")
  echo "applied $(basename "$p")"
done
touch "$stamp"
