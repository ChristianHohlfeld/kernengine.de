#!/usr/bin/env bash
# Builds SpawnCity on Kern: the WebAssembly module and a single-file HTML page.
#
#   kern/games/spawncity/build.sh [--skip-wasm] [--from-source] [out.html]   (default: generated/spawncity.html)
#
# The game is built from its project (level/spawncity.kproject: the App is its program Blueprint SpawnCity, every Blueprint
# compiled in as its C++ class - kern/build.sh --project --classes; the one source is entry.cpp). --from-source builds it
# from src/*.cpp instead, as it was built until 4.12.2026 (tests/wege/run.sh compares the two ways natively).
#
# Output:
#   kern/games/spawncity/web/spawncity.wasm  the game (Kern engine + Box3D + game runtime +
#                          SpawnCity), built with kern/build.sh --app --game --commercial (no
#                          non-commercial assets). web/index.html loads it next to itself and the
#                          Kern web modules from kern/web (serve the repository root).
#   generated/spawncity.html  everything inlined (modules + wasm as base64): runs from file:// or
#                          any static host
#
# kern/build.sh keys its object cache on Kern's own headers only; the game's headers (src/*.h,
# firmware/*.hpp) go into the flags as a hash, so a header change rebuilds the game's objects.
#   kern/games/spawncity/build.sh --only-blueprints [out.html]   (default: generated/spawncity_blueprints.html)
#
# The way "only Blueprints" (BLUEPRINTS.md, "5 - Umschalten": the end, src/ empty): the level alone, its
# Blueprints compiled in as C++ classes, as Kern Studio exports any level (tools/export_game.sh) - no line
# of src/. It goes as far as the level carries; what it still lacks - functions without a Blueprint, the
# exports the page calls, the engine calling the program's C++, the entry - stands in
# generated/spawncity_gaps.txt (tools/blueprint_gaps.py; with the log of a run over the whole program:
# SC_CONVERT_LOG=<convert.log[.xz]>).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
if [ "${1:-}" = "--only-blueprints" ]; then
  out="${2:-$root/generated/spawncity_blueprints.html}"
  mkdir -p "$(dirname "$out")" "$root/generated"
  "$root/tools/export_game.sh" "$here/level/spawncity.klevel" "$out" "SpawnCity (Blueprints)"
  python3 -I "$root/tools/blueprint_gaps.py" --level "$here/level/spawncity.klevel" --src "$here/src" \
    ${SC_CONVERT_LOG:+--log "$SC_CONVERT_LOG"} --out "$root/generated/spawncity_gaps.txt"
  sed -n 2p "$root/generated/spawncity_gaps.txt"
  exit 0
fi
skip_wasm=0 from_source=0
if [ "${1:-}" = "--skip-wasm" ]; then skip_wasm=1; shift; fi
if [ "${1:-}" = "--from-source" ]; then from_source=1; shift; fi
out="${1:-$root/generated/spawncity.html}"
mkdir -p "$(dirname "$out")"
wasm="$here/web/spawncity.wasm"
if [ "$skip_wasm" = 0 ] && [ "$from_source" = 0 ]; then
  # The game is its project (kern/games/murmel is built so): the engine, the project embedded and every Blueprint of it -
  # the App SpawnCity, the program's libraries, the level's - as its C++ class; the one source is the entry (entry.cpp).
  # No source of src/ is in the game: the converter writes the project from them, and tests/wege/run.sh flies this
  # program and the game of the source the same flight. (--from-source builds the game from src/ as before, below.)
  # (the heap is grown once at start by the game itself; the job workers run the same module and must stay small, so no big
  # initial memory here: Kern's 32 MiB, and the project and its level the module carries in its data on top - in whole 64 KiB pages)
  level_bytes=$(( $(wc -c < "$here/level/spawncity.klevel") + $(wc -c < "$here/level/spawncity.kproject") ))
  initial=$(( (33554432 + level_bytes + 65535) / 65536 * 65536 ))
  KERN_INITIAL_MEMORY="${KERN_INITIAL_MEMORY:-$initial}" "$root/kern/build.sh" --app --game --commercial --project "$here/level/spawncity.kproject" --classes "$wasm" "$here/entry.cpp"
