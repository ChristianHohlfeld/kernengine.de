#!/usr/bin/env bash
# Builds a Kern WebAssembly module: the engine plus the optional components and
# game sources given.
#
#   kern/build.sh [--app] [--physics] [--game] [--studio] [--lehrer] [--project <game.kproject> [--classes]] [--classes-of <game.kproject>]... <out.wasm> [compiler flags / game sources...]
#
# Components (the core renderer, geometry and JSON are always linked):
#   --app      application runtime (kern/src/app) for games written entirely in
#              C++ against kern::App; the host is kern/web/app.mjs.
#   --physics  Box3D (kern/third_party/box3d, compiled as C17) and the C++ layer
#              kern/src/physics.
#   --game     levels, actors and components, the game runtime and the
#              procedural city (kern/src/game); implies --physics.
#   --studio   Kern Studio, the engine editor (kern/src/studio) and its C ABI;
#              implies --game and --app (Play Project runs the app runtime in the editor).
#   --commercial  leaves out the assets that may not be used commercially: Pollen Robotics'
#              Micro Duck 3D models (CC BY-NC-SA 4.0). Everything else in the module is
#              Apache 2.0 or permissive (kern/LICENSES.md).
#   --project  the game's project with its levels embedded (kern/game/embedded.h, kern/docs/app.md 7.); with
#              --classes the Blueprints of its levels compiled in as C++ classes (kern/tools/project_sources.sh).
#   --classes-of  the Blueprints of a project compiled in as C++ classes, the project itself not embedded: a program that
#              opens it runs each Blueprint as its class while it is as it was written (Kern Studio's example projects).
#   --lehrer   the headless Lehrer (kern/src/lehrer: environments, PPO, ONNX
#              export) and its C ABI for the browser's Web Workers; implies --game.
#   --classes-loadable  Blueprint classes compiled later can be loaded into the running module (KernModule.loadClasses,
#              kern/web/kern.mjs; tools/blueprint_module.sh): the engine is compiled with default visibility and linked
#              with --export-dynamic, and the module exports its stack pointer and the C library's functions - what such
#              classes call is the module's own. --studio implies it (a Blueprint changed in the editor runs compiled).
#
# Toolchain: wasi-sdk (clang + wasm-ld + wasi-libc + libc++). Set WASI_SDK to
# its install directory; the CI workflow downloads release 25 from GitHub.
# The module is a WASI "reactor": the host calls _initialize once, then the
# exported kern_* / game functions. No Emscripten runtime is involved.
#
# Every source compiles to its own object in parallel (KERN_JOBS, default: all
# cores) and ThinLTO links them. Nothing is kept from one run to the next: the
# objects stand in the folder of this run (kern/tools/run_dir.sh, KERN_RUN_DIR),
# keyed by the flags, the source and the headers - so within one run (a CI job
# that builds the Studio and the example games) the engine is compiled once.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
with_app=0 with_physics=0 with_game=0 with_studio=0 with_lehrer=0 commercial=0 loadable=0 project="" classes="" classes_of=()
while [ $# -gt 0 ]; do
  case "$1" in
    --app) with_app=1 ;;
    --physics) with_physics=1 ;;
    --game) with_game=1; with_physics=1 ;;
    --studio) with_studio=1; with_app=1; with_game=1; with_physics=1; loadable=1 ;;   # (Play Project: the app runtime in the editor)
    --classes-loadable) loadable=1 ;;
    --lehrer) with_lehrer=1; with_game=1; with_physics=1 ;;
    --commercial) commercial=1 ;;
    --project) project="${2:?--project needs a project file}"; shift ;;
    --classes) classes=--classes ;;
    --classes-of) classes_of+=("${2:?--classes-of needs a project file}"); shift ;;
    *) break ;;
  esac
  shift
