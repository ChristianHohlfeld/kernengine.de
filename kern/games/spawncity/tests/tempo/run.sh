#!/usr/bin/env bash
# How long the city takes from a dense tile to standing (tests/tempo/tempo.cpp), on the two ways the game is built - the
# project (its Blueprints as their C++ classes, build_native.sh --project --classes) and the source (as build.sh builds
# it). A measurement, no test: it says both times.
#
#   kern/games/spawncity/tests/tempo/run.sh [step]    (step: kachel.mjs's street grid - smaller is denser; KERN_RUN_DIR,
#                                                      CXX / CC as for build_native.sh; RUNS: how often each way runs
#                                                      (default 5 - the median is the measurement); PROFILE=1: built with -pg, gprof
#                                                      of each way into <run dir>/spawncity-tempo/*.prof.txt)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
game="$(cd "$here/../.." && pwd)"
kern="$(cd "$game/../.." && pwd)"
root="$(dirname "$kern")"
. "$kern/tools/run_dir.sh"
out="$KERN_RUN_DIR/spawncity-tempo"
rm -rf "$out" && mkdir -p "$out/quelle"
node "$here/kachel.mjs" "$out/kachel.pbf" "${1:-160}"
pg=(); [ -n "${PROFILE:-}" ] && pg=(-pg)
# (both built as the page's game is - kern/build.sh: -O3, NDEBUG, the engine as well; build_native.sh's own -O1 is for
# tests. The page links with thin LTO besides - here each part is compiled on its own.)
pg+=(-O3 -DNDEBUG)
export KERN_ENGINE_OPT="-O3 -DNDEBUG"
"$kern/tools/build_native.sh" --project "$game/level/spawncity.kproject" --classes -o "$out/projekt" "${pg[@]}" "$here/tempo.cpp"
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
"$kern/tools/build_native.sh" -o "$out/quelle/spiel" -DSC_QUELLE "${pg[@]}" -I"$out/quelle/src" "$here/tempo.cpp" "$out/quelle/src"/*.cpp
echo "== the project (its Blueprints as their classes)"
# Each way runs RUNS times (default 5, the two ways in turn - what else the machine does falls on both alike); the
# median of each time is the measurement, every run's lines stay in the log above it.
runs="${RUNS:-5}"
[ -n "${PROFILE:-}" ] && runs=1
for ((r = 1; r <= runs; r++)); do
  echo "== the project (run $r)"
  (cd "$out" && ./projekt "$out/kachel.pbf") > "$out/projekt.$r.txt" 2>&1 || true
  cat "$out/projekt.$r.txt"
  [ -n "${PROFILE:-}" ] && (cd "$out" && gprof -b ./projekt gmon.out > projekt.prof.txt 2>/dev/null; rm -f gmon.out)
  echo "== the source (run $r)"
  (cd "$out" && ./quelle/spiel "$out/kachel.pbf") > "$out/quelle.$r.txt" 2>&1 || true
  cat "$out/quelle.$r.txt"
  [ -n "${PROFILE:-}" ] && (cd "$out" && gprof -b ./quelle/spiel gmon.out > quelle.prof.txt 2>/dev/null; rm -f gmon.out)
done
median() {   # median <sed pattern with one group> <files...>: the middle of the numbers the runs say there
  local pattern="$1"; shift
  cat "$@" | sed -n "s/$pattern/\\1/p" | sort -n | awk '{v[NR]=$1} END {if (NR) print v[int((NR+1)/2)]; else print "-"}'
}
echo "== median of $runs runs                  the project   the source"
for row in "started (ms)|.*started in \\([0-9]*\\) ms.*" "placed, in all (ms)|.*frames: \\([0-9]*\\) ms in all.*" \
           "the worst frame (ms)|.*the worst frame \\([0-9]*\\) ms.*" "frames until placed|.*placed after \\([0-9]*\\) frames.*"; do
  printf '  %-30s %10s %12s\n' "${row%%|*}" "$(median "${row#*|}" "$out"/projekt.*.txt)" "$(median "${row#*|}" "$out"/quelle.*.txt)"
done
echo "(the run's folder: $out)"