fi
if [ "$skip_wasm" = 0 ] && [ "$from_source" = 1 ]; then
  # The project (level/spawncity.kproject: the settings) and its level (world settings, actors, their Blueprints) as
  # a source the game links (kern/tools/embed_project.py). The built game carries what it runs: not the folder
  # "Source" - the Blueprints written from the game's C++, which stand beside it until their file switches
  # (BLUEPRINTS.md; tools/ship_level.py) - but for the libraries the Blueprints that stay use (the program's
  # call libraries of "Source"). The tests take the whole level.
  # (the program's Blueprints stand in the project, a world's in the level - kern/docs/project.md: both lose "Source")
  shipped="${TMPDIR:-/tmp}/spawncity-level-$(printf '%s' "$here" | sha256sum | cut -c1-12).klevel"
  shipped_project="${shipped%.klevel}.kproject"
  python3 "$here/tools/ship_level.py" "$here/level/spawncity.klevel" "$shipped" --without Source --project "$here/level/spawncity.kproject" "$shipped_project"
  python3 "$root/kern/tools/embed_project.py" "$shipped_project" "$here/src/level_data.cpp" --level spawncity.klevel "$shipped"
  # ... and its Blueprints as C++ classes: the game runs them as compiled code (kern/docs/blueprint_cpp.md).
  # The project's - the program's: files of the game that are Blueprints now - the game's C++ calls as their
  # classes: they, and the libraries they use, stand in level_blueprints.h (BLUEPRINTS.md, "5 - Umschalten").
  # (a project that ships no Blueprint of the program - the small game: its program is C++, the level's rules are
  # world Blueprints - has no such header: the game's C++ calls no class of it)
  if python3 -I -c 'import json, sys; sys.exit(0 if json.load(open(sys.argv[1])).get("blueprints") else 1)' "$shipped_project"; then
    "$root/tools/blueprint_cpp.sh" --project "$shipped_project" "$shipped" "$here/src/level_blueprints.cpp" "$here/src/level_blueprints.h"
  else
    rm -f "$here/src/level_blueprints.h"
    "$root/tools/blueprint_cpp.sh" --project "$shipped_project" "$shipped" "$here/src/level_blueprints.cpp"
  fi
  # Each game source compiles through a generated wrapper that names the hashes of the game's
  # headers and of the source: kern/build.sh hashes the wrapper's text, so a change recompiles the
  # game's objects only (a -D flag would change the flags key and rebuild the whole engine).
  header_hash="$(find "$here/src" "$here/firmware" -name '*.h' -o -name '*.hpp' | sort | xargs cat | sha256sum | cut -c1-16)"
  # One wrapper folder per checkout (parallel builds of several worktrees must not share it).
  wrap="${TMPDIR:-/tmp}/spawncity-wrap-$(printf '%s' "$here" | sha256sum | cut -c1-12)"
  rm -rf "$wrap" && mkdir -p "$wrap"
  wrapped=()
  for f in "$here"/src/*.cpp; do
    w="$wrap/sc_$(basename "$f")"
    printf '// SpawnCity game headers %s, source %s\n#include "%s"\n' "$header_hash" "$(sha256sum "$f" | cut -c1-16)" "$f" > "$w"
    wrapped+=("$w")
  done
  # (the heap is grown once at start by the game itself - main.cpp start(); the job workers run
  # the same module and must stay small, so no big initial memory here: Kern's 32 MiB, and the level
  # the module carries in its data (level_data.cpp: the level as it is embedded) on top - in whole 64 KiB pages)
  level_bytes=$(wc -c < "$shipped")
  initial=$(( (33554432 + level_bytes + 65535) / 65536 * 65536 ))
  KERN_INITIAL_MEMORY="${KERN_INITIAL_MEMORY:-$initial}" "$root/kern/build.sh" --app --game --commercial "$wasm" "${wrapped[@]}" -I"$here/src"
fi
[ -s "$wasm" ] || { echo "missing $wasm (run without --skip-wasm)" >&2; exit 1; }

python3 - "$root" "$here" "$wasm" "$out" <<'PY'
import base64, re, sys, pathlib
root, here, wasm, out = map(pathlib.Path, sys.argv[1:5])
web = root / "kern/web"
html = (here / "web/index.html").read_text()
sources = {
    "kern": (web / "kern.mjs").read_text(),
    "kern_audio": (web / "audio.mjs").read_text(),
    "app": (web / "app.mjs").read_text(),
    "game": (web / "studio/game.mjs").read_text(),
    "ui": (here / "web/ui.mjs").read_text(),
    "jobs": (web / "jobs.mjs").read_text(),
    "view": (here / "web/view.mjs").read_text(),
    "view_modes": (here / "web/view_modes.mjs").read_text(),
    "view_menu": (here / "web/view_menu.mjs").read_text(),
    "audio": (here / "web/audio.mjs").read_text(),
    "host": (here / "web/host.mjs").read_text(),
}
BUNDLED = ("kern", "kern_audio", "app", "game", "ui", "jobs", "view", "view_modes", "view_menu", "audio", "host")
if set(sources) != set(BUNDLED):   # (a module read and left out of the one file: what it exports is not defined on the page)
    sys.exit(f"the one file bundles {sorted(BUNDLED)}, the sources are {sorted(sources)}")
for name, text in sources.items():
    if re.search(r"</script", text, re.I):
        sys.exit(f"{name} source contains '</script'; cannot inline it")
# One inline module: the sources concatenated without their imports and export keywords (no
# blob: imports, so strict content security policies still work), the wasm as base64.
def strip(text):
    text = re.sub(r'^import \{[^}]*\} from "[^"]+";\n', "", text, flags=re.M)
    return re.sub(r"^export (?=(const|let|function|async function|class) )", "", text, flags=re.M)
b64 = base64.b64encode(wasm.read_bytes()).decode()
# The original's view layer (web/view, view.mjs): markup, CSS with the fonts as data: URLs, and its
# layout modules as one function (their top-level names stay their own).
view_dir = here / "web/view"
css = (view_dir / "original.css").read_text()
for font in ("InterVariable.woff2", "InterVariable-Italic.woff2"):
    css = css.replace(f'url("fonts/{font}")', 'url("data:font/woff2;base64,' + base64.b64encode((view_dir / "fonts" / font).read_bytes()).decode() + '")')
import json
layouts = "\n".join("{\n" + strip((view_dir / f).read_text()) + "\n}" for f in ("edge_hud_layout.mjs", "thumb_layout.mjs", "start_location.mjs"))
# world_options_menu.mjs imports world_options.mjs: one block for both (its names stay visible to it)
layouts += "\n{\n" + strip((view_dir / "world_options.mjs").read_text()) + "\n" + strip((view_dir / "world_options_menu.mjs").read_text()) + "\n}\n{\n" + strip((view_dir / "changelog_menu.mjs").read_text()) + "\n}"
view_inline = ("globalThis.__scViewHtml = " + json.dumps((view_dir / "original.html").read_text()) + ";\n" +
               "globalThis.__scViewCss = " + json.dumps(css) + ";\n" +
               "globalThis.__scViewLayouts = () => {\n" + layouts + "\n};\n" +
               "globalThis.__scViewFlyover = () => {\n" + (view_dir / "menu_flyover.js").read_text() + "\n" + (view_dir / "install_app.js").read_text() + "\n};\n").replace("</script", "<\\/script")
# The original's sound (web/audio, audio.mjs): each of its modules becomes a function scope whose
# exports land in __scAudio[name]; its imports read them from there. The music file stays a file
# (sim/audio/8_bits_only.m4a, 4.4 MB): the page loads it next to itself (copied there below).
AUDIO_MODULES = ["audio_settings", "combat_audio_bank", "site_config", "music_player", "motor_sound", "police_sirens", "jetpack_audio", "animal_audio",
                 "immersive_soundscape", "ambience", "car_radio", "world_organic_hit_audio", "headshot_feedback", "original_sfx"]
def audio_imports(text):
    def named(m):
        names = ", ".join(n.strip().replace(" as ", ": ") for n in m.group(1).split(",") if n.strip())
        return f'const {{{names}}} = __scAudio["{m.group(2)}"];'
    text = re.sub(r'import\s*\{([^}]*)\}\s*from\s*"\./(?:audio/)?([a-z_]+)\.mjs";', named, text)
    text = re.sub(r'import\s*\*\s*as\s+(\w+)\s+from\s*"\./(?:audio/)?([a-z_]+)\.mjs";', lambda m: f'const {m.group(1)} = __scAudio["{m.group(2)}"];', text)
    if re.search(r'\bimport\s*["{*]', text): sys.exit("audio: an import left over")
    return text
audio_dir = here / "web/audio"
audio_inline = "globalThis.__scAudio = {};\n"
for name in AUDIO_MODULES:
    text = audio_imports((audio_dir / f"{name}.mjs").read_text())
    exports = re.findall(r"\bexport (?:const|let|class|function|async function) ([A-Za-z_$][\w$]*)", text)
    text = re.sub(r"\bexport (?=(?:const|let|class|function|async function) )", "", text)
    audio_inline += f'__scAudio["{name}"] = (() => {{\n{text}\nreturn {{{", ".join(exports)}}};\n}})();\n'
audio_inline += "globalThis.__scMenuMusic = () => {\n" + (audio_dir / "menu_music.js").read_text() + "\n};\n"
audio_inline += "globalThis.__scMenuBlip = () => {\n" + (audio_dir / "menu_blip.js").read_text() + "\n};\n"
if "</script" in audio_inline.lower(): sys.exit("audio sources contain '</script'")
sources["audio"] = audio_imports(sources["audio"])
view_inline += audio_inline
music = here / "web/sim/audio/8_bits_only.m4a"
(out.parent / "sim/audio").mkdir(parents=True, exist_ok=True)
import shutil
shutil.copyfile(music, out.parent / "sim/audio/8_bits_only.m4a")
# the job workers load kern.mjs from this text (no module URL in a single file)
view_inline += "globalThis.__kernSource = " + json.dumps(sources["kern"]).replace("</script", "<\\/script") + ";\n"
# the big map's ground (world_map.mjs with its tile reader / painter): two scopes of their own
map_tiles = strip((here / "web/world_map_tiles.mjs").read_text())
map_base = strip((here / "web/world_map.mjs").read_text())
view_inline += ("globalThis.__scMapTiles = (() => {\n" + map_tiles + "\nreturn {parseTile, renderTile, labelsOf};\n})();\n" +
                "const {WorldBasemap, mercX, mercY, lonOf, latOf} = (() => {\n" + map_base + "\nreturn {WorldBasemap, mercX, mercY, lonOf, latOf};\n})();\n").replace("</script", "<\\/script")
bundle = view_inline + "\n".join(f"// ---- {n} ----\n" + strip(sources[n]) for n in BUNDLED)
boot = ('<script type="text/plain" id="sc-wasm">' + b64 + '</script>\n<script type="module">\n' + bundle +
        '\nstartSpawnCity({base64: document.getElementById("sc-wasm").textContent.trim()});\n</script>')
start = html.index('<script type="module"')
end = html.index("</script>", start) + len("</script>")
single = html[:start] + boot + html[end:]
out.write_text(single)
print(f"{out}: {len(single):,} bytes (wasm {wasm.stat().st_size:,} bytes)")
PY