done
out="${1:?usage: kern/build.sh [--app] [--physics] [--game] [--studio] <out.wasm> [game sources...]}"
shift || true
WASI_SDK="${WASI_SDK:-/opt/wasi-sdk}"
CXX="$WASI_SDK/bin/clang++"
CC="$WASI_SDK/bin/clang"
[ -x "$CXX" ] || { echo "wasi-sdk clang++ not found at $CXX (set WASI_SDK)" >&2; exit 1; }

mode="${KERN_BUILD:-release}"
if [ "$mode" = debug ]; then opt=(-O1 -g); lto=(); else opt=(-O3 -flto=thin -DNDEBUG); lto=(-flto=thin); fi
jobs="${KERN_JOBS:-$(nproc)}"
. "$here/tools/run_dir.sh"   # (no cache: the folder of this run only)
cache_root="$KERN_RUN_DIR/kern-obj"

# Conservative feature set: runs on every WebGL2-capable browser (Safari 15+).
features=(-mcpu=mvp -msign-ext -mbulk-memory -mnontrapping-fptoint -mmutable-globals)
target=(--target=wasm32-wasip1 --sysroot="$WASI_SDK/share/wasi-sysroot")

component_dirs=(app physics game studio lehrer)
sources=()
exclude=()
for dir in "${component_dirs[@]}"; do exclude+=(-not -path "$here/src/$dir/*"); done
while IFS= read -r f; do sources+=("$f"); done < <(find "$here/src" -name '*.cpp' "${exclude[@]}" | sort)
add_component() { while IFS= read -r f; do sources+=("$f"); done < <(find "$here/src/$1" -name '*.cpp' | sort); }
[ "$with_app" = 1 ] && add_component app
[ "$with_physics" = 1 ] && add_component physics
[ "$with_game" = 1 ] && add_component game
[ "$with_studio" = 1 ] && add_component studio
[ "$with_lehrer" = 1 ] && add_component lehrer

