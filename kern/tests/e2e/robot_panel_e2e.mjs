// Browser end-to-end test of the Roboter panel's first start against the duck's own daemon on the
// virtual duck (Playwright + Chromium; docs/roboter.md "Der erste Start").
//
//   node kern/tests/e2e/robot_panel_e2e.mjs <base-url> <kern_robotd>
//
// Serve the repository root first (python3 -m http.server 8771) with the Studio's build in generated/.
// The test starts `kern_robotd --virtual` itself, opens the Studio's module build, and walks the first
// start as its owner would: the install command before a duck is there, connecting, the checklist's
// steps with the section each one opens, the emergency stop, standing, walking, the weight.
import {createRequire} from "node:module";
import {spawn} from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const {chromium} = await import("playwright").catch(() => createRequire(import.meta.url)("playwright"));
const base = process.argv[2] || "http://127.0.0.1:8771";
const exe = process.argv[3];
if (!exe) { console.error("usage: robot_panel_e2e.mjs <base-url> <kern_robotd>"); process.exit(2); }
let failures = 0;
const annotate = text => { if (process.env.GITHUB_ACTIONS) console.log("::error::" + String(text).replace(/\r?\n/g, " ").slice(0, 900)); };
const check = (ok, what) => { if (!ok) { failures++; console.log("FAIL", what); annotate("robot panel: " + what); } else console.log("ok  ", what); };
const until = async (f, ms = 30000) => { const t0 = Date.now(); for (;;) { if (await f()) return true; if (Date.now() - t0 > ms) return false; await new Promise(r => setTimeout(r, 150)); } };

// The virtual duck: the daemon as on the Radxa, on the HD-1910 simulator (its state in a folder of its own).
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "kern-robot-e2e-"));
const policies = path.join(tmp, "policies");
fs.mkdirSync(policies);
const nets = path.resolve("kern/third_party/microduck");
for (const f of fs.readdirSync(nets)) if (f.endsWith(".onnx")) fs.copyFileSync(path.join(nets, f), path.join(policies, f));
const duck = spawn(exe, ["--virtual", "--http", "0", "--https", "0", "--policies", policies, "--ssh-home", path.join(tmp, "home"), "--site", "https://example.invalid",
  "--web", path.resolve("kern/web"), "--state", path.join(tmp, "state")], {stdio: ["ignore", "pipe", "inherit"]});
let out = "";
duck.stdout.on("data", d => { out += d; });
const stop = () => { try { duck.kill(); } catch { /* gone */ } };
process.on("exit", stop);
process.on("uncaughtException", e => { annotate("robot panel crashed: " + (e?.stack || e)); console.error(e); stop(); process.exit(1); });
process.on("unhandledRejection", e => { annotate("robot panel crashed: " + (e?.stack || e)); console.error(e); stop(); process.exit(1); });
check(await until(() => /http:\/\/0\.0\.0\.0:\d+/.test(out)), "the virtual duck's daemon is up");
const port = Number(out.match(/http:\/\/0\.0\.0\.0:(\d+)/)?.[1]);

// (the page speaks to this computer only - also by its address in the network: no proxy of the environment in between,
// which would carry the page and refuse its WebSocket)
const browser = await chromium.launch({args: ["--use-gl=angle", "--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist", "--no-proxy-server"],
  env: Object.fromEntries(Object.entries(process.env).filter(([name]) => !/proxy/i.test(name)))});
const ctx = await browser.newContext({viewport: {width: 1280, height: 800}});
const page = await ctx.newPage();
const errors = [];
page.on("pageerror", e => errors.push(e.message));
await page.goto(base + "/kern/web/studio/index.html?lang=en");
await page.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
await page.click("#robotBtn");
check(await until(() => page.locator("#robotPanel").isVisible()), "the Roboter panel opens");

const steps = () => page.$$eval("#rbStart .rb-step", rows => rows.map(r => ({
  what: r.querySelector(".rb-found span")?.textContent, done: r.classList.contains("done"), next: r.classList.contains("next"),
  go: r.querySelector("[data-go]")?.dataset.go || null, text: r.querySelector(".tr-note")?.textContent || ""})));
const step = async what => (await steps()).find(s => s.what === what);

// Before a duck is there: the first start is the panel's first section, open, and begins with installing.
check(await page.$eval("#robot .sec", s => s.dataset.rsec === "start" && !s.classList.contains("closed")), "the first start is the panel's first section, open");
let s = await steps();
check(s.length === 2 && s[0].what === "Install Kern on the duck" && s[0].next && !s[0].done && s[1].what === "Connect to the duck",
      "without a duck: install, then connect (" + JSON.stringify(s.map(x => x.what)) + ")");
