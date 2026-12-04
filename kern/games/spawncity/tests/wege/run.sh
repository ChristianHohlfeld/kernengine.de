#!/usr/bin/env bash
# SpawnCity, played natively on two ways (tests/wege/spiel_wege.cpp) - and both flights are the same, line for line:
#   - the project: the program is level/spawncity.kproject alone - its App is the program Blueprint SpawnCity, every
#     Blueprint of the project compiled in as its C++ class (kern/tools/build_native.sh --project --classes); no source
#     of src/ is in the program. This is the game as a project the engine loads and runs (kern/games/murmel is built so).
#   - the source: the game as build.sh builds it - src/*.cpp with the level it ships (the folder "Source" taken out, the
#     Blueprints that stay as classes).
#
#   kern/games/spawncity/tests/wege/run.sh [--spur]      (CXX / CC: the compilers; KERN_RUN_DIR: kern/tools/run_dir.sh)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
game="$(cd "$here/../.." && pwd)"
kern="$(cd "$game/../.." && pwd)"
root="$(dirname "$kern")"
. "$kern/tools/run_dir.sh"   # (the engine once for both programs of this run - in no other)
out="$KERN_RUN_DIR/spawncity-wege"
rm -rf "$out/quelle" && mkdir -p "$out/quelle"
# the project: nothing but its entry (spiel_wege.cpp has it) and the project
"$kern/tools/build_native.sh" --project "$game/level/spawncity.kproject" --classes -o "$out/projekt" "$here/spiel_wege.cpp"
# the source: a copy of the game's folder (what the build writes beside the sources - the level it ships, its classes -
# stands in the copy, not in the tree), built as build.sh builds the game
cp -r "$game/src" "$out/quelle/src"
ln -s "$game/firmware" "$out/quelle/firmware"
rm -rf "$out/quelle/src/level_blueprints"
rm -f "$out/quelle/src"/level_data.cpp "$out/quelle/src"/level_blueprints*
shipped="$out/quelle/spawncity.klevel"
python3 "$game/tools/ship_level.py" "$game/level/spawncity.klevel" "$shipped" --without Source --project "$game/level/spawncity.kproject" "$out/quelle/spawncity.kproject"
python3 "$kern/tools/embed_project.py" "$out/quelle/spawncity.kproject" "$out/quelle/src/level_data.cpp" --level spawncity.klevel "$shipped"
if python3 -I -c 'import json, sys; sys.exit(0 if json.load(open(sys.argv[1])).get("blueprints") else 1)' "$out/quelle/spawncity.kproject"; then
  "$root/tools/blueprint_cpp.sh" --project "$out/quelle/spawncity.kproject" "$shipped" "$out/quelle/src/level_blueprints.cpp" "$out/quelle/src/level_blueprints.h"
else
  "$root/tools/blueprint_cpp.sh" --project "$out/quelle/spawncity.kproject" "$shipped" "$out/quelle/src/level_blueprints.cpp"
fi
"$kern/tools/build_native.sh" -o "$out/quelle/spiel" -DSC_QUELLE -I"$out/quelle/src" "$here/spiel_wege.cpp" "$out/quelle/src"/*.cpp
rc=0
echo "== the project (the App is the program Blueprint SpawnCity; no source of src/)"
"$out/projekt" --ergebnis "$out/projekt.txt" "$@" > "$out/projekt.out" 2>&1 || rc=1
grep -v '^\[status\]' "$out/projekt.out" | grep -v '^engine\.' || true
# (a call of the engine the program's Blueprints made and the engine refused - "engine.<node>: <why>" - is a fault of the
# project: the source's call of the same function is C++ and cannot be refused)
if grep -q '^engine\.' "$out/projekt.out"; then
  echo "FAIL the engine refused calls of the project's Blueprints:"
  grep '^engine\.' "$out/projekt.out" | sort | uniq -c | sort -rn | head -10
  rc=1
else
  echo "ok   the engine refused no call of the project's Blueprints"
fi
echo "== the source (src/*.cpp, as build.sh builds the game)"
"$out/quelle/spiel" --ergebnis "$out/quelle.txt" "$@" || rc=1
if ! cmp -s "$out/projekt.txt" "$out/quelle.txt"; then
  echo "FAIL the flight of the project is another than the source's:"
  diff "$out/quelle.txt" "$out/projekt.txt" | head -20
  rc=1
else
  echo "ok   two ways (the project alone, the source), one flight ($(wc -l < "$out/projekt.txt") lines)"
fi
exit $rc
