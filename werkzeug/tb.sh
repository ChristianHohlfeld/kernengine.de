#!/usr/bin/env bash
# local incremental test build (sanitizer build like kern/tests/run.sh, clang)
set -euo pipefail
R=/home/claude/kernengine.de/kern; OLD=/home/claude/christianhohlfeld/kernengine.de/kern; out=/home/claude/build/t
. "$R/third_party/musl_math/flags.sh"; read -r -a mf <<< "$(kern_math_flags clang++)"
flags=(-std=c++20 -O2 -ffp-contract=off "${mf[@]}" -fno-exceptions -fno-rtti -Wall -Wextra -Wno-unused-parameter -Wno-unused-const-variable -Werror -I"$R/include" -I"$R/third_party/box3d/include" -I"$R/tests")
objs=(); todo=()
while IFS= read -r f; do
  o="$out/obj/$(echo "$OLD${f#$R}" | sed 's|/|_|g').o"; objs+=("$o")
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ -n "${FORCE:-}" ]; then todo+=("$f|$o"); fi
done < <( (find "$R/src" -name '*.cpp'; echo "$R/tests/gl_stub.cpp"; echo "$R/tests/test_main.cpp") | sort)
if [ ${#todo[@]} -gt 0 ]; then printf '%s\n' "${todo[@]}" | xargs -P 2 -I{} bash -c 'p="$1"; shift; clang++ "$@" -c "${p%%|*}" -o "${p##*|}"' _ {} "${flags[@]}"; fi
bobjs=()
for c in "$R"/third_party/box3d/src/*.c; do o="$out/box3d/$(basename "$c" .c).o"; bobjs+=("$o"); if [ "$c" -nt "$o" ]; then clang -std=c17 -O2 -g -DBOX3D_DISABLE_SIMD -ffp-contract=off -w -I"$R/third_party/box3d/include" -I"$R/third_party/box3d/src" -c "$c" -o "$o"; fi; done
clang++ "${objs[@]}" "${bobjs[@]}" "$out"/musl_math/*.o -lm -o "$out/kern_tests"
echo built ${#todo[@]}
