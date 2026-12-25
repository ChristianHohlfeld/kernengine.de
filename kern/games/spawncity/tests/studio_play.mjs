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
let fetchLines = 0;   // the compiler's first fetch (104 MB) must not log each chunk to the console
page.on("console", m => { if (/: fetched \d+% \(/.test(m.text())) fetchLines++; });
let tileJson = 0, tiles = 0;
await page.route("https://tiles.openfreemap.org/planet", r => { tileJson++; return r.fulfill({contentType: "application/json", body: JSON.stringify({tiles: ["https://tiles.test/t/{z}/{x}/{y}.pbf"]})}); });
await page.route("https://tiles.test/t/**", r => { tiles++; return r.fulfill({body: tile, headers: {"content-type": "application/x-protobuf"}}); });
await page.route("https://s3.amazonaws.com/**", r => r.fulfill({status: 404, body: ""}));
await page.route("https://services.arcgisonline.com/**", r => r.fulfill({status: 404, body: ""}));
await page.goto(`${base}/kern/web/studio/index.html`);
const until = async (fn, ms, arg) => {
  const end = Date.now() + ms;
  for (;;) {
    const v = await page.evaluate(fn, arg).catch(() => null);
    if (v) return v;
    if (Date.now() > end) return null;
    await page.waitForTimeout(500);
  }
};
// (the same, for a test of this side - fn runs here, not in the page)
const untilHere = async (fn, ms) => {
  const end = Date.now() + ms;
  for (;;) {
    const v = await fn().catch(() => null);
    if (v) return v;
    if (Date.now() > end) return null;
    await page.waitForTimeout(1000);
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
// What of the viewport is neither the ground nor the sky - the city's walls, roofs and streets: the share of its pixels
// (a 160 x 90 copy) far from the ground's colour (the most common one of its lowest rows) that are not the sky's (bluish,
// or a cloud's white). The ground alone, the editor's grid hidden, is about 0.005 of it.
const cityShare = () => page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => {
  const c = document.getElementById("gl"), r = window.KernStudio.viewportRect(0), cr = c.getBoundingClientRect();
  const sx = c.width / cr.width, sy = c.height / cr.height;
  const t = document.createElement("canvas");
  t.width = 160; t.height = 90;
  const g = t.getContext("2d");
  g.drawImage(c, (r.left - cr.left) * sx, (r.top - cr.top) * sy, r.width * sx, r.height * sy, 0, 0, t.width, t.height);
  const d = g.getImageData(0, 0, t.width, t.height).data;
  const counts = new Map();
  for (let i = 80 * 160 * 4; i < d.length; i += 4) { const k = (d[i] >> 3) << 10 | (d[i + 1] >> 3) << 5 | d[i + 2] >> 3; counts.set(k, (counts.get(k) || 0) + 1); }
  let best = 0, key = 0;
  for (const [k, n] of counts) if (n > best) { best = n; key = k; }
  const gr = ((key >> 10) << 3) + 4, gg = (((key >> 5) & 31) << 3) + 4, gb = ((key & 31) << 3) + 4;
  let other = 0;
  for (let i = 0; i < d.length; i += 4) {
    const [R, G, B] = [d[i], d[i + 1], d[i + 2]];
    const ground = Math.abs(R - gr) + Math.abs(G - gg) + Math.abs(B - gb) < 60;
    const sky = (B > R + 20 && B >= G) || (R > 200 && G > 200 && B > 200 && Math.abs(R - B) < 25);
    if (!ground && !sky) ++other;
  }
  resolve(other / (d.length / 4));
})));
// Editing, before any Play: the viewport shows the game's world - its App runs (update only), the editor's camera
// looks at the city it builds from the map, as Unreal shows a level's world in the editor. Its Blueprints run as their C++
// classes, the module beside the editor loaded into it (tools/build_studio.sh, KernModule.loadClasses): as fast as the game itself
const tier = await until(() => { const l = window.KernStudio.status?.worldPreview?.logic; return l?.graphs > 30 ? l : null; }, 120000);
check(!!tier && tier.native === tier.graphs, `editing, the game's Blueprints run in the editor as their C++ classes, as in the game (${JSON.stringify(tier)})`);
const previewed = await until(() => {
  const w = window.KernStudio.status?.worldPreview?.widgets;
  if (!w) return null;
  return w.find(x => x.id === "status") ? null : "placed: the status line is gone";
}, 300000);
check(!!previewed && tiles >= 1, `editing, the game's world stands: the drone placed in the city from the map (tiles ${tiles}x)`);
check(await page.evaluate(() => !window.KernStudio.status?.projectPlay && window.KernStudio.state.play?.state === "editing"), "... while editing (not playing)");
await page.click("#drawerClose").catch(() => {});
await page.evaluate(() => window.KernStudio.command({cmd: "gameView", viewport: 0}));   // (G: the grid and the icons hidden)
let seen = 0;
await untilHere(async () => (seen = await cityShare()) > 0.03, 120000);
await page.screenshot({path: path.join(os.tmpdir(), "spawncity-studio-preview.png")}).catch(() => {});
check(seen > 0.03, `... and the viewport shows it: walls, roofs and streets are ${(seen * 100).toFixed(1)} % of the picture (the ground alone: about 0.5 %)`);
await page.evaluate(() => window.KernStudio.command({cmd: "gameView", viewport: 0}));
// A value changed in one of the game's Blueprints - settings, a library the App uses: Settings_on compares a setting with
// 0.5, now with 0.75 (a switch is 0 or 1: the game plays as before) -: that Blueprint and the App - which uses it -
// have no class in the editor now. The page compiles them (LLVM in a worker: docs/studio.md "Klassen"), only those - the
// editor's other classes declared, called where they are -, and loads them; meanwhile the world stays as it was, nothing
// runs in the interpreter. Then the world is built again from the changed game, every Blueprint as its class.
const cmd = c => page.evaluate(c => window.KernStudio.command(c), c);
const since = await page.evaluate(() => window.KernStudio.status?.worldPreview?.since);
check((await cmd({cmd: "logicOpen", program: "settings"})).ok, "editing: the library settings opens");
await cmd({cmd: "logicSheet", function: "Settings_on"});
const picked = await until(() => {
  const l = window.KernStudio.state.logic;
  if (!l?.open || l.ownerName !== "settings") return null;
  for (const n of l.nodes || [])
    for (const p of n.inputs || [])
      if (!p.linked && p.type === "f32" && p.value === 0.5) return {node: n.id, pin: p.id, value: p.value};
  return null;
}, 30000);
const changed = picked && await cmd({cmd: "logicValue", node: picked.node, pin: picked.pin, value: 0.75});
check(!!changed?.ok, `editing: a value in it changed (Settings_on, node ${picked?.node}, ${picked?.pin}: 0.5 -> 0.75)`);
await cmd({cmd: "logicClose"});
const wanted = await until(() => { const c = window.KernStudio.status?.classes; return c?.missing?.includes("settings") && c.missing.includes("SpawnCity") ? c.missing : null; }, 60000);
check(!!wanted, `... the classes of what changed are wanted: ${JSON.stringify(wanted)}`);
const declared = await page.evaluate(() => window.KernStudio.command({cmd: "projectClasses"}));
check(declared.ok && declared.declared > 0 && declared.classes - declared.declared === wanted?.length,
      `... and only those are compiled - the others declared (${declared.classes} classes, ${declared.declared} declared, ${wanted?.length} wanted)`);
