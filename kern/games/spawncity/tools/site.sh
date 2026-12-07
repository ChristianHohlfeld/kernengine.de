#!/usr/bin/env bash
# The game's part of the page (kernengine.de), laid out as it is published: the game (kern/games/spawncity/web), the
# engine's modules it imports (kern/web/*.mjs), the game as one file (kern/games/spawncity/web/spawncity.html), the
# original's page (spawncity-de), its music (sim/audio) and the addresses /spawncity/ and /spawncity.html (GitHub Pages
# serves /spawncity from it): both lead to the game. The deploy (.github/workflows/spawncity.yml) publishes exactly this folder
# on gh-pages, and the smoke test runs in it (SC_ROOT) - so a file the game asks for and the page lacks fails the test,
# not the player.
#
#   kern/games/spawncity/tools/site.sh <from> <to> [sha]
#     <from>  a tree with the built game: the repository root after build.sh, or the deploy's artifact
#     <to>    the folder of the page (what it held of the game before is replaced)
#     [sha]   the build's commit: the page carries it (first comment of index.html) and ./build.json says it - the
#             update check (web/update_check.js) compares the two
# Ends with 1 if a module, script or style the game's pages name relatively is not in <to>.
set -euo pipefail
from="$(cd "$1" && pwd)"
mkdir -p "$2"
to="$(cd "$2" && pwd)"
sha="${3:-}"
game=kern/games/spawncity/web
rm -rf "$to/$game" "$to/spawncity-de" "$to/spawncity"
mkdir -p "$to/kern/games/spawncity" "$to/kern/web/studio" "$to/spawncity" "$to/sim/audio"
cp -r "$from/$game" "$to/$game"
cp "$from"/kern/web/*.mjs "$to/kern/web/"
cp "$from"/kern/web/studio/*.mjs "$to/kern/web/studio/"
# (the game as one file stands beside the game's files - its manifest, icons and update check are named relatively, as
# the game's own page names them; /spawncity and /spawncity.html lead to the game)
cp "$from/generated/spawncity.html" "$to/$game/spawncity.html"
printf '<!doctype html><meta charset="utf-8"><meta http-equiv="refresh" content="0; url=kern/games/spawncity/web/"><a href="kern/games/spawncity/web/">SpawnCity</a>\n' > "$to/spawncity.html"
cp -r "$from/_site/spawncity-de" "$to/spawncity-de"
cp "$from/$game/sim/audio/8_bits_only.m4a" "$to/sim/audio/"
printf '<!doctype html><meta charset="utf-8"><meta http-equiv="refresh" content="0; url=../kern/games/spawncity/web/"><a href="../kern/games/spawncity/web/">SpawnCity</a>\n' > "$to/spawncity/index.html"
if [ -n "$sha" ]; then
  { echo "<!--BUILD_SHA:${sha}-->"; cat "$from/$game/index.html"; } > "$to/$game/index.html"
  printf '{"sha":"%s"}\n' "$sha" > "$to/$game/build.json"
fi
# Every relative module, script and style the game's pages and modules name must be in the folder.
node - "$to" "$to/$game" <<'JS'
const fs = require("fs"), path = require("path");
const [root, start] = process.argv.slice(2);
const seen = new Set(), missing = [];
const named = text => {
  const out = [];
  for (const re of [/\bimport\s*(?:[^"'()]*?\bfrom\s*)?["']([^"']+)["']/g, /\bimport\s*\(\s*["']([^"']+)["']\s*\)/g,
                    /\bexport\s+[^"';]*?\bfrom\s*["']([^"']+)["']/g, /<script[^>]*\bsrc\s*=\s*["']([^"']+)["']/g,
                    /<link[^>]*\bhref\s*=\s*["']([^"']+\.(?:css|mjs|js))["']/g, /new\s+Worker\s*\(\s*["']([^"']+)["']/g,
                    /new\s+URL\s*\(\s*["']([^"'`$]+)["']\s*,\s*import\.meta\.url/g])
    for (const m of text.matchAll(re)) out.push(m[1]);
  return out.filter(s => s.startsWith("./") || s.startsWith("../") || s.startsWith("/"));
};
const visit = file => {
  if (seen.has(file)) return;
  seen.add(file);
  if (!fs.existsSync(file)) { missing.push(path.relative(root, file)); return; }
  if (!/\.(mjs|js|html)$/.test(file)) return;
  for (const s of named(fs.readFileSync(file, "utf8"))) {
    const target = s.startsWith("/") ? path.join(root, s.split(/[?#]/)[0]) : path.resolve(path.dirname(file), s.split(/[?#]/)[0]);
    if (!target.startsWith(root + path.sep)) { missing.push(`${path.relative(root, file)} names ${s}, outside the page`); continue; }
    visit(target);
  }
};
// (the game as one file holds its modules inside: what they name beside themselves it does not load - tests/pages_check.mjs
// opens it in the browser)
for (const f of fs.readdirSync(start)) if (/\.(html|mjs|js)$/.test(f) && f !== "spawncity.html") visit(path.join(start, f));
if (missing.length) { console.log("site.sh: the page lacks what the game names:\n  " + missing.join("\n  ")); process.exit(1); }
console.log(`site.sh: ${seen.size} files the game names, all in the page`);
JS