check(await page.$eval("#rbStart .rb-cmd", e => e.textContent) === "curl -fsSL https://kernengine.de/robot/install.sh | sudo bash -s -- --replace",
      "the install command is there to copy");
check(await page.$eval("#rbStart [data-copy]", b => !b.disabled) && await page.$eval("#rbStart [data-go=link]", b => !b.disabled), "its buttons work without a duck");

// Connecting: both get their tick, the duck's own checklist follows, and exactly one step is the next.
await page.fill("#rbAddress", "127.0.0.1:" + port);
await page.click("#rbConnect");
check(await until(async () => (await steps()).length >= 10), "connected: the duck's checklist is in the first start");
s = await steps();
check(s[0].done && s[1].done && !s[0].text && !s.some(x => x.what === undefined), "installing and connecting are ticked");
check(JSON.stringify(s.slice(2).map(x => x.what)) === JSON.stringify(["Servo zeros", "IMU mounting", "Written for the runtime", "Gamepad", "Emergency stop tried",
      "Stood", "Walked a few steps", "Weighed", "Measure one servo (bench)"]), "the steps in the order to do them (" + JSON.stringify(s.slice(2).map(x => x.what)) + ")");
check(s.filter(x => x.next).length === 1, "exactly one step is the next");
// The virtual duck's calibration: IMU and motion are set, its zeros are not - the zeros are next, and their button opens that section.
const first = s.find(x => x.next);
check(first.what === "Servo zeros" && first.go === "zero" && /zero pose/.test(first.text), "the next step says what to do and where (" + JSON.stringify(first) + ")");
check(await page.$eval('[data-rsec="zero"]', e => e.classList.contains("closed")), "the zero calibration is closed before");
await page.click("#rbStart .rb-step.next [data-go]");
check(await until(() => page.$eval('[data-rsec="zero"]', e => !e.classList.contains("closed"))), "Open opens the step's section");

// What the duck does gets its tick by itself: the emergency stop, standing, walking.
check(!(await step("Emergency stop tried")).done && !(await step("Stood")).done, "not stopped and not stood yet");
// (the virtual duck's zeros stay as they are: the steps after it are done by hand, as an owner may)
await page.evaluate(() => window.KernStudio.robot.go("servos"));
await page.click("#rbHoldAll");
await page.click("#rbRelease");
check(await until(async () => (await step("Emergency stop tried")).done, 15000), "the emergency stop gets its tick by itself");
// "Written for the runtime": the calibration file allows motion (the virtual duck's IMU mount is taken as verified here).
check(!(await step("Written for the runtime")).done, "motion is not allowed yet");
await page.evaluate(() => window.KernStudio.robot.go("file"));
await page.fill("#rbFile", "");   // (so what is edited below is what this Load brings, not an earlier one's answer arriving late)
await page.click("#rbLoad");
check(await until(async () => /motion_enabled/.test(await page.inputValue("#rbFile"))), "the calibration file is read");
await page.fill("#rbFile", (await page.inputValue("#rbFile")).replace(/motion_enabled\s*=\s*false/, "motion_enabled = true").replace(/imu_mount_verified\s*=\s*false/, "imu_mount_verified = true"));
await page.click("#rbSave");
check(await until(async () => (await step("Written for the runtime")).done && (await step("IMU mounting")).done, 15000), "allowing motion in the calibration file gets its tick");
await page.evaluate(() => window.KernStudio.robot.go("walk"));
// (The virtual duck's IMU never moves while its legs do - to the pause when lifted it is a duck held in the air,
// and under velstand, kern_robotd's default, that pause is on: here it is switched off, as for a duck on a stand.)
await page.selectOption("#rbPickup", "off");
await page.click("#rbHoldAll");
await page.click("#rbWalk");
check(await until(async () => (await step("Stood")).done, 30000), "standing on Kern's controller gets its tick (" + await page.locator("#rbWalkState").textContent() + " | " + await page.locator("#toast").textContent() + ")");
await page.$eval("#rbVx", e => { e.value = 0.15; e.dispatchEvent(new Event("input")); });
check(await until(async () => (await step("Walked a few steps")).done, 40000), "walking a few steps gets its tick");
await page.click("#rbWalkStop");

// The weight: beside what the walking network was trained for; a slip of the key is refused; the tick stays after a reload of the overview.
let w = await step("Weighed");
check(!w.done && await page.$eval("#rbWeight", e => e.value) === "", "not weighed yet");
check(/trained for 0\.82 kg/.test(await page.$eval("#rbStart", e => e.textContent)) && /0\.782 kg – 0\.82 kg/.test(await page.$eval("#rbStart", e => e.textContent)),
      "the weight step says what the walking network was trained for and what the build weighs");