. "$here/third_party/musl_math/flags.sh"   # (kern_math_flags: the engine's mathematics, never computed by the compiler)
read -r -a mathflags <<< "$(kern_math_flags "$CXX")"
objects=()
if [ "$with_physics" = 1 ]; then
  cflags=("${target[@]}" -std=c17 "${opt[@]}" "${features[@]}" -fvisibility=hidden -ffunction-sections -fdata-sections -DBOX3D_DISABLE_SIMD -ffp-contract=off "${mathflags[@]}"
          -I"$here/third_party/box3d/include" -I"$here/third_party/box3d/src" -w)
  key="$(printf '%s ' "${cflags[@]}" "$({ "$CC" --version || true; } | head -1)" | sha256sum | cut -c1-16)"
  cache="$cache_root/box3d-$key"
  mkdir -p "$cache"
  pids=()
  for c in "$here"/third_party/box3d/src/*.c; do
    o="$cache/$(basename "$c" .c).o"
    objects+=("$o")
    newest_header="$({ ls -t "$here"/third_party/box3d/src/*.h "$here"/third_party/box3d/src/*.inl "$here"/third_party/box3d/include/box3d/*.h || true; } | head -1)"  # ls may die of SIGPIPE under pipefail
    if [ ! -f "$o" ] || [ "$c" -nt "$o" ] || [ "$newest_header" -nt "$o" ]; then
      "$CC" "${cflags[@]}" -c "$c" -o "$o" &
      pids+=($!)
      if [ "${#pids[@]}" -ge "$jobs" ]; then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
    fi
  done
  for p in "${pids[@]}"; do wait "$p"; done
fi
# Deterministic libm (kern/core/dmath.h): musl's sin, exp, atan2 ... compiled the same way everywhere.
# (loadable classes call the engine's mathematics: then it is visible - default visibility, exported with the rest)
visibility=(-fvisibility=hidden)
[ "$loadable" = 1 ] && visibility=(-fvisibility=default)
mflags=("${target[@]}" -std=c17 "${opt[@]}" "${features[@]}" "${visibility[@]}" -ffunction-sections -fdata-sections -ffp-contract=off -fno-math-errno -w)
mkey="$(printf '%s ' "${mflags[@]}" "$({ "$CC" --version || true; } | head -1)" | sha256sum | cut -c1-16)"
mcache="$cache_root/musl-math-$mkey"
mkdir -p "$mcache"
pids=()
for c in "$here"/third_party/musl_math/src/*.c "$here"/src/math/*.c; do
  o="$mcache/$(basename "$c" .c).o"
  objects+=("$o")
  newest_header="$({ ls -t "$here"/third_party/musl_math/src/*.h || true; } | head -1)"
  if [ ! -f "$o" ] || [ "$c" -nt "$o" ] || [ "$newest_header" -nt "$o" ]; then
    "$CC" "${mflags[@]}" -c "$c" -o "$o" &
    pids+=($!)
    if [ "${#pids[@]}" -ge "$jobs" ]; then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
  fi
done
for p in "${pids[@]}"; do wait "$p"; done

includes=(-I"$here/include")
[ "$with_physics" = 1 ] && includes+=(-I"$here/third_party/box3d/include")

# Game sources (*.cpp) compile like the engine's; other arguments are compiler flags. A project brings its own
# (kern/tools/project_sources.sh: the project embedded, with --classes its levels' Blueprints as classes).
[ -z "$classes" ] || [ -n "$project" ] || { echo "kern/build.sh: --classes compiles the Blueprints of a project's levels - it needs --project" >&2; exit 1; }
if [ -n "$project" ]; then
  gen="$cache_root/project-$(echo "$(cd "$(dirname "$project")" && pwd)/$(basename "$project") $classes" | sha256sum | cut -c1-12)"
  while IFS= read -r f; do set -- "$@" "$f"; done < <("$here/tools/project_sources.sh" "$project" "$gen" $classes)
fi
for p in "${classes_of[@]}"; do
  gen="$cache_root/classes-$(echo "$(cd "$(dirname "$p")" && pwd)/$(basename "$p")" | sha256sum | cut -c1-12)"
  while IFS= read -r f; do set -- "$@" "$f"; done < <("$here/tools/project_sources.sh" "$p" "$gen" --classes-only)
done
extra_flags=()
[ "$commercial" = 1 ] && extra_flags+=(-DKERN_NO_NONCOMMERCIAL_ASSETS)
for a in "$@"; do
  case "$a" in
    *.cpp|*.cc) sources+=("$(cd "$(dirname "$a")" && pwd)/$(basename "$a")") ;;
    *) extra_flags+=("$a") ;;
  esac
done
cxxflags=("${target[@]}" -std=c++20 "${opt[@]}" "${features[@]}"
          -fno-exceptions -fno-rtti "${visibility[@]}" -ffunction-sections -fdata-sections -ffp-contract=off "${mathflags[@]}"
          -Wall -Wextra -Wno-unused-parameter -Werror=return-type
          "${includes[@]}" "${extra_flags[@]}")
flags_key="$(printf '%s ' "${cxxflags[@]}" "$({ "$CXX" --version || true; } | head -1)" | sha256sum | cut -c1-16)"
# Any header or included data (.inc) change rebuilds everything (simple and safe) - the engine's and those of the
# folders given with -I and of the sources' own folders (a game's headers, kern/tests/logic_cases.h of a test module).
header_dirs=("$here/include" "$here/src" "$here/third_party/box3d/include" "$here/third_party/microduck")
for a in "${extra_flags[@]}"; do case "$a" in -I?*) [ -d "${a#-I}" ] && header_dirs+=("$(cd "${a#-I}" && pwd)") ;; esac; done
for f in "${sources[@]}"; do case "$f" in "$here"/src/*) ;; *) header_dirs+=("$(dirname "$f")") ;; esac; done
headers_key="$(printf '%s\n' "${header_dirs[@]}" | sort -u | xargs -I{} find {} -name '*.h' -o -name '*.inl' -o -name '*.inc' | sort -u | xargs cat | sha256sum | cut -c1-16)"
cpp_cache="$cache_root/cpp-$flags_key"
mkdir -p "$cpp_cache"
cpp_objects=()
todo=()
for f in "${sources[@]}"; do
  key="$( { echo "$headers_key $f"; cat "$f"; } | sha256sum | cut -c1-24)"
  o="$cpp_cache/$(basename "$f" .cpp)-$key.o"
  cpp_objects+=("$o")
  [ -f "$o" ] || todo+=("$f|$o")
done
if [ "${#todo[@]}" -gt 0 ]; then
  echo "compiling ${#todo[@]} of ${#sources[@]} C++ sources ($jobs jobs)"
  export CXX
  printf '%s\n' "${todo[@]}" | xargs -P "$jobs" -I{} bash -c 'src="${1%%|*}"; obj="${1##*|}"; shift; "$CXX" "$@" -c "$src" -o "$obj.tmp" && mv "$obj.tmp" "$obj"' _ {} "${cxxflags[@]}"
fi

mkdir -p "$(dirname "$out")"
# (an app's one entry, kern_main - the program defines it, kern/app/app.h - is exported for kern/web/app.mjs, which
# calls it before kern_app_start; a module without it - the Studio - cannot start an app, and the page says so)
entry=()
[ "$with_app" = 1 ] && entry=(-Wl,--export-if-defined=kern_main)
link() {
  "$CXX" "${target[@]}" "${opt[@]}" "${features[@]}" "${lto[@]}" \
    "${cpp_objects[@]}" "${objects[@]}" \
    -mexec-model=reactor "${entry[@]}" "$@" \
    -Wl,--gc-sections -Wl,--strip-debug -Wl,-z,stack-size=1048576 -Wl,--export-table -Wl,--growable-table \
    -Wl,--initial-memory="${KERN_INITIAL_MEMORY:-33554432}" -Wl,--max-memory=2147483648 \
    ${lto[@]:+-Wl,--thinlto-jobs=$jobs -Wl,--thinlto-cache-dir=$cache_root/thinlto}
}
if [ "$loadable" = 1 ]; then
  # Loadable classes call what the module has: the engine (default visibility, --export-dynamic), its stack pointer, and
  # of the C library the functions the module links - one heap, one C library. The C library is compiled hidden, so those
  # are named, each - found by a first link (--trace: the members of libc.a it takes; naming one it does not take would
  # draw that member in, beside the engine's own mathematics). The second link reuses the first's ThinLTO work (this
  # run's folder).
  libc="$WASI_SDK/share/wasi-sysroot/lib/wasm32-wasip1"
  link -Wl,--export-dynamic -Wl,--export=__stack_pointer -Wl,--trace -o "$cache_root/first-link.wasm" > "$cache_root/first-link.txt"
  python3 -I - "$cache_root/first-link.txt" "$WASI_SDK/bin/llvm-nm" "$libc" > "$cache_root/libc-exports.rsp" <<'PY'
import re, subprocess, sys
trace, nm, libc = sys.argv[1:4]
members = {}   # archive -> members the first link took
for line in open(trace):
    m = re.search(r"([^\s()]+\.a)\(([^)]+)\)", line)
    if m and m.group(1).startswith(libc): members.setdefault(m.group(1), set()).add(m.group(2))
names = set()
for archive, taken in members.items():
    member = None
    for line in subprocess.run([nm, "-g", "--defined-only", archive], capture_output=True, text=True).stdout.splitlines():
        if line.endswith(":") and not line.startswith(" "): member = line[:-1]; continue
        parts = line.split()
        if member in taken and len(parts) >= 2 and parts[-2] in "TDBRWV": names.add(parts[-1])
for n in sorted(names): print(f"--export-if-defined={n}")
PY
  entry+=(-Wl,--export-dynamic -Wl,--export=__stack_pointer -Wl,@"$cache_root/libc-exports.rsp")
fi
link -o "$out"
echo "built $out ($(wc -c < "$out") bytes)"
