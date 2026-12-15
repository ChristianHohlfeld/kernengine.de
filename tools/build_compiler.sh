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
#   compile_kit.tar.gz    the headers and flags the editor's own classes are compiled with (tools/compile_kit.sh)
#
# Toolchain: npm (the package), wasi-sdk 25 (WASI_SDK: the kit's C and C++ library headers).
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
cp "$root/kern/web/studio/compile_worker.mjs" "$out/"
"$root/tools/compile_kit.sh" "$out/compile_kit.tar.gz" >/dev/null
echo "build_compiler.sh: $out ($(du -sh "$out" | cut -f1): @yowasp/clang $version, compile_kit.tar.gz $(wc -c < "$out/compile_kit.tar.gz") bytes)"
