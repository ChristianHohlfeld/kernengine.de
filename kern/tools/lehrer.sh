#!/usr/bin/env bash
# Builds kern_lehrer, the headless Lehrer (native, optimised, all cores; Linux and macOS, x86 and ARM):
#   kern/tools/lehrer.sh [out-dir]      -> <out-dir>/kern_lehrer (default kern/build)
# Then e.g.: kern/build/kern_lehrer --task jump --iterations 600 --out jump.onnx
#
# Bit-identical with the browser and the Studio (docs/lehrer.md, determinism): Box3D's scalar path,
# no FMA contraction anywhere (-ffp-contract=off), the deterministic libm (third_party/musl_math).
# The CPU-specific flags (KERN_NATIVE=1, the default) only let the compiler pick instructions; they
# never change a result.
set -euo pipefail
# The C locale: a list of files (a glob, find | sort) comes in the same order on every machine. In a
# German locale the order is another (de_DE sorts "__cos.c" among the c's, C before "a"), and with
# it the learner's hash in the trainer's id (on mag, German: 4c06865a... against the CI's 01938ea3...;
# the learner's files in de_DE's order give exactly mag's id).
export LC_ALL=C
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(dirname "$here")"
out="${1:-$root/build}"
mkdir -p "$out/obj/box3d" "$out/obj/musl_math" "$out/obj/cpp"
cc="${CC:-cc}" cxx="${CXX:-c++}"
jobs="${KERN_JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu)}"
hip="${KERN_LEHRER_HIP:-0}"
# KERN_WALKER_SCALE=1|4|16 builds the Micro Duck at another scale (include/kern/game/walker.h): the
# same robot in other units, to prove that the scale changes nothing (CI job "skala").
scale="${KERN_WALKER_SCALE:-4}"
mode="$hip"
if [ "$scale" != 4 ]; then mode="$hip scale=$scale"; fi
# CPU and HIP objects, and objects of different scales, must never share a build cache.
modefile="$out/.lehrer-mode"
if [ -f "$modefile" ] && [ "$(cat "$modefile")" != "$mode" ]; then
  echo "Use a separate output directory for CPU and HIP builds and for each KERN_WALKER_SCALE" >&2; exit 2
fi
printf '%s\n' "$mode" > "$modefile"
if [ "$hip" = 1 ]; then
  hipcc="${HIPCC:-hipcc}"
  if ! command -v "$hipcc" >/dev/null; then
    echo "HIP build: the compiler '$hipcc' was not found. Put ROCm's bin directory on PATH or set HIPCC=/path/to/hipcc" >&2; exit 2
  fi
fi
. "$root/third_party/musl_math/flags.sh"   # (kern_math_flags: the engine's mathematics, never computed by the compiler)
read -r -a mathflags <<< "$(kern_math_flags "$cxx")"
# Counted into the trainer's id (the learner's part, below). Raise it with every change to a flag in
# this file that changes what kern_lehrer computes; a message or a comment is no such change.
trainer_flags=2
# Box3D keeps its worlds in a table of B3_MAX_WORLDS (128 by default); the trainer gives every duck a
# world of its own, and mag runs thousands (workers x 64). Beyond the table a duck had no world.
worlds=8192
opt=(-O3 -DNDEBUG -ffp-contract=off "${mathflags[@]}" -DB3_MAX_WORLDS=$worlds)
if [ "${KERN_NATIVE:-1}" = 1 ]; then
  for f in -march=native -mcpu=native; do
    if echo 'int main(){return 0;}' | "$cxx" -x c++ "$f" -o /dev/null - 2>/dev/null; then opt+=("$f"); break; fi
  done
fi

# Objects built with other flags are not reused: a changed flag builds everything again.
flagfile="$out/.lehrer-flags"
if [ ! -f "$flagfile" ] || [ "$(cat "$flagfile")" != "${opt[*]}" ]; then rm -rf "$out/obj"; fi
mkdir -p "$out/obj/box3d" "$out/obj/musl_math" "$out/obj/cpp"
printf '%s\n' "${opt[*]}" > "$flagfile"

# A small job pool (portable to macOS' bash 3.2 and BSD tools): at most $jobs compilers at once,
# and any failing one fails the build.
pids=()
run() {
  "$@" &
  pids+=($!)
  if [ "${#pids[@]}" -ge "$jobs" ]; then
    wait "${pids[0]}"
    pids=("${pids[@]:1}")
  fi
}
finish() {
  local p
  for p in ${pids[@]+"${pids[@]}"}; do wait "$p"; done
  pids=()
}
# Is the object $1 older than its source $2 or the header $3?
stale() { [ ! -f "$1" ] || [ "$2" -nt "$1" ] || [ "$3" -nt "$1" ]; }

