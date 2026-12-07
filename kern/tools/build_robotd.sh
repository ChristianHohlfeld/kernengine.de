#!/usr/bin/env bash
# Builds kern_robotd (tools/kern_robotd.cpp, docs/roboter.md): the duck's daemon - its servo bus, Kern
# Studio and the WebSocket the Studio's "Roboter" panel speaks to, and the control loop that walks the
# duck on Kern's network. Native, for the board it runs on (on the Radxa itself, or with an aarch64
# cross compiler as CXX / CC).
#   kern/tools/build_robotd.sh [out]      (default build-robotd/kern_robotd)
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${1:-build-robotd/kern_robotd}"
mkdir -p "$(dirname "$out")"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
# The engine's mathematics (kern/core/dmath.h): the network computes as in the Lehrer and the Studio.
objects=()
for c in "$root"/third_party/musl_math/src/*.c "$root"/src/math/*.c; do
  o="$tmp/$(basename "$c" .c).o"
  "${CC:-cc}" -std=c17 -O2 -ffp-contract=off -fno-math-errno -w -c "$c" -o "$o"
  objects+=("$o")
done
cxx="${CXX:-c++}"
. "$root/third_party/musl_math/flags.sh"
read -r -a mathflags <<< "$(kern_math_flags "$cxx")"
# (walker_policy.cpp: only its ONNX reader and the network are used - the rest of the game is not linked)
"$cxx" -std=c++20 -O2 -ffp-contract=off "${mathflags[@]}" -fno-exceptions -fno-rtti -Wall -Wextra -Wno-unused-parameter -Werror \
  -ffunction-sections -fdata-sections -Wl,--gc-sections ${KERN_ROBOTD_FLAGS:-} -I"$root/include" \
  "$root/tools/kern_robotd.cpp" "$root"/src/robot/*.cpp "$root/src/core/json.cpp" "$root/src/core/base.cpp" "$root/src/game/walker_policy.cpp" \
  "${objects[@]}" -lm -o "$out" 2>&1 | grep -v "note: disable pass" || true
test -x "$out"
echo "$out"
