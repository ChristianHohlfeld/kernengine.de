// The addresses of SpawnCity on the page, opened as a player opens them (Playwright + Chromium): each loads without an error
// in the console, without an uncaught error and without a file of the page that is not there (a status of 400 or more) -
// and START starts the game the same way.
// Run in the page as it is published (kern/games/spawncity/tools/site.sh lays it out):
//
//   SC_ROOT=<the page's folder> node kern/games/spawncity/tests/pages_check.mjs
//
// (/spawncity is /spawncity.html on GitHub Pages; python's server does not do that - the test opens /spawncity.html.)
// Offline (?offline=1): no map data from outside - what is checked is the page's own.
import {createRequire} from "node:module";
import {spawn} from "node:child_process";
import path from "node:path";
const {chromium} = await import("playwright").catch(() => createRequire(import.meta.url)("playwright"));
const root = path.resolve(process.env.SC_ROOT || ".");
const port = 8500 + Math.floor(Math.random() * 200);
const server = spawn("python3", ["-m", "http.server", String(port), "--bind", "127.0.0.1"], {cwd: root, stdio: "ignore"});
process.on("exit", () => { try { server.kill(); } catch {} });
await new Promise(r => setTimeout(r, 800));
const base = `http://127.0.0.1:${port}`;
const pages = ["/spawncity.html", "/spawncity/", "/kern/games/spawncity/web/", "/kern/games/spawncity/web/spawncity.html"];
// (the game's own pages are opened once more with their title (?menu=1 - an automated browser skips it) and START is
// pressed, as a player presses it; the two addresses that lead to the game lose what is asked of them on the way)
const started = ["/kern/games/spawncity/web/", "/kern/games/spawncity/web/spawncity.html"];
const browser = await chromium.launch({args: ["--use-gl=swiftshader", "--enable-unsafe-swiftshader", "--autoplay-policy=no-user-gesture-required"]});
let failures = 0;
for (const [address, press] of [...pages.map(a => [a, false]), ...started.map(a => [a, true])]) {
  const page = await browser.newPage();
  const wrong = [];
  // (a file that does not load is told by its address below - the page's own; what the page asks of other hosts - map
  // tiles, elevation, imagery after a redirect that keeps no ?offline - is not the page's file)
  page.on("console", m => { if (m.type() === "error" && !/^Failed to load resource/.test(m.text())) wrong.push(`console: ${m.text()}`); });
  // (a fetch the page itself breaks off - the music, streamed, when the page goes on - is no missing file: that one has
  // its status above)
  page.on("requestfailed", r => {
    if (r.url().startsWith(base) && r.failure()?.errorText !== "net::ERR_ABORTED") wrong.push(`failed ${r.url().slice(base.length)}: ${r.failure()?.errorText}`);
  });
  page.on("pageerror", e => wrong.push(`uncaught: ${e.message}`));
  page.on("response", r => { if (r.url().startsWith(base) && r.status() >= 400) wrong.push(`${r.status()} ${r.url().slice(base.length)}`); });
  await page.goto(`${base}${address}?offline=1${press ? "&menu=1" : ""}`, {waitUntil: "load", timeout: 60000}).catch(e => wrong.push(`load: ${e.message}`));
  await page.waitForTimeout(8000);
  const at = page.url().slice(base.length);
  const canvas = await page.evaluate(() => !!document.querySelector("canvas")).catch(() => false);
  if (!canvas) wrong.push("no canvas: the game did not start");
  // (START, as a player presses it: the game starts without an error - asking for the pointer lock among it; the visible
  // one: the original's page keeps a START of its own, hidden)
  if (press && canvas) {
    const start = page.locator("button:visible", {hasText: /^\s*START\s*$/}).first();
    if (await start.waitFor({state: "visible", timeout: 30000}).then(() => true, () => false)) {
      await start.click({timeout: 10000}).catch(e => wrong.push(`START: ${e.message.split("\n")[0]}`));
      await page.waitForTimeout(6000);
    } else wrong.push("no START: the title screen did not come");
  }
  console.log(`${wrong.length ? "FAIL" : "ok  "} ${address}${press ? " (title, START)" : ""}${at.split("?")[0] !== address ? ` (-> ${at.split("?")[0]})` : ""}`);
  for (const w of wrong) console.log(`       ${w}`);
  failures += wrong.length ? 1 : 0;
  await page.close();
}
await browser.close();
console.log(`${pages.length} addresses, ${started.length} started from their title, ${failures} failing`);
process.exit(failures ? 1 : 0);
