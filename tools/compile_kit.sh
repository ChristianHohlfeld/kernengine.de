#!/usr/bin/env bash
# What Kern Studio compiles a changed Blueprint's classes with, in the browser (kern/web/studio/compile_worker.mjs):
# the engine's headers, Box3D's, the C and C++ library headers of the wasi-sdk the editor itself is built with (the
# classes lay out what they share with it as it does), and the compiler's and linker's flags of tools/blueprint_module.sh
# (flags.txt, link.txt) - one tar,
# gzipped. The compiler is LLVM's own, as WebAssembly (@yowasp/clang, beside it: tools/build_studio.sh).
#
#   tools/compile_kit.sh <out.tar.gz>
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${1:?usage: tools/compile_kit.sh <out.tar.gz>}"
WASI_SDK="${WASI_SDK:-/opt/wasi-sdk}"
sysroot="$WASI_SDK/share/wasi-sysroot"
[ -d "$sysroot/include/wasm32-wasip1" ] || { echo "compile_kit.sh: no wasi-sdk sysroot at $sysroot (set WASI_SDK)" >&2; exit 1; }
. "$root/kern/tools/run_dir.sh"
kit="$KERN_RUN_DIR/compile-kit"
rm -rf "$kit" && mkdir -p "$kit/sysroot/include" "$kit/kern" "$kit/box3d"
cp -r "$sysroot/include/wasm32-wasip1" "$kit/sysroot/include/"
cp -r "$root/kern/include" "$kit/kern/include"
cp -r "$root/kern/third_party/box3d/include" "$kit/box3d/include"
"$root/tools/blueprint_module.sh" --flags > "$kit/flags.txt"
"$root/tools/blueprint_module.sh" --link > "$kit/link.txt"
mkdir -p "$(dirname "$out")"
# (sorted, without owners or times: the same headers give the same kit)
(cd "$kit" && find . -type f | LC_ALL=C sort | tar --owner=0 --group=0 --numeric-owner --mtime=@0 -cf - -T -) | gzip -n -9 > "$out"
echo "compile_kit.sh: $out ($(wc -c < "$out") bytes)"