await page.fill("#rbWeight", "84");
await page.click("#rbWeightSave");
check(await until(async () => /between 0\.5 and 1\.5/.test(await page.locator("#toast").textContent())), "84 kg is refused, with the reason");
await page.fill("#rbWeight", "0,843");   // (a German comma)
await page.click("#rbWeightSave");
check(await until(async () => (await step("Weighed")).done, 15000), "the weight gets its tick");
const text = await page.$eval("#rbStart", e => e.textContent);
check(/\+23 g \(2\.8 %\)/.test(text) && await page.$eval("#rbWeight", e => e.value) === "0.843", "the difference to the trained weight is said: +23 g (2.8 %)");

// The gamepad is optional: it is never the step that holds the others up.
s = await steps();
check(!s.find(x => x.what === "Gamepad").next, "the gamepad is never the next step");

// In German: the same steps, translated.
await page.goto(base + "/kern/web/studio/index.html?lang=de");
await page.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
await page.click("#robotBtn");
await page.fill("#rbAddress", "127.0.0.1:" + port);
await page.click("#rbConnect");
check(await until(async () => (await steps()).length >= 10), "German: connected");
s = await steps();
check(s[0].what === "Kern auf der Ente installieren" && s.some(x => x.what === "Gewogen" && x.done) && s.some(x => x.what === "Not-Aus ausprobiert" && x.done) &&
      await page.$eval('[data-rsec="start"] .sec-head', e => e.textContent.trim()) === "Erster Start", "German: the first start in German (" + JSON.stringify(s.map(x => x.what)) + ")");
check(errors.length === 0, "no page errors" + (errors.length ? ": " + errors.join(" | ") : ""));

