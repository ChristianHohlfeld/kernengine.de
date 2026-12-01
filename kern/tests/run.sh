#!/usr/bin/env bash
# Builds and runs the Kern unit tests natively (host compiler, sanitizers on).
#   kern/tests/run.sh            (CXX / CC override the compilers, default c++ / cc)
#
# Box3D is compiled without sanitizers (third-party C code, scalar path as in
# WebAssembly); all Kern C++ is built with ASan and UBSan. Everything is compiled
# in every run - nothing is kept from one run to the next (kern/tools/run_dir.sh).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(dirname "$here")"
. "$root/tools/run_dir.sh"   # (no cache: the folder of this run, or KERN_TEST_OUT - compiled anew either way)
out="${KERN_TEST_OUT:-$KERN_RUN_DIR/kern-tests}"
mkdir -p "$out/box3d"
cc="${CC:-cc}"
objects=()
pids=()
for c in "$root"/third_party/box3d/src/*.c; do
  o="$out/box3d/$(basename "$c" .c).o"
  objects+=("$o")
  "$cc" -std=c17 -O2 -g -DBOX3D_DISABLE_SIMD -ffp-contract=off -w -I"$root/third_party/box3d/include" -I"$root/third_party/box3d/src" -c "$c" -o "$o" &
  pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done
# The deterministic libm (kern/core/dmath.h).
mkdir -p "$out/musl_math"
for c in "$root"/third_party/musl_math/src/*.c "$root"/src/math/*.c; do
  o="$out/musl_math/$(basename "$c" .c).o"
  objects+=("$o")
  "$cc" -std=c17 -O2 -g -ffp-contract=off -fno-math-errno -w -c "$c" -o "$o"
done
sources=()
while IFS= read -r f; do sources+=("$f"); done < <(find "$root/src" -name '*.cpp' | sort)
sources+=("$here/gl_stub.cpp" "$here/test_diagnostics.cpp" "$here/test_main.cpp")
# One object per source, compiled in parallel (all cores).
cxx="${CXX:-c++}"
. "$root/third_party/musl_math/flags.sh"   # (kern_math_flags: the engine's mathematics, never computed by the compiler)
read -r -a mathflags <<< "$(kern_math_flags "$cxx")"
flags=(-std=c++20 -O1 -g -ffp-contract=off "${mathflags[@]}" -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=undefined
       -Wall -Wextra -Wno-unused-parameter -Werror -I"$root/include" -I"$root/third_party/box3d/include" -I"$here")
"$cxx" "${flags[@]}" "$here/motor_test.cpp" "$out"/musl_math/*.o -lm -o "$out/motor_test"
"$out/motor_test"
mkdir -p "$out/obj"
export cxx
printf '%s\n' "${sources[@]}" | xargs -P "${KERN_JOBS:-$(nproc)}" -I{} bash -c 'src="$1"; shift; o="'"$out"'/obj/$(echo "$src" | sed "s|/|_|g").o"; "$cxx" "$@" -c "$src" -o "$o"' _ {} "${flags[@]}"
cpp_objects=()
for f in "${sources[@]}"; do cpp_objects+=("$out/obj/$(echo "$f" | sed "s|/|_|g").o"); done
"$cxx" -fsanitize=address,undefined "${cpp_objects[@]}" "${objects[@]}" -lm -o "$out/kern_tests"
# A small, independent real-Box3D test of the passive electrical integrator.
# Run it before the larger motion regressions; no renderer or hardware fixture.
motor_engine=()
for f in "${cpp_objects[@]}"; do case "$f" in *test_main.cpp.o) ;; *) motor_engine+=("$f") ;; esac; done
"$cxx" "${flags[@]}" "$here/motor_solver_test.cpp" "${motor_engine[@]}" "${objects[@]}" -lm -o "$out/motor_solver_test"
"$out/motor_solver_test"
# Keep native traps fatal and make their stack traces visible under ASan.
export ASAN_OPTIONS="${ASAN_OPTIONS:+$ASAN_OPTIONS:}handle_sigill=1"
fingerprint_status=0
if [ -n "${KERN_FINGERPRINT_OUT:-}" ]; then
  (cd "$here" && "$out/kern_tests" --robot-fingerprint) > "$KERN_FINGERPRINT_OUT" || fingerprint_status=$?
  if [ "$fingerprint_status" -eq 0 ]; then
    (cd "$here" && "$out/kern_tests" --robot-fingerprint) > "$KERN_FINGERPRINT_OUT.repeat" || fingerprint_status=$?
    if [ "$fingerprint_status" -eq 0 ]; then
      cmp "$KERN_FINGERPRINT_OUT" "$KERN_FINGERPRINT_OUT.repeat" || fingerprint_status=$?
    fi
  fi
  if [ "$fingerprint_status" -ne 0 ]; then
    echo "Robot fingerprint failed (status $fingerprint_status); running remaining tests for independent diagnostics" >&2
  fi
fi
(cd "$here" && "$out/kern_tests" "$@")
# Blueprints compiled as C++ must behave exactly like the interpreter.
if [ $# -eq 0 ]; then
  core=()
  for f in "${cpp_objects[@]}"; do case "$f" in *_src_logic_*|*_src_core_*) core+=("$f") ;; esac; done
  # A Blueprint's C++ text (docs/blueprint_cpp.md), compiled as it is, computes what the
  # interpreter computes: every call of every case, value for value - and the tier cases
  # (logic_cases.h) play their scenarios as classes.
  nat="$out/native_gen"
  rm -rf "$nat" && mkdir -p "$nat"
  "$out/kern_tests" --emit-native "$nat"
  # (linked with the whole engine: a class calls the functions of the engine's nodes itself - the case
  # "Engine" has every one of them, and is played once more on the engine itself, against the interpreter
  # that calls them through the host's door)
  engine=()
  for f in "${cpp_objects[@]}"; do case "$f" in *test_main.cpp.o) ;; *) engine+=("$f") ;; esac; done
  "$cxx" "${flags[@]}" -I"$nat" "$nat/blueprint_native_main.cpp" "${engine[@]}" "${objects[@]}" -lm -o "$out/blueprint_native_test"
  "$out/blueprint_native_test" "$nat/blueprint_native_expected.txt" "$nat/blueprint_native_on_engine.txt"
  # The Blueprints of a game as classes: the levels of game_cases.h, written as level files; their
  # Blueprints as C++ by the tool a game's build uses (tools/blueprint_cpp), compiled and linked
  # with the engine. Every scenario, played in the interpreter and as those classes, is the same.
  gam="$out/game_native_gen"
  rm -rf "$gam" && mkdir -p "$gam"
  "$out/kern_tests" --emit-game-native "$gam"
  shapes="$out/obj/$(echo "$root/src/game/logic_node_shapes.cpp" | sed "s|/|_|g").o"
  rules="$out/obj/$(echo "$root/src/game/world_export.cpp" | sed "s|/|_|g").o"
  "$cxx" "${flags[@]}" -w "$root/../tools/blueprint_cpp.cpp" "$shapes" "$rules" "${core[@]}" "$out"/musl_math/*.o -lm -o "$out/blueprint_cpp"
  for level in "$gam"/*.klevel; do "$out/blueprint_cpp" "$level" "${level%.klevel}_blueprints.cpp"; done
  "$cxx" "${flags[@]}" "$here/game_native_test.cpp" "$gam"/*_blueprints.cpp "${engine[@]}" "${objects[@]}" -lm -o "$out/game_native_test"
  "$out/game_native_test" "$gam"
fi

# A failed fingerprint remains a failed job, even if every other test passed.
exit "$fingerprint_status"
