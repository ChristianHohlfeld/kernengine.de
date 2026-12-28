#!/usr/bin/env bash
# Builds Kern Studio as one self-contained HTML file.
#
#   tools/build_studio.sh [--skip-wasm] [out.html]     (default: generated/studio.html)
#
# Steps:
#   1. kern/build.sh --studio generated/kern_studio.wasm   (C++ engine, Box3D, game runtime, studio; classes can be
#      loaded into it - --classes-loadable), and beside it the Blueprints of each example project (File > Example
#      Projects, kExampleProjects in kern/src/studio/ui.cpp) as their C++ classes, a module of its own
#      (tools/blueprint_module.sh: generated/<name>.classes.wasm). Opened in the editor, such a project loads it first
#      and runs as its game does, compiled - its world in the viewport, Play (kern/docs/studio.md, "Beispielprojekte").
#      The same for the Blueprints of the built-in levels (File > New): generated/templates.classes.wasm, loaded when
#      the editor starts
#   2. inline kern/web/studio/studio.css, the module sources kern/web/kern.mjs, kern/web/audio.mjs,
#      kern/web/app.mjs (the widgets of an App: Play Project draws them, mountUi),
#      kern/web/studio/game.mjs, logic.mjs, trainer.mjs, calib_pictures.mjs, robot.mjs and studio.mjs and the
#      wasm (base64) into the markup of kern/web/studio/index.html.
#
# The trainer this Studio names (window.KERN_TRAINER_BUILD, what the Lehrer's service on MAG must
# be): KERN_TRAINER_ID if set (the CI reckons it from its own build of kern_lehrer), else this
# checkout's, from a build of kern_lehrer into kern/build (kern/tools/trainer_id.sh). "none": a page
# for tests that names no trainer (MAG then takes no training from it).
#
# The result runs from file:// or any static host without network access.
# The page runs the module sources as one inline module; kern.mjs and game.mjs
# are also embedded as text, from which packaged games are written and which
# the Lehrer's workers run. The Lehrer's own module (kern/build.sh --lehrer:
# kern_lehrer.wasm) is not inlined: the page fetches it from beside itself
# when a training run starts.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
skip_wasm=0
if [ "${1:-}" = "--skip-wasm" ]; then skip_wasm=1; shift; fi
out="${1:-$root/generated/studio.html}"
wasm="$root/generated/kern_studio.wasm"
mkdir -p "$(dirname "$out")" "$root/generated"
# (the example projects' Blueprints as their C++ classes: a module beside the editor, loaded into it when the project
# opens - KernModule.loadClasses; the editor itself carries none, and a Blueprint changed in it is compiled the same way)
examples=("$root/kern/games/spawncity/level/spawncity.kproject")
if [ "$skip_wasm" = 0 ]; then
  "$root/kern/build.sh" --studio ${KERN_COMMERCIAL:+--commercial} "$wasm"
  for p in "${examples[@]}"; do "$root/tools/blueprint_module.sh" "$p" "$root/generated/$(basename "$p" .kproject).classes.wasm"; done
  # (and the Blueprints of the editor's own levels - File > New, game::level_templates - the same way: written out by
  # a program of the engine, kern/tools/template_levels.cpp, compiled to generated/templates.classes.wasm; the page loads
  # it when it starts, so Play of a template starts at once - studio_e2e checks every template)
  . "$root/kern/tools/run_dir.sh"
  templates="$KERN_RUN_DIR/templates"
  mkdir -p "$templates"
  "$root/kern/tools/build_native.sh" -o "$templates/template_levels" "$root/kern/tools/template_levels.cpp"
  "$templates/template_levels" "$templates"
  "$root/tools/blueprint_module.sh" "$templates/templates.kproject" "$root/generated/templates.classes.wasm"
  # (and the compiler of the classes the editor has not: a changed Blueprint's - generated/compiler, tools/build_compiler.sh;
  # the page finds it at ../generated/compiler/ - kernengine.de/editor/ as generated/studio.html)
  "$root/tools/build_compiler.sh" "$root/generated/compiler"
fi
trainer="${KERN_TRAINER_ID:-}"
if [ -z "$trainer" ]; then
  "$root/kern/tools/lehrer.sh" "$root/kern/build" >/dev/null
  trainer="$("$root/kern/tools/trainer_id.sh" "$root/kern/build/kern_lehrer")"
