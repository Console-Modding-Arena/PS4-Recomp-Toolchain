#!/usr/bin/env bash
# clang/lld/llvm 22 from apt.llvm.org into /usr/lib/llvm-22/bin. Used by CI (.github/actions/clang22)
# and by machines that build from the toolchain bundle. usage: install-clang22.sh [--host-libcxx]
set -euo pipefail
sudo=""; [ "$(id -u)" -eq 0 ] || sudo=sudo
codename="$(. /etc/os-release && echo "$VERSION_CODENAME")"
curl -sSfL https://apt.llvm.org/llvm-snapshot.gpg.key | $sudo gpg --dearmor --yes -o /usr/share/keyrings/llvm.gpg
echo "deb [signed-by=/usr/share/keyrings/llvm.gpg] http://apt.llvm.org/$codename/ llvm-toolchain-$codename-22 main" \
  | $sudo tee /etc/apt/sources.list.d/llvm-22.list >/dev/null
$sudo apt-get update -y -o Acquire::Retries=3
pkgs="clang-22 lld-22 llvm-22"
[ "${1:-}" = "--host-libcxx" ] && pkgs="$pkgs libc++-22-dev libc++abi-22-dev"
$sudo env DEBIAN_FRONTEND=noninteractive apt-get install -y -o Acquire::Retries=3 --no-install-recommends $pkgs
/usr/lib/llvm-22/bin/clang --version | head -1
