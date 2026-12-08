// SpawnCity in the editor (Kern Studio): an example project - File > Example Projects > SpawnCity -, Play Project - the game
// fetches its map itself, through the engine (kern/net/fetch.h, map_feed.h), in the editor as on its page: the city
// comes. The map service is played here (Playwright routes): the TileJSON names a tile address, every tile is
// kachel.mjs's town centre, elevation and aerial images are not there (404: flat ground, the fallback colour).
//
//   node kern/games/spawncity/tests/studio_play.mjs <base: the repository root served, the editor built (tools/build_studio.sh)>
import {createRequire} from "node:module";
import {execFileSync} from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
const {chromium} = await import("playwright").catch(() => createRequire(import.meta.url)("playwright"));
const base = process.argv[2] || "http://127.0.0.1:8772";
const here = path.dirname(new URL(import.meta.url).pathname);
const tileFile = path.join(fs.mkdtempSync(path.join(os.tmpdir(), "sc-studio-")), "kachel.pbf");
execFileSync("node", [path.join(here, "tempo/kachel.mjs"), tileFile, "320"]);
const tile = fs.readFileSync(tileFile);
let failures = 0;
const check = (ok, what) => { console.log(`${ok ? "ok  " : "FAIL"} ${what}`); failures += ok ? 0 : 1; };

const browser = await chromium.launch({args: ["--use-gl=swiftshader", "--enable-unsafe-swiftshader"]});
const page = await browser.newPage({viewport: {width: 1280, height: 720}});
const errors = [];
page.on("pageerror", e => errors.push(`uncaught: ${e.message}`));
page.on("console", m => { if (m.type() === "error" && !/^Failed to load resource/.test(m.text())) errors.push(`console: ${m.text()}`); });
let tileJson = 0, tiles = 0;
await page.route("https://tiles.openfreemap.org/planet", r => { tileJson++; return r.fulfill({contentType: "application/json", body: JSON.stringify({tiles: ["https://tiles.test/t/{z}/{x}/{y}.pbf"]})}); });
await page.route("https://tiles.test/t/**", r => { tiles++; return r.fulfill({body: tile, headers: {"content-type": "application/x-protobuf"}}); });
await page.route("https://s3.amazonaws.com/**", r => r.fulfill({status: 404, body: ""}));
await page.route("https://services.arcgisonline.com/**", r => r.fulfill({status: 404, body: ""}));
await page.goto(`${base}/kern/web/studio/index.html`);
const until = async (fn, ms) => {
  const end = Date.now() + ms;
  for (;;) {
    const v = await page.evaluate(fn).catch(() => null);
    if (v) return v;
    if (Date.now() > end) return null;
    await page.waitForTimeout(500);
  }
};
await until(() => window.KernStudio?.frames?.() > 3, 120000);
await page.click('.mb[data-menu="file"]');
await page.locator(".menu .mi", {hasText: "Example Projects"}).hover();
await page.locator(".menu .mi", {hasText: /^SpawnCity/}).click();
check(await until(() => window.KernStudio?.state?.project?.name === "SpawnCity" && window.KernStudio.state.project.levels?.length === 1, 240000),
      "File > Example Projects > SpawnCity opens SpawnCity's project, with its level");
// Its logic, seen and changed as in Unreal's Content Browser: the drawer shows the project's Blueprints, a double-click
// opens one in the Blueprint editor - on its logic (a library on a function's graph, never an empty sheet) - and its
// C++ is the same thing in its second notation.
const blueprints = await page.evaluate(() => window.KernStudio.state.project.blueprints.length);
check(blueprints > 30 && await until(() => !document.querySelector("#drawer").hidden && !document.querySelector("#bpPane").hidden &&
        document.querySelectorAll("#bpPane .bp-tile[data-bp]").length === window.KernStudio.state.project.blueprints.length, 30000),
      `the Content Drawer opens on the project's ${blueprints} Blueprints, a tile each`);
await page.dblclick('#bpPane .bp-tile[data-bp="spiel_cpp"]');
const opened = await until(() => {
  const l = window.KernStudio.state.logic;
  return l?.open && l.program && l.ownerName === "spiel_cpp" && l.sheet && document.querySelectorAll("#logicEditor .lg-node").length > 0 ? l.sheet : null;
}, 30000);
check(!!opened, `a double-click opens the library spiel_cpp on the graph of its function ${opened} - its nodes are drawn`);
await page.click("#logicEditor .lg-cpp");
check(await until(() => /\bmap_sources\b/.test(document.querySelector("#logicEditor .lg-cpptext")?.value || ""), 30000), "its C++: the same Blueprint, map_sources and all");
await page.click("#logicEditor .lg-cppclose");
await page.evaluate(() => window.KernStudio.command({cmd: "logicClose"}));
// Editing, before any Play: the viewport shows the game's world - its App runs (update only), the editor's camera
// looks at the city it builds from the map, as Unreal shows a level's world in the editor
const previewed = await until(() => {
  const w = window.KernStudio.status?.worldPreview?.widgets;
  if (!w) return null;
  const s = w.find(x => x.id === "status")?.text;
  if (s === undefined) return "placed: the status line is gone";
  const n = /(\d+) Gebaeude/.exec(s);
  return n && +n[1] > 0 ? s : null;
}, 600000);
check(!!previewed && tiles >= 1 && !/Ersatzstadt/.test(previewed), `editing, the viewport shows the game's world: the city from the map (${previewed}; tiles ${tiles}x)`);
check(await page.evaluate(() => !window.KernStudio.status?.projectPlay && window.KernStudio.state.play?.state === "editing"), "... while editing (not playing)");
// The editor's Play (the toolbar's ▶, as a person presses it) plays the game, as Unreal's Play runs the game
check(/Play the game SpawnCity/.test(await page.getAttribute("#playBtn", "title") || ""), "the Play button names the game");
await page.click("#playBtn");
check(await until(() => !!window.KernStudio.status?.projectPlay, 30000), "the editor's Play starts the game (Play Project), not the bare level");
// (the App's status line: "SpawnCity: die Stadt wird geladen ... N Gebaeude" until it stands)
const status = () => (window.KernStudio.status?.projectPlay?.widgets || []).find(w => w.id === "status")?.text || "";
const built = await until(() => {
  const widgets = window.KernStudio.status?.projectPlay?.widgets;
  if (!widgets) return null;
  const s = widgets.find(w => w.id === "status")?.text;
  if (s === undefined) return "placed: the status line is gone";
  const n = /(\d+) Gebaeude/.exec(s);
  return n && +n[1] > 0 ? s : null;
}, 600000);
console.log(`  the map service was asked: TileJSON ${tileJson}x, tiles ${tiles}x; the status: ${JSON.stringify(await page.evaluate(status).catch(() => null))}`);
check(tileJson >= 1 && tiles >= 1, "the game asks the map service itself, in the editor (TileJSON, tiles)");
check(!!built && !/Ersatzstadt/.test(built), `the city comes in the editor - from the map, not the stand-in town (${built})`);
check(errors.length === 0, `no error in the console${errors.length ? ": " + errors.slice(0, 5).join(" | ") : ""}`);
await browser.close();
console.log(failures ? `${failures} failing` : "SpawnCity plays in the editor with its map");
process.exit(failures ? 1 : 0);