fi
[[ "$trainer" =~ ^[a-f0-9]{40}$ ]] || [ "$trainer" = none ] || { echo "no trainer's id: $trainer" >&2; exit 1; }
[ -s "$wasm" ] || { echo "missing $wasm (run without --skip-wasm)" >&2; exit 1; }

python3 - "$root" "$wasm" "$out" "$trainer" <<'PY'
import base64, json, re, sys, pathlib, subprocess
root, wasm, out = map(pathlib.Path, sys.argv[1:4])
# The trainer this Studio is built with (kern/tools/trainer_id.sh): what the Lehrer's service on MAG must be too.
version = sys.argv[4]
web = root / "kern/web"
html = (web / "studio/index.html").read_text()
css = (web / "studio/studio.css").read_text()
sources = {
    "kern": (web / "kern.mjs").read_text(),
    "audio": (web / "audio.mjs").read_text(),
    "app": (web / "app.mjs").read_text(),
    "game": (web / "studio/game.mjs").read_text(),
    "logic": (web / "studio/logic.mjs").read_text(),
    "trainer": (web / "studio/trainer.mjs").read_text(),
    "calib_pictures": (web / "studio/calib_pictures.mjs").read_text(),
    "robot": (web / "studio/robot.mjs").read_text(),
    "studio": (web / "studio/studio.mjs").read_text(),
}
for name, text in sources.items():
    # (an imported module that is not joined in would be missing only once the page runs)
    for wanted in re.findall(r'^import \{[^}]*\} from "[^"]*?([^/"]+)\.mjs";$', text, flags=re.M):
        if wanted not in sources: sys.exit(f"{name} imports {wanted}.mjs, which is not among the page's modules")
    if re.search(r"</script", text, re.I):
        sys.exit(f"{name} source contains '</script'; cannot inline it")
b64 = base64.b64encode(wasm.read_bytes()).decode()
# The networks the built duck walks on (game::kBuiltDuck, its gait alpha: kRobotNetworks): the example level's duck and every
# new one stand on them from the first moment, also from file://. The others are fetched when a level needs them.
table = re.findall(r'\{"hd1910-heavy", "([^"]+)", "([^"]+)"\}', (root / "kern/src/game/walker_policy.cpp").read_text())
networks = {file: base64.b64encode((root / "kern/policies" / file).read_bytes()).decode() for role, file in table if role != "velstand.onnx"}
if len(networks) != 2: sys.exit(f"the built duck's networks: {sorted(networks)}, not two")

html = html.replace('<link rel="stylesheet" href="./studio.css">', "<style>\n" + css + "\n</style>")
# Module sources stay embedded as text: packaged games are written from them.
blocks = "".join(f'<script type="text/plain" id="kern-src-{n}">{t}</script>\n' for n, t in sources.items() if n in ("kern", "audio", "game"))
blocks += f'<script type="text/plain" id="kern-wasm">{b64}</script>\n'
blocks += f'<script type="application/json" id="kern-networks">{json.dumps(networks)}</script>\n'

# The page runs one inline module: the sources concatenated with their import
# lines and export keywords removed (no blob: imports, so strict content
# security policies that forbid them still work).
def strip(text):
    text = re.sub(r'^import \{[^}]*\} from "[^"]+";\n', "", text, flags=re.M)
    return re.sub(r"^export (?=(const|let|function|async function|class) )", "", text, flags=re.M)
bundle = "\n".join(f"// ---- {n} ----\n" + strip(sources[n]) for n in ("kern", "audio", "app", "game", "logic", "trainer", "calib_pictures", "robot", "studio"))
boot = """<script type="module">
""" + "window.KERN_TRAINER_BUILD = " + repr(version) + ";\n" + bundle + """
// ---- single-file boot ----
{
  const text = id => document.getElementById(id).textContent;
  window.KERN_NETWORKS = JSON.parse(text("kern-networks"));
  window.KERN_SOURCES = {kern: text("kern-src-kern"), audio: text("kern-src-audio"), game: text("kern-src-game")};
  startStudio({base64: text("kern-wasm").trim(), compiler: new URL("../generated/compiler/", document.baseURI)}).catch(error => {
    const n = document.getElementById("engineNotice");
    n.style.display = "block";
    n.textContent = "Kern Studio failed to start: " + error.message;
    console.error(error);
  });
}
</script>"""
start = html.index('<script type="module">')
end = html.index("</script>", start) + len("</script>")
html = html[:start] + blocks + boot + html[end:]
out.write_text(html)
print(f"{out}: {out.stat().st_size:,} bytes (wasm {wasm.stat().st_size:,} bytes)")
PY