box_header="$({ ls -t "$root"/third_party/box3d/src/*.h "$root"/third_party/box3d/include/box3d/*.h || true; } | head -1)"
for c in "$root"/third_party/box3d/src/*.c; do
  o="$out/obj/box3d/$(basename "$c" .c).o"
  if stale "$o" "$c" "$box_header"; then
    run "$cc" -std=c17 "${opt[@]}" -DBOX3D_DISABLE_SIMD -w -I"$root/third_party/box3d/include" -I"$root/third_party/box3d/src" -c "$c" -o "$o"
  fi
done
musl_header="$({ ls -t "$root"/third_party/musl_math/src/*.h || true; } | head -1)"
for c in "$root"/third_party/musl_math/src/*.c "$root"/src/math/*.c; do
  o="$out/obj/musl_math/$(basename "$c" .c).o"
  if stale "$o" "$c" "$musl_header"; then run "$cc" -std=c17 "${opt[@]}" -fno-math-errno -w -c "$c" -o "$o"; fi
done
sources=()
while IFS= read -r f; do sources+=("$f"); done < <(find "$root/src" -name '*.cpp' -not -path "*/studio/*" -not -path "*/app/*" | sort)
sources+=("$root/tests/gl_stub.cpp" "$here/kern_lehrer.cpp" "$here/lehrer_train.cpp")
flags=(-std=c++20 "${opt[@]}" -fno-exceptions -fno-rtti -I"$root/include" -I"$root/third_party/box3d/include" -I"$root/tests")
if [ "$hip" = 1 ]; then flags+=(-DKERN_LEHRER_HIP); fi
if [ "$scale" != 4 ]; then flags+=(-DKERN_WALKER_SCALE="$scale"); fi
newest_header="$({ ls -t $(find "$root/include" "$root/src" "$here" -name '*.h' -o -name '*.inc') || true; } | head -1)"
# The learner's part of the trainer's id (kern_lehrer --kennung, docs/lehrer-mag.md): Git's hash over
# the learner's sources - PPO, the network, its export, the recipes, the jump's imitation, the distillation from teachers, the GPU's
# kernels, the training run, the mathematics they compute with - and the line trainer_flags=. Not
# run but compared: a GPU need not compute the same bits as a CPU. (The robot, the tasks and their
# rewards and randomisation are the probe's part: run, on the CPU.)
learner_files=("$root"/src/lehrer/{ppo,nn,backend,onnx_export,recipe,vorbild,distill}.cpp
  "$root"/include/kern/lehrer/{ppo,nn,backend,onnx_export,recipe,vorbild,distill,checkpoint,hip_dense}.h
  "$here"/lehrer_hip.hip "$here"/lehrer_train.cpp "$here"/lehrer_train.h "$root"/include/kern/core/dmath.h
  "$root"/third_party/musl_math/flags.sh "$root"/third_party/musl_math/src/*.[ch] "$root"/src/math/*.c)
learner="$({ for f in "${learner_files[@]}"; do printf '%s\n' "${f#"$root"/}"; cat "$f"; done; printf 'trainer_flags=%s\n' "$trainer_flags"; } | git hash-object --stdin)"
objects=()
for f in "${sources[@]}"; do
  rel="${f#"$root"/}"
  o="$out/obj/cpp/$(echo "$rel" | tr '/' '_').o"
  objects+=("$o")
  if stale "$o" "$f" "$newest_header"; then run "$cxx" "${flags[@]}" -c "$f" -o "$o"; fi
done
# (built every time: it carries the learner's hash of this checkout)
objects+=("$out/obj/cpp/kern_tools_lehrer_kennung.cpp.o")
run "$cxx" "${flags[@]}" -DKERN_LERNER_QUELLE="\"$learner\"" -c "$here/lehrer_kennung.cpp" -o "$out/obj/cpp/kern_tools_lehrer_kennung.cpp.o"
finish
if [ "$hip" = 1 ]; then
  "$hipcc" -x hip -std=c++20 -O3 -ffp-contract=off -fno-fast-math --offload-arch="${KERN_HIP_ARCH:-gfx906}" -DKERN_LEHRER_HIP -I"$root/include" -c "$here/lehrer_hip.hip" -o "$out/obj/lehrer_hip.o"
  "$hipcc" --offload-arch="${KERN_HIP_ARCH:-gfx906}" "${objects[@]}" "$out"/obj/box3d/*.o "$out"/obj/musl_math/*.o "$out/obj/lehrer_hip.o" -lm -lpthread -o "$out/kern_lehrer"
else
  "$cxx" "${opt[@]}" "${objects[@]}" "$out"/obj/box3d/*.o "$out"/obj/musl_math/*.o -lm -lpthread -o "$out/kern_lehrer"
fi
echo "built $out/kern_lehrer"
