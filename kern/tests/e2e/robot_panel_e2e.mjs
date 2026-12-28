// Browser end-to-end test of the Roboter panel's first start against the duck's own daemon on the
// virtual duck (Playwright + Chromium; docs/roboter.md "Der erste Start").
//
//   node kern/tests/e2e/robot_panel_e2e.mjs <base-url> <kern_robotd> [panel|access]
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
const part = process.argv[4] || "";
if (!exe || !["", "panel", "access"].includes(part)) { console.error("usage: robot_panel_e2e.mjs <base-url> <kern_robotd> [panel|access]"); process.exit(2); }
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
// A board whose Tailscale is not logged in yet stands in for Tailscale (as in robot_daemon_test.py): "up" says the
// link to open and waits until the board was logged in (the file logged-in), then the board has its name in a tailnet.
const tsBin = path.join(tmp, "ts-bin"), tsOut = path.join(tmp, "ts-out");
fs.mkdirSync(tsBin); fs.mkdirSync(tsOut);
fs.writeFileSync(path.join(tsBin, "tailscale"), `#!/bin/sh
in_tailnet() { [ -f "$FAKE_OUT/logged-in" ]; }
case "$*" in
  "status") in_tailnet || { echo "Logged out."; exit 1; }; echo "100.64.0.7  duck-test  linux  -"; exit 0 ;;
  "up") printf '\\nTo authenticate, visit:\\n\\n\\thttps://login.tailscale.com/a/1a2b3c4d\\n\\n'
        n=0; while ! in_tailnet && [ $n -lt 600 ]; do sleep 0.1; n=$((n + 1)); done; in_tailnet || exit 1; exit 0 ;;
  "status --json") printf '{\\n  "Self": {\\n    "DNSName": "duck-test.tail0000.ts.net."\\n  }\\n}\\n'; exit 0 ;;
  "serve status") echo "No serve config"; exit 0 ;;
  serve*) exit 0 ;;
esac
`, {mode: 0o755});
// The ducks of this test read no gamepad of the computer they run on (KERN_ROBOT_PAD): what a computer reports as a
// joystick would drive them. (The first whole run of this test on the CI: from the card's Start on the duck was told to
// walk before anything was touched, and the first start's Gamepad had its tick. What the computer has is said here.)
process.env.KERN_ROBOT_PAD = "none";
{
  let sticks = [];
  try { sticks = fs.readdirSync("/dev/input").filter(n => /^js\d+$/.test(n)); } catch { /* no input devices at all */ }
  let names = "";
  try { names = fs.readFileSync("/proc/bus/input/devices", "utf8").split("\n\n").filter(d => /Handlers=.*\bjs\d/.test(d)).map(d => d.match(/Name="([^"]*)"/)?.[1] || "?").join(", "); } catch { /* not readable here */ }
  console.log(`note this computer's joysticks: ${sticks.length ? sticks.join(" ") + (names ? " (" + names + ")" : "") : "none"}`);
}
const duck = spawn(exe, ["--virtual", "--http", "0", "--https", "0", "--policies", policies, "--ssh-home", path.join(tmp, "home"), "--site", "https://example.invalid",
  "--web", path.resolve("kern/web"), "--state", path.join(tmp, "state")], {stdio: ["ignore", "pipe", "inherit"], env: {...process.env, PATH: `${tsBin}:${process.env.PATH}`, FAKE_OUT: tsOut, KERN_DUCK: path.resolve("kern/tools/kern-duck")}});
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
page.on("pageerror", e => errors.push(String(e.stack || e.message).split("\n").slice(0, 4).join(" | ")));
/// Kern Studio is up on `pg` (window.KernStudio) - and when it is not within three minutes, the test says what the
/// page did meanwhile: where it went, what it asked for and never got an answer to, what it logged, what it shows.
/// (A page from the network that never started was seen once on the CI, with nothing to tell why.)
function watched(pg) {
  const seen = {went: [], open: new Map(), said: []};
  const at = () => `${((Date.now() - seen.t0) / 1000).toFixed(1)}s`;
  seen.t0 = Date.now();
  pg.on("framenavigated", f => { if (f === pg.mainFrame()) seen.went.push(`${at()} ${f.url().replace(/key=[^&#]*/, "key=...")}`); });
  pg.on("request", r => seen.open.set(r, `${at()} ${r.method()} ${new URL(r.url()).pathname}`));
  pg.on("requestfinished", r => seen.open.delete(r));
  pg.on("requestfailed", r => { seen.open.delete(r); seen.said.push(`${at()} failed ${new URL(r.url()).pathname}: ${r.failure()?.errorText}`); });
  pg.on("console", m => { if (m.type() === "error" || m.type() === "warning") seen.said.push(`${at()} ${m.type()} ${m.text().slice(0, 200)}`); });
  pg.on("pageerror", e => seen.said.push(`${at()} pageerror ${String(e.message).slice(0, 200)}`));
  pg.kernSeen = seen;
  return pg;
}
async function studioUp(pg, what) {
  try {
    await pg.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
  } catch (e) {
    const seen = pg.kernSeen || {went: [], open: new Map(), said: []};
    const shows = await pg.evaluate(() => ({text: document.body?.innerText.slice(0, 160).replace(/\s+/g, " "), secure: isSecureContext, ready: document.readyState,
      splash: !!document.getElementById("splash") && !document.getElementById("splash").hidden})).catch(x => ({error: String(x.message).slice(0, 120)}));
    const told = `Kern Studio did not start (${what}). Went: ${seen.went.join(" -> ") || "nowhere"}. Asked and not answered: ${[...seen.open.values()].slice(0, 12).join(", ") || "nothing"}. ` +
                 `Said: ${seen.said.slice(-12).join(" | ") || "nothing"}. Shows: ${JSON.stringify(shows)}`;
    console.log("FAIL", told);
    annotate("robot panel: " + told);
    throw e;
  }
}
// The two halves (the CI runs them side by side): the first start in the panel, and how the duck is reached, calibrated and
// updated. Each opens its own pages; without a third argument both run.
if (part !== "access") {
  watched(page);
  await page.goto(base + "/kern/web/studio/index.html?lang=en");
  await studioUp(page, "the module page");
  await page.click("#robotBtn");
  check(await until(() => page.locator("#robotPanel").isVisible()), "the Roboter panel opens");

  const steps = () => page.$$eval("#rbStart .rb-step", rows => rows.map(r => ({
    what: r.querySelector(".rb-found span")?.textContent, done: r.classList.contains("done"), next: r.classList.contains("next"),
    go: [...r.querySelectorAll("[data-go]")].map(b => b.dataset.go).join(",") || null, text: r.querySelector(".tr-note, .rb-how")?.textContent || "",
    list: r.querySelectorAll(".rb-how li").length})));
  const step = async what => (await steps()).find(s => s.what === what);

  // Before a duck is there: the first start is the panel's first section, open, and begins with installing.
  check(await page.$eval("#robot .sec", s => s.dataset.rsec === "start" && !s.classList.contains("closed")), "the first start is the panel's first section, open");
  let s = await steps();
  check(s.length === 2 && s[0].what === "Install Kern on the duck" && s[0].next && !s[0].done && s[1].what === "Connect to the duck",
        "without a duck: install, then connect (" + JSON.stringify(s.map(x => x.what)) + ")");
  check(await page.$eval("#rbStart .rb-cmd", e => e.textContent) === "curl -fsSL https://kernengine.de/robot/install.sh | sudo bash -s -- --replace",
        "the install command is there to copy");
  check(await page.$eval("#rbStart [data-copy]", b => !b.disabled) && await page.$eval("#rbStart [data-go=link]", b => !b.disabled), "its buttons work without a duck");
  // What one uses with a duck that is set up is what the panel shows; setting up and tools are behind one button.
  const shown = () => page.$$eval("#robot > .sec", s => s.filter(e => getComputedStyle(e).display !== "none").map(e => e.dataset.rsec));
  check(JSON.stringify(await shown()) === JSON.stringify(["start", "calib", "link", "walk", "pad", "camera", "audio", "power"]) &&
        /^Setting up and tools \(\d+\)$/.test(await page.textContent("#rbMore")), "the panel shows the everyday sections; setting up and tools wait behind one button (" + (await shown()).join(" ") + ")");
  await page.click("#rbMore");
  check((await shown()).length >= 20 && /^Hide setting up and tools$/.test(await page.textContent("#rbMore")), "one press shows them all (" + (await shown()).length + " sections)");
  await page.click("#rbMore");
  check((await shown()).length === 8, "... and one hides them again");
  // The card at the top: the duck in one sentence, and Start, Stop, Release all. Without a duck nothing to press.
  const card = () => page.$eval("#rbCard", c => ({state: c.querySelector("#rbCardState").textContent, dot: c.querySelector("#rbDot").className.replace("rb-dot", "").trim(),
    name: c.querySelector("#rbCardName").textContent, battery: c.querySelector("#rbCardBattery").textContent,
    go: !c.querySelector("#rbGo").disabled, halt: !c.querySelector("#rbHalt").disabled, free: !c.querySelector("#rbFree").disabled}));
  let c = await card();
  // (the card in its holder, which keeps it at the panel's top)
  check(await page.$eval("#robot > :first-child", e => e.firstElementChild?.id === "rbCard") && !c.go && !c.halt && !c.free && c.dot === "off" && c.state.length > 0,
        "the card is the panel's first thing; without a duck it says so and nothing can be pressed (" + JSON.stringify(c) + ")");

  // Connecting: both get their tick, the duck's own checklist follows, and exactly one step is the next.
  await page.fill("#rbAddress", "127.0.0.1:" + port);
  await page.click("#rbConnect");
  check(await until(async () => (await steps()).length >= 10), "connected: the duck's checklist is in the first start");
  s = await steps();
  check(s[0].done && s[1].done && !s[0].text && !s.some(x => x.what === undefined), "installing and connecting are ticked");
  check(JSON.stringify(s.slice(2).map(x => x.what)) === JSON.stringify(["Servo zeros", "IMU mounting", "Motion allowed", "Gamepad", "Emergency stop tried",
        "Weighed", "Stood", "Walked a few steps", "Measure one servo (bench)"]), "the steps in the order to do them (" + JSON.stringify(s.slice(2).map(x => x.what)) + ")");
  check(s.filter(x => x.next).length === 1, "exactly one step is the next");
  check(await until(async () => /V · \d+ %/.test((await card()).battery)), "connected: the card names the duck and its battery");
  c = await card();
  check(/^Virtual duck · 127\.0\.0\.1:/.test(c.name) && /Set it up first/.test(c.state) && !c.go && c.free, "a duck that may not move yet: the card says to set it up first, Start is off (" + JSON.stringify(c) + ")");
  // An open duck - as it is installed - is secured from here: one press, the duck makes its key, this device keeps it.
  await page.evaluate(() => document.querySelector("#rbAccess").closest(".sec").classList.remove("closed"));
  check(await page.locator("#rbSecure").isVisible() && await page.locator("#rbNewKey").isHidden() && /^Open: anyone/.test(await page.textContent("#rbAccessNote")),
        "an open duck says that anyone in its network can drive it, with the button that secures it");
  await page.click("#rbSecure");
  check(await until(async () => /^Secured:/.test(await page.textContent("#rbAccessNote"))) && await page.locator("#rbNewKey").isVisible() && await page.locator("#rbSecure").isHidden(),
        "Secure it: the duck is secured, and the button now offers a new key");
  const kept = () => page.evaluate(() => Object.values(JSON.parse(localStorage.getItem("kern-studio.robot-keys.v1") || "{}"))[0] || "");
  const firstKey = await kept();
  check(/^[a-z2-7]{4}-[a-z2-7]{4}-[a-z2-7]{4}$/.test(firstKey), "this device keeps the duck's key");
  await page.click("#rbNewKey");
  check(await until(async () => { const k = await kept(); return k !== firstKey && /^[a-z2-7]{4}-/.test(k); }), "New key: another key, kept here");
  // Tailscale from the panel: one press, Tailscale's login as a link to open, and the duck is reached from anywhere.
  check(await page.locator("#rbTsGo").isVisible() && /One press sets it up on the board/.test(await page.textContent("#rbTsNote")), "a duck outside a tailnet: the panel offers to set Tailscale up, with one button");
  await page.click("#rbTsGo");
  check(await until(() => page.locator("#rbTsLogin").isVisible(), 20000) && await page.getAttribute("#rbTsLogin", "href") === "https://login.tailscale.com/a/1a2b3c4d" &&
        /open the link and log the board in/.test(await page.textContent("#rbTsNote")) && await page.locator("#rbTsGo").isHidden(),
        "the set-up runs on the board, and Tailscale's login is a link in the panel (" + await page.textContent("#rbTsNote") + ")");
  fs.writeFileSync(path.join(tsOut, "logged-in"), "");   // (its owner opened the link and logged the board in)
  check(await until(async () => /^From anywhere, for the devices of your tailnet/.test(await page.textContent("#rbTsNote")), 20000) && await page.locator("#rbTsLogin").isHidden(),
        "logged in: the panel says the duck is reached from anywhere");
  check((await page.$$eval("#rbShare code", c => c.map(e => e.textContent))).includes("https://duck-test.tail0000.ts.net/"), "... and gives the tailnet's link for other devices");
  // The virtual duck's calibration: IMU and motion are set, its zeros are not - the zeros are next, and their button opens that section.
  const first = s.find(x => x.next);
  check(first.what === "Servo zeros" && first.go === "calib" && /joint by joint, with a picture/.test(first.text), "the next step says what to do and where: one button (" + JSON.stringify(first) + ")");
  await page.$eval('[data-rsec="calib"]', e => e.classList.add("closed"));
  await page.click('#rbStart .rb-step.next [data-go="calib"]');
  check(await until(() => page.$eval('[data-rsec="calib"]', e => !e.classList.contains("closed"))), "Open opens the step's section");
  // (by hand it goes too - a tool, that opens with setting up and tools)
  check(await page.$eval('[data-rsec="zero"]', e => e.classList.contains("closed")), "the zero calibration by hand is closed before");
  await page.evaluate(() => window.KernStudio.robot.go("zero"));
  check(await until(() => page.$eval('[data-rsec="zero"]', e => !e.classList.contains("closed"))) && (await shown()).includes("zero") && (await shown()).length >= 20, "... a tool is shown with setting up and tools");

  // What the duck does gets its tick by itself: the emergency stop, standing, walking.
  check(!(await step("Emergency stop tried")).done && !(await step("Stood")).done, "not stopped and not stood yet");
  // (the virtual duck's zeros stay as they are: the steps after it are done by hand, as an owner may)
  await page.evaluate(() => window.KernStudio.robot.go("servos"));
  await page.click("#rbHoldAll");
  await page.click("#rbRelease");
  check(await until(async () => (await step("Emergency stop tried")).done, 15000), "the emergency stop gets its tick by itself");
  // "Motion allowed": the calibration file allows motion (the virtual duck's zeros and IMU mount are taken as done here).
  check(!(await step("Motion allowed")).done, "motion is not allowed yet");
  await page.evaluate(() => window.KernStudio.robot.go("file"));
  await page.fill("#rbFile", "");   // (so what is edited below is what this Load brings, not an earlier one's answer arriving late)
  await page.click("#rbLoad");
  check(await until(async () => /motion_enabled/.test(await page.inputValue("#rbFile"))), "the calibration file is read");
  await page.fill("#rbFile", (await page.inputValue("#rbFile")).replace(/imu_mount_verified\s*=\s*false/, "imu_mount_verified = true").replace(/\bcalibrated\s*=\s*false/g, "calibrated = true"));
  await page.click("#rbSave");
  check(await until(async () => (await step("IMU mounting")).done && (await step("Servo zeros")).done, 15000) && !(await step("Motion allowed")).done, "zeros and the IMU's mount taken as done: motion is still not allowed");
  // (allowing motion is one press in the first start - the step's button, once zeros and IMU are done; nobody edits the file for it)
  await page.evaluate(() => window.KernStudio.robot.go("start"));
  check(await until(() => page.locator("#rbStart [data-allow]").isVisible()), "the first start offers to allow motion, by a button");
  await page.click("#rbStart [data-allow]");
  check(await until(async () => (await step("Motion allowed")).done && (await step("IMU mounting")).done, 15000), "allowing motion in the calibration file gets its tick");
  await page.evaluate(() => window.KernStudio.robot.go("walk"));
  // (The virtual duck's IMU never moves while its legs do - to the pause when lifted it is a duck held in the air,
  // and while it stands that pause is on: here it is switched off, as for a duck on a stand.)
  await page.selectOption("#rbPickup", "off");
  await page.click("#rbHoldAll");
  await page.click("#rbWalk");
  check(await until(async () => (await step("Stood")).done, 30000), "standing on Kern's controller gets its tick (" + await page.locator("#rbWalkState").textContent() + " | " + await page.locator("#toast").textContent() + ")");
  await page.$eval("#rbVx", e => { e.value = 0.3; e.dispatchEvent(new Event("input")); });
  check(await until(async () => (await step("Walked a few steps")).done, 40000), "walking a few steps gets its tick");
  // (a command to go lasts half a second and the page renews it; on a page that draws a frame or two a second it lapses now and then)
  check(await until(async () => { c = await card(); return /^Walks\./.test(c.state) && c.dot === "on" && !c.go && c.halt; }, 15000), "while it walks the card says so, Stop is on, Start off (" + JSON.stringify(c) + ")");
  await page.click("#rbWalkStop");
  // Start and Stop on the card: one press and the duck rises and stands on its controller; one press and the controller lets go.
  check(await until(async () => { const k = await card(); return /^Stands still \(servos held\)/.test(k.state) && k.go && !k.halt && k.dot === "idle"; }, 15000),
        "stopped: the card says it stands still, Start is on (" + JSON.stringify(await card()) + ")");
  check(!(await page.locator("#rbStick").isVisible()), "the card has no stick while the controller does not have the duck");
  await page.click("#rbGo");
  check(await until(async () => { const k = await card(); return /^Stands\. Ready to walk\./.test(k.state) && k.halt && !k.go && k.dot === "on"; }, 30000),
        "Start: the duck rises and stands on its controller (" + JSON.stringify(await card()) + ")");
  // The card's stick: dragged, the duck walks; let go, it stands - without opening a section. It is not a gamepad to the
  // first start, and the card stays at the panel's top however far the panel is scrolled: Stop is always there.
  {
    check(await until(() => page.locator("#rbStick").isVisible()), "on its controller the card shows a stick");
    const pad = await page.locator("#rbStick").boundingBox(), mx = pad.x + pad.width / 2, my = pad.y + pad.height / 2;
    // What the duck is told is seen through a connection of the test's own, not on the card: the daemon lets go of a
    // page's stick half a second after its last message, and the page sends when it is its turn - on software GL, this
    // test's renderer, that is not ten times a second (measured in a workspace with two cores: 9 to 14 messages in 1.1
    // to 3.7 s of holding, and this check on the card's text failed once in three runs): the duck walks in pieces there,
    // and the card's text of an instant says either. (That the card says "Walks." is checked above, with the sliders.)
    const told = [];
    const watch = new WebSocket(`ws://127.0.0.1:${port}/robot/ws`);
    await new Promise((done, failed) => { watch.onopen = done; watch.onerror = () => failed(new Error("the test's own connection to the duck")); });
    watch.onmessage = e => { const m = JSON.parse(e.data); if (m.t === "state") told.push([Date.now(), !!m.commanded]); };
    watch.send(JSON.stringify({seq: 1, op: "telemetry", on: true}));
    check(await until(() => told.length > 3) && told.every(([, on]) => !on), "(before the stick is touched the duck is told nothing)");
    await page.mouse.move(mx, my);
    await page.mouse.down();
    await page.mouse.move(mx, my - 30, {steps: 4});
    check(await until(() => told.some(([, on]) => on), 15000) && await page.$eval("#rbStick", e => e.classList.contains("held")), "the stick pushed forward: the duck is told to walk");
    await page.$eval("#robotPanel", e => { for (let n = e.querySelector("#robot"); n && n !== e.parentElement; n = n.parentElement) n.scrollTop = 1e6; });
    const top = await page.$eval("#robotPanel", e => e.getBoundingClientRect().top);
    const halt = await page.locator("#rbHalt").boundingBox();
    check(await page.$eval("#robotPanel", e => [e, ...e.querySelectorAll("*")].some(n => n.scrollTop > 100)) && halt && halt.y >= top && halt.y + halt.height <= 800,
          `the panel scrolled to its end: the card with Stop stays at its top (${JSON.stringify(halt)})`);
    await page.mouse.up();
    // (let go: the stick's rest is sent at once; from then on nothing tells the duck to walk)
    check(await until(async () => !(await page.$eval("#rbStick", e => e.classList.contains("held")))), "the stick let go is at rest");
    await new Promise(r => setTimeout(r, 1000));
    const since = Date.now();
    await new Promise(r => setTimeout(r, 2000));
    const after = told.filter(([at]) => at >= since);
    check(after.length > 10 && after.every(([, on]) => !on), `... and the duck stands: told nothing for two seconds (${after.filter(([, on]) => on).length} of ${after.length} said walk)`);
    watch.close();
    check(await until(async () => /^Stands\. Ready to walk\./.test((await card()).state), 15000), "the card says that it stands, ready (" + JSON.stringify(await card()) + ")");
    check(!(await step("Gamepad")).done, "the stick is not the gamepad of the first start");
    await page.$eval("#robotPanel", e => { for (const n of [e, ...e.querySelectorAll("*")]) n.scrollTop = 0; });
  }
  await page.click("#rbHalt");
  check(await until(async () => /^Stands still/.test((await card()).state), 15000), "Stop: the controller lets go, the duck stands");
  check(!(await page.locator("#rbStick").isVisible()), "... and the stick is gone with it");
  // Release all is the emergency stop; Start after it holds the servos again first, then rises.
  await page.click("#rbFree");
  check(await until(async () => { const k = await card(); return /^Everything released/.test(k.state) && k.go; }, 15000), "Release all: the card says that everything is free (" + JSON.stringify(await card()) + ")");
  await page.click("#rbGo");
  check(await until(async () => /^Stands\. Ready to walk\./.test((await card()).state), 30000), "Start after a release holds the servos again and rises (" + JSON.stringify(await card()) + ")");
  await page.click("#rbHalt");
  check(await until(async () => /^Stands still/.test((await card()).state), 15000), "... and Stop again");

  // One device has the duck's controls (docs/roboter.md "Ein Gerät steuert"): a second one that opens the same duck
  // watches - its card says so, Start is off, Stop stays -, is refused in plain words, and takes over by one button.
  {
    await page.click("#rbGo");
    check(await until(async () => /^Stands\. Ready to walk\./.test((await card()).state), 30000), "(the first device has the duck standing on its controller)");
    const second = await browser.newContext({viewport: {width: 1280, height: 800}});
    const other = await second.newPage();
    await other.goto(base + `/kern/web/studio/index.html?lang=en&robot=127.0.0.1:${port}`);
    await other.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
    const seen = () => other.$eval("#rbCard", c => ({state: c.querySelector("#rbCardState").textContent, go: !c.querySelector("#rbGo").disabled, halt: !c.querySelector("#rbHalt").disabled,
      free: !c.querySelector("#rbFree").disabled, take: !c.querySelector("#rbTake").hidden, stick: !c.querySelector("#rbStick").hidden}));
    check(await until(async () => { const k = await seen(); return /^Another device has the duck's controls\./.test(k.state) && !k.go && k.halt && k.free && k.take && !k.stick; }, 60000),
          "a second device watches: its card says who drives, Start is off, Stop and Release all stay, no stick (" + JSON.stringify(await seen().catch(() => null)) + ")");
    await other.evaluate(() => window.KernStudio.robot.go("walk"));
    await other.click("#rbWalk");
    check(await until(async () => /Another device has the duck's controls\. Take over/.test(await other.locator("#toast").textContent().catch(() => ""))), "what it asks of the duck is refused in plain words (" + await other.locator("#toast").textContent() + ")");
    check(/^Stands\. Ready to walk\./.test((await card()).state) && !(await page.locator("#rbTake").isVisible()), "the first device goes on driving");
    await other.click("#rbTake");
    check(await until(async () => { const k = await seen(); return /^Stands\. Ready to walk\./.test(k.state) && !k.take && k.stick; }, 15000), "Take over: the second device drives (" + JSON.stringify(await seen()) + ")");
    check(await until(async () => /^Another device has the duck's controls\./.test((await card()).state) && await page.locator("#rbTake").isVisible() && !(await page.locator("#rbStick").isVisible()), 15000),
          "... and the first one watches (" + JSON.stringify(await card()) + ")");
    // the watching device may stop; and when the driving one is gone, the controls are free again
    await page.click("#rbHalt");
    check(await until(async () => /Stands still/.test((await seen()).state), 15000), "the watching device stops the duck (" + JSON.stringify(await seen()) + ")");
    await other.close();
    await second.close();
    check(await until(async () => !(await page.locator("#rbTake").isVisible()) && /^Stands still/.test((await card()).state), 15000), "the driving device gone: the first one's card is its own again (" + JSON.stringify(await card()) + ")");
  }

  // A network from a file: it takes the place it was trained for, and the duck goes on in the gait that uses it.
  {
    const gait = () => page.$eval("#rbGait", e => e.value);
    check(await gait() === "alpha", "the gait nobody chose is alpha, the simulated duck's too");
    await page.selectOption("#rbGait", "velstand");
    check(await until(async () => (await page.evaluate(() => window.KernStudio.robot.call("hello"))).gait === "velstand", 15000), "... velstand is chosen by the field");
    check(!(await page.getAttribute("#rbNetworkFile", "accept")), "any file can be chosen (a phone that does not know .onnx greys out nothing)");
    await page.setInputFiles("#rbNetworkFile", path.resolve("kern/policies/standup_hd1910_heavy.onnx"));
    check(await until(async () => await gait() === "alpha", 15000), "a stand-up network from a file: the duck goes on in the gait alpha");
    const said = await page.evaluate(() => window.KernStudio.robot.call("hello"));
    check(said.alpha_stand === "file" && said.gait === "alpha", `... and gets up with it (${said.alpha_stand}, ${said.gait})`);
  }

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
  check(await until(async () => /\+23 g \(2\.8 %\)/.test(await page.$eval("#rbStart", e => e.textContent)), 15000) && await page.$eval("#rbWeight", e => e.value) === "843" && !(await step("Weighed")).done,
        "the difference to the trained weight is said: +23 g (2.8 %) - and where it sits is still open");
  // Where it sits: with the same scale under the front of its feet, the duck stiff in its standing pose. The step leads through it
  // with a picture; what came of it is said in millimetres, with what to do - and the training for this duck is one press away.
  check(await page.locator("#rbStart svg.rb-balance").isVisible() && (await page.$$eval("#rbStart .rb-how li", l => l.length)) >= 4, "how to measure it, with a picture");
  await page.fill("#rbWeight", "782");   // (grams, as the scale says them)
  await page.click("#rbWeightSave");
  check(await until(async () => await page.$eval("#rbWeight", e => e.value) === "782", 15000), "782 g is taken as grams");
  await page.click("#rbToesHold");
  check(await until(async () => /stiff in its standing pose/i.test((await card()).state) || /standing pose/i.test((await card()).state), 30000), "the step makes it stiff itself (" + (await card()).state + ")");
  check(await until(async () => /Then weigh it before the first Start/.test((await card()).state), 30000), "straight on both soles, and not weighed at its toes yet: the card sends it to the scale, not to Start (" + (await card()).state + ")");
  await page.fill("#rbToes", "224");
  check(await until(async () => { await page.click("#rbToesSave"); await page.waitForTimeout(1500); return page.locator("#rbBalance").isVisible(); }, 40000), "what the scale shows is taken once it stands there (" + await page.locator("#toast").textContent() + ")");
  const told = await page.$eval("#rbBalance", e => e.textContent);
  check(/5 mm further back than in the model/.test(told) && /by 3\.9 cm to the front/.test(told) && (await step("Weighed")).done, "it says where the weight sits and how far 100 g would have to move (" + told + ")");
  check(await until(async () => /weight sits too far back/.test((await card()).state), 15000), "the card does not send it off with that: it says so in place of Start (" + (await card()).state + ")");
  await page.click("#rbTrain");
  await page.waitForSelector("#trMass");   // (the Lehrer's window is built with the next picture)
  check(await until(async () => await page.$eval("#trMass", e => e.value) === "0.782" && /^0\.22[34]/.test(await page.$eval("#trToes", e => e.value)), 15000) &&
        await page.$eval("#trWhat", e => e.value) === "velstand" && await page.$eval("#trCompute", e => e.value) === "mag" && await page.$eval("#trIterations", e => e.value) === "10000",
        "the Lehrer is set for this duck: its network, its weight and where that sits (" + JSON.stringify(await page.evaluate(() => ["trMass", "trToes", "trWhat", "trCompute", "trServo"].map(id => document.getElementById(id).value))) + ")");
  await page.click("#trainerClose");
  await page.click("#rbFree");   // (and out of the pose again: released, then held where it is)
  check(await until(async () => /limp|released/i.test((await card()).state), 15000), "released again (" + (await card()).state + ")");
  await page.$eval("#rbHoldAll", b => b.click());
  check(await until(async () => /^Stands still/.test((await card()).state), 20000), "and held where it is (" + (await card()).state + ")");

  // The gamepad is optional: it is never the step that holds the others up.
  s = await steps();
  check(!s.find(x => x.what === "Gamepad").next, "the gamepad is never the next step");

  // In German: the same steps, translated.
  await page.goto(base + "/kern/web/studio/index.html?lang=de");
  await studioUp(page, "the module page, in German");
  await page.click("#robotBtn");
  await page.fill("#rbAddress", "127.0.0.1:" + port);
  await page.click("#rbConnect");
  check(await until(async () => (await steps()).length >= 10), "German: connected");
  check(await until(async () => /^Steht still \(Servos gehalten\)/.test((await card()).state)) && await page.$eval("#rbHalt", b => b.textContent) === "Stopp" &&
        await page.$eval("#rbFree", b => b.textContent) === "Alle loslassen", "German: the card in German (" + JSON.stringify(await card()) + ")");
  s = await steps();
  check(s[0].what === "Kern auf der Ente installieren" && s.some(x => x.what === "Gewogen" && x.done) && s.some(x => x.what === "Not-Aus ausprobiert" && x.done) &&
        await page.$eval('[data-rsec="start"] .sec-head', e => e.textContent.trim()) === "Erster Start", "German: the first start in German (" + JSON.stringify(s.map(x => x.what)) + ")");
  check(errors.length === 0, "no page errors" + (errors.length ? ": " + errors.join(" | ") : ""));
}

// How the duck is reached (docs/roboter.md "Zugang"): one opens the duck's own page - the link its installer prints.
// It is Kern Studio as the duck serves it (the single file, as install_robotd.sh puts it there); it knows it is a
// duck's, opens the Roboter panel and connects by itself. From the network the duck asks for its key: the link
// carries it (#key=), the page keeps it for the duck and takes it out of the address bar.
if (part !== "panel") {
  stop();
  const web = path.join(tmp, "web"), key = "abcd-efgh-2345";
  fs.mkdirSync(path.join(web, "editor"), {recursive: true});
  fs.copyFileSync(path.resolve("generated/studio.html"), path.join(web, "editor/index.html"));
  // (... and with it what the installer puts on a duck - kern/tools/install_robotd.sh: the published Studio, whole, as
  // the CI lays it out: the app's files, the Micro Duck's networks, Kern's own, the Lehrer's module, and beside the
  // editor's folder the classes of the built-in levels' Blueprints and the compiler of a changed one)
  fs.cpSync(path.resolve("site/editor"), path.join(web, "editor"), {recursive: true});
  // (build.json is the page's own build, as on a duck - one deploy, mirrored whole. Any other SHA and the page takes
  // it for a newer version and reloads itself twice: the CI's page carries its SHA, and with '{"sha":"test"}' here
  // Kern Studio never came up within the wait - measured 24.12.2026: the address went to ...&v=test at 82 s and 120 s)
  const pageSha = /^<!--BUILD_SHA:([0-9a-f]{7,40})-->/.exec(fs.readFileSync(path.resolve("generated/studio.html"), "utf8").slice(0, 80))?.[1] || "";
  fs.writeFileSync(path.join(web, "editor/build.json"), JSON.stringify({sha: pageSha}));
  fs.cpSync(path.resolve("kern/third_party/microduck"), path.join(web, "editor/microduck"), {recursive: true});
  fs.mkdirSync(path.join(web, "editor/policies"), {recursive: true});
  for (const f of fs.readdirSync(path.resolve("kern/policies"))) if (f.endsWith(".onnx")) fs.copyFileSync(path.resolve("kern/policies", f), path.join(web, "editor/policies", f));
  fs.copyFileSync(path.resolve("generated/kern_lehrer.wasm"), path.join(web, "editor/kern_lehrer.wasm"));
  fs.mkdirSync(path.join(web, "generated"));
  fs.copyFileSync(path.resolve("generated/templates.classes.wasm"), path.join(web, "generated/templates.classes.wasm"));
  fs.symlinkSync(path.resolve("generated/compiler"), path.join(web, "generated/compiler"));
  const own = spawn(exe, ["--virtual", "--http", "0", "--https", "-1", "--policies", policies, "--ssh-home", path.join(tmp, "home"), "--site", "https://example.invalid",
    "--web", web, "--state", path.join(tmp, "state-own")], {stdio: ["ignore", "pipe", "inherit"], env: {...process.env, KERN_ROBOT_KEY: key, KERN_ROBOT_ADDRESS: "duck-test.tail0000.ts.net"}});
  let said = "";
  own.stdout.on("data", d => { said += d; });
  process.on("exit", () => { try { own.kill(); } catch { /* gone */ } });
  check(await until(() => /http:\/\/0\.0\.0\.0:\d+/.test(said)), "the duck with a key is up");
  const p = Number(said.match(/http:\/\/0\.0\.0\.0:(\d+)/)?.[1]);
  const connected = pg => until(async () => /Virtual duck on /.test(await pg.locator("#rbStatus").textContent().catch(() => "")), 60000);
  // on the board itself (where Tailscale Serve hands the tailnet's devices on): no key, nothing to type
  const board = await ctx.newPage();
  watched(board);
  board.on("pageerror", e => errors.push(String(e.stack || e.message).split("\n").slice(0, 4).join(" | ")));
  const refused = [];   // what the duck's page asked the duck for and did not get
  board.on("response", r => { if (r.status() >= 400) refused.push(`${r.status()} ${new URL(r.url()).pathname}`); });
  await board.goto(`http://127.0.0.1:${p}/?lang=en`);
  await studioUp(board, "the duck's own page, on the board");
  check(await until(() => board.locator("#robotPanel").isVisible()) && await connected(board), "the duck's own page opens the Roboter panel and connects by itself");
  check(await board.locator("#rbAddress").inputValue() === `127.0.0.1:${p}`, "... to the duck it comes from");
  check(await until(async () => await board.locator("#levelName").textContent() === "Micro Duck"), `... and shows the duck in the viewport: the Micro Duck's level (${await board.locator("#levelName").textContent()})`);
  check(new URL(board.url()).pathname === "/editor/" && board.url().includes("lang=en"), `the duck's address led to its Studio's folder, with what was asked (${board.url()})`);
  // Play means play on the duck's page too: the level's Blueprint has its class from beside the page, nothing waits
  {
    const r = await board.evaluate(() => {
      const k = window.KernStudio;
      k.command({cmd: "play", mode: "simulate"});
      const out = {state: k.state.play?.state, classes: k.status.classes ?? null};
      k.command({cmd: "stop"});
      return out;
    });
    check(r.state !== "editing" && !r.classes, `the Micro Duck's level plays at once on the duck's page (${r.state}${r.classes ? ", waits for " + JSON.stringify(r.classes.missing) : ""})`);
  }
  check(refused.length === 0, "the duck has everything its page asks it for" + (refused.length ? ": " + [...new Set(refused)].join(" | ") : ""));
  await board.close();
  // from the network: the duck's address there
  const mine = Object.values(os.networkInterfaces()).flat().find(a => a && a.family === "IPv4" && !a.internal)?.address;
  check(!!mine, `this computer has an address in a network to come from (${mine})`);
  if (mine) {
    // without the key: the page says what to do, and does not ask again and again
    const far = await browser.newContext({viewport: {width: 1280, height: 800}});
    const plain = await far.newPage();
    watched(plain);
    plain.on("pageerror", e => errors.push(String(e.stack || e.message).split("\n").slice(0, 4).join(" | ")));
    await plain.goto(`http://${mine}:${p}/?lang=en`);
    await studioUp(plain, "the duck's page from the network, without its key");
    check(await until(async () => /This duck asks for its key/.test(await plain.locator("#rbStatus").textContent().catch(() => ""))) && await plain.locator("#rbKey").isVisible(),
          "from the network without the key: the page says that the duck asks for it, and where the link is");
    // (Chris, 26.12.2026: "jedes Mal wegen Schlüsseln komm ich nicht wieder rein" - the way that needs none is one press away)
    check(await plain.locator("#rbNoKeyLink").isVisible() && await plain.getAttribute("#rbNoKeyLink", "href") === "https://duck-test.tail0000.ts.net/", "... and the duck's address in the tailnet, which needs no key, is a button beside it");
    // the key typed (or the whole link pasted) connects, and is kept
    await plain.fill("#rbKey", `http://${mine}:${p}/#key=${key}`);
    await plain.click("#rbConnect");
    check(await connected(plain) && await plain.locator("#rbKey").isHidden(), "the link pasted into the key's field connects");
    const links = await plain.$$eval("#rbShare code", c => c.map(e => e.textContent));
    check(links.length === 2 && links[0] === "https://duck-test.tail0000.ts.net/" && links[1] === `http://${mine}:${p}/#key=${key}` && await plain.locator("#rbNoKey").isHidden(), `the panel gives the link for another device (${JSON.stringify(links)})`);
    // Copy works on this page too: plain http in the network, where the browser has no navigator.clipboard
    check(await plain.evaluate(() => !navigator.clipboard), "(this page is not a secure one to the browser: no navigator.clipboard)");
    await plain.locator("#rbShare [data-link]").last().click();
    check(await until(async () => /Link copied/.test(await plain.locator("#toast").textContent().catch(() => ""))), "the link's Copy says that it copied (" + await plain.locator("#toast").textContent() + ")");
    await plain.fill("#rbKey", "").catch(() => {});
    const into = await plain.evaluateHandle(() => { const t = document.createElement("textarea"); t.id = "pasteProbe"; document.body.appendChild(t); t.focus(); return t; });
    await plain.keyboard.press("Control+V");
    const pasted = await plain.$eval("#pasteProbe", t => { const v = t.value; t.remove(); return v; });
    check(pasted === `http://${mine}:${p}/#key=${key}`, `... and the link is on the clipboard (${pasted.replace(key, "<key>")})`);
    await into.dispose();
    await plain.close();
    await far.close();
    // the installer's link on a new device: connected, the key out of the address bar, and still there after a reload
    const fresh = await browser.newContext({viewport: {width: 390, height: 780}});
    const phone = await fresh.newPage();
    watched(phone);
    phone.on("pageerror", e => errors.push(String(e.stack || e.message).split("\n").slice(0, 4).join(" | ")));
    await phone.goto(`http://${mine}:${p}/?lang=en#key=${key}`);
    await studioUp(phone, "the duck's link on a phone");
    check(await connected(phone), "the installer's link on a new device (a phone's size): connected, nothing typed");
    check(!phone.url().includes(key), `the key does not stay in the address bar (${phone.url().replace(key, "<key>")})`);
    // (a phone's panel is a sheet: folded it is one line at the bottom - who comes by the duck's link finds it unfolded,
    // the duck's card and its Start on the screen)
    const seen = sel => phone.locator(sel).evaluate(e => { const r = e.getBoundingClientRect(); return r.height > 0 && r.top >= 0 && r.bottom <= innerHeight; }).catch(() => false);
    check(await until(() => seen("#rbCard")) && await seen("#rbGo"), "... and on a phone the duck's card and its Start are on the screen, not folded away");
    check(await phone.locator("#levelName").textContent() === "Micro Duck", "... above it the Micro Duck in the viewport");
    await phone.reload();
    await studioUp(phone, "the duck's link on a phone");
    check(await connected(phone), "... and after a reload the device still has the duck");
    await phone.close();
    await fresh.close();
  }
  // The guided calibration on a phone, in German (docs/kalibrieren.md): one press begins it, the freeze comes by itself,
  // then joint by joint a picture, a sentence and one button; the step is the duck's, a page loaded anew goes on in it.
  {
    const hand = await browser.newContext({viewport: {width: 390, height: 844}, hasTouch: true, isMobile: true});
    const pg = await hand.newPage();
    pg.on("pageerror", e => errors.push(String(e.stack || e.message).split("\n").slice(0, 4).join(" | ")));
    await pg.addInitScript(() => {
      window.screenHeld = 0; window.spoken = [];
      const lock = () => { const l = new EventTarget(); ++window.screenHeld; l.release = async () => { --window.screenHeld; l.dispatchEvent(new Event("release")); }; return l; };
      Object.defineProperty(navigator, "wakeLock", {value: {request: async () => lock()}});
      Object.defineProperty(window, "speechSynthesis", {value: {cancel() {}, speak: u => window.spoken.push(u.text)}});
    });
    const open = async () => {
      await pg.goto(`http://127.0.0.1:${p}/?lang=de`);
      await pg.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
      await connected(pg);
      await pg.evaluate(() => window.KernStudio.robot.go("calib"));
    };
    await open();
    const says = () => pg.textContent("#rbCalSay"), at = () => pg.textContent("#rbCalAt");
    const op = (name, args) => pg.evaluate(([n, a]) => window.KernStudio.robot.call(n, a), [name, args || {}]);
    const step = () => op("guide").then(r => r.guide.step);
    const shot = async name => { if (process.env.SHOTS) { await pg.screenshot({path: path.join(process.env.SHOTS, name + ".png")}); } };
    check(/^Drück den Knopf und halte die Ente dann am Kopf/.test(await says()) && await pg.textContent("#rbCalOk") === "Kalibrierung starten", `one button, one sentence (${await says()})`);
    await shot("start");
    await op("virtual_hand", {});
    // (left alone the duck lets go after 20 seconds - robot_daemon_test.py times that; this page, drawn by the CI's processor,
    // takes a minute and more to load anew, and what is asked here is where it goes on)
    await op("virtual_patience", {ms: 240000});
    await pg.tap("#rbCalOk");
    check(await until(async () => /^Halte die Ente am Kopf in die Luft und lass die Beine hängen\. \d+$/.test(await says())) && await pg.locator("#rbCalOk").isHidden(), `the countdown runs, nothing to press (${await says()})`);
    check(await pg.evaluate(() => window.screenHeld) === 1, "... and the phone's screen stays on meanwhile");
    await shot("halten");
    check(await until(async () => await step() === "joint:20", 15000), "after ten seconds it is frozen by itself and the first joint is free");
    check(await until(async () => await at() === "Schritt 2 von 21 · Links: Hüfte drehen") && /^Schau von unten/.test(await says()), `the step, the joint and what to do (${await at()}: ${await says()})`);
    // (all of a step on the screen at once, nothing to scroll with a duck in the hand)
    const fits = () => pg.evaluate(() => {
      const on = sel => { const e = document.querySelector(sel), b = e.getBoundingClientRect(), top = document.elementFromPoint(b.left + b.width / 2, b.top + b.height / 2); return b.height > 0 && b.top >= 0 && b.bottom <= innerHeight && b.left >= 0 && b.right <= innerWidth && (top === e || e.contains(top)); };
      return {pic: on("#rbCalPic"), wide: Math.round(document.querySelector("#rbCalPic").getBoundingClientRect().width), loaded: document.querySelector("#rbCalPic").naturalWidth, says: on("#rbCalSay"), ok: on("#rbCalOk"), okHigh: document.querySelector("#rbCalOk").getBoundingClientRect().height, stop: on("#rbCalStop")};
    });
    const all = f => f.pic && f.wide >= 300 && f.loaded === 420 && f.says && f.ok && f.okHigh >= 56 && f.stop;
    let seen = await fits();
    check(all(seen), `the picture, what to do, a large button and Stop, all on the phone's screen at once (${JSON.stringify(seen)})`);
    check((await pg.evaluate(() => window.spoken)).some(t => /^Links: Hüfte drehen\. Schau von unten/.test(t)), "... and it is said aloud");
    check(await pg.evaluate(() => window.KernStudio.training), "the page does not load itself anew meanwhile");
    // (nothing is redrawn under a finger while the duck's states come in)
    await pg.evaluate(() => { window.pressed = document.querySelector("#rbCalOk"); });
    await shot("gelenk");
    const zeros = {};
    for (const [k, id] of [20, 21, 22, 23, 24, 10, 11, 12, 13, 14, 30, 31, 32, 33, 34].entries()) {
      zeros[id] = 1500 + 70 * k;
      await op("virtual_hand", {pos: {[id]: zeros[id]}});
      if (!await until(async () => await pg.locator("#rbCalOk").isVisible() && await pg.textContent("#rbCalOk") === "Festmachen" && await step() === `joint:${id}`)) { check(false, `joint ${id} is free and can be made fast (${await step()})`); break; }
      await pg.tap("#rbCalOk");
      if (!await until(async () => await pg.textContent("#rbCalOk") === "Passt, weiter" && await pg.locator("#rbCalFine").isVisible(), 8000)) { check(false, `joint ${id} is stiff and asked about (${await step()}, ${await says()})`); break; }
      if (id === 22) {
        await pg.tap("#rbCalMore"); await pg.tap("#rbCalMore");
        check(await until(async () => await pg.textContent("#rbCalDeg") === "+0,53°"), `set finely with + and − (${await pg.textContent("#rbCalDeg")})`);
        await shot("fein");
        seen = await fits();
        check(all(seen) && await pg.evaluate(() => { const b = document.querySelector("#rbCalAgain").getBoundingClientRect(); return b.height > 0 && b.bottom <= innerHeight; }), `... also with − and + (${JSON.stringify(seen)})`);
        await open();
        check(await until(async () => await pg.textContent("#rbCalOk") === "Passt, weiter" && await at() === "Schritt 4 von 21 · Links: Oberschenkel"), `the page loaded anew: it goes on in the same step (${await at()})`);
      }
      await pg.tap("#rbCalOk");
    }
    check(await until(async () => await step() === "table" && /^Stell die Ente auf den Tisch/.test(await says())), `every joint confirmed one by one: onto the table (${await says()})`);
    await shot("tisch");
    await pg.tap('#rbCalList [data-calib="24"]');
    check(await until(async () => await at() === "Schritt 16 von 21 · Links: Fuß" && await step() === "joint:24"), `a joint that does not fit is tapped and set again (${await at()})`);
    await pg.tap("#rbCalOk");
    await until(async () => await pg.textContent("#rbCalOk") === "Passt, weiter", 8000);
    await pg.tap("#rbCalOk");
    await until(async () => await step() === "table");
    await until(async () => /^Stell die Ente auf den Tisch/.test(await says()));
    await pg.tap("#rbCalOk");
    check(await until(async () => await step() === "tilt:fwd", 8000) && await until(async () => /^Kipp die Ente nach vorn/.test(await says())), `it stood still: now the tilts (${await says()})`);
    await new Promise(r => setTimeout(r, 1200));
    await pg.tap("#rbCalOk");
    check(await until(async () => /^Nur 0\.0° gekippt/.test(await pg.textContent("#rbCalNote"))), `not tilted: it says so, in German (${await pg.textContent("#rbCalNote")})`);
    await shot("kippen");
    for (const [tilt, axis, deg] of [["fwd", "pitch", 20], ["back", "pitch", -20], ["left", "roll", -20], ["right", "roll", 20]]) {
      await until(async () => await step() === `tilt:${tilt}` && await pg.textContent("#rbCalOk") === "OK");
      await op("virtual_tilt", {axis, deg});
      await new Promise(r => setTimeout(r, 1800));
      await pg.tap("#rbCalOk");
      await until(async () => await step() !== `tilt:${tilt}`);
      await op("virtual_tilt", {axis, deg: 0});
    }
    check(await until(async () => /^Kalibriert\. Drück jetzt „Stehposition halten“/.test(await says())), `calibrated, and what comes next (${await says()}, ${await step()})`);
    check(await until(async () => !await pg.locator("#rbGo").isDisabled()), "... and Start on the card is free");
    check(await until(() => pg.evaluate(() => window.screenHeld === 0)), "... the screen may go dark again");
    await shot("fertig");
    // Stiff before it walks: the zero pose and the standing pose from the card, beside Start (Chris, 25.12.2026).
    const state = () => pg.textContent("#rbCardState");
    const wide = () => pg.$eval("#rbCalib", e => e.classList.contains("full"));
    check(await wide() && await pg.textContent("#rbCalOk") === "Stehposition halten", "the calibration keeps the screen until it is read, and its button is what comes next");
    await pg.tap("#rbCalOk");
    check(!await wide() && await until(async () => /Stehposition/.test(await state())), `pressed: back at the card, and the duck goes there (${await state()})`);
    await pg.tap("#rbZeroPose");
    check(await until(async () => /^Fährt langsam in die Nullstellung/.test(await state())) && !await pg.locator("#rbHalt").isDisabled(), `"Nullstellung halten": it goes there slowly, Stop is free (${await state()})`);
    check(await until(async () => /^Steif in der Nullstellung, sie läuft nicht/.test(await state()), 15000) && !await pg.evaluate(() => window.KernStudio.robot.last.walking), `... and stays there stiff, without walking (${await state()})`);
    await shot("nullstellung");
    // A joint that does not fit there is set again alone: chosen in the list, set, saved - the other 14 and the IMU stay.
    check(await until(async () => await pg.locator("#rbCalFix").isVisible()) && await pg.textContent("#rbCalFix") === "Ein Gelenk nachstellen", "in the zero pose a single joint can be set again");
    const file = (await op("calibration")).text;
    await pg.tap("#rbCalFix");
    check(await until(async () => /tipp auf das Gelenk, das nicht stimmt/.test(await says()) && await pg.locator("#rbCalList").isVisible()) && await pg.locator("#rbCalOk").isHidden() && await at() === "Ein Gelenk nachstellen", `it asks which one, and has nothing to save yet (${await at()}: ${await says()})`);
    await shot("nachstellen");
    await pg.tap('#rbCalList [data-calib="23"]');
    check(await until(async () => await step() === "joint:23" && await pg.textContent("#rbCalOk") === "Festmachen"), "the joint tapped is free");
    await op("virtual_hand", {pos: {23: 2048 + 40}});
    await pg.tap("#rbCalOk");
    await until(async () => await pg.textContent("#rbCalOk") === "Passt", 8000);
    await pg.tap("#rbCalOk");
    check(await until(async () => await pg.textContent("#rbCalOk") === "Speichern" && /^Eingestellt\./.test(await says())) && await pg.$$eval("#rbCalList .ok", l => l.length) === 1, `set: one tick, and it can be saved (${await says()})`);
    await pg.tap("#rbCalOk");
    check(await until(async () => /^Gespeichert\./.test(await says())) && (await op("calibration")).text === file && Math.abs((await op("virtual_hand")).pos["23"] - 2048) <= 1, `saved: the joint counts from where it was set (${await says()})`);
    check(await pg.textContent("#rbCalOk") === "Nullstellung halten", "... and its button goes to look at it");
    await pg.tap("#rbCalOk");
    check(!await wide() && await until(async () => /^Steif in der Nullstellung/.test(await state()), 30000), "... the zero pose shows it once more");
    await pg.tap("#rbStandPose");
    check(await until(async () => /^Steif in der Stehposition, sie läuft nicht/.test(await state()), 15000) && !await pg.locator("#rbGo").isDisabled(), `"Stehposition halten" the same way, and Start is free after it (${await state()})`);
    await pg.tap("#rbCalGo");
    check(await wide() && /^Drück den Knopf/.test(await says()) && await pg.textContent("#rbCalOk") === "Kalibrierung starten", `"Kalibrieren" on the card has the whole screen, and begins at the beginning (${await says()})`);
    await pg.tap("#rbCalClose");
    check(!await wide() && await pg.$eval("#rbCard", e => e.getBoundingClientRect().top >= 0), "... closed again without anything done: back at the card");
    await pg.tap("#rbCalGo");
    await pg.tap("#rbCalUndo");
    check(await until(async () => await pg.locator("#rbCalUndo").isHidden()) && /^Drück den Knopf/.test(await says()), "... and the calibration before can be brought back");
    await pg.tap("#rbCalOk");
    await until(async () => await pg.locator("#rbCalStop").isVisible());
    await pg.tap("#rbCalStop");
    check(await until(async () => /^Nicht kalibriert, es wurde nichts geändert\.$/.test(await says())) && await pg.textContent("#rbCalOk") === "Neu starten", `stopped: nothing changed, and it can be started again (${await says()})`);
    await hand.close();
  }
  // On a phone the panel has room (Chris, 26.12.2026, with a picture of it: the card left Erster Start and Kalibrieren "nur
  // noch so ein Panzerschlitz"): the size of his page, the card at the panel's top wherever it is scrolled, and more than
  // half of the page for the rest; what comes first is on the screen without scrolling.
  for (const [width, height, least] of [[390, 684, 0.5], [360, 600, 0.45]]) {
    const small = await browser.newContext({viewport: {width, height}, hasTouch: true, isMobile: true});
    const pg = await small.newPage();
    pg.on("pageerror", e => errors.push(String(e.stack || e.message).split("\n").slice(0, 4).join(" | ")));
    await pg.goto(`http://127.0.0.1:${p}/?lang=de`);
    await pg.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
    await connected(pg);
    const look = () => pg.evaluate(() => {
      const box = s => document.querySelector(s).getBoundingClientRect(), panel = box("#robotPanel"), top = box(".rb-top");
      const hit = s => { const b = box(s), e = document.elementFromPoint(b.x + b.width / 2, b.y + b.height / 2); return !!e?.closest(s); };
      return {room: Math.round(panel.bottom - top.bottom), page: innerHeight, sticky: top.top >= panel.top && hit("#rbFree"), first: ["#rbCalGo", "#rbZeroPose", "#rbStandPose", "#rbGo"].filter(s => !hit(s)),
              start: box('[data-rsec="start"]').top < panel.bottom - 40};
    });
    const at = await look();
    check(at.room >= at.page * least && at.first.length === 0 && at.start, `a phone, ${width}x${height}: the card leaves room, and Start, Kalibrieren, both poses and Erster Start are on the screen (${JSON.stringify(at)})`);
    await pg.evaluate(() => { document.querySelector("#robotPanel").scrollTop = 900; document.querySelector("#robot").scrollTop = 900; });
    const down = await look();
    check(down.sticky && down.room >= down.page * least, `... scrolled down, "Alle loslassen" stays under the finger (${JSON.stringify(down)})`);
    await pg.tap("#robotFold");
    check(await until(() => pg.evaluate(() => document.querySelector("#robotPanel").getBoundingClientRect().height < 60)), "... folded to its head, the stage is there");
    await pg.close();
    await small.close();
  }
  // On a phone the servos' rows are a finger's, and keep their place whatever the live lines above them show (Chris,
  // 24.12.2026: the row with + and - jumped as the readings above it changed length, and ran over the panel's edge).
  {
    const small = await browser.newContext({viewport: {width: 390, height: 780}, hasTouch: true, isMobile: true});
    const pg = await small.newPage();
    pg.on("pageerror", e => errors.push(String(e.stack || e.message).split("\n").slice(0, 4).join(" | ")));
    await pg.goto(`http://127.0.0.1:${p}/?lang=en`);
    await pg.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
    await connected(pg);
    await pg.waitForFunction(() => document.querySelectorAll("#rbRows [data-id]:not(.off)").length === 15, null, {timeout: 60000});
    await pg.evaluate(() => { if (!document.querySelector("#main").classList.contains("panels-open")) document.querySelector("#panelsBtn").click(); });
    // (the servos are one of the tools: behind their button until one asks for them)
    if (await pg.$eval("#rbRows", e => !e.offsetHeight)) await pg.evaluate(() => document.querySelector("#rbMore").click());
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

// The duck's software is on the card, before everything else (Chris, 25.12.2026: "sonst übersieht man die Updates",
// with the version it has and the one it gets): the page asks the site itself, the button installs, and the card says
// how it stands until the new daemon speaks. systemd and the site are stand-ins; the new daemon is this one again,
// told to be another build.
if (part !== "panel") {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "robot-update-")), bin = path.join(dir, "bin"), unit = path.join(dir, "unit-runs");
  fs.mkdirSync(bin);
  const old = {sha: "beef4567beef", version: 11, date: "2026-12-24"}, neu = {sha: "cafe1234cafe", version: 12, date: "2026-12-25"};
  let published = old;
  const fake = (name, text) => { fs.writeFileSync(path.join(bin, name), "#!/bin/sh\n" + text + "\n"); fs.chmodSync(path.join(bin, name), 0o755); };
  fake("systemctl", `[ -f "${unit}" ]`);
  fake("systemd-run", `touch "${unit}"`);
  fake("journalctl", "echo 'curl: (6) Could not resolve host'");
  fake("curl", `echo '${JSON.stringify(neu)}'`);
  const start = (build, http) => {
    const d = spawn(exe, ["--virtual", "--http", String(http), "--https", "-1", "--policies", policies, "--site", "https://updates.invalid", "--web", path.resolve("kern/web"), "--state", path.join(dir, "state")],
      {stdio: ["ignore", "pipe", "inherit"], env: {...process.env, PATH: bin + ":" + process.env.PATH, KERN_VIRTUAL_UPDATE: "1", KERN_VIRTUAL_BUILD: `${build.sha} ${build.version} ${build.date}`}});
    d.said = "";
    d.stdout.on("data", x => { d.said += x; });
    process.on("exit", () => { try { d.kill(); } catch { /* gone */ } });
    return d;
  };
  let duck = start(old, 0);
  check(await until(() => /http:\/\/0\.0\.0\.0:\d+/.test(duck.said)), "a duck of version 11 is up");
  const http = Number(duck.said.match(/http:\/\/0\.0\.0\.0:(\d+)/)?.[1]);
  const phone = await browser.newContext({viewport: {width: 390, height: 780}, hasTouch: true, isMobile: true});
  await phone.route("https://updates.invalid/**", r => r.fulfill({status: 200, contentType: "application/json", headers: {"Access-Control-Allow-Origin": "*"}, body: JSON.stringify(published)}));
  const pg = await phone.newPage();
  pg.on("pageerror", e => errors.push(String(e.stack || e.message).split("\n").slice(0, 4).join(" | ")));
  const open = async () => {
    await pg.goto(`${base}/generated/studio.html?robot=127.0.0.1:${http}&lang=de`);
    await pg.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
  };
  const line = () => pg.locator("#rbUpd").textContent().catch(() => "");
  await open();
  check(await until(async () => await line() === "Version 11 (24.12.2026) · aktuell", 60000) && await pg.locator("#rbUpdApply").isHidden(), `the card says which version the duck has, and that it is up to date (${await line()})`);
  published = neu;   // (the page stays as it is: it looks every minute)
  check(await until(async () => await line() === "Installiert: Version 11 (24.12.2026)\nNeu: Version 12 (25.12.2026)", 90000), `a newer one, without a reload: the card says what is installed and what is new (${JSON.stringify(await line())})`);
  const seen = await pg.evaluate(() => { const b = document.querySelector("#rbUpdApply").getBoundingClientRect(), go = document.querySelector("#rbGo").getBoundingClientRect(), card = document.querySelector("#rbCard").getBoundingClientRect();
    return {inside: b.top >= 0 && b.bottom <= innerHeight && b.right <= card.right, above: b.bottom <= go.top, h: Math.round(b.height), goInside: go.bottom <= innerHeight, text: document.querySelector("#rbUpdApply").textContent}; });
  check(seen.inside && seen.above && seen.goInside && seen.h >= 44 && seen.text === "Update installieren", `... its button is on the phone's screen at once, above Start, a finger's size (${JSON.stringify(seen)})`);
  if (process.env.SHOT) await pg.screenshot({path: process.env.SHOT});
  await pg.tap("#rbUpdApply");
  const state = () => pg.locator("#rbCardState").textContent();
  check(await until(async () => /Ein Update wird installiert/.test(await state())) && await pg.locator("#rbGo").isDisabled() && await pg.locator("#rbUpdate").isHidden(), `installing: the card says so, and Start waits (${await state()})`);
  fs.unlinkSync(unit);   // (the installer ended, and the daemon is still the one from before)
  check(await until(async () => /^Das Update hat nicht geklappt\. \(curl: \(6\) Could not resolve host\)\n/.test(await line()), 20000) && await pg.locator("#rbUpdApply").isVisible(), `an update that did not go through is said, with why, and can be tried again (${JSON.stringify(await line())})`);
  await pg.tap("#rbUpdApply");
  check(await until(() => fs.existsSync(unit)), "(once more)");
  // (the duck has begun before its answer is at the page)
  check(await until(() => pg.evaluate(() => window.KernStudio.training), 5000), "the page waits with its own new version while the duck installs one");
  published = {sha: "d00d9999d00d", version: 13, date: "2026-12-26"};   // (published while version 12 was being installed)
  duck.kill();
  await new Promise(r => duck.once("exit", r));
  duck = start(neu, http);
  check(await until(async () => /Virtual duck on /.test(await pg.locator("#rbStatus").textContent()), 60000), "the new daemon speaks: the panel is connected again by itself");
  await new Promise(r => setTimeout(r, 6000));   // (the installer still runs for a while beside the new daemon)
  fs.unlinkSync(unit);
  check(await until(async () => await line() === "Installiert: Version 12 (25.12.2026)\nNeu: Version 13 (26.12.2026)", 60000), `... says the version it has now, and the one published meanwhile, not a failure (${JSON.stringify(await line())})`);
  published = neu;
  check(await until(async () => await line() === "Version 12 (25.12.2026) · aktuell", 90000) && !await pg.evaluate(() => window.KernStudio.training), `... and that it is up to date (${await line()})`);
  // a duck that falls silent without closing its connection (its Wi-Fi gone): the page finds out and connects again
  duck.kill("SIGSTOP");
  check(await until(async () => !/Virtual duck on /.test(await pg.locator("#rbStatus").textContent()), 45000), "a duck that says nothing any more is not shown as connected");
  duck.kill("SIGCONT");
  check(await until(async () => /Virtual duck on /.test(await pg.locator("#rbStatus").textContent()), 45000), "... and is connected again by itself when it answers");
  await phone.close();
  duck.kill();
  check(errors.length === 0, "no page errors while updating" + (errors.length ? ": " + errors.join(" | ") : ""));
}

// The page's own new version (index.html): it loads itself anew, never onto a server that is just gone (a duck that
// installs an update ends its own web server for a moment), and the Roboter panel is open again afterwards.
if (part !== "panel") {
  const mine = "aaaaaaa1", theirs = "bbbbbbb2", html = fs.readFileSync(path.resolve("generated/studio.html"), "utf8").replace(/^<!--BUILD_SHA:[^>]*-->/, "");
  const fresh = await browser.newContext({viewport: {width: 390, height: 780}, hasTouch: true, isMobile: true, serviceWorkers: "block"});
  let served = mine, asked = 0, loads = 0, gone = false;
  await fresh.route(u => u.pathname === "/generated/studio.html", r => { loads++; return r.fulfill({status: 200, contentType: "text/html", body: `<!--BUILD_SHA:${served}-->` + html}); });
  await fresh.route(u => u.pathname === "/generated/build.json", r => {
    asked++;
    if (served === mine && asked === 1) return r.fulfill({status: 200, contentType: "application/json", body: JSON.stringify({sha: mine})});
    // (the first answer says a new version is there; asked again right before loading it, the server is gone)
    if (!gone) { gone = true; return r.fulfill({status: 200, contentType: "application/json", body: JSON.stringify({sha: theirs})}); }
    if (served === mine) return r.abort();
    return r.fulfill({status: 200, contentType: "application/json", body: JSON.stringify({sha: theirs})});
  });
  const pg = await fresh.newPage();
  pg.on("pageerror", e => errors.push(String(e.stack || e.message).split("\n").slice(0, 4).join(" | ")));
  await pg.goto(`${base}/generated/studio.html?lang=de`);
  await pg.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
  await pg.evaluate(() => window.KernStudio.robot.toggle(true));
  await pg.evaluate(() => dispatchEvent(new Event("kern-check-version")));
  await new Promise(r => setTimeout(r, 4000));
  check(gone && asked >= 3 && loads === 1 && await pg.evaluate(() => !!window.KernStudio), `a new version whose server is gone at that moment: the page stays (${asked} asked, ${loads} loaded)`);
  served = theirs;
  await pg.evaluate(() => dispatchEvent(new Event("kern-check-version")));
  check(await until(() => loads === 2, 15000), "... and loads it by itself once the server answers");
  await pg.waitForFunction(() => window.KernStudio, null, {timeout: 180000});
  check(await until(async () => await pg.evaluate(() => window.KernStudio.robot.open)) && await pg.locator("#robotPanel").isVisible(), "the Roboter panel is open again on the new version");
  await fresh.close();
  check(errors.length === 0, "no page errors with the page's own new version" + (errors.length ? ": " + errors.join(" | ") : ""));
}

await browser.close();
stop();
console.log(failures ? `${failures} FAILED` : "robot panel: passed");
process.exit(failures ? 1 : 0);
