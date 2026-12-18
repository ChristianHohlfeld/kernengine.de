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

const browser = await chromium.launch({args: ["--use-gl=angle", "--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]});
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

await browser.close();
stop();
console.log(failures ? `${failures} FAILED` : "robot panel: passed");
process.exit(failures ? 1 : 0);