check(await until(() => !!window.KernStudio.status?.worldPreview && (window.KernStudio.state.log || []).some(e => /^Compiling the classes of/.test(e[1])), 60000),
      "... compiled in the page while the world stays");
const compiled = await until(() => (window.KernStudio.state.log || []).map(e => e[1]).find(t => /^Compiled the classes of|could not be compiled|still has none/.test(t)), 1800000);
console.log(`  ${compiled}`);
check(/^Compiled the classes of/.test(compiled || ""), "... compiled and loaded into the editor");
const again = await until(since => { const w = window.KernStudio.status?.worldPreview, l = w?.logic; return w?.since !== since && l?.graphs > 30 && l.native === l.graphs && !window.KernStudio.status?.classes ? l : null; }, 300000, since);
check(!!again, `... the changed game's world anew, every Blueprint as its class (${JSON.stringify(again)})`);
const rebuilt = await until(() => { const w = window.KernStudio.status?.worldPreview?.widgets; return w && !w.find(x => x.id === "status"); }, 300000);
check(!!rebuilt, "... and it stands: the drone placed in the city again");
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
const playTier = await page.evaluate(() => window.KernStudio.status?.projectPlay?.logic);
check(playTier?.graphs > 30 && playTier.native === playTier.graphs, `playing, every Blueprint of the game runs as its C++ class (${JSON.stringify(playTier)})`);
const placed = await until(() => { const w = window.KernStudio.status?.projectPlay?.widgets; return w && !w.find(x => x.id === "status"); }, 300000);
let played = 0;
if (placed) await untilHere(async () => (played = await cityShare()) > 0.03, 120000);
await page.screenshot({path: path.join(os.tmpdir(), "spawncity-studio-play.png")}).catch(() => {});
check(!!placed && played > 0.03, `the game stands in the editor and is seen: the city is ${(played * 100).toFixed(1)} % of the picture`);
// On a phone the game is steered with fingers, in the editor's Play as on its own page: the game lays its sticks and
// buttons out (the drone's), the editor draws them and hands every finger on (Chris, 17.12.2026: not steerable).
{
  await cmd({cmd: "device", platform: {fine: false, coarse: true, touchPoints: 5}});
  const size = await page.evaluate(() => { const r = document.querySelector(".vp.active, .vp").getBoundingClientRect(); return {w: r.width, h: r.height}; });
  const finger = (type, id, x, y) => page.evaluate(([type, id, x, y]) => window.KernStudio.engine.touch(type, id, x, y, performance.now()), [type, id, x, y]);
  await finger(0, 3, size.w * 0.5, size.h * 0.5);   // (a finger on free ground: the touch layout comes)
  await finger(2, 3, size.w * 0.5, size.h * 0.5);
  const controls = await until(() => { const t = window.KernStudio.status?.projectPlay?.touch; return t?.move?.size > 0 && t.buttons?.length > 0 && t; }, 30000);
  check(!!controls && (controls.buttons || []).some(b => b.id === "arm"),
        `on a touch device the game shows its controls in the editor: two sticks, ${controls ? controls.buttons.map(b => b.id).join(" ") : "-"}`);
  const drawn = await until(() => document.querySelectorAll(".vp .k-touch .ts").length === 2 && document.querySelectorAll(".vp .k-touch .tb").length > 0, 10000);
  check(!!drawn, "... drawn over the viewport");
  if (controls) {
    // a finger on the left stick, pushed up: the stick is live and deflected
    const cx = controls.move.x + controls.move.size / 2, cy = controls.move.y + controls.move.size / 2;
    await finger(0, 4, cx, cy);
    await finger(1, 4, cx, cy - controls.move.size * 0.3);
    const pushed = await until(() => { const m = window.KernStudio.status?.projectPlay?.touch?.move; return m?.live && m.ky < -0.3 && m; }, 10000);
    check(!!pushed, `a finger on the left stick moves it (${JSON.stringify(pushed || await page.evaluate(() => window.KernStudio.status?.projectPlay?.touch?.move))})`);
    await finger(2, 4, cx, cy - controls.move.size * 0.3);
    check(await until(() => window.KernStudio.status?.projectPlay?.touch?.move?.live === false, 10000), "lifted: the stick is let go");
    // ARM, tapped: the drone's motors are armed (the button says so)
    const arm = controls.buttons.find(b => b.id === "arm");
    await finger(0, 5, arm.x + arm.w / 2, arm.y + arm.h / 2);
    await finger(2, 5, arm.x + arm.w / 2, arm.y + arm.h / 2);
    const armed = await until(label => { const b = (window.KernStudio.status?.projectPlay?.touch?.buttons || []).find(b => b.id === "arm"); return b && (b.on || b.label !== label) && b; }, 10000, arm.label);
    // (when it does not: what the game shows then - its texts and its buttons. The check fails now and then on the CI,
    // also with a tap that the game is sure to see (Input keeps a finger for the frame it came down in); what the
    // game is doing at that moment - its flight controller calibrates after the drone is placed - is not known yet.)
    const shows = armed ? null : await page.evaluate(() => { const p = window.KernStudio.status?.projectPlay || {}; return {widgets: (p.widgets || []).map(w => `${w.id}: ${String(w.text || "").slice(0, 60)}`), buttons: (p.touch?.buttons || []).map(b => `${b.id}=${b.label}${b.on ? "*" : ""}`)}; });
    check(!!armed, `a tap on ARM arms the drone (${JSON.stringify(armed || arm)}${shows ? "; the game shows " + JSON.stringify(shows) : ""})`);
  }
  await cmd({cmd: "device", platform: {fine: true, coarse: false, touchPoints: 0}});
}
check(fetchLines === 0, `the compiler fetches quietly (${fetchLines} progress lines in the console)`);
check(errors.length === 0, `no error in the console${errors.length ? ": " + errors.slice(0, 5).join(" | ") : ""}`);
await browser.close();
console.log(failures ? `${failures} failing` : "SpawnCity plays in the editor with its map");
process.exit(failures ? 1 : 0);