// How the duck is reached (docs/roboter.md "Zugang"): one opens the duck's own page - the link its installer prints.
// It is Kern Studio as the duck serves it (the single file, as install_robotd.sh puts it there); it knows it is a
// duck's, opens the Roboter panel and connects by itself. From the network the duck asks for its key: the link
// carries it (#key=), the page keeps it for the duck and takes it out of the address bar.
{
  stop();
  const web = path.join(tmp, "web"), key = "abcd-efgh-2345";
  fs.mkdirSync(path.join(web, "editor"), {recursive: true});
  fs.copyFileSync(path.resolve("generated/studio.html"), path.join(web, "editor/index.html"));
  const own = spawn(exe, ["--virtual", "--http", "0", "--https", "-1", "--policies", policies, "--ssh-home", path.join(tmp, "home"), "--site", "https://example.invalid",
    "--web", web, "--state", path.join(tmp, "state-own")], {stdio: ["ignore", "pipe", "inherit"], env: {...process.env, KERN_ROBOT_KEY: key}});
  let said = "";
  own.stdout.on("data", d => { said += d; });
  process.on("exit", () => { try { own.kill(); } catch { /* gone */ } });
  check(await until(() => /http:\/\/0\.0\.0\.0:\d+/.test(said)), "the duck with a key is up");
  const p = Number(said.match(/http:\/\/0\.0\.0\.0:(\d+)/)?.[1]);
  const connected = pg => until(async () => /Virtual duck on /.test(await pg.locator("#rbStatus").textContent().catch(() => "")), 60000);
  // on the board itself (where Tailscale Serve hands the tailnet's devices on): no key, nothing to type
  const board = await ctx.newPage();
  board.on("pageerror", e => errors.push(e.message));
  await board.goto(`http://127.0.0.1:${p}/?lang=en`);
  await board.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
  check(await until(() => board.locator("#robotPanel").isVisible()) && await connected(board), "the duck's own page opens the Roboter panel and connects by itself");
  check(await board.locator("#rbAddress").inputValue() === `127.0.0.1:${p}`, "... to the duck it comes from");
  await board.close();
  // from the network: the duck's address there
  const mine = Object.values(os.networkInterfaces()).flat().find(a => a && a.family === "IPv4" && !a.internal)?.address;
  check(!!mine, `this computer has an address in a network to come from (${mine})`);
  if (mine) {
    // without the key: the page says what to do, and does not ask again and again
    const far = await browser.newContext({viewport: {width: 1280, height: 800}});
    const plain = await far.newPage();
    plain.on("pageerror", e => errors.push(e.message));
    await plain.goto(`http://${mine}:${p}/?lang=en`);
    await plain.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
    check(await until(async () => /This duck asks for its key/.test(await plain.locator("#rbStatus").textContent().catch(() => ""))) && await plain.locator("#rbKey").isVisible(),
          "from the network without the key: the page says that the duck asks for it, and where the link is");
    // the key typed (or the whole link pasted) connects, and is kept
    await plain.fill("#rbKey", `http://${mine}:${p}/#key=${key}`);
    await plain.click("#rbConnect");
    check(await connected(plain) && await plain.locator("#rbKey").isHidden(), "the link pasted into the key's field connects");
    const links = await plain.$$eval("#rbShare code", c => c.map(e => e.textContent));
    check(links.length === 1 && links[0] === `http://${mine}:${p}/#key=${key}`, `the panel gives the link for another device (${JSON.stringify(links)})`);
    await plain.close();
    await far.close();
    // the installer's link on a new device: connected, the key out of the address bar, and still there after a reload
    const fresh = await browser.newContext({viewport: {width: 390, height: 780}});
    const phone = await fresh.newPage();
    phone.on("pageerror", e => errors.push(e.message));
    await phone.goto(`http://${mine}:${p}/?lang=en#key=${key}`);
    await phone.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
    check(await connected(phone), "the installer's link on a new device (a phone's size): connected, nothing typed");
    check(!phone.url().includes(key), `the key does not stay in the address bar (${phone.url().replace(key, "<key>")})`);
    await phone.reload();
    await phone.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
    check(await connected(phone), "... and after a reload the device still has the duck");
    await phone.close();
    await fresh.close();
  }
  // On a phone the servos' rows are a finger's, and keep their place whatever the live lines above them show (Chris,
  // 24.12.2026: the row with + and - jumped as the readings above it changed length, and ran over the panel's edge).
  {
    const small = await browser.newContext({viewport: {width: 390, height: 780}, hasTouch: true, isMobile: true});
    const pg = await small.newPage();
    pg.on("pageerror", e => errors.push(e.message));
    await pg.goto(`http://127.0.0.1:${p}/?lang=en`);
    await pg.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
    await connected(pg);
    await pg.waitForFunction(() => document.querySelectorAll("#rbRows [data-id]:not(.off)").length === 15, null, {timeout: 60000});
    await pg.evaluate(() => { if (!document.querySelector("#main").classList.contains("panels-open")) document.querySelector("#panelsBtn").click(); });
    await pg.evaluate(() => document.querySelector("#rbRows").scrollIntoView({block: "center"}));
    const m = await pg.evaluate(() => {
      const panel = document.querySelector("#robot"), imu = document.querySelector("#rbImu"), rows = document.querySelector("#rbRows"), row = rows.querySelector('[data-id="12"]');
      const edge = panel.getBoundingClientRect();
      const outside = [...row.children].filter(c => { const r = c.getBoundingClientRect(); return r.width > 0 && (r.right > edge.right + 0.5 || r.left < edge.left - 0.5); }).length;
      const buttons = [...row.querySelectorAll("button")].map(b => { const r = b.getBoundingClientRect(); return [Math.round(r.width), Math.round(r.height)]; });
      // the live line with the shortest and the longest it can say (robot.mjs renderRows: a sign and the same digits)
      const was = imu.textContent, places = [];
      for (const text of [was, "IMU board: no answer", "IMU gravity -1.00 -1.00 -1.00 (settling)\n    gyro    -2000.0 -2000.0 -2000.0 °/s", "IMU gravity +0.00 +0.00 -1.00\n    gyro      +0.0   +0.0   +0.0 °/s"]) {
        imu.textContent = text;
        places.push([imu.getBoundingClientRect().height, rows.getBoundingClientRect().top, row.getBoundingClientRect().top, imu.scrollWidth - imu.clientWidth].join("/"));
      }
      imu.textContent = was;
      return {outside, sideways: panel.scrollWidth - panel.clientWidth, buttons, places, lines: was.split("\n").length};
    });
    check(m.outside === 0 && m.sideways === 0, `a phone: a servo's row fits the panel (${m.outside} cells outside, ${m.sideways} px sideways)`);
    check(m.buttons.length === 4 && m.buttons.every(([w, h]) => w >= 44 && h >= 36), `... its buttons are a finger's (${m.buttons.map(b => b.join("x")).join(", ")})`);
    check(m.lines === 2 && new Set(m.places).size === 1 && m.places[0].endsWith("/0"), `... and the rows keep their place whatever the IMU line says (${[...new Set(m.places)].join(" | ")})`);
    await pg.close();
    await small.close();
  }
  check(errors.length === 0, "no page errors on the duck's own page" + (errors.length ? ": " + errors.join(" | ") : ""));
  try { own.kill(); } catch { /* gone */ }
}

await browser.close();
stop();
console.log(failures ? `${failures} FAILED` : "robot panel: passed");
process.exit(failures ? 1 : 0);
