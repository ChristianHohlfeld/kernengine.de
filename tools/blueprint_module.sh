#!/usr/bin/env bash
# The Blueprints of a project as a module of classes (wasm-ld -shared, -fPIC): loaded into a running Kern module built
# with --classes-loadable (Kern Studio) by KernModule.loadClasses (kern/web/kern.mjs), each class registers under the key
# of its graph (logic::register_native_blueprint) - a Blueprint with that key then runs as it, not in the interpreter.
# The same C++ as kern/build.sh --classes-of compiles into a module (kern/tools/project_sources.sh --classes-only), with
# the same flags; only -fPIC and the link (-shared, nothing of the C library: the module's own is called) differ.
#
#   tools/blueprint_module.sh <game.kproject> <out.wasm>
#   tools/blueprint_module.sh --flags     the compiler's flags (one a line, without the sysroot and the include folders):
#                                         what Kern Studio compiles a changed Blueprint with (tools/compile_kit.sh)
#   tools/blueprint_module.sh --link      the linker's (clang++'s, one a line, without the objects and -o): the same
#
# Toolchain: wasi-sdk 25 (WASI_SDK, as kern/build.sh).
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
here="$root/kern"
# (kern/build.sh's features and flags - a class must lay out what it shares with the module as the module does; the
# mathematics is the engine's, never the compiler's - kern/third_party/musl_math/flags.sh, as for clang)
. "$here/third_party/musl_math/flags.sh"
mode="${KERN_BUILD:-release}"
if [ "$mode" = debug ]; then opt=(-O1 -g); else opt=(-O3 -DNDEBUG); fi
read -r -a mathflags <<< "$(kern_math_flags clang)"
common=(--target=wasm32-wasip1 -std=c++20 "${opt[@]}" -fPIC -mcpu=mvp -msign-ext -mbulk-memory -mnontrapping-fptoint -mmutable-globals
        -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -ffp-contract=off "${mathflags[@]}" -w)
# (-shared: memory, table and stack are the program's; what the classes call stays an import the loader finds there - in
# the program or in a module loaded before. --export-all: what the module defines it calls itself (wasm's hidden: never
# an import of its own) and gives every module after it - the functions of its classes, kept (BlueprintClassesOf::loadable),
# for one that has them declared. What is one for the program is the program's, KERN_SHARED, never defined in a module)
link=(--target=wasm32-wasip1 -nostdlib -shared -fPIC -Wl,--allow-undefined -Wl,--no-entry -Wl,--export-all)
if [ "${1:-}" = --flags ]; then printf '%s\n' "${common[@]}"; exit 0; fi
if [ "${1:-}" = --link ]; then printf '%s\n' "${link[@]}"; exit 0; fi
project="${1:?usage: tools/blueprint_module.sh <game.kproject> <out.wasm>}"
out="${2:?usage: tools/blueprint_module.sh <game.kproject> <out.wasm>}"
WASI_SDK="${WASI_SDK:-/opt/wasi-sdk}"
CXX="$WASI_SDK/bin/clang++"
[ -x "$CXX" ] || { echo "wasi-sdk clang++ not found at $CXX (set WASI_SDK)" >&2; exit 1; }
. "$here/tools/run_dir.sh"   # (no cache: the folder of this run only)
gen="$KERN_RUN_DIR/blueprint-module-$(echo "$(cd "$(dirname "$project")" && pwd)/$(basename "$project")" | sha256sum | cut -c1-12)"
sources=()
while IFS= read -r f; do sources+=("$f"); done < <("$here/tools/project_sources.sh" "$project" "$gen" --classes-loadable)
[ "${#sources[@]}" -gt 0 ] || { echo "blueprint_module.sh: $project has no Blueprint classes to write" >&2; exit 1; }
flags=("${common[@]}" --sysroot="$WASI_SDK/share/wasi-sysroot" -I"$here/include" -I"$here/third_party/box3d/include")
objects=()
for s in "${sources[@]}"; do
  o="$gen/$(basename "$s" .cpp).o"
  "$CXX" "${flags[@]}" -c "$s" -o "$o"
  objects+=("$o")
done
mkdir -p "$(dirname "$out")"
"$CXX" "${link[@]}" "${objects[@]}" -o "$out" 2>&1 | grep -v "creating shared libraries, with -shared, is not yet stable" || true
[ -s "$out" ] || { echo "blueprint_module.sh: no $out" >&2; exit 1; }
echo "blueprint_module.sh: $out ($(wc -c < "$out") bytes, ${#sources[@]} source(s))"
