#!/usr/bin/env bash
# The C++ sources a game's project brings into its build (kern/docs/app.md 7.): the project with its levels
# embedded (kern/tools/embed_project.py: kern::game::embedded_project()), and with --classes every Blueprint of it as
# its C++ class (tools/blueprint_cpp.sh - they then run compiled, the tier "native C++"): the Blueprints of each of its
# levels, and the project's own - the program's (kern/docs/project.md 1.), its App among them -, once, beside those of
# its first level. A project with Blueprints of its own and no level is an error (the classes are written beside a
# level's).
#
#   kern/tools/project_sources.sh <game.kproject> <out-dir> [--classes]     prints the sources, one a line
#   kern/tools/project_sources.sh <game.kproject> <out-dir> --classes-only   the classes alone: the project not embedded
#   kern/tools/project_sources.sh <game.kproject> <out-dir> --classes-loadable   ... for a module of classes loaded into a
#                                                                               running program (tools/blueprint_module.sh)
#
# kern/build.sh --project and kern/tools/build_native.sh --project use it; a game does not list them itself. --classes-only
# is for a program that opens the project itself - Kern Studio, whose example projects run as their classes as long as
# their Blueprints are as they were written (a module of them: tools/blueprint_module.sh; kern/build.sh --classes-of builds
# them in).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
project="${1:?usage: kern/tools/project_sources.sh <game.kproject> <out-dir> [--classes]}"
out="${2:?usage: kern/tools/project_sources.sh <game.kproject> <out-dir> [--classes]}"
classes="${3:-}"
[ -f "$project" ] || { echo "project_sources.sh: $project: no such project file" >&2; exit 1; }
[ -z "$classes" ] || [ "$classes" = --classes ] || [ "$classes" = --classes-only ] || [ "$classes" = --classes-loadable ] ||
  { echo "project_sources.sh: $classes: unknown option (--classes, --classes-only, --classes-loadable)" >&2; exit 1; }
only=0 loadable=()
if [ "$classes" = --classes-loadable ]; then loadable=(--loadable) classes=--classes-only; fi
if [ "$classes" = --classes-only ]; then only=1 classes=--classes; fi
mkdir -p "$out"
name="$(basename "$project" .kproject)"
embedded="$project"
cooked=""
if [ "$classes" = --classes ]; then
  dir="$(cd "$(dirname "$project")" && pwd)"
  # (the project's own Blueprints - the program's - are written once: with its first level)
  own=()
  if python3 -c 'import json,sys; sys.exit(0 if json.load(open(sys.argv[1])).get("blueprints") else 1)' "$project"; then
    own=(--project "$project")
    python3 -c 'import json,sys; sys.exit(0 if json.load(open(sys.argv[1])).get("levels") else 1)' "$project" ||
      { echo "project_sources.sh: $project: --classes writes the program's Blueprints beside the classes of the project's first level - the project has Blueprints of its own but no level" >&2; exit 1; }
    # (a project of one level whose Blueprints all get their classes: the program carries each of the project's as its
    # class_shell with the key of its class - tools/blueprint_cpp --shell; with more levels, each written by itself, as it is)
    # - cooked (--cook: kern/game/project.h cook_blueprints): the program reads them without JSON, without the engine's libraries
    if [ "$only" = 0 ] && python3 -c 'import json,sys; sys.exit(0 if len(json.load(open(sys.argv[1])).get("levels", [])) == 1 else 1)' "$project"; then
      embedded="$out/${name}.shell.kproject"
      cooked="$out/${name}.cooked"
      own=(--shell "$embedded" --cook "$cooked" "${own[@]}")
    fi
  fi
  while IFS= read -r level; do
    [ -n "$level" ] || continue
    c="$out/$(basename "$level" .klevel)_blueprints.cpp"
    # (--jobs: the project is the program here - the jobs of its Blueprints are the program's, kern/core/jobs.h)
    "$here/../../tools/blueprint_cpp.sh" "${loadable[@]}" "${own[@]}" --jobs "$dir/$level" "$c" >&2
    own=()
    echo "$c"
  done < <(python3 -c 'import json,sys; [print(l) for l in json.load(open(sys.argv[1])).get("levels", [])]' "$project")
fi
[ "$only" = 0 ] || exit 0
# (the levels as the project file names them - beside the project file, wherever the project embedded comes from)
levels=()
if [ "$embedded" != "$project" ]; then
  while IFS= read -r level; do [ -n "$level" ] && levels+=(--level "$level" "$(cd "$(dirname "$project")" && pwd)/$level"); done \
    < <(python3 -c 'import json,sys; [print(l) for l in json.load(open(sys.argv[1])).get("levels", [])]' "$project")
fi
if [ -n "$cooked" ]; then levels+=(--cooked "$cooked"); fi
python3 "$here/embed_project.py" "$embedded" "$out/${name}_project.cpp" "${levels[@]}" >&2
echo "$out/${name}_project.cpp"
