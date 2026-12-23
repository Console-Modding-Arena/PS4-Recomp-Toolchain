#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Apply every *.patch in <patch dir>, in name order (or in the order an order file lists, one patch
# name per line, when later patches build on earlier ones), to <source dir>. Each patch is checked first,
# so one that no longer fits fails here instead of half-applying. A stamp file makes a rerun on the
# same tree a no-op, not a failure.
#
#   scripts/apply-patches.sh <source dir> <patch dir> [order file]
set -euo pipefail

die() { echo "apply-patches: $*" >&2; exit 1; }
[[ $# -eq 2 || $# -eq 3 ]] || die "usage: $0 <source dir> <patch dir> [order file]"
src="$(cd "$1" && pwd)" || die "no source dir $1"
pdir="$(cd "$2" && pwd)" || die "no patch dir $2"

shopt -s nullglob
if [[ $# -eq 3 ]]; then
  [[ -f "$3" ]] || die "no order file $3"
  patches=()
  while IFS= read -r name || [[ -n "$name" ]]; do
    [[ -z "$name" ]] && continue
    [[ -f "$pdir/$name" ]] || die "order file names $name, not in $pdir"
    patches+=("$pdir/$name")
  done < "$3"
else
  patches=("$pdir"/*.patch)
fi
[[ ${#patches[@]} -gt 0 ]] || die "no patches to apply from $pdir"

# Keyed on the patches' contents and order, not the directory name: two sets can share a name
# (upstream's patches/ and ours), and an edited patch must not count as already applied.
key="$(cat "${patches[@]}" | sha256sum | cut -c1-16)"
stamp="$src/.ps4-recomp-patched-$key"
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
