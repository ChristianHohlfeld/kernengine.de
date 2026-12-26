#!/usr/bin/env bash
# Builds kern_robotd (tools/kern_robotd.cpp, docs/roboter.md): the duck's daemon - its servo bus, Kern
# Studio over http and https, the WebSocket the Studio's "Roboter" panel speaks to, and Kern's own
# controller (the game's walker, headless, fed the real sensors) that walks the duck. Native, for the
# board it runs on: on the Radxa itself, or with an aarch64 cross compiler as CXX / CC (the CI's job
# "robotd-arm64" builds it that way).
#   kern/tools/build_robotd.sh [out]      (default build-robotd/kern_robotd; objects kept beside it)
# Needs OpenSSL's headers and libraries (libssl-dev) for the https port.
set -euo pipefail
export LC_ALL=C
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${1:-build-robotd/kern_robotd}"
obj="$(dirname "$out")/robotd-obj"
mkdir -p "$obj/box3d" "$obj/math" "$obj/cpp"
cc="${CC:-cc}" cxx="${CXX:-c++}"
jobs="${KERN_JOBS:-$(nproc 2>/dev/null || echo 2)}"
. "$root/third_party/musl_math/flags.sh"
read -r -a mathflags <<< "$(kern_math_flags "$cxx")"
opt=(-O2 -DNDEBUG -ffp-contract=off "${mathflags[@]}")
flags=(-std=c++20 "${opt[@]}" -fno-exceptions -fno-rtti -I"$root/include" -I"$root/third_party/box3d/include" -I"$root/tests")
# (the daemon's own sources with every warning an error; the engine as kern_lehrer builds it)
own=(-Wall -Wextra -Wno-unused-parameter -Werror)
pids=()
run() { "$@" & pids+=($!); if [ "${#pids[@]}" -ge "$jobs" ]; then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi; }
finish() { local p; for p in ${pids[@]+"${pids[@]}"}; do wait "$p"; done; pids=(); }
stale() { [ ! -f "$1" ] || [ "$2" -nt "$1" ] || [ -n "$(find "$root/include" "$root/src" -newer "$1" \( -name '*.h' -o -name '*.inc' \) -print -quit)" ]; }
objects=()
for c in "$root"/third_party/box3d/src/*.c; do
  o="$obj/box3d/$(basename "$c" .c).o"; objects+=("$o")
  if stale "$o" "$c"; then run "$cc" -std=c17 -O2 -DBOX3D_DISABLE_SIMD -ffp-contract=off -w -I"$root/third_party/box3d/include" -I"$root/third_party/box3d/src" -c "$c" -o "$o"; fi
done
for c in "$root"/third_party/musl_math/src/*.c "$root"/src/math/*.c; do
  o="$obj/math/$(basename "$c" .c).o"; objects+=("$o")
  if stale "$o" "$c"; then run "$cc" -std=c17 -O2 -ffp-contract=off -fno-math-errno -w -c "$c" -o "$o"; fi
done
# the two networks the daemon carries itself (tools/kern_robotd_networks.S: the repository's files, byte for byte)
nets="$root/tools/kern_robotd_networks.S"
o="$obj/networks.o"; objects+=("$o")
fresh=1
[ -f "$o" ] && [ ! "$nets" -nt "$o" ] || fresh=0
while IFS= read -r n; do [ ! "$root/$n" -nt "$o" ] || fresh=0; done < <(sed -n 's/^ *\.incbin "\(.*\)"$/\1/p' "$nets")
if [ "$fresh" = 0 ]; then run "$cc" -I"$root" -c "$nets" -o "$o"; fi
# the engine without its editor and its app shell (as kern_lehrer), the GL stub of a headless build
sources=()
while IFS= read -r f; do sources+=("$f"); done < <(find "$root/src" -name '*.cpp' -not -path "*/studio/*" -not -path "*/app/*" | sort)
sources+=("$root/tests/gl_stub.cpp" "$root/tools/kern_robotd.cpp")
for f in "${sources[@]}"; do
  rel="${f#"$root"/}"
  o="$obj/cpp/$(echo "$rel" | tr '/' '_').o"; objects+=("$o")
  extra=()
  case "$f" in */tools/kern_robotd.cpp|*/src/robot/*) extra=("${own[@]}") ;; esac
  if stale "$o" "$f" || { [[ "$f" == */tools/kern_robotd.cpp ]] && [[ "$root/tools/motion_interlock.h" -nt "$o" ]]; }; then run "$cxx" "${flags[@]}" ${extra[@]+"${extra[@]}"} -c "$f" -o "$o"; fi
done
# (which build it is: always compiled, never an object from before)
read -r build_sha build_version build_date <<< "$("$root/tools/build_version.sh")"
o="$obj/build.o"; objects+=("$o")
run "$cxx" "${flags[@]}" "${own[@]}" -DKERN_BUILD_SHA="\"${build_sha#-}\"" -DKERN_BUILD_DATE="\"${build_date#-}\"" -DKERN_BUILD_VERSION="$build_version" -c "$root/tools/robotd_build.cpp" -o "$o"
finish
"$cxx" "${opt[@]}" "${objects[@]}" -lssl -lcrypto -lm -lpthread -o "$out" 2>&1 | grep -v "note: disable pass" || true
test -x "$out"
echo "$out"
