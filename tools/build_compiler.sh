#!/usr/bin/env bash
# Kern Studio's compiler of a project's Blueprint classes, as a folder beside the editor's page (kern/docs/studio.md,
# "Klassen"): a Blueprint the editor has no class of - changed, or new - is compiled there, in the browser, from the C++
# the build writes for it, and loaded into the editor (kern/web/studio/compile_worker.mjs, KernModule.loadClasses).
#
#   tools/build_compiler.sh [out-dir]     (default: generated/compiler)
#
#   compile_worker.mjs    the Web Worker that compiles (kern/web/studio/compile_worker.mjs)
#   llvm/                 clang and wasm-ld as WebAssembly: the npm package @yowasp/clang, this version exactly
#                         (YoWASP, ISC; LLVM, Apache-2.0 WITH LLVM-exception) - its gen/ folder as published
#   compile_steps.mjs     the compiler's arguments, said once (the worker's and tools/compile_pch.mjs's)
#   compile_kit.tar.gz    the headers and flags the editor's own classes are compiled with (tools/compile_kit.sh)
#   prelude.pch.gz        the headers every class's text begins with, precompiled by this compiler (tools/compile_pch.mjs)
#   classes.wasm          what writes the classes' text, in the worker: tools/blueprint_cpp's sources with
#                         tools/blueprint_classes_wasm.cpp for its main (game::blueprint_classes, off the editor's thread)
#
# Toolchain: npm (the package), node 22 (the precompiled header: the compiler itself runs), wasi-sdk 25 (WASI_SDK: the kit's C and C++ library headers).
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${1:-$root/generated/compiler}"
# (the one version of the compiler: its C++ and its libc++ ABI - std::__2, as wasi-sdk 25's - are what the classes are
# compiled against; another is chosen here, and checked by kern/games/spawncity/tests/studio_compile.mjs)
version="22.0.0-git20695-13"
. "$root/kern/tools/run_dir.sh"   # (no cache: the folder of this run only)
npm_dir="$KERN_RUN_DIR/yowasp-clang"
rm -rf "$npm_dir" && mkdir -p "$npm_dir"
npm install --prefix "$npm_dir" --no-save --no-audit --no-fund --ignore-scripts "@yowasp/clang@$version" >/dev/null
gen="$npm_dir/node_modules/@yowasp/clang/gen"
[ -s "$gen/bundle.js" ] || { echo "build_compiler.sh: @yowasp/clang@$version has no gen/bundle.js" >&2; exit 1; }
rm -rf "$out" && mkdir -p "$out/llvm"
cp "$gen"/bundle.js "$gen"/*.wasm "$gen"/*-resources.tar "$out/llvm/"
cp "$root/kern/web/studio/compile_worker.mjs" "$root/kern/web/studio/compile_steps.mjs" "$out/"
"$root/tools/compile_kit.sh" "$out/compile_kit.tar.gz" >/dev/null
# (the headers of every class's text, read once by this compiler with this kit: tools/compile_pch.mjs - it checks on the
# classes of a level, written as the page's are, that the object is the same with it)
"$root/tools/blueprint_cpp.sh" --loadable --jobs "$root/kern/tests/native_build/levels/eins.klevel" "$KERN_RUN_DIR/pch-probe.cpp" >/dev/null
node "$root/tools/compile_pch.mjs" "$out/llvm" "$out/compile_kit.tar.gz" "$KERN_RUN_DIR/pch-probe.cpp" "$out/prelude.pch.gz"
# (the writer of the classes: as the host tool is built, for WebAssembly - wasi-sdk, kern/build.sh's features)
WASI_SDK="${WASI_SDK:-/opt/wasi-sdk}"
. "$root/kern/third_party/musl_math/flags.sh"
read -r -a mathflags <<< "$(kern_math_flags "$WASI_SDK/bin/clang")"
wasm=(--target=wasm32-wasip1 --sysroot="$WASI_SDK/share/wasi-sysroot" -O2 -mcpu=mvp -msign-ext -mbulk-memory -mnontrapping-fptoint -mmutable-globals
      -ffp-contract=off "${mathflags[@]}" -w)
obj="$KERN_RUN_DIR/classes-writer"
mkdir -p "$obj"
objects=()
while IFS= read -r f; do
  [ "$(basename "$f")" = blueprint_cpp.cpp ] && f="$root/tools/blueprint_classes_wasm.cpp"
  objects+=("$obj/$(basename "$f").o")
  "$WASI_SDK/bin/clang++" "${wasm[@]}" -std=c++20 -fno-exceptions -fno-rtti -I"$root/kern/include" -I"$root/kern/third_party/box3d/include" -c "$f" -o "${objects[-1]}" &
  [ "$(jobs -r | wc -l)" -lt "${KERN_JOBS:-$(nproc)}" ] || wait -n
done < <("$root/tools/blueprint_cpp.sh" --sources)
for f in "$root"/kern/third_party/musl_math/src/*.c "$root"/kern/src/math/*.c; do
  objects+=("$obj/$(basename "$f").o")
  "$WASI_SDK/bin/clang" "${wasm[@]}" -std=c17 -fno-math-errno -c "$f" -o "${objects[-1]}" &
  [ "$(jobs -r | wc -l)" -lt "${KERN_JOBS:-$(nproc)}" ] || wait -n
done
wait
# (the engine's stack and memory, as kern/build.sh links it: its tables of the engine's functions are built on the stack)
"$WASI_SDK/bin/clang++" "${wasm[@]}" -mexec-model=reactor "${objects[@]}" -o "$out/classes.wasm" \
  -Wl,--gc-sections -Wl,--strip-debug -Wl,-z,stack-size=1048576 -Wl,--initial-memory=33554432 -Wl,--max-memory=2147483648
echo "build_compiler.sh: $out ($(du -sh "$out" | cut -f1): @yowasp/clang $version, compile_kit.tar.gz $(wc -c < "$out/compile_kit.tar.gz") bytes, classes.wasm $(wc -c < "$out/classes.wasm") bytes)"
