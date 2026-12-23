#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Print WWE All Stars Recomp's ReXGlue patch order (the $patches list in its
# scripts/apply-vulkan-patches.ps1), one name per line, for apply-patches.sh's order file.
#   scripts/wwe-upstream-patch-order.sh <WWE-AllStars-Recomp checkout>
set -euo pipefail
ps1="$1/scripts/apply-vulkan-patches.ps1"
[[ -f "$ps1" ]] || { echo "wwe-upstream-patch-order: no $ps1" >&2; exit 1; }
order="$(sed -n '/^\$patches = @(/,/)$/p' "$ps1" | grep -oE 'rexglue-[a-z0-9-]+\.patch' || true)"
[[ -n "$order" ]] || { echo "wwe-upstream-patch-order: no patch list in $ps1" >&2; exit 1; }
echo "$order"
