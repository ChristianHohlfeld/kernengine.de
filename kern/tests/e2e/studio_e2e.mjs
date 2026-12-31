// Browser end-to-end test of Kern Studio and packaged games (Playwright + Chromium).
//
//   node kern/tests/e2e/studio_e2e.mjs [base-url]     (default http://127.0.0.1:8771)
//
// Serve the repository root first (python3 -m http.server 8771). The test opens
// generated/studio.html (the single-file build) and kern/web/studio/index.html
// (the module build), drives the editor through its UI - menus, viewport fly
// navigation, the outliner, the details panel, the content drawer, Play and
// Simulate - packages a game and plays the packaged page, and teaches the
// Micro Duck in the Lehrer's workspace (generated/kern_lehrer.wasm beside the page).
import {createRequire} from "node:module";
import fs from "node:fs";
import path from "node:path";
import {pathToFileURL} from "node:url";
import os from "node:os";

// ESM ignores NODE_PATH; fall back to require() for a global Playwright install.
const {chromium} = await import("playwright").catch(() => createRequire(import.meta.url)("playwright"));
const base = process.argv[2] || "http://127.0.0.1:8771";
const shots = process.env.KERN_E2E_SHOTS ? path.resolve(process.env.KERN_E2E_SHOTS) : fs.mkdtempSync(path.join(os.tmpdir(), "kern-e2e-"));
fs.mkdirSync(shots, {recursive: true});
let failures = 0, checks = 0;
const annotate = text => { if (process.env.GITHUB_ACTIONS) console.log("::error::" + String(text).replace(/\r?\n/g, " ").slice(0, 900)); };
const check = (ok, what) => { checks++; if (!ok) { failures++; console.log("FAIL", what); annotate("e2e: " + what); } else console.log("ok  ", what); };
process.on("uncaughtException", e => { annotate("e2e crashed: " + (e?.stack || e)); console.error(e); process.exit(1); });
process.on("unhandledRejection", e => { annotate("e2e crashed: " + (e?.stack || e)); console.error(e); process.exit(1); });

// Screenshots are slow with software WebGL: only when KERN_E2E_SHOTS names a folder.
const shot = (page, name) => !process.env.KERN_E2E_SHOTS ? Promise.resolve()
  : page.screenshot({path: path.join(shots, name), timeout: 180000}).catch(e => console.log("screenshot", name, "skipped:", e.message.split("\n")[0]));
const browser = await chromium.launch({args: ["--use-gl=angle", "--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]});

// Software WebGL (SwiftShader) renders the city at about one frame per second,
// so every check waits for its effect instead of a fixed time.
async function openStudio(url, viewport = {width: 1024, height: 640}) {
  const ctx = await browser.newContext({viewport, acceptDownloads: true, deviceScaleFactor: Number(process.env.KERN_E2E_SCALE || 1)});  // KERN_E2E_SCALE: print-resolution screenshots for the book
  const page = await ctx.newPage();
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  page.on("console", m => { if (m.type() === "error" || /GL_INVALID/.test(m.text())) errors.push(m.text()); });
  await page.goto(url);
  await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 5, null, {timeout: 90000});
  await page.waitForTimeout(400);
  return {ctx, page, errors};
}

/** Polls `fn` until it returns truthy or `ms` pass; returns the last value. */
async function until(fn, ms = 20000) {
  const end = Date.now() + ms;
  let v;
  while (!(v = await fn()) && Date.now() < end) await new Promise(r => setTimeout(r, 50));
  return v;
}

/** Number of distinct colours in the canvas (proves the renderer drew a scene). */
async function ink(page, id = "gl") {
  return page.evaluate(id => new Promise(resolve => requestAnimationFrame(() => {
    const c = document.getElementById(id);
    const t = document.createElement("canvas");
    t.width = 160; t.height = 100;
    const g = t.getContext("2d");
    g.drawImage(c, 0, 0, t.width, t.height);
    const d = g.getImageData(0, 0, t.width, t.height).data;
    const colors = new Set();
    for (let i = 0; i < d.length; i += 4) colors.add((d[i] >> 4) << 8 | (d[i + 1] >> 4) << 4 | d[i + 2] >> 4);
    resolve(colors.size);
  })), id);
}

const state = page => page.evaluate(() => window.KernStudio.state);
const status = page => page.evaluate(() => window.KernStudio.status);
const cmd = (page, c) => page.evaluate(c => window.KernStudio.command(c), c);
// Play of a level: its Blueprints run as their C++ classes, never in the interpreter - Play waits while the page compiles
// those the editor has not (docs/studio.md "Klassen"), then starts (at once when there are none)
const playLevel = async page => {
  await cmd(page, {cmd: "play", mode: "play"});
  const started = await until(async () => (await state(page)).play?.state !== "editing", 300000);
  check(started, `Play starts once the level's classes are compiled${started ? "" : ` (${JSON.stringify((await status(page)).classes ?? null)})`}`);
};
const vpCenter = async (page, i = 0) => {
  const r = await page.evaluate(i => window.KernStudio.viewportRect(i), i);
  return {x: r.left + r.width / 2, y: r.top + r.height / 2, r};
};

// ---- single-file studio ---------------------------------------------------------
{
  const {ctx, page, errors} = await openStudio(base + "/generated/studio.html");
  let s = await state(page);
  check(s.level.name === "Orb Run", "starts with the Orb Run level");
  check(s.outliner.rows.some(r => r.folder === "Orbs") && s.outliner.rows.some(r => r.name === "Hover Car"), "outliner shows the Orbs folder and the hover car");
  check(await page.locator("#outliner .row").count() === s.outliner.rows.length, "outliner rendered into the DOM");
  check(await ink(page) > 40, "the viewport renders the city");
  await shot(page, "studio.png");

  // Menus.
  await page.click('.mb[data-menu="file"]');
  check(await page.locator(".menu .mi").count() > 5, "File menu opens");
  await page.hover('.mb[data-menu="edit"]');
  check(await until(async () => (await page.locator(".menu .mi").allTextContents()).some(t => t.includes("Duplicate"))), "hovering the menu bar switches to Edit");
  await page.keyboard.press("Escape");
  check(await page.locator(".menu").count() === 0, "Escape closes menus");

  // Fly mode: hold the right mouse button and W.
  const c = await vpCenter(page);
  const before = (await status(page)).camera.position;
  const looked = (await status(page)).camera;   // (where it looked: put back below)
  await page.mouse.move(c.x, c.y);
  await page.mouse.down({button: "right"});
  await page.keyboard.down("KeyW");
  await until(async () => {
    const p = (await status(page)).camera.position;
    return Math.hypot(p[0] - before[0], p[1] - before[1], p[2] - before[2]) > 1;
  }, 30000);
  await page.keyboard.up("KeyW");
  await page.mouse.move(c.x + 60, c.y, {steps: 4});
  await page.mouse.up({button: "right"});
  const after = (await status(page)).camera.position;
  const flown = Math.hypot(after[0] - before[0], after[1] - before[1], after[2] - before[2]);
  check(flown > 1, `right mouse + W flies the camera (${flown.toFixed(1)} m)`);
  // (the checks below look where the camera looked before: the right button locks the pointer, and headless Chrome's own
  // moves under the lock come in pairs of some 350 px there and back - measured: [370,341],[-370,-341] - which the
  // camera's pitch, held at its limits, does not take back to where it was. In the CI it once ended looking up 70
  // degrees: the marquee further down then held nothing but the sky. What a locked pointer turns is checked next, with
  // moves as the browser reports them.)
  await cmd(page, {cmd: "viewCamera", viewport: 0, position: after, yaw: looked.yaw, pitch: looked.pitch});
  check((await state(page)).tool === "translate", "W while flying does not switch tools");
  check(await page.locator(".menu").count() === 0, "a right-drag does not open the context menu");
  // A camera drag locks the pointer, as in Unreal: no screen edge stops the turn, and releasing the
  // button gives the pointer back (Studio::navigation_lock).
  {
    const camera = (await status(page)).camera;   // (put back after: the checks below look where it looked)
    await page.mouse.move(c.x, c.y);
    await page.mouse.down({button: "right"});
    await page.mouse.move(c.x + 20, c.y, {steps: 2});
    check(await until(() => page.evaluate(() => !!document.pointerLockElement), 5000), "a right-drag in the viewport locks the pointer");
    // (locked, the browser reports movement alone - movementX on mousemove; headless Chrome's own locked moves are
    // not reliable, murmel_e2e.mjs: so the test sends them as the browser does)
    const yawLocked = (await status(page)).camera.yaw;
    await page.evaluate(() => { for (let k = 0; k < 8; ++k) document.dispatchEvent(new MouseEvent("mousemove", {movementX: 40, bubbles: true})); });
    const turned = await until(async () => Math.abs((await status(page)).camera.yaw - yawLocked) > 10, 5000);
    check(turned, `the locked pointer turns the camera on, without an edge (${((await status(page)).camera.yaw - yawLocked).toFixed(1)} degrees)`);
    await page.mouse.up({button: "right"});
    check(await until(() => page.evaluate(() => !document.pointerLockElement), 5000), "releasing the right button gives the pointer back");
    check(await page.locator(".menu").count() === 0, "a locked right-drag does not open the context menu");
    await cmd(page, {cmd: "viewCamera", viewport: 0, position: camera.position, yaw: camera.yaw, pitch: camera.pitch});
  }
  // F11 as Unreal's immersive mode: the active viewport alone over the whole screen; F11 again brings the editor back.
  const immersive = () => page.evaluate(() => {
    const r = document.getElementById("viewArea").getBoundingClientRect();
    return document.getElementById("app").classList.contains("immersive-view") && r.width >= innerWidth - 1 && r.height >= innerHeight - 1;
  });
  await page.keyboard.press("F11");
  check(await until(immersive, 5000), "F11 shows the viewport alone over the whole screen");
  await page.keyboard.press("F11");
  check(await until(async () => !(await immersive()), 5000), "F11 again brings the editor back");

  // Tools by keyboard and toolbar.
  await page.keyboard.press("KeyE");
  check(await until(async () => (await state(page)).tool === "rotate"), "E selects the rotate tool");
  await page.click('[data-tool="scale"]');
  check(await until(async () => (await state(page)).tool === "scale"), "toolbar selects the scale tool");
  await page.keyboard.press("KeyW");

  // Outliner selection and the details panel.
  await page.locator("#outliner .row", {hasText: "Hover Car"}).first().click();
  check(await until(async () => (await state(page)).selection.length === 1), "clicking an outliner row selects the actor");
  check(await until(async () => (await page.locator("#details .sec-head", {hasText: "Player Controller"}).count()) > 0), "details show the player controller");
  check(await page.locator("#details .sec-head", {hasText: "Rigid Body"}).count() > 0, "details show the Box3D body");
  // Edit the X location through the panel.
  const x = page.locator('#details input.num[data-path="transform.position"][data-part="0"]');
  await x.click();
  await x.fill("12.5");
  await x.press("Enter");
  check(await until(async () => {
    const st = await state(page);
    const f = st.details.sections.find(sec => sec.id === "transform").fields.find(f => f.path === "transform.position");
    return Math.abs(f.value[0] - 12.5) < 1e-3;
  }), "typing a location moves the actor");
  await page.keyboard.press("Control+z");
  check(await until(async () => {
    const st = await state(page);
    const f = st.details.sections.find(sec => sec.id === "transform").fields.find(f => f.path === "transform.position");
    return Math.abs(f.value[0] - 12.5) > 0.01;
  }), "Ctrl+Z undoes the edit");
  // Focus with F.
  await page.mouse.move(c.x, c.y);
  await page.keyboard.press("KeyF");
  await page.waitForTimeout(200);
  await shot(page, "studio-selected.png");

  // Content drawer: click and drag to place actors.
  await page.keyboard.press("Control+Space");
  check(await until(async () => await page.locator("#drawer").isVisible()), "Ctrl+Space opens the content drawer");
  const n0 = (await state(page)).level.actors;
  await page.locator('.tile[data-item="physics_cube"]').click();
  check(await until(async () => (await state(page)).level.actors === n0 + 1), "clicking a tile places an actor");
  await page.locator('.tile[data-item="orb"]').dragTo(page.locator('.vp[data-index="0"]'), {targetPosition: {x: 300, y: 300}});
  check(await until(async () => (await state(page)).level.actors === n0 + 2), "dragging a tile into the viewport places an actor");
  await page.locator('.tile[data-item="hover_car"]').click();
  await page.keyboard.press("Control+z");
  check(await until(async () => (await state(page)).level.actors === n0 + 2), "undo removes the placed prefab");
  await page.keyboard.press("Control+Space");

  // Left mouse: a click selects, dragging an actor slides it over the surfaces, the camera stays put.
  {
    const vr = (await vpCenter(page)).r;
    const prevSelection = (await state(page)).selection;
    await cmd(page, {cmd: "tool", tool: "select"});  // no gizmo in the way: grab the actor itself
    // A cube in the open (high above the city) so nothing else is under the cursor.
    await cmd(page, {cmd: "spawn", item: "cube", at: [40, 40, 120]});
    const id = (await state(page)).selection[0];
    await cmd(page, {cmd: "focus", ids: [id]});
    await page.waitForTimeout(200);
    const pos = async () => (await state(page)).details.sections.find(sec => sec.id === "transform").fields.find(f => f.path === "transform.position").value;
    const p0 = await pos();
    const cam0 = (await status(page)).camera.position;
    const pr = await cmd(page, {cmd: "project", id});
    check(pr.visible, "the new cube is on screen");
    await page.mouse.move(vr.left + pr.x, vr.top + pr.y);
    await page.mouse.down();
    for (let k = 1; k <= 10; k++) await page.mouse.move(vr.left + pr.x + k * 12, vr.top + pr.y + k * 3);
    await page.mouse.up();
    const st = await state(page);
    check(st.selection.length === 1 && st.selection[0] === id, `pressing an actor selects it (${JSON.stringify(st.selection)} / ${id})`);
    const p1 = await pos();
    const cam1 = (await status(page)).camera.position;
    check(Math.hypot(p1[0] - p0[0], p1[1] - p0[1]) < 1e-4, "left-dragging an actor does not move it (the gizmo moves actors)");
    check(Math.hypot(cam1[0] - cam0[0], cam1[1] - cam0[1], cam1[2] - cam0[2]) < 1e-4, "left-dragging never moves the camera");
    // Dragging always draws a marquee (Shift adds to the selection).
    await page.keyboard.down("Shift");
    await page.mouse.move(vr.left + 8, vr.top + 30);
    await page.mouse.down();
    await page.mouse.move(vr.left + vr.width - 8, vr.top + vr.height - 8, {steps: 6});
    await page.mouse.up();
    await page.keyboard.up("Shift");
    {
      const ok = await until(async () => (await state(page)).selection.length > 1);
      // (when it does not: what lay at the corners of the drag, and what the editor said - the reason, in the log)
      const why = ok ? "" : ": " + JSON.stringify(await page.evaluate(([a, b]) => ({
        at: [a, b].map(([x, y]) => { const e = document.elementFromPoint(x, y); return e ? e.tagName + "#" + e.id + "." + e.className : null; }),
        toast: document.querySelector("#toast")?.hidden === false ? document.querySelector("#toast").textContent : null,
        selection: window.KernStudio.state.selection, log: (window.KernStudio.state.log || []).slice(-3).map(e => e[1]),
      }), [[vr.left + 8, vr.top + 30], [vr.left + vr.width - 8, vr.top + vr.height - 8]]));
      // (and where the editor sees each actor on the screen, with its camera: inside the drag or not)
      const seen = ok ? "" : " actors " + JSON.stringify(await page.evaluate(() => {
        const k = window.KernStudio, rows = (k.state.outliner?.rows || []).filter(r => r.id).slice(0, 12);
        return {camera: k.status.camera, play: k.state.play?.state, at: rows.map(r => { const p = k.command({cmd: "project", id: r.id}); return [r.id, r.name, p.visible, Math.round(p.x), Math.round(p.y)]; })};
      })) + " viewport " + JSON.stringify([Math.round(vr.left), Math.round(vr.top), Math.round(vr.width), Math.round(vr.height)]);
      check(ok, "a marquee selects everything inside" + why + seen);
    }
    await cmd(page, {cmd: "select", ids: prevSelection});
    await cmd(page, {cmd: "tool", tool: "translate"});
  }

  // Sound: the C++ mixer plays through Web Audio (worklet), built-ins preview, imported files decode.
  {
    await page.mouse.click(5, 5);
    check(await until(async () => (await page.evaluate(() => window.KernStudio.audio))?.state === "running", 10000), "the audio context runs after the first click");
    const a0 = await page.evaluate(() => window.KernStudio.audio);
    check(a0.mode === "worklet", `audio goes through an AudioWorklet (${a0.mode})`);
    check(a0.rate >= 22050, `the mixer runs at the device rate (${a0.rate} Hz)`);
    await page.waitForTimeout(400);
    const a1 = await page.evaluate(() => window.KernStudio.audio);
    check(a1.consumed > a0.consumed, "the device consumes the mixer's output");
    await page.keyboard.press("Control+Space");
    await page.click('#drawer .tab[data-dtab="sounds"]');
    check(await until(async () => (await page.locator("#soundPane .snd").count()) >= 25), "the Sounds tab lists the built-in library");
    await page.locator('#soundPane .snd[data-sound="builtin:quack"]').click();
    check(await until(async () => (await status(page)).audio?.voices > 0, 5000), "clicking a sound previews it");
    check(await until(async () => (await status(page)).audio?.peakHold?.[0] > 0.01, 5000), "the preview is audible on the meter");
    // Import a generated WAV file.
    const sid = await page.evaluate(async () => {
      const rate = 22050, n = Math.round(rate * 2), bytes = new DataView(new ArrayBuffer(44 + n * 2));
      const str = (o, t) => { for (let i = 0; i < t.length; i++) bytes.setUint8(o + i, t.charCodeAt(i)); };
      str(0, "RIFF"); bytes.setUint32(4, 36 + n * 2, true); str(8, "WAVEfmt "); bytes.setUint32(16, 16, true);
      bytes.setUint16(20, 1, true); bytes.setUint16(22, 1, true); bytes.setUint32(24, rate, true); bytes.setUint32(28, rate * 2, true);
      bytes.setUint16(32, 2, true); bytes.setUint16(34, 16, true); str(36, "data"); bytes.setUint32(40, n * 2, true);
      for (let i = 0; i < n; i++) bytes.setInt16(44 + i * 2, Math.round(Math.sin(i / rate * 2 * Math.PI * 660) * 12000), true);
      return window.KernStudio.importSoundFile(new File([bytes.buffer], "beep.wav", {type: "audio/wav"}));
    });
    check(!!sid, `an imported WAV becomes a sound asset (${sid})`);
    const st = await state(page);
    check(st.sounds.imported.some(x => x.id === sid && Math.abs(x.duration - 2) < 0.05), "the import knows its duration");
    await cmd(page, {cmd: "stopSound"});
    await page.waitForTimeout(150);
    await cmd(page, {cmd: "previewSound", sound: sid});
    check(await until(async () => (await state(page)).sounds.previewing && (await status(page)).audio?.voices > 0, 5000), "the imported sound decodes and plays");
    await page.keyboard.press("Control+z");
    check(await until(async () => !(await state(page)).sounds.imported.some(x => x.id === sid)), "undo removes the imported sound");
    // Mute.
    await page.click("#muteBtn");
    check(await until(async () => (await state(page)).sounds.muted), "the status bar mutes the sound");
    await page.click("#muteBtn");
    await page.keyboard.press("Control+Space");
  }

  // Context menu on a right click (no drag).
  await page.mouse.click(c.x, c.y, {button: "right"});
  check(await until(async () => (await page.locator(".menu .mi").count()) > 2), "right click opens the viewport context menu");
  await page.keyboard.press("Escape");

  // Right clicks belong to the engine everywhere: the browser menu never opens, panels get engine menus.
  const native = await page.evaluate(() => {
    const out = {};
    for (const sel of ["#outliner", "#details", "#toolbar", "#statusbar", "#menubar", "body", "#details input"]) {
      const el = document.querySelector(sel);
      if (!el) continue;
      const ev = new MouseEvent("contextmenu", {bubbles: true, cancelable: true, clientX: 200, clientY: 200, button: 2});
      el.dispatchEvent(ev);
      out[sel] = ev.defaultPrevented;
      document.querySelectorAll(".menu").forEach(m => m.remove());
    }
    return out;
  });
  check(Object.values(native).length >= 5 && Object.values(native).every(Boolean), "no native browser context menu anywhere: " + JSON.stringify(native));
  await page.locator("#details .f input.num").first().click({button: "right"});
  check(await until(async () => (await page.locator(".menu .mi", {hasText: "Reset to Default"}).count()) === 1), "details fields have an engine context menu");
  await page.keyboard.press("Escape");
  await page.mouse.click(5, 5);

  // Deterministic undo: a scrub is one step, undo and redo restore exactly.
  const histBefore = (await state(page)).history?.index;
  const docBefore = await page.evaluate(() => window.KernStudio.engine.command({cmd: "packageText"}).text ?? "");
  const scrubLabel = page.locator("#details label.scrub").first();
  if (await scrubLabel.count()) {
    await scrubLabel.scrollIntoViewIfNeeded();
    const lb = await scrubLabel.boundingBox();
    await page.mouse.move(lb.x + lb.width / 2, lb.y + lb.height / 2);
    await page.mouse.down();
    for (let k = 1; k <= 8; k++) await page.mouse.move(lb.x + lb.width / 2 + k * 6, lb.y + lb.height / 2);
    await page.mouse.up();
    const after = (await state(page)).history;
    check(after?.index === histBefore + 1, `a scrub of ${8} moves is one undo step (${histBefore} -> ${after?.index})`);
    await page.keyboard.press("Control+z");
    const docUndo = await page.evaluate(() => window.KernStudio.engine.command({cmd: "packageText"}).text ?? "");
    check(await until(async () => (await state(page)).history?.index === histBefore) && docUndo === docBefore, "undo restores the exact document");
    await page.keyboard.press("Control+y");
    check(await until(async () => (await state(page)).history?.index === histBefore + 1), "redo re-applies the scrub");
    await page.keyboard.press("Control+z");
  }

  // Play in the viewport.
  await page.click("#playBtn");
  check(await until(async () => (await state(page)).play.state === "playing"), "Play starts the game");
  check(await until(async () => (await page.locator(".vp.active .k-hud-stats").count()) > 0), "the HUD shows while playing");
  await page.locator(".vp.active").click({position: {x: 200, y: 200}}).catch(() => {});
  await page.keyboard.down("KeyW");
  const playing = await until(async () => { const st = await status(page); return st.hud?.speed > 2 && st; }, 45000) || await status(page);
  await page.keyboard.up("KeyW");
  check(playing.hud && playing.hud.speed > 2, `W drives the hover car (${playing.hud?.speed} m/s)`);
  check(playing.hud?.pickupsTotal >= 24, `orbs to collect (${playing.hud?.pickupsTotal})`);
  await shot(page, "studio-play.png");
  await page.keyboard.press("F8");
  check(await until(async () => (await state(page)).play.state === "simulating"), "F8 ejects from the player");
  await page.keyboard.press("Escape");
  if ((await state(page)).play.state !== "editing") await page.keyboard.press("Escape");
  check(await until(async () => (await state(page)).play.state === "editing"), "Escape stops playing");

  // Simulate with the physics debug view.
  await cmd(page, {cmd: "showFlag", viewport: 0, flag: "colliders", value: true});
  await page.click("#simBtn");
  check(await until(async () => (await status(page)).sim?.bodies > 10), "Simulate builds the Box3D world");
  await page.waitForTimeout(400);
  await shot(page, "studio-simulate.png");
  await page.click("#stopBtn");
  check(await until(async () => (await state(page)).play.state === "editing"), "Stop ends the simulation");
  await cmd(page, {cmd: "showFlag", viewport: 0, flag: "colliders", value: false});

  // Four viewports.
  await page.click("#layoutBtn");
  await page.locator(".menu .mi", {hasText: "4 viewports"}).click();
  check(await until(async () => (await page.locator(".vp:not(.hidden)").count()) === 4), "quad layout shows four viewports");
  await page.waitForTimeout(300);
  check(await ink(page) > 40, "quad layout renders");
  await shot(page, "studio-quad.png");
  await page.locator('.vp[data-index="0"] [data-vp="maximize"]').click();
  check(await until(async () => (await page.locator(".vp:not(.hidden)").count()) === 1), "maximise returns to one viewport");

  // Play means play, now: every built-in level starts in the very command that asks for it. The classes of their
  // Blueprints come with the editor (templates.classes.wasm, tools/build_studio.sh) - nothing is compiled first.
  {
    await page.click('.mb[data-menu="file"]');
    await page.locator(".menu .mi", {hasText: "New Level"}).click();
    await until(async () => (await page.locator(".dialog .tpl:not(.proj)").count()) > 0);
    const ids = await page.locator(".dialog .tpl:not(.proj)").evaluateAll(els => els.map(e => e.dataset.tpl));
    await page.keyboard.press("Escape");
    check(ids.length === 6 && ids.every(Boolean), `the templates of New Level by their ids (${ids})`);
    for (const id of ids) {
      for (const mode of ["play", "simulate"]) {
        const r = await page.evaluate(([id, mode]) => {
          const k = window.KernStudio;
          k.command({cmd: "new", template: id});
          k.command({cmd: "play", mode});
          const out = {state: k.state.play?.state, classes: k.status.classes ?? null};
          k.command({cmd: "stop"});
          return out;
        }, [id, mode]);
        check(r.state !== "editing" && !r.classes, `${id}: ${mode} starts at once (${r.state}${r.classes ? ", waits for " + JSON.stringify(r.classes.missing) : ""})`);
      }
    }
  }

  // New level from a template via the dialog.
  await page.click('.mb[data-menu="file"]');
  await page.locator(".menu .mi", {hasText: "New Level"}).click();
  check(await until(async () => (await page.locator(".dialog .tpl:not(.proj)").count()) === 6), "New Level shows six templates (with Micro Duck)");
  check(await page.locator('.dialog .tpl.proj[data-project="spawncity"]', {hasText: "SpawnCity"}).count() === 1, "New Level shows SpawnCity among the example projects");
  await page.locator(".tpl", {hasText: "Physics Lab"}).click();
  await page.locator(".dialog .btn.primary").click();
  check(await until(async () => (await state(page)).level.name === "Physics Lab"), "Physics Lab opens");
  await page.click("#simBtn");
  check(await until(async () => (await status(page)).sim?.joints >= 10), "Physics Lab simulates its joints");
  await page.waitForTimeout(800);
  await shot(page, "studio-physics-lab.png");
  await page.click("#stopBtn");

  // Soldier (first-person shooter): the Shooting Range template, mouse fires, HUD shows ammo and crosshair.
  await cmd(page, {cmd: "new", template: "shootingRange"});
  await playLevel(page);
  check(await until(async () => (await status(page)).hud?.soldier?.ammo === 30, 30000), "Shooting Range plays a Soldier with a full magazine");
  check(await until(async () => (await page.locator(".vp .k-xh, .vp .k-xh-dot").count()) > 0, 20000), "the soldier HUD draws a crosshair");
  {
    const c = await vpCenter(page);
    await page.mouse.move(c.x, c.y);
    await page.mouse.down();  // capture click: does not fire
    await page.mouse.up();
    await page.mouse.down();
    check(await until(async () => (await status(page)).hud?.soldier?.ammo < 30, 120000), "holding the left mouse button fires");
    await page.mouse.up();
    // Aim with the right button, then fire with the left. The browser reports a second button
    // pressed while one is held as a pointermove (chorded buttons), not as a pointerdown.
    await page.mouse.down({button: "right"});
    check(await until(async () => (await status(page)).hud?.soldier?.aiming === true, 60000), "holding the right mouse button aims");
    const aimed = (await status(page)).hud.soldier.ammo;
    await page.mouse.down();
    check(await until(async () => { const so = (await status(page)).hud?.soldier; return so?.aiming && so.ammo < aimed; }, 120000), "the left button fires while the right one aims");
    await page.mouse.up();
    check((await status(page)).hud?.soldier?.aiming === true, "letting go of the left button keeps aiming");
    await page.mouse.up({button: "right"});
    check(await until(async () => (await status(page)).hud?.soldier?.aiming === false, 60000), "letting go of the right button stops aiming");
    await page.keyboard.press("Escape");
  }
  await page.waitForTimeout(300);
  if ((await state(page)).play?.state !== "editing") await cmd(page, {cmd: "stop"});
  // (the same level as a packaged game: played further down)
  const rangeFile = path.join(shots, "shooting-range-game.html");
  fs.writeFileSync(rangeFile, await page.evaluate(() => window.KernStudio.packageHtml("Shooting Range")));

  // Logic (Blueprint-style graph): start node, drag a wire into empty space, search, type a value, play.
  {
    await cmd(page, {cmd: "new", template: "basic"});
    await page.click("#logicBtn");
    check(await until(async () => await page.locator("#logicEditor:not([hidden]) .lg-canvas").count() === 1, 30000), "the Logic button opens the graph editor");
    await page.click(".lg-starts [data-t='event.begin']");
    check(await until(async () => await page.locator(".lg-node").count() === 1, 30000), "a start button adds Begin Play");
    const pin = await page.locator(".lg-node .lg-row.out[data-pin='then'] .lg-pin").first().boundingBox();
    await page.mouse.move(pin.x + 5, pin.y + 5);
    await page.mouse.down();
    await page.mouse.move(pin.x + 220, pin.y + 60, {steps: 5});
    await page.mouse.up();
    check(await until(async () => await page.locator(".lg-palette").count() === 1, 20000), "dropping a wire on empty space opens the node search");
    await page.keyboard.type("show message");
    check(await until(async () => (await page.locator(".lg-pal-it.active").textContent())?.startsWith("Show Message"), 20000), "the search finds Show Message");
    await page.keyboard.press("Enter");
    check(await until(async () => (await state(page)).logic?.links?.length === 1, 20000), "the new node is wired to the pin it came from");
    const txt = page.locator(".lg-node input.lg-lit.txt").first();
    await txt.fill("Hello from Logic");
    await txt.press("Enter");
    check(await until(async () => (await state(page)).logic?.issues?.filter(i => i.error).length === 0, 20000), "the graph compiles");
    await page.click(".lg-back");
    await cmd(page, {cmd: "spawn", item: "rolling_ball"});
    await playLevel(page);
    check(await until(async () => (await status(page)).hud?.message === "Hello from Logic", 60000), "Play runs the graph");
    check(await until(async () => (await status(page)).logic?.native >= 1, 30000), "the graph runs as its C++ class (compiled in the page)");
    await cmd(page, {cmd: "stop"});
    // Play means play, now: a change to the Blueprint is its class again within seconds, compiled as soon as it stands -
    // nobody asks for Play. The headers are read once when the compiler is built (prelude.pch.gz, tools/compile_pch.mjs),
    // not for every change, and their templates are instantiated there too: measured 1.1 s for this compilation
    // (3.1 s on a CI runner before the templates were), 8.4-8.8 s from the headers' text
    {
      const compiled = async () => (await state(page)).log.map(e => e[1]).filter(t => /^Compiled the classes of Level in /.test(t));
      const before = (await compiled()).length;
      await cmd(page, {cmd: "logicOpen", owner: 0});
      const message = (await state(page)).logic?.nodes?.find(n => n.type === "game.message")?.id;
      check((await cmd(page, {cmd: "logicValue", node: message, pin: "text", value: "Hello again"})).ok, "the Blueprint's text is changed");
      const again = await until(async () => (await compiled()).length > before, 120000);
      const seconds = again ? Number(/ in ([\d.]+) s/.exec((await compiled()).at(-1))[1]) : NaN;
      check(again && seconds < 4, `a changed Blueprint is its class again without Play, compiled in under 4 s (${seconds} s)`);
      await cmd(page, {cmd: "logicClose"});
    }
  }

  // The Micro Duck: its policy runs, its head camera and ToF show in the corner while playing.
  {
    await cmd(page, {cmd: "new", template: "basic"});
    await cmd(page, {cmd: "spawn", item: "micro_duck", at: [4, -3, 0]});
    await playLevel(page);
    {
      const shown = await until(async () => (await status(page)).robot?.zones?.length === 64, 60000);
      // (when it does not: what plays, who the player is, which viewport is active and shows the robot camera, the frames)
      const why = shown ? "" : ": " + JSON.stringify(await page.evaluate(() => {
        const K = window.KernStudio, st = K.state, su = K.status;
        return {play: st.play, frames: K.frames(), active: (st.viewports || []).map(v => ({i: v.index, active: v.active, visible: v.visible, robotCamera: v.flags?.robotCamera})),
                hud: su.hud && {player: su.hud.player, walker: su.hud.walker}, robot: su.robot ?? null, layout: st.layout, logic: st.logic?.open ?? null,
                log: (st.log || []).slice(-4).map(e => e[1])};
      }));
      check(shown, "the Micro Duck shows its head camera and ToF while playing" + why);
    }
    // Its whole policy set reached the engine: nothing the level needs is still pending.
    const pending = () => page.evaluate(() => { const e = window.KernStudio.engine; return e.result(e.e.kern_studio_pending_policies()) || []; });
    check(await until(async () => (await pending()).length === 0, 60000), "every network of the Micro Duck's set is loaded (pending: " + JSON.stringify(await pending()) + ")");
    await cmd(page, {cmd: "stop"});
  }

  // Help.
  await page.evaluate(() => { window.__keys = []; addEventListener("keydown", e => window.__keys.push(e.code + (e.defaultPrevented ? "!" : ""))); });
  await page.keyboard.press("F1");
  {
    const shown = await until(async () => (await page.locator(".dialog .keys tr").count()) > 10);
    const why = shown ? "" : await page.evaluate(() => `focus=${document.activeElement?.tagName}#${document.activeElement?.id}.${document.activeElement?.className} ` +
      `dialogs=${document.querySelectorAll(".dialog").length} logic=${!document.getElementById("logicEditor")?.hidden} locked=${!!document.pointerLockElement} keys=${(window.__keys || []).join(",")} ` +
      `layer=${document.getElementById("dialogLayer")?.innerHTML.length ?? "-"} menus=${document.querySelectorAll(".menu-pop, .popup").length} ` +
      `frames=${window.KernStudio.frames()} dlg=${window.KernStudio.dialog} lgc=${window.KernStudio.logicOpenCached} direct=${(() => { const r = window.KernStudio.command({cmd: "dialog", name: "controls"}); return r.ok + "/" + document.querySelectorAll(".dialog .keys tr").length; })()}`);
    check(shown, "F1 shows the controls" + (why ? ` (${why})` : ""));
  }
  await page.keyboard.press("Escape");

  // Multiplayer in the editor: a listen server and a local client in the next viewport.
  await cmd(page, {cmd: "new", template: "orbRun"});
  await cmd(page, {cmd: "netPlayers", players: 2});
  await playLevel(page);
  check(await until(async () => (await status(page)).net?.clients?.[0]?.hud?.status === "playing", 45000), "2 players: the local client joins the listen server");
  check((await status(page)).net?.players === 2, "the server counts both players");
  await page.waitForTimeout(500);
  await shot(page, "studio-multiplayer.png");
  await cmd(page, {cmd: "stop"});
  await cmd(page, {cmd: "netPlayers", players: 1});
  await cmd(page, {cmd: "layout", layout: "single"});

  // Online between two tabs of the browser (BroadcastChannel transport, Kern Net on top).
  {
    // Both tabs play the lighter Shooting Range (software rendering of two cities is too slow here).
    await cmd(page, {cmd: "new", template: "shootingRange"});
    const guest = await ctx.newPage();
    guest.on("pageerror", e => errors.push("guest: " + e.message));
    await guest.goto(base + "/generated/studio.html");
    await guest.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 2, null, {timeout: 240000});
    await cmd(guest, {cmd: "new", template: "shootingRange"});
    await cmd(page, {cmd: "submitDialog", name: "netHost", values: {room: "e2e", relay: ""}});
    check(await until(async () => (await status(page)).net?.role === "server", 15000), "Host Online Game starts a server");
    await cmd(guest, {cmd: "submitDialog", name: "netJoin", values: {room: "e2e", relay: ""}});
    check(await until(async () => (await status(guest)).net?.status?.startsWith("Connected (slot"), 90000), "a second tab joins the hosted game");
    check(await until(async () => (await status(page)).net?.players === 2, 60000), "the host sees two players");
    const gs = await status(guest);
    check(gs.hud?.status === "playing", "the guest plays the host's game");
    await cmd(guest, {cmd: "netStop"});
    check(await until(async () => (await status(page)).net?.players === 1, 60000), "the host notices the guest leaving");
    await cmd(page, {cmd: "netStop"});
    await guest.close();
  }

  // Package a game and play the packaged page.
  await cmd(page, {cmd: "new", template: "orbRun"});
  const html = await page.evaluate(() => window.KernStudio.packageHtml("Orb Run"));
  check(html.length > 500000 && html.includes("startGame"), `packaged game written (${(html.length / 1048576).toFixed(1)} MB)`);
  const gameFile = path.join(shots, "orb-run-game.html");
  fs.writeFileSync(gameFile, html);
  check(errors.length === 0, "no page errors in the studio" + (errors.length ? ": " + errors.slice(0, 3).join(" | ") : ""));
  await ctx.close();

  const gctx = await browser.newContext({viewport: {width: 1100, height: 680}});
  const game = await gctx.newPage();
  const gerrors = [];
  game.on("pageerror", e => gerrors.push(e.message));
  await game.goto(pathToFileURL(gameFile).href);
  await game.waitForFunction(() => window.KernGame, null, {timeout: 90000});
  check(await until(async () => (await game.evaluate(() => window.KernGame.status.hud?.status)) === "playing"), "the packaged game plays");
  await game.click("#gl", {position: {x: 500, y: 300}}).catch(() => {});
  await game.keyboard.down("KeyW");
  const gs = await until(async () => { const st = await game.evaluate(() => window.KernGame.status); return st.hud?.speed > 2 && st; }, 45000) || await game.evaluate(() => window.KernGame.status);
  await game.keyboard.up("KeyW");
  check(gs.hud.speed > 2, `the packaged game drives (${gs.hud.speed} m/s)`);
  check(await until(async () => (await game.evaluate(() => window.KernGame.audio?.context?.state)) === "running", 10000), "the packaged game's audio runs");
  check(await until(async () => (await game.evaluate(() => window.KernGame.status.audio?.voices)) >= 2, 10000), "the packaged game plays music and the engine");
  check(await game.evaluate(() => window.KernGame.audio.mode) !== "none", `the packaged game outputs sound (${await game.evaluate(() => window.KernGame.audio.mode)})`);
  check(await ink(game) > 40, "the packaged game renders");
  check(await game.locator(".k-hud-stats").count() === 1, "the packaged game shows its HUD");
  await shot(game, "game.png");
  check(gerrors.length === 0, "no page errors in the game" + (gerrors.length ? ": " + gerrors.join(" | ") : ""));
  await gctx.close();

  // The packaged first-person game: aim with the right mouse button, fire with the left.
  {
    const rctx = await browser.newContext({viewport: {width: 1100, height: 680}});
    const range = await rctx.newPage();
    const rerrors = [];
    range.on("pageerror", e => rerrors.push(e.message));
    await range.goto(pathToFileURL(rangeFile).href);
    await range.waitForFunction(() => window.KernGame, null, {timeout: 90000});
    const soldier = () => range.evaluate(() => window.KernGame.status.hud?.soldier);
    check(await until(async () => (await soldier())?.ammo === 30, 60000), "the packaged Shooting Range plays a Soldier");
    await range.mouse.move(550, 340);
    await range.mouse.down();  // the capture click
    await range.mouse.up();
    check(await until(() => range.evaluate(() => !!document.pointerLockElement), 20000), "the packaged game captures the mouse");
    const before = (await soldier()).ammo;
    await range.mouse.down({button: "right"});
    check(await until(async () => (await soldier())?.aiming === true, 60000), "the packaged game aims with the right mouse button");
    await range.mouse.down();
    check(await until(async () => { const so = await soldier(); return so?.aiming && so.ammo < before; }, 120000), "the packaged game fires with the left button while the right one aims");
    await range.mouse.up();
    await range.mouse.up({button: "right"});
    check(await until(async () => (await soldier())?.aiming === false, 60000), "the packaged game stops aiming when the right button is let go");
    check(rerrors.length === 0, "no page errors in the packaged Shooting Range" + (rerrors.length ? ": " + rerrors.join(" | ") : ""));
    await rctx.close();
  }

  // The same game on a phone: the engine detects touch, draws its sticks and never locks the pointer.
  const tctx = await browser.newContext({viewport: {width: 844, height: 390}, hasTouch: true, isMobile: true, deviceScaleFactor: 1});
  const phone = await tctx.newPage();
  const terrors = [];
  phone.on("pageerror", e => terrors.push(e.message));
  await phone.goto(pathToFileURL(gameFile).href);
  await phone.waitForFunction(() => window.KernGame, null, {timeout: 90000});
  const tst = await until(async () => { const st = await phone.evaluate(() => window.KernGame.status); return st.touch && st; }, 30000);
  check(tst?.input?.device === "touch", "a phone is detected as a touch device");
  check(await phone.locator(".k-touch .ts").count() === 2, "the touch sticks are drawn");
  const cdp = await tctx.newCDPSession(phone);
  const touch = (type, pts) => cdp.send("Input.dispatchTouchEvent", {type, touchPoints: pts.map(([x, y], i) => ({x, y, id: i + 1}))});
  const mx = tst.touch.move.x + tst.touch.move.size / 2, my = tst.touch.move.y + tst.touch.move.size / 2;
  await touch("touchStart", [[mx, my]]);
  for (let k = 1; k <= 6; k++) await touch("touchMove", [[mx, my - k * 14]]);
  const moving = await until(async () => (await phone.evaluate(() => window.KernGame.status.hud?.speed)) > 1.5, 30000);
  check(moving, "the left touch stick moves the player");
  check(await phone.evaluate(() => window.KernGame.status.touch?.move?.live) === true, "the stick shows the thumb");
  await touch("touchEnd", []);
  check(await phone.evaluate(() => !document.pointerLockElement), "touch play never locks the pointer");
  await shot(phone, "game-phone.png");
  check(terrors.length === 0, "no page errors on the phone" + (terrors.length ? ": " + terrors.join(" | ") : ""));
  await tctx.close();
}

// ---- module build (development page) ------------------------------------------------
{
  const {ctx, page, errors} = await openStudio(base + "/kern/web/studio/index.html", {width: 1280, height: 800});
  const s = await state(page);
  check(s.level.name === "Orb Run", "module build starts with Orb Run");
  check(await ink(page) > 40, "module build renders");
  // The colour picker is the editor's own: every colour on the way applies at once - while the pointer is still down -,
  // the panel is not rebuilt under it, and the whole session is one undo step. (A phone's own picker reports only the
  // colour one confirms: Chris, 24.12.2026.)
  {
    await cmd(page, {cmd: "spawn", item: "cube", at: [40, 40, 120]});
    const sel = '#details .color:has([data-hex][data-path="components.mesh.material.color"]) [data-swatch]';
    check(await until(() => page.locator(sel).count()), "color: the cube's colour swatch is in the details panel");
    const colorOf = () => page.evaluate(() => window.KernStudio.state.details.sections.flatMap(s => s.fields).find(f => f.path === "components.mesh.material.color")?.value);
    const histBefore = (await state(page)).history?.index;
    const before = await colorOf();
    await page.evaluate(sel => { window.__swatch = document.querySelector(sel); }, sel);
    await page.locator(sel).click();
    check(await until(() => page.locator(".colorpop .cp-sv").isVisible()), "color: a press on the swatch opens the editor's picker");
    // a drag through the field: full saturation and value at its top right corner (one channel full, one empty), less
    // on the way there
    const pure = c => { const v = [1, 3, 5].map(i => parseInt(c.slice(i, i + 2), 16)); return Math.max(...v) >= 253 && Math.min(...v) <= 2; };
    const box = await page.locator(".colorpop .cp-sv").boundingBox();
    await page.mouse.move(box.x + box.width * 0.5, box.y + box.height * 0.5);
    await page.mouse.down();
    const mid = await until(async () => (await colorOf()) !== before, 10000) && await colorOf();
    await page.mouse.move(box.x + box.width - 1, box.y + 1, {steps: 4});
    const corner = await until(async () => { const c = await colorOf(); return c !== mid && pure(c); }, 10000) && await colorOf();
    check(mid && corner, `color: every colour of a drag applies while the pointer is down (${before} -> ${mid} -> ${corner})`);
    await page.mouse.up();
    // the strip of hues, typed hex, a colour to take
    await page.locator(".colorpop .cp-hue").evaluate(el => { el.value = "240"; el.dispatchEvent(new Event("input", {bubbles: true})); });
    const blue = await until(async () => /^#0[0-2]0[0-2]f[d-f]$/.test(await colorOf()), 10000);
    await page.locator(".colorpop .cp-hex").fill("#12ab34");
    const typed = await until(async () => (await colorOf()) === "#12ab34", 10000);
    await page.locator('.colorpop [data-chip="#e5484d"]').click();
    const chip = await until(async () => (await colorOf()) === "#e5484d", 10000);
    check(blue && typed && chip, `color: the hue strip, typed hex and a colour chip each apply at once (${blue}, ${typed}, ${chip})`);
    const f = await page.evaluate(() => window.KernStudio.frames());
    await until(() => page.evaluate(n => window.KernStudio.frames() > n + 2, f));  // panels had their chance to rebuild
    check(await page.evaluate(() => window.__swatch.isConnected) && await page.locator(".colorpop").count() === 1, "color: the swatch and its picker stay in place meanwhile");
    await page.locator(".colorpop .cp-done").click();
    check(await until(async () => await page.locator(".colorpop").count() === 0) && (await state(page)).history?.index === histBefore + 1, "color: Done closes it; the picker session is one undo step");
    check(await until(async () => await page.locator(sel).evaluate(el => getComputedStyle(el).backgroundColor) === "rgb(229, 72, 77)"), "color: the swatch shows the colour taken");
    await cmd(page, {cmd: "undo"});
    check(await until(async () => (await colorOf()) === before), "color: undo takes the whole session back");
  }
  // The standard materials (Content Drawer > Materials, kern/game/materials.h): a click puts one on the selection, a
  // drop puts one on the actor under the pointer - selected or not -, each one undo step. (Chris, 24.12.2026)
  {
    const selected = (await state(page)).selection;   // (what the checks after this one work on: left as it was)
    const cube = (await cmd(page, {cmd: "spawn", item: "cube"})).id;
    const look = async id => { const a = await page.evaluate(id => { const k = window.KernStudio; k.command({cmd: "select", ids: [id]}); const f = k.state.details.sections.flatMap(s => s.fields); const v = p => f.find(x => x.path === p)?.value; return [v("components.mesh.material.color"), v("components.mesh.material.metalness")]; }, id); return a; };
    const drawerWasHidden = await page.locator("#drawer").isHidden();   // (the layout the checks after this one click in: left as it was)
    if (drawerWasHidden) await page.click("#drawerBtn");
    await page.click('#drawer .tab[data-dtab="materials"]');
    check(await until(async () => await page.locator("#materialPane .tile.mat").count() >= 30), "materials: the Content Drawer shows the standard materials");
    const gold = await page.evaluate(() => window.KernStudio.command({cmd: "materials"}).groups.flatMap(g => g.items).find(m => m.id === "gold"));
    const histBefore = (await state(page)).history?.index;
    await cmd(page, {cmd: "select", ids: [cube]});
    await page.click('#materialPane .tile[data-material="gold"]');
    const clicked = await look(cube);
    check(clicked[0] === gold.color && clicked[1] === 1 && (await state(page)).history?.index === histBefore + 1, `materials: a click puts Gold on the selection, one undo step (${clicked})`);
    // dropped on the cube while nothing is selected
    await cmd(page, {cmd: "select", ids: []});
    const copper = await page.evaluate(() => window.KernStudio.command({cmd: "materials"}).groups.flatMap(g => g.items).find(m => m.id === "copper"));
    const dropped = await page.evaluate(async id => {
      const k = window.KernStudio;
      k.command({cmd: "select", ids: [id]});
      k.command({cmd: "focus", viewport: 0});
      await new Promise(r => setTimeout(r, 1500));   // (the camera arrives)
      k.command({cmd: "select", ids: []});
      const at = k.command({cmd: "project", id}), r = k.viewportRect(0);
      const el = document.elementFromPoint(r.left + at.x, r.top + at.y)?.closest(".vp");
      const data = new DataTransfer();
      data.setData("text/x-kern-material", "copper");
      for (const type of ["dragover", "drop"]) el?.dispatchEvent(new DragEvent(type, {bubbles: true, cancelable: true, dataTransfer: data, clientX: r.left + at.x, clientY: r.top + at.y}));
      return {visible: at.visible, on: !!el};
    }, cube);
    const got = await look(cube);
    check(dropped.visible && dropped.on && got[0] === copper.color, `materials: dropped on an actor, Copper is on it (${JSON.stringify(dropped)}, ${got})`);
    await cmd(page, {cmd: "undo"});
    check((await look(cube))[0] === gold.color, "materials: undo takes the drop back");
    // nothing selected: a click says so and changes nothing
    await cmd(page, {cmd: "select", ids: []});
    const h = (await state(page)).history?.index;
    await page.click('#materialPane .tile[data-material="chrome"]');
    check(await until(async () => /Material: select/.test(await page.locator("#toast").textContent().catch(() => ""))) && (await state(page)).history?.index === h, "materials: with nothing selected a click says what to do and changes nothing");
    await cmd(page, {cmd: "select", ids: [cube]});
    await cmd(page, {cmd: "delete"});
    await cmd(page, {cmd: "select", ids: selected});
    if (drawerWasHidden) {
      await page.click("#drawerBtn");
      check(await until(() => page.locator("#drawer").isHidden()), "materials: the Content Drawer closes again");
    }
  }
  // Collision channels: the level names them, a collider shows a box per name (Box3D's category
  // and mask bits behind them).
  {
    await cmd(page, {cmd: "setWorld", path: "world.channels", value: "World, Vehicle, Drone"});
    await cmd(page, {cmd: "addComponent", type: "collider"});
    const box = (path, bit) => `#details .flags.channels input[data-path="${path}"][data-part="${bit}"]`;
    check(await until(() => page.locator(box("components.colliders.0.category", 1)).count()), "channels: a collider's channels are boxes with the level's names");
    const labels = await page.locator('#details .flags.channels').first().locator("label").allTextContents();
    check(labels.join("|") === "World|Vehicle|Drone", `channels: the boxes carry the names (${labels.join("|")})`);
    const bitsOf = path => page.evaluate(path => window.KernStudio.state.details.sections.flatMap(s => s.fields).find(f => f.path === path)?.value, path);
    check(await bitsOf("components.colliders.0.category") === 1 && await bitsOf("components.colliders.0.mask") === 4294967295, "channels: a new collider is of the first channel and collides with all");
    await page.click(box("components.colliders.0.category", 1));
    await page.click(box("components.colliders.0.category", 0));
    check(await until(async () => (await bitsOf("components.colliders.0.category")) === 2), "channels: ticking Vehicle and unticking World makes it a vehicle (bit 2)");
    await page.click(box("components.colliders.0.mask", 2));
    check(await until(async () => (await bitsOf("components.colliders.0.mask")) === 4294967291), "channels: unticking Drone under Collides with clears only that bit");
  }
  // The project (kern/docs/project.md) in the outliner: its program Blueprints added and opened in the Blueprint editor,
  // its levels and start level, saved and opened from a .kproject file; a wrong one says where and why.
  {
    // (on a desktop the outliner stands beside the viewport: no tabs)
    await page.click("#projectBox > summary");
    await cmd(page, {cmd: "projectSet", levels: ["levels/a.klevel", "levels/b.klevel"]});
    check(await until(async () => await page.locator('#projectBody input[name="projectStart"]').count() === 2), "project: the outliner lists its levels");
    await page.check('#projectBody input[name="projectStart"][value="levels/b.klevel"]');
    check(await until(async () => (await state(page)).project.startLevel === "levels/b.klevel"), "project: a click on a level makes it the start level");
    await page.fill("#projectBpName", "Spiel");
    // With the Content Drawer open in this window (1024 x 640) the Outliner is 122 px high and the project's box
    // 281: the box hung out under the Details panel, which covered its Add. The Outliner's panel scrolls now.
    {
      const drawerWasHidden = await page.locator("#drawer").isHidden();
      if (drawerWasHidden) await page.click("#drawerBtn");
      await page.locator('#projectBody [data-act="addBp"]').scrollIntoViewIfNeeded();
      const seen = await page.evaluate(() => {
        const add = document.querySelector('#projectBody [data-act="addBp"]'), r = add.getBoundingClientRect(), panel = document.getElementById("outlinerPanel").getBoundingClientRect();
        return {own: document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2) === add, inside: r.top >= panel.top && r.bottom <= panel.bottom + 0.5, panel: Math.round(panel.height)};
      });
      check(seen.own && seen.inside, `project: with the Content Drawer open its Add is inside the Outliner and nothing covers it (${JSON.stringify(seen)})`);
      if (drawerWasHidden) await page.click("#drawerBtn");
    }
    await page.click('#projectBody [data-act="addBp"]');
    check(await until(async () => (await state(page)).project.blueprints.map(b => b.name).join() === "Spiel"), "project: a program Blueprint is added by name");
    await page.click('#projectBody .prow[data-name="Spiel"] [data-act="openBp"]');
    check(await until(async () => { const l = (await state(page)).logic; return l?.open && l.program && l.ownerName === "Spiel"; }), "project: a click opens the program Blueprint in the Blueprint editor");
    await cmd(page, {cmd: "logicClose"});
    const saved = await cmd(page, {cmd: "projectSave"});
    check(saved.ok && saved.file === "Untitled.kproject" && JSON.parse(saved.text).blueprints[0].name === "Spiel", "project: Save gives the .kproject with its Blueprints");
    await page.fill("#projectBpName", "Spiel");
    await page.click('#projectBody [data-act="addBp"]');
    check(await until(async () => /the project has a Blueprint "Spiel" already/.test(await page.locator("#toast").textContent())) &&
          (await state(page)).project.blueprints.length === 1, "project: a name stands once (the page says so)");
    // The project's Blueprints in the Content Drawer, as a content browser: a tile each; a double-click opens it;
    // copied (and named) from its menu, moved by dragging it onto a folder, deleted with Delete - each one undo step
    if (await page.locator("#drawer").isHidden()) await page.click("#drawerBtn");
    await page.click('#drawer .tab[data-dtab="blueprints"]');
    const bpTile = name => page.locator(`#bpPane .bp-tile[data-bp="${name}"]`);
    check(await until(async () => await bpTile("Spiel").isVisible()), "blueprints: the Content Drawer shows the project's Blueprint as a tile");
    await bpTile("Spiel").dblclick();
    const bpOpened = await until(async () => { const l = (await state(page)).logic; return l?.open && l.program && l.ownerName === "Spiel"; });
    const drawerAfter = await page.locator("#drawer").isHidden();
    check(bpOpened && drawerAfter, "blueprints: a double-click opens it in the Blueprint editor (the drawer makes room)" +
          (bpOpened && drawerAfter ? "" : `: opened ${!!bpOpened}, drawer hidden ${drawerAfter}, logic ${JSON.stringify((await state(page)).logic?.ownerName ?? null)}, errors ${JSON.stringify(errors.slice(-3))}`));
    await cmd(page, {cmd: "logicClose"});
    check(await until(async () => await page.locator("#drawer").isVisible() && await bpTile("Spiel").isVisible()),
          "blueprints: back at the viewport the drawer is open again, as it was");
    await bpTile("Spiel").click({button: "right"});
    await page.locator("#menuLayer .mi", {hasText: /^Duplicate/}).click();
    const bpRename = page.locator("#bpPane .bp-rename");
    check(await until(async () => await bpRename.isVisible()) && (await state(page)).project.blueprints.some(b => b.name === "Spiel_Copy"),
          "blueprints: Duplicate copies it - and asks for the copy's name");
    await bpRename.fill("Spiel2");
    await bpRename.press("Enter");
    check(await until(async () => (await state(page)).project.blueprints.map(b => b.name).join() === "Spiel,Spiel2"), "blueprints: the copy is named in place");
    await page.click("#bpPane [data-bp-newfolder]");
    check(await until(async () => await page.locator('#bpPane .bp-frow[data-folder="NewFolder"]').isVisible()), "blueprints: New Folder makes a folder");
    await page.click("#bpPane [data-folder-all]");
    await bpTile("Spiel2").dragTo(page.locator('#bpPane .bp-frow[data-folder="NewFolder"]'));
    check(await until(async () => (await state(page)).project.blueprints.find(b => b.name === "Spiel2")?.folder === "NewFolder"),
          "blueprints: a tile dragged onto a folder moves the Blueprint there");
    await page.locator('#bpPane .bp-frow[data-folder="NewFolder"]').click({button: "right"});
    await page.locator("#menuLayer .mi", {hasText: /^Rename/}).click();
    await page.locator("#bpPane .bp-frename").fill("Regeln");
    await page.locator("#bpPane .bp-frename").press("Enter");
    check(await until(async () => (await state(page)).project.blueprints.find(b => b.name === "Spiel2")?.folder === "Regeln" &&
                                  await page.locator('#bpPane .bp-frow[data-folder="Regeln"]').isVisible()),
          "blueprints: a folder renamed from its menu takes its Blueprints with it");
    const actorsBefore = JSON.stringify((await state(page)).actors);
    await bpTile("Spiel2").click();
    await page.keyboard.press("Delete");
    check(await until(async () => (await state(page)).project.blueprints.map(b => b.name).join() === "Spiel") &&
          JSON.stringify((await state(page)).actors) === actorsBefore, "blueprints: Delete removes it (and nothing of the level)");
    await cmd(page, {cmd: "undo"});
    check(await until(async () => (await state(page)).project.blueprints.some(b => b.name === "Spiel2")), "blueprints: undo brings it back");
    await cmd(page, {cmd: "projectBlueprint", op: "remove", name: "Spiel2"});
    await page.click("#drawerClose");
    await page.setInputFiles("#fileProject", {name: "bad.kproject", mimeType: "application/json", buffer: Buffer.from('{"format":"kern-project","startLevel":"x"}')});
    check(await until(async () => (await state(page)).log.some(e => /startLevel "x": is none of the project.s levels/.test(e[1]))), "project: a wrong file is refused with where and why");
    // (a project opens with its levels - the .kproject and the files of the levels it names, chosen together; alone it
    // is refused, the missing levels named)
    const levelFile = name => ({name, mimeType: "application/json", buffer: Buffer.from(`{"format":"kern-level","version":1,"name":"${name}","nextId":1,"actors":[]}`)});
    const second = {name: "Spiel.kproject", mimeType: "application/json", buffer: Buffer.from(saved.text.replace('"Untitled"', '"Zweites"'))};
    await page.setInputFiles("#fileProject", second);
    check(await until(async () => /not given: levels\/a\.klevel, levels\/b\.klevel/.test(await page.locator("#toast").textContent())), "project: a .kproject without its levels is refused, the levels named");
    await page.setInputFiles("#fileProject", [second, levelFile("a.klevel"), levelFile("b.klevel")]);
    check(await until(async () => (await state(page)).project.name === "Zweites" && !(await state(page)).project.dirty), "project: a .kproject opens from its files, with its levels");
    // (a link opens a project of the page with its levels: ?project=<its path> - kernengine.de/editor/?project=spawncity;
    // another page's address is refused)
    {
      const linked = await ctx.newPage();
      linked.on("pageerror", e => errors.push("linked: " + e.message));
      await linked.goto(base + "/generated/studio.html?project=/kern/games/murmel/murmel.kproject");
      await linked.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 2, null, {timeout: 240000});
      check(await until(async () => { const p = (await state(linked)).project; return p?.name === "Murmel" && p.levels?.length === 2 && !p.dirty; }, 60000),
            "project: ?project=<path> opens the project of the page with its levels");
      await linked.goto(base + "/generated/studio.html?project=https://example.com/x.kproject");
      await linked.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 2, null, {timeout: 240000});
      check(await until(async () => /another page - a link opens only a project of this page/.test(await linked.locator("#toast").textContent())),
            "project: ?project= of another page is refused");
      await linked.close();
    }
    // SpawnCity, whose Blueprints this editor carries as their classes: Begin Play is no node of one of its libraries,
    // and a change of a program Blueprint - after which it and the Blueprints that use it run in the interpreter, many
    // times slower (Chris, 14.12.2026: the editor at 1 fps) - pauses the game's world in the viewport instead of
    // stalling the editor; undo brings it back as it was built (Studio::start_world_preview)
    {
      // (a browser of its own: what it remembers of its last session - the project - is not the main page's)
      const sctx = await browser.newContext({viewport: {width: 1280, height: 800}});
      const sc = await sctx.newPage();
      sc.on("pageerror", e => errors.push("spawncity: " + e.message));
      await sc.goto(base + "/generated/studio.html?project=/kern/games/spawncity/level/spawncity.kproject");
      await sc.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 2, null, {timeout: 240000});
      const native = async () => (await status(sc)).worldPreview?.logic?.native || 0;
      check(await until(async () => await native() > 0, 240000), "spawncity: its world in the viewport, its Blueprints as their classes");
      // The editor opened anew without a link reopens the level of the last session - with the project it belongs to, read
      // anew from where it lies: its Blueprints stand in the Content Drawer again (Chris, 16.12.2026: after a reload
      // often 0 Blueprints - the level came back alone)
      {
        const count = await sc.evaluate(() => window.KernStudio.engine.state().project?.blueprints?.length || 0);
        const kept = await until(async () => await sc.evaluate(() => { try { return !!JSON.parse(localStorage.getItem("kern-studio.last.v1") || "null")?.project; } catch { return false; } }), 30000);
        const again = await sctx.newPage();
        again.on("pageerror", e => errors.push("spawncity reopened: " + e.message));
        await again.goto(base + "/generated/studio.html");
        await again.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 2, null, {timeout: 240000});
        const back = await until(async () => await again.evaluate(() => window.KernStudio.engine.state().project?.blueprints?.length || 0) === count, 240000);
        const tiles = back && await until(async () => await again.locator("#bpPane .bp-tile[data-bp]").count() === count, 30000);
        check(kept && count > 30 && back && tiles,
              `spawncity: opened anew without a link, the project of the last session is back with its ${count} Blueprints (remembered ${kept}, in the Content Drawer ${await again.locator("#bpPane .bp-tile[data-bp]").count()})`);
        await again.close();
      }
      check((await cmd(sc, {cmd: "logicOpen", program: "spiel_cpp"})).ok, "spawncity: spiel_cpp opens");
      // (how quick this browser draws the editor with the game's world as its classes: the measure below; a runner's
      // software GL draws few frames anyway)
      // (counted over 10 s: a runner's software GL draws the city at about one frame a second - in 2 s that is 0, 1 or
      // 2 frames by chance, with or without anything holding the editor up; CI 16.12.2026: 0 against 1, no long task
      // of the page's thread in those 2 s)
      // (beside the editor's frames, how often the browser offered one - requestAnimationFrame - in the same 10 s: few
      // frames with as many offers is the browser's drawing held up, few frames with many offers the editor's)
      await sc.evaluate(() => { window.__offers = 0; const offer = () => { ++window.__offers; requestAnimationFrame(offer); }; requestAnimationFrame(offer); });
      const offers = [];
      const framesIn10s = async () => {
        const a = await sc.evaluate(() => [window.KernStudio.frames(), window.__offers]);
        await sc.waitForTimeout(10000);
        const b = await sc.evaluate(() => [window.KernStudio.frames(), window.__offers]);
        offers.push(b[1] - a[1]);
        return b[0] - a[0];
      };
      const quick = await framesIn10s();
      // (what holds the page's thread up, when it is not as quick: its long tasks, as the browser counts them)
      await sc.evaluate(() => { window.__longTasks = []; new PerformanceObserver(l => window.__longTasks.push(...l.getEntries().map(e => `${Math.round(e.startTime)}+${Math.round(e.duration)}`))).observe({type: "longtask"}); });
      // (and what ran in them: the scripts of each long frame, as the browser names them; how much of the time the thread
      // computed - ThreadTime, its own CPU clock -: a thread that is held without computing waits, for the drawing for
      // one)
      await sc.evaluate(() => { window.__longFrames = []; new PerformanceObserver(l => window.__longFrames.push(...l.getEntries().map(e => ({at: Math.round(e.startTime), ms: Math.round(e.duration), scriptsMs: Math.round((e.scripts || []).reduce((sum, x) => sum + x.duration, 0)),
        render: e.renderStart ? Math.round(e.renderStart - e.startTime) : null, scripts: (e.scripts || []).map(x => `${x.invoker || x.invokerType} ${x.sourceFunctionName} ${Math.round(x.startTime - e.startTime)}+${Math.round(x.duration)}`)})))).observe({type: "long-animation-frame"}); });
      const clock = await sctx.newCDPSession(sc);
      await clock.send("Performance.enable", {timeDomain: "threadTicks"});
      const computed = async () => (await clock.send("Performance.getMetrics")).metrics.find(m => m.name === "ThreadTime")?.value * 1000;
      const pal = await cmd(sc, {cmd: "logicPalette", query: "begin play"});
      check(!(pal.items || []).some(i => i.type === "event.begin"), "spawncity: a library's palette has no Begin Play");
      const begin = await cmd(sc, {cmd: "logicAdd", type: "event.begin", x: 0, y: 0});
      check(!begin.ok && /a library keeps nothing/.test(begin.error || ""), "spawncity: Begin Play is not taken into a library");
      check((await cmd(sc, {cmd: "logicAdd", type: "math.mul", params: {type: "f64"}, x: 0, y: 0})).ok, "spawncity: a node added to spiel_cpp");
      // (its class and the App's - which uses it - are compiled in the page now; the world stays as it was meanwhile, nothing
      // of the game runs in the interpreter: docs/studio.md "Klassen")
      check(await until(async () => { const s = await status(sc); return s.worldPreview && ["spiel_cpp", "SpawnCity"].every(n => s.classes?.missing?.includes(n)); }, 60000) &&
            await until(async () => (await state(sc)).log.some(e => /^Compiling the classes of .*spiel_cpp/.test(e[1])), 60000),
            "spawncity: the changed game's world stays while the classes of what changed are compiled (and the log says so)");
      const from = await sc.evaluate(() => performance.now());
      const cpuBefore = await computed();
      const meanwhile = await framesIn10s();
      const cpu = Math.round(await computed() - cpuBefore);
      // What is the editor's in "as quick": it draws every frame the browser offers it, and its thread is free at least
      // half of the time - what it computed (its CPU clock), and what its scripts held it, waiting included (the long
      // frames' scripts, as the browser names them). How many frames the browser offers is not the editor's: on the CI's
      // software GL the compiler's worker and the drawing share the cores, and the editor drew 0 to 11 frames in the
      // 10 s of the compile against 14 to 39 before (six failed runs, 23./24.12.2026; the two that counted the offers:
      // 8 drawn of 8 and 2 of 2). Nor are the browser's long tasks, which this check counted before: they hold the
      // browser's own waiting, with no script of the page and no computing in it. Measured 25.12.2026, two cores: 10257 ms of long tasks in these
      // 10 s with every frame drawn (63 of 63), of which the thread computed 292 ms; the CI that day 15152 ms in one.
      const longTasks = await sc.evaluate(from => window.__longTasks.map(t => t.split("+").map(Number)).filter(([start]) => start >= from).reduce((sum, [, ms]) => sum + ms, 0), from);
      const scripts = await sc.evaluate(from => window.__longFrames.filter(f => f.at >= from).reduce((sum, f) => sum + f.scriptsMs, 0), from);
      const busy = Math.max(cpu, scripts);
      const drawsWhatIsOffered = meanwhile >= offers[1] - 1 - Math.floor(offers[1] / 10);
      // (and where the classes stand, with what the log says of them: compiling, loaded or failed - and why)
      const held = drawsWhatIsOffered && busy <= 5000 ? "" : `; ${await sc.evaluate(() => navigator.hardwareConcurrency)} cores` +
        `; long tasks ${JSON.stringify(await sc.evaluate(() => [Math.round(performance.now()), ...window.__longTasks.slice(-12)]))}` +
        `; longest frames ${JSON.stringify(await sc.evaluate(() => [...window.__longFrames].sort((x, y) => y.ms - x.ms).slice(0, 2)))}` +
        `; classes ${JSON.stringify((await status(sc)).classes ?? null)}; log ${JSON.stringify((await state(sc)).log.filter(e => /class|compil/i.test(e[1])).slice(-6))}`;
      check(drawsWhatIsOffered && busy <= 5000, `spawncity: the editor stays as quick meanwhile (it drew ${meanwhile} of the ${offers[1]} frames the browser offered in 10 s, ` +
            `its thread computed ${cpu} ms of them, its scripts held it ${scripts} ms, the browser's long tasks ${longTasks} ms; before: ${quick} of ${offers[0]})${held}`);
      check((await cmd(sc, {cmd: "undo"})).ok, "spawncity: undo");
      check(await until(async () => await native() > 0, 120000), "spawncity: after undo its world is back, as its classes");
      await sctx.close();
    }
    // Play Project (docs/studio.md): the program Blueprint that implements App plays in the viewport - it starts a
    // level of the project, its widget is drawn over the viewport, Escape stops and the editor is back
    check((await cmd(page, {cmd: "logicOpen", program: "Spiel"})).ok, "play project: the App Blueprint opens");
    const app = await cmd(page, {cmd: "logicCppApply", text: `struct Spiel : virtual kern::Blueprint, virtual engine_game_runtime, kern::Implements<kern::App> {
  // ---- types ----
  KERN_STRUCT(Frame) {
    f64 time = 0.0;
    f32 dt = 0.0f;
    u64 index = 0;
  };

  // ---- variables ----
  Object<kern::game::GameWorld> Welt = Object<kern::game::GameWorld>{};

  // ---- functions ----
  struct startResult { bool result = false; };
  KERN_OVERRIDE startResult start(Object<kern::Engine> engine = Object<kern::Engine>{}) {
    engine_game_world_make_2(n1, engine);
    Welt = n1.result;
    engine_game_world_start_level(n2, Welt, "levels/a.klevel", game_SimMode::play);
    return {n2.result};
  }

  KERN_OVERRIDE void update(Object<kern::Engine> engine = Object<kern::Engine>{}, Frame frame = Frame{0.0, 0.0f, 0}) {
    engine_engine_ui_text(engine, "punkte", "Punkte", 0.1f, 0.1f);
    engine_engine_input(n3, engine);
    if (engine_input_pointer_locked(n3.result)) {
      engine_engine_ui_text(engine, "maus", "gefangen", 0.1f, 0.2f);
    }
    if (engine_input_button(n3.result, 0)) {
      engine_engine_ui_text(engine, "taste", "links", 0.1f, 0.3f);
    }
  }

  struct { Object<kern::game::GameWorld> result = Object<kern::game::GameWorld>{}; } n1;
  struct { bool result = false; } n2;
  struct { Object<kern::Input> result = Object<kern::Input>{}; } n3;
};
`});
    check(app.ok, "play project: the App is written as C++" + (app.ok ? "" : ": " + app.error));
    await cmd(page, {cmd: "logicClose"});
    const played = await cmd(page, {cmd: "playProject"});
    check(played.ok, "play project: it starts" + (played.ok ? "" : ": " + played.error));
    // (the App's class is compiled in the page first - the editor has none of it: docs/studio.md "Klassen" - and it starts then)
    check(await until(async () => await page.locator('.kern-ui [data-id="punkte"]').count() === 1, 300000), "play project: the App's widget is drawn over the viewport");
    // The mouse is the game's, as in Unreal's Play In Editor: a click captures it (the game sees it locked, and the
    // button), Shift+F1 gives it back while the game plays on, a click takes it again.
    {
      const v = await vpCenter(page);
      const widget = id => page.locator(`.kern-ui [data-id="${id}"]`).count();
      // (captured as the page knows it: the browser's lock and the page's own pointerlockchange - the browser sets the
      // element before it tells the page, and a lock taken away before the page heard of it is no Escape to the page)
      const locked = () => page.evaluate(() => { const p = window.KernStudio.pointerLock; return p.element === "canvas" && p.locked; });
      await page.mouse.move(v.x, v.y);
      await page.mouse.down();
      check(await until(async () => await widget("taste") === 1, 20000), "play project: the game sees the mouse button");
      await page.mouse.up();
      check(await until(locked, 5000), "play project: a click captures the mouse");
      check(await until(async () => await widget("maus") === 1, 20000), "play project: the game knows it has the mouse (Input::pointer_locked)");
      await page.keyboard.down("Shift");
      await page.keyboard.press("F1");
      await page.keyboard.up("Shift");
      check(await until(async () => !(await locked()), 5000), "play project: Shift+F1 gives the mouse back");
      check(await until(async () => await widget("maus") === 0, 20000), "play project: the game knows the mouse is free");
      check(!!(await page.evaluate(() => window.KernStudio.status.projectPlay)), "play project: Shift+F1 does not stop it");
      await page.mouse.click(v.x, v.y);
      check(await until(locked, 5000), "play project: a click captures it again");
      // Escape under the lock: the browser takes that key to end the lock (the page never sees it) - and that ends Play
      await page.evaluate(() => document.exitPointerLock());
      check(await until(async () => (await page.evaluate(() => window.KernStudio.status.projectPlay)) === undefined, 20000),
            "play project: Escape under the captured mouse stops it");
      check((await cmd(page, {cmd: "playProject"})).ok, "play project: it starts again");
      check(await until(async () => await widget("punkte") === 1), "play project: again in the viewport");
      // F11 is the editor's while the game plays (Unreal): the game alone over the whole screen, and back. (After it,
      // headless Chrome reports the page unfocused - so Escape under the lock is checked before.)
      await page.mouse.click(v.x, v.y);
      check(await until(locked, 5000), "play project: the mouse captured for F11");
      const whole = () => page.evaluate(() => document.getElementById("app").classList.contains("immersive-view"));
      await page.keyboard.press("F11");
      check(await until(whole, 5000) && !!(await page.evaluate(() => window.KernStudio.status.projectPlay)), "play project: F11 shows the game over the whole screen, it plays on");
      check(await until(locked, 5000), "play project: the game keeps the mouse through F11");
      await page.keyboard.press("F11");
      check(await until(async () => !(await whole()), 5000), "play project: F11 again brings the editor back");
      check(await until(locked, 5000) && !!(await page.evaluate(() => window.KernStudio.status.projectPlay)), "play project: ... and still has the mouse, still plays");
    }
    await page.mouse.move(400, 300);
    await page.keyboard.press("Escape");
    check(await until(async () => await page.locator('.kern-ui [data-id="punkte"]').count() === 0 && (await page.evaluate(() => window.KernStudio.status.projectPlay)) === undefined),
          "play project: Escape stops it, the widgets are gone");
  }
  check(errors.length === 0, "no page errors in the module build" + (errors.length ? ": " + errors.slice(0, 3).join(" | ") : ""));
  await ctx.close();
}

// ---- restore from the last session --------------------------------------------------------
// Offered only when the last session left unsaved work behind (docs/studio.md, "Wiederherstellen").
{
  const {ctx, page, errors} = await openStudio(base + "/generated/studio.html");
  page.on("dialog", d => d.accept().catch(() => {}));  // "leave the page?" when reloading unsaved work
  // The offer is a toast shown at start; read it as soon as the Studio exists (it hides after 15 s).
  const offer = () => page.evaluate(() => {
    const t = document.getElementById("toast");
    return t && /last session/.test(t.textContent) ? t.textContent : "";
  });
  const reload = async () => {
    await page.reload();
    await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 0, null, {timeout: 90000});
  };
  const stored = () => page.evaluate(() => localStorage.getItem("kern-studio.autosave.v1"));
  check(!(await offer()), "restore: first start offers nothing");
  await reload();
  check(!(await offer()), "restore: a reload without changes offers nothing");
  check(!(await stored()), "restore: a clean editor stores nothing");
  // A change that is undone again leaves nothing to restore.
  await cmd(page, {cmd: "spawn", item: "cube", at: [40, 40, 120]});
  await cmd(page, {cmd: "undo"});
  check(!(await state(page)).level.dirty, "restore: undone back to the opened level is clean");
  await reload();
  check(!(await offer()), "restore: a change undone before the reload offers nothing");
  // An unsaved change, then a reload: offered.
  await cmd(page, {cmd: "spawn", item: "cube", at: [40, 40, 120]});
  const id = (await state(page)).selection[0];
  check((await state(page)).level.dirty, "restore: the change is unsaved");
  await reload();
  check(/Restore "Orb Run"/.test(await offer()), "restore: a reload with unsaved changes offers the level");
  // Restore brings the change back, still unsaved.
  await page.evaluate(() => document.querySelector('#toast [data-a="0"]').click());
  let s = await until(async () => { const v = await state(page); return v.outliner.rows.some(r => r.id === id) && v; });
  check(!!s && s.level.dirty, "restore: the restored level has the change and is still unsaved");
  // Not saved yet: offered again on the next reload; Dismiss drops it for good.
  await reload();
  check(!!(await offer()), "restore: still unsaved after restoring, offered again");
  await page.evaluate(() => document.querySelector('#toast [data-a="1"]').click());
  check(!(await stored()), "restore: Dismiss deletes the stored copy");
  await reload();
  check(!(await offer()), "restore: after Dismiss a reload offers nothing");
  // The Studio starts where you worked last time: the level opened last comes back after a reload.
  await cmd(page, {cmd: "new", template: "physicsLab"});
  const lastName = () => page.evaluate(() => { try { return JSON.parse(localStorage.getItem("kern-studio.last.v1") || "null")?.name; } catch { return null; } });
  check(await until(async () => (await lastName()) === "Physics Lab", 30000), "reopen: the level worked on is remembered");
  await reload();
  check(await until(async () => (await state(page)).level.name === "Physics Lab", 30000), "reopen: a reload starts with the level worked on last");
  check(!(await offer()), "reopen: a clean level comes back without asking");
  check(errors.length === 0, "no page errors around restoring" + (errors.length ? ": " + errors.slice(0, 3).join(" | ") : ""));
  await ctx.close();
}

// ---- user settings: defaults, kept across reloads, reset to defaults ----------------------------
// docs/studio.md, "Einstellungen": only the user's own choices are stored; Reset puts everything back.
{
  const {ctx, page, errors} = await openStudio(base + "/generated/studio.html");
  const KEY = "kern-studio.settings.v1";
  const stored = () => page.evaluate(k => JSON.parse(localStorage.getItem(k) || "null"), KEY);
  const reload = async () => {
    await page.reload();
    await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 3, null, {timeout: 90000});
  };
  let s = await state(page);
  check(s.viewports.every(v => v.flags.joints === false), "settings: Constraints are off by default in every viewport");
  await page.waitForTimeout(800);
  check(await stored() === null, "settings: nothing is stored while the user chose nothing");
  await cmd(page, {cmd: "showFlag", viewport: 0, flag: "joints", value: true});
  await cmd(page, {cmd: "showFlag", viewport: 0, flag: "colliders", value: true});
  await cmd(page, {cmd: "layout", layout: "quad"});
  await cmd(page, {cmd: "snap", gridSize: 2, grid: true});
  await cmd(page, {cmd: "mute", muted: true});
  check(await until(async () => (await stored())?.values?.["viewport0.show.joints"] === true), "settings: a choice is stored");
  // Five choices were made: wait until all of them are written (software WebGL frames are slow), then compare the set.
  await until(async () => Object.keys((await stored())?.values || {}).length >= 5);
  const keys = Object.keys((await stored()).values).sort();
  check(JSON.stringify(keys) === JSON.stringify(["layout", "muted", "snap.gridSize", "viewport0.show.colliders", "viewport0.show.joints"]),
        "settings: only the user's choices are stored (" + keys.join(", ") + ")");
  await reload();
  s = await state(page);
  check(s.viewports[0].flags.joints && s.viewports[0].flags.colliders && s.prefs.layout === "quad" && s.snap.gridSize === 2 && s.sounds?.muted === true,
        "settings: the choices come back after a reload");
  check(s.viewports[1].flags.joints === false, "settings: settings not chosen keep their defaults");
  // Edit > Reset Settings to Defaults: the Studio's own confirmation, no browser dialog.
  let browserDialog = false;
  page.on("dialog", d => { browserDialog = true; d.dismiss().catch(() => {}); });
  await page.click('#menubar .mb[data-menu="edit"]');
  await until(() => page.locator(".menu .mi", {hasText: "Reset Settings to Defaults"}).isVisible());
  await page.locator(".menu .mi", {hasText: "Reset Settings to Defaults"}).click();
  check(await until(() => page.locator(".dialog .btn.primary", {hasText: "Reset"}).isVisible()), "settings: Reset asks in the Studio's own dialog");
  await page.locator(".dialog .btn.primary", {hasText: "Reset"}).click();
  check(await until(async () => { const v = await state(page); return v.prefs.layout === "single" && !v.viewports[0].flags.joints && !v.viewports[0].flags.colliders && v.snap.gridSize === 0.5 && !v.sounds?.muted; }),
        "settings: Reset puts every setting back to its default");
  check(await until(async () => (await stored()) === null), "settings: Reset drops the stored choices");
  check(!browserDialog, "settings: no window.confirm / alert");
  await reload();
  s = await state(page);
  check(s.prefs.layout === "single" && !s.viewports[0].flags.joints, "settings: the defaults stay after a reload");
  // A store from an older build with one choice: everything else follows today's defaults.
  await page.evaluate(k => localStorage.setItem(k, JSON.stringify({version: 1, values: {cameraSpeed: 6}})), KEY);
  await reload();
  s = await state(page);
  check(s.prefs.cameraSpeed === 6 && s.viewports.every(v => !v.flags.joints), "settings: a stored choice applies, new defaults reach everything else");
  check(errors.length === 0, "no page errors around settings" + (errors.length ? ": " + errors.slice(0, 3).join(" | ") : ""));
  await ctx.close();
}

// ---- narrow window ----------------------------------------------------------------------
{
  const {ctx, page, errors} = await openStudio(base + "/generated/studio.html", {width: 820, height: 900});
  check(await ink(page) > 20, "narrow layout renders");
  const overflow = await page.evaluate(() => document.documentElement.scrollWidth > innerWidth + 1);
  check(!overflow, "no horizontal page scroll at 820 px");
  await shot(page, "studio-narrow.png");
  check(errors.length === 0, "no page errors in the narrow layout");
  await ctx.close();
}

// ---- phone: compact layout, menus by touch, the Micro Duck example -----------------------
{
  const ctx = await browser.newContext({viewport: {width: 844, height: 390}, hasTouch: true, isMobile: true});
  const page = await ctx.newPage();
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  await page.goto(base + "/generated/studio.html");
  await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 3, null, {timeout: 120000});
  check(await page.evaluate(() => document.querySelector("#app").classList.contains("compact")), "phone: compact layout");
  check(!(await page.locator("#side").isVisible()), "phone: the viewport gets the whole main area");
  await page.tap("#panelsBtn");
  check(await until(() => page.locator("#side").isVisible()), "phone: the panels button opens Outliner / Details");
  await page.tap('#sideTabs .tab[data-pane="world"]');
  check(await until(() => page.locator("#worldSettings").isVisible()), "phone: World tab");
  await page.tap("#sideClose");
  await page.tap('#menubar .mb[data-menu="file"]');
  await until(() => page.locator(".menu .mi", {hasText: "Example Levels"}).isVisible());
  await page.locator(".menu .mi", {hasText: "Example Levels"}).tap();
  check(await until(() => page.locator(".menu .mi.mback").isVisible()) && await page.locator(".menu").count() === 1, "phone: a submenu drills down in place (one menu, back row)");
  await page.locator(".menu .mi", {hasText: "Micro Duck"}).tap();
  check(await until(async () => (await state(page)).level.name === "Micro Duck"), "phone: File > Example Levels > Micro Duck opens");
  // Play watches (observer camera); a finger takes the ball with the mouse joint and lifts it.
  await playLevel(page);
  check(await until(async () => (await state(page)).play?.observing), "phone: Micro Duck plays with the observer camera (free, watching)");
  const ballId = (await state(page)).outliner.rows.find(r => r.name === "Ball")?.id;
  const at = async () => cmd(page, {cmd: "project", id: ballId});
  const p0 = await at();
  const finger = (type, x, y) => page.evaluate(([type, x, y]) => {
    const el = document.querySelectorAll("#viewArea .vp")[0], r = el.getBoundingClientRect();
    el.dispatchEvent(new PointerEvent(type, {pointerId: 31, pointerType: "touch", isPrimary: true, bubbles: true, cancelable: true, clientX: r.left + x, clientY: r.top + y, buttons: type === "pointerup" ? 0 : 1}));
  }, [type, x, y]);
  await finger("pointerdown", p0.x, p0.y);
  const grabbed = await until(async () => (await state(page)).play?.grabbing, 5000);
  for (let i = 1; i <= 8; i++) { await finger("pointermove", p0.x, p0.y - 10 * i); await page.waitForTimeout(60); }
  const lifted = await until(async () => { const p = await at(); return p.y < p0.y - 25; }, 30000);
  await finger("pointerup", p0.x, p0.y - 80);
  check(grabbed && lifted, "phone: a finger on the ball takes it and lifts it (mouse joint)");
  await cmd(page, {cmd: "stop"});
  check(errors.length === 0, "no page errors on the phone studio" + (errors.length ? ": " + errors.join(" | ") : ""));
  await ctx.close();
}

// ---- phone: a slider under a finger ---------------------------------------------------------------
// A finger holds a slider and moves it across, wobbling up and down a little as fingers do: the value follows to
// the end of the drag, the slider is the same element throughout (a touch gives it no focus - the panel was rebuilt
// under it at its first step and the drag was over: Chris, 24.12.2026 "kaum bedienbar"), the drag is one undo step.
// And it is something to hit: 44 px high, moved across (up and down scrolls the panel).
{
  const ctx = await browser.newContext({viewport: {width: 412, height: 915}, hasTouch: true, isMobile: true});
  const page = await ctx.newPage();
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  await page.goto(base + "/generated/studio.html");
  await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 3, null, {timeout: 120000});
  await cmd(page, {cmd: "new", template: "basic"});
  await cmd(page, {cmd: "spawn", item: "cube", at: [0, 0, 1]});
  await page.tap("#panelsBtn");
  const sel = '#details input[type=range][data-path="components.mesh.material.roughness"]';
  check(await until(() => page.locator(sel).count()), "phone slider: the cube's Roughness slider is in the details");
  await page.locator(sel).scrollIntoViewIfNeeded();
  const valueOf = () => page.evaluate(() => window.KernStudio.state.details.sections.flatMap(s => s.fields).find(f => f.path === "components.mesh.material.roughness")?.value);
  const g = await page.locator(sel).evaluate(el => { window.__slider = el; const r = el.getBoundingClientRect(); return {x: r.x, y: r.y, w: r.width, h: r.height, touch: getComputedStyle(el).touchAction, min: +el.min, max: +el.max, value: +el.value}; });
  check(g.h >= 44 && g.touch === "pan-y", `phone slider: 44 px to hit, moved across (${g.h} px, touch-action ${g.touch})`);
  const before = await valueOf(), histBefore = (await state(page)).history?.index;
  const cdp = await ctx.newCDPSession(page);
  const touch = (type, x, y) => cdp.send("Input.dispatchTouchEvent", {type, touchPoints: type === "touchEnd" ? [] : [{x, y, id: 1}]});
  const from = g.x + 15 + (g.w - 30) * (g.value - g.min) / (g.max - g.min), to = g.x + g.w - 4, y = g.y + g.h / 2;
  await touch("touchStart", from, y);
  for (let k = 1; k <= 12; ++k) { await touch("touchMove", from + (to - from) * k / 12, y + (k % 2 ? 3 : -3)); await page.waitForTimeout(30); }
  const held = await until(async () => (await valueOf()) >= 0.99, 10000);
  const same = await page.evaluate(() => window.__slider.isConnected);
  await touch("touchEnd");
  check(held && same, `phone slider: the value follows the finger to the end, on the same slider (${before} -> ${await valueOf()}, the same element ${same})`);
  check(await until(async () => (await state(page)).history?.index === histBefore + 1), "phone slider: the drag is one undo step");
  check(await until(() => page.locator(sel).evaluate(el => el !== window.__slider && +el.value >= 0.99)), "phone slider: the panel is up to date once the finger is up");
  await cmd(page, {cmd: "undo"});
  check(await until(async () => (await valueOf()) === before), "phone slider: undo takes the drag back");
  check(errors.length === 0, "no page errors with the phone's slider" + (errors.length ? ": " + errors.slice(0, 3).join(" | ") : ""));
  await ctx.close();
}

// ---- phone: Play / Simulate (and Pause / Stop while running) one tap away in every state ----------
for (const viewport of [{width: 390, height: 844}, {width: 844, height: 390}]) {
  const tag = `phone ${viewport.width}x${viewport.height}`;
  const ctx = await browser.newContext({viewport, hasTouch: true, isMobile: true});
  const page = await ctx.newPage();
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  await page.goto(base + "/generated/studio.html");
  await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 3, null, {timeout: 120000});
  // On screen, not covered, touch-sized: a tap at its centre reaches it.
  const tappable = sels => page.evaluate(sels => sels.map(sel => {
    const el = document.querySelector(sel), r = el?.getBoundingClientRect();
    if (!r || r.width < 1 || r.left < 0 || r.top < 0 || r.right > innerWidth + 0.5 || r.bottom > innerHeight + 0.5) return sel + " off screen";
    if (r.width < 36 || r.height < 36) return `${sel} too small (${r.width}x${r.height})`;
    const hit = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
    return hit && hit.closest(sel) ? "" : sel + " covered";
  }).filter(Boolean), sels);
  const expect = async (sels, what) => {
    let bad = [];
    await until(async () => (bad = await tappable(sels)).length === 0, 8000);
    check(bad.length === 0, `${tag}: ${what}` + (bad.length ? ` (${bad.join(", ")})` : ""));
  };
  await expect(["#playBtn", "#simBtn", "#panelsBtn"], "Play, Simulate and the panels button are one tap away");
  // The toolbar scrolled to its start: the dock stays.
  await page.evaluate(() => { document.getElementById("toolbar").scrollLeft = 0; });
  await expect(["#playBtn", "#simBtn"], "Play and Simulate stay put when the toolbar scrolls");
  await page.tap("#panelsBtn");
  await until(() => page.locator("#side").isVisible());
  for (const pane of ["outliner", "details", "world"]) {
    await page.tap(`#sideTabs .tab[data-pane="${pane}"]`);
    await expect(["#playBtn", "#simBtn", "#sideClose"], `Play and Simulate with the ${pane} sheet open`);
  }
  await page.tap('#menubar .mb[data-menu="window"]');
  await until(() => page.locator(".menu").isVisible());
  await page.locator(".menu .mi", {hasText: "Content Drawer"}).tap();
  await expect(["#playBtn", "#simBtn", "#drawerClose"], "Play, Simulate and the drawer's close button with the content drawer open");
  // One sheet at a time, each closed the same way: the drawer put the panels away; the panels put the drawer away.
  check(await until(async () => !(await page.locator("#side").isVisible())), `${tag}: the drawer puts the panels sheet away`);
  await page.tap("#logBtn");
  check(await until(async () => await page.locator("#logPane").isVisible() && !(await page.locator("#placePane").isVisible())), `${tag}: Output Log shows the log in the open drawer`);
  await page.tap("#logBtn");
  check(await until(() => page.locator("#drawer").isHidden()), `${tag}: Output Log again puts the drawer away`);
  await page.tap("#drawerBtn");
  check(await until(async () => await page.locator("#placePane").isVisible()), `${tag}: Content Drawer shows the content again`);
  await page.tap("#panelsBtn");
  check(await until(async () => await page.locator("#side").isVisible() && await page.locator("#drawer").isHidden()), `${tag}: the panels sheet puts the drawer away`);
  {
    const [view, side] = await page.evaluate(() => ["#viewArea", "#side"].map(sel => { const r = document.querySelector(sel).getBoundingClientRect(); return [r.left, r.top, r.right, r.bottom]; }));
    check(viewport.width > viewport.height ? view[2] <= side[0] + 1 : view[3] <= side[1] + 1, `${tag}: the sheet is docked beside the viewport, not over it`);
  }
  await page.tap("#sideClose");
  await cmd(page, {cmd: "logicOpen", owner: 0});
  await expect(["#playBtn", "#simBtn", "#panelsBtn"], "Play and Simulate with the Logic editor open");
  await cmd(page, {cmd: "logicClose"});
  await page.tap("#simBtn");
  check(await until(async () => (await state(page)).play.state === "simulating"), `${tag}: one tap on Simulate simulates`);
  await expect(["#pauseBtn", "#stopBtn", "#playBtn"], "Pause, Stop and Play while simulating");
  await page.tap("#pauseBtn");
  check(await until(async () => (await state(page)).play.paused), `${tag}: one tap on Pause pauses`);
  await page.tap("#stopBtn");
  check(await until(async () => (await state(page)).play.state === "editing"), `${tag}: one tap on Stop stops`);
  await page.tap("#playBtn");
  check(await until(async () => (await state(page)).play.state === "playing"), `${tag}: one tap on Play plays`);
  // Playing on a touch device: the game fills the screen with EXIT and PAUSE.
  await expect(["#touchExit", "#touchPause"], "EXIT and PAUSE while playing full screen");
  await page.tap("#touchPause");
  check(await until(async () => (await state(page)).play.paused), `${tag}: PAUSE pauses the game`);
  await page.tap("#touchPause");
  check(await until(async () => !(await state(page)).play.paused), `${tag}: RESUME resumes it`);
  await shot(page, `phone-play-${viewport.width}.png`);
  await page.tap("#touchExit");
  check(await until(async () => (await state(page)).play.state === "editing"), `${tag}: EXIT stops`);
  await expect(["#playBtn", "#simBtn", "#panelsBtn"], "Play and Simulate again after stopping");
  check(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth + 1), `${tag}: no horizontal page scroll`);
  await shot(page, `phone-dock-${viewport.width}.png`);
  check(errors.length === 0, `no page errors on the ${tag}` + (errors.length ? ": " + errors.join(" | ") : ""));
  await ctx.close();
}

// ---- Android: open a level through the file picker and come back to the editor -------------------
// Android has no showOpenFilePicker and its picker knows no ".klevel": the input must not filter.
{
  const ctx = await browser.newContext({viewport: {width: 844, height: 390}, hasTouch: true, isMobile: true,
    userAgent: "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Mobile Safari/537.36"});
  await ctx.addInitScript(() => { delete window.showOpenFilePicker; delete window.showSaveFilePicker; });
  const page = await ctx.newPage();
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  await page.goto(base + "/generated/studio.html");
  await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 3, null, {timeout: 120000});
  await cmd(page, {cmd: "new", template: "basic"});
  const text = (await cmd(page, {cmd: "save"})).text, picked = (await state(page)).level.name;
  await cmd(page, {cmd: "new", template: "empty"});
  check((await state(page)).level.name !== picked, "android: another level is open before picking");
  const level = path.join(shots, "android-test.klevel");
  fs.writeFileSync(level, text);
  await page.tap('#menubar .mb[data-menu="file"]');
  await until(() => page.locator(".menu .mi", {hasText: "Open Level"}).isVisible());
  const chooser = page.waitForEvent("filechooser", {timeout: 20000}).catch(() => null);
  await page.locator(".menu .mi", {hasText: "Open Level"}).tap();
  const fc = await chooser;
  check(!!fc, "android: Open Level opens the file picker");
  check(await page.evaluate(() => !document.getElementById("fileOpen").hasAttribute("accept")), "android: the picker does not filter out .klevel files");
  if (fc) await fc.setFiles(level);
  check(await until(async () => (await state(page)).level.name === picked), "android: the picked level opens");
  const f0 = await page.evaluate(() => window.KernStudio.frames());
  check(await until(() => page.evaluate(n => window.KernStudio.frames() > n + 2, f0)), "android: back in the running editor after picking");
  check(errors.length === 0, "no page errors when opening on Android" + (errors.length ? ": " + errors.join(" | ") : ""));
  await ctx.close();
}

// ---- The Lehrer's workspace (docs/lehrer.md): the trainer is a part of the one Studio page. The
// duck stands on its stage in the Studio's own viewport and is posed with the real mouse (Box3D's
// mouse joint), keyframes are what its joints measure, the servos show them, a short training run
// goes through the workers and the duck tries the network. What it is taught is the level's: steps
// of its history, saved with it, in the packaged game, played by the level's own duck. ---------------
{
  const {ctx, page, errors} = await openStudio(base + "/generated/studio.html?train=1", {width: 1280, height: 800});
  const pose = async () => (await cmd(page, {cmd: "trainerPose"})).joints;
  const apart = (a, b) => a.reduce((sum, v, i) => sum + Math.abs(v - b[i]), 0);
  let s = await state(page);
  check(s.trainer?.stage === "pose" && s.play.state === "simulating", "Lehrer: ?train=1 opens the workspace on the posing stage");
  check(s.level.name === "Orb Run" && !s.level.dirty && s.motions.length === 0 && !s.trainer.motion.saved, "Lehrer: the level stays open; opening the workspace changes nothing of it");
  check(await page.locator("#trainerPanel").isVisible() && !(await page.locator("#outlinerPanel").isVisible()) && !(await page.locator("#detailsPanel").isVisible()),
        "Lehrer: its panel takes the side panels' place");
  check(await page.locator("#trainerBar").isVisible() && await page.locator("#trainerBtn.on").count() === 1, "Lehrer: the bar on the stage, its toolbar button lit");
  check(await page.locator("iframe").count() === 0, "Lehrer: one page, no embedded one");
  check(await ink(page) > 12, "Lehrer: the viewport renders the duck on its stage");
  const home = await pose();
  check(home?.length === 14 && home.every(v => Math.abs(v) < 0.03) && s.trainer.motion.keys.length === 1, "Lehrer: the duck stands in its home pose, the motion's first keyframe");
  // The real mouse takes a limb: press where a link is, drag, let go - it holds the new pose.
  const c = await vpCenter(page);
  let held = null;
  for (const [dx, dy] of [[0, -0.22], [0, -0.3], [0.05, -0.25], [-0.05, -0.25], [0, -0.16], [0.08, 0.2], [-0.08, 0.2], [0, 0.25]]) {
    const x = c.x + dx * c.r.height, y = c.y + dy * c.r.height;
    await page.mouse.move(x, y);
    await page.mouse.down();
    if (await until(async () => (await state(page)).play.grabbing, 1500)) { held = {x, y}; break; }
    await page.mouse.up();
  }
  check(!!held, "Lehrer: the mouse takes a limb of the duck (the mouse joint)");
  if (held) {
    for (let i = 1; i <= 10; i++) { await page.mouse.move(held.x + 9 * i, held.y - 12 * i); await page.waitForTimeout(40); }
    await until(async () => apart(await pose(), home) > 0.05, 20000);
    await page.mouse.up();
  }
  check(await until(async () => !(await state(page)).play.grabbing), "Lehrer: letting go releases the limb");
  const posed = await pose();
  check(apart(posed, home) > 0.05, `Lehrer: the drag moved real joints (${apart(posed, home).toFixed(2)} rad in all)`);
  await page.waitForTimeout(600);
  check(apart(await pose(), posed) < 0.05, "Lehrer: the limb holds where it was let go");
  check((await state(page)).selection.length === 0, "Lehrer: nothing of the stage is selected");
  // Two keyframes from the bar: the pose in the middle, then - shown by the servos - home at the end.
  check(await page.inputValue("#trTime") === "0.3", "Lehrer: a new motion offers its first keyframe a quarter of the way in");
  await page.fill("#trTime", "0.6");
  await page.click("#trCapture");
  check(await until(async () => (await state(page)).trainer.motion.keys.length === 2), "Lehrer: + Keyframe takes the pose at its time");
  check(await until(async () => await page.locator("#trKeys .tr-key").count() === 2), "Lehrer: the keyframes are listed in the panel");
  // The motion is the level's now, and a keyframe is a step of the level's history.
  s = await state(page);
  check(s.level.dirty && s.motions.length === 1 && s.motions[0].name === "nod" && s.motions[0].bytes === 0 && s.trainer.motion.saved, "Lehrer: the motion belongs to the level from its first keyframe on");
  await page.click("#undoBtn");
  check(await until(async () => { const t = await state(page); return t.trainer?.motion.keys.length === 1 && t.motions.length === 0; }), "Lehrer: Undo takes the keyframe back");
  await page.click("#redoBtn");
  check(await until(async () => { const t = await state(page); return t.trainer?.motion.keys.length === 2 && t.motions.length === 1; }), "Lehrer: Redo brings it again");
  await page.locator("#trKeys .tr-key").first().locator("[data-show]").click();
  check(await until(async () => (await pose()).every(v => Math.abs(v) < 0.05), 30000), "Lehrer: Show - the servos take the duck back to the first keyframe");
  check(await page.inputValue("#trTime") === "1.2", "Lehrer: the next keyframe is offered one step on (here: the motion's end)");
  await page.click("#trCapture");
  check(await until(async () => (await state(page)).trainer.motion.keys.length === 3), "Lehrer: a second keyframe at the end");
  const keys = (await state(page)).trainer.motion.keys;
  check(keys.length === 3 && keys[1].time === 0.6 && keys[2].time === 1.2 && apart(keys[1].joints, keys[2].joints) > 0.05 && apart(keys[1].joints, posed) < 0.02,
        "Lehrer: the two keyframes are the measured joint angles, and they differ");
  // The timeline: a keyframe's time is edited in the list.
  await page.locator("#trKeys .tr-key").nth(1).locator("input").fill("0.5");
  await page.keyboard.press("Enter");
  check(await until(async () => (await state(page)).trainer.motion.keys[1].time === 0.5), "Lehrer: a keyframe's time is edited in the list");
  await page.click("#trSpread");
  check(await until(async () => (await state(page)).trainer.motion.keys[1].time === 0.6) && await until(async () => await page.locator("#trKeys .tr-key").nth(1).locator("input").inputValue() === "0.6"),
        "Lehrer: Spread evenly sets the keyframes in equal steps over the motion's length");
  // A hand under the weightless duck: the slider lifts all of it, and the panel says where it is.
  await page.locator("#trLift").fill("3");
  const lifted = await until(async () => Math.abs((await state(page)).trainer.body.lift - 0.03) < 1e-4 && (await page.locator("#trLiftOut").textContent()) === "+3 cm", 8000);
  const seen = lifted ? "" : " - " + JSON.stringify({value: await page.locator("#trLift").inputValue(), out: await page.locator("#trLiftOut").textContent(),
    body: (await state(page)).trainer?.body ?? null, stage: (await state(page)).trainer?.stage, toast: await page.locator(".toast").allTextContents().catch(() => [])});
  check(lifted, "Lehrer: the height slider lifts the duck 3 cm (the panel shows it)" + seen);
  if (lifted) await page.click("#trBodyReset");
  check(lifted && await until(async () => (await state(page)).trainer.body.lift === 0), "Lehrer: Stand again puts it back");
  // A run as short as can be: one worker, one duck, one iteration - through the workers and the
  // Lehrer's module, the network into the level, the duck tries it on its training ground.
  await page.locator(".tr-more > summary").click();  // (the run's size and the checkpoints are under "More")
  await page.fill("#trWorkers", "1");
  await page.fill("#trEnvs", "1");
  await page.fill("#trIterations", "1");
  await page.click("#trStart");
  check(await until(() => page.evaluate(() => window.KernStudio.training), 20000), "Lehrer: Start begins a training run");
  const trained = await until(() => page.evaluate(() => !window.KernStudio.training && window.KernStudio.trainer.onnx?.bytes.length), 240000);
  check(trained > 50000, `Lehrer: the run ends with a network (${trained} bytes of ONNX)` + (trained ? "" : ": " + await page.locator("#trStatus").textContent()));
  const row = page.locator('#trLearned .tr-learned[data-move="nod"]');
  check(await until(async () => await row.count() === 1 && await row.locator("[data-try]").isEnabled()), "Lehrer: the taught motion is listed with the level's motions");
  s = await state(page);
  check(s.motions[0]?.bytes === trained && s.motions[0].keys === 3 && s.trainer.motion.trained, "Lehrer: the trained network is in the level");
  // One run is one step of the history, however many networks it handed over.
  await page.click("#undoBtn");
  check(await until(async () => { const t = await state(page); return t.motions[0]?.bytes === 0 && t.trainer.motion.keys.length === 3; }), "Lehrer: one Undo takes the run's network back, the keyframes stay");
  await page.click("#redoBtn");
  check(await until(async () => (await state(page)).motions[0]?.bytes === trained), "Lehrer: Redo teaches it again");
  check(await page.locator("#trDownload").isEnabled(), "Lehrer: the network can be downloaded as .onnx");
  const [file] = await Promise.all([page.waitForEvent("download"), row.locator("[data-net]").click()]);
  check(file.suggestedFilename() === "nod_kern.onnx" && fs.statSync(await file.path()).size === trained, "Lehrer: a motion's network downloads from the level's list");
  await page.click("#trTest");
  check(await until(async () => { const t = (await state(page)).trainer; return t.stage === "test" && t.testing === "nod"; }), "Lehrer: the duck tries the network on its training ground");
  check(await until(() => page.locator("#trPosing").isVisible()), "Lehrer: the bar leads back to posing");
  await page.click("#trPosing");
  check(await until(async () => (await state(page)).trainer.stage === "pose"), "Lehrer: back on the posing stage");
  check((await state(page)).trainer.motion.keys.length === 3, "Lehrer: the keyframes are kept while trying");
  await shot(page, "lehrer.png");
  // Restore a portable checkpoint in a fresh browser profile with an unrelated level.
  // The downloaded file is the only link to the original training.
  const [checkpointFile] = await Promise.all([page.waitForEvent("download"), page.click("#trCheckpointDownload")]);
  check(checkpointFile.suggestedFilename() === "nod.kernckpt", "Lehrer: full checkpoint downloads");
  const imported = await openStudio(base + "/generated/studio.html?train=1", {width: 1280, height: 800});
  try {
    await imported.page.locator("#trCheckpointFile").setInputFiles(await checkpointFile.path());
    const restored = await until(() => imported.page.evaluate(() => {
      const t=window.KernStudio.trainer;
      return !window.KernStudio.training && t.onnx?.preview && t.onnx.iteration===1 && t.onnx.bytes.length;
    }), 30000);
    const details=await imported.page.evaluate(()=>{
      const t=window.KernStudio.trainer;
      return {status:t.statusText,error:t.statusError,note:t.note,checkpoint:t.localSaved,
        busy:t.localBusy,transfer:t.checkpointBusy,run:t.run?.iteration,network:t.onnx?.iteration};
    });
    check(restored === trained, "Lehrer: checkpoint upload restores the completed iteration and ONNX"+(restored===trained?"":": "+JSON.stringify(details)+"; "+imported.errors.join(" | ")));
    if(restored!==trained)throw Error("Portable checkpoint restoration failed: "+JSON.stringify(details));
    check(await imported.page.locator("#trTest").isEnabled(), "Lehrer: restored snapshot can be played");
    await imported.page.click("#trTest");
    check(await until(async()=>{const t=await state(imported.page);return t.trainer.stage==="test"&&t.trainer.testing==="lehrer_preview";}), "Lehrer: restored network plays on an independent stage");
    check((await state(imported.page)).motions.length===0 && !(await state(imported.page)).level.dirty, "Lehrer: restored preview leaves unrelated level unchanged");
    await imported.page.click("#trAgain");
    check(await until(async()=> (await state(imported.page)).trainer.testing==="lehrer_preview"), "Lehrer: restored network can be replayed");
    check(imported.errors.length===0,"Lehrer: no page errors on portable restore"+(imported.errors.length?": "+imported.errors.join(" | "):""));
  } finally { await imported.ctx.close(); }

  // Out through the toolbar: the editor as it was.
  await page.click("#trainerBtn");
  s = await until(async () => { const t = await state(page); return !t.trainer && t.play.state === "editing" ? t : null; });
  check(!!s && s.level.name === "Orb Run" && s.level.dirty && s.motions.length === 1 && s.outliner.rows.length > 10, "Lehrer: the toolbar button leaves the workspace; the level has what its ducks were taught");
  check(await until(async () => await page.locator("#outlinerPanel").isVisible() && !(await page.locator("#trainerPanel").isVisible()) && !(await page.locator("#trainerBar").isVisible())), "Lehrer: the editor's panels are back");
  // In again through the menu, out with Escape.
  await page.click('.mb[data-menu="window"]');
  await page.locator(".menu .mi", {hasText: "Lehrer"}).click();
  check(await until(async () => !!(await state(page)).trainer), "Lehrer: Window > Lehrer opens the workspace");
  await page.mouse.move(c.x, c.r.top + 60);
  await page.keyboard.press("Escape");
  check(await until(async () => !(await state(page)).trainer), "Lehrer: Escape leaves it");
  // The packaged game's level carries the motion; saved and opened again, the level still has it.
  const packaged = await page.evaluate(() => window.KernStudio.packageHtml("Orb Run"));
  const packed = JSON.parse(/<script type="application\/json" id="kern-level">([\s\S]*?)<\/script>/.exec(packaged)[1]).motions;
  check(packed?.length === 1 && packed[0].name === "nod" && packed[0].keys.length === 3 && Buffer.from(packed[0].onnx, "base64").length === trained,
        "Lehrer: the packaged game's level carries the motion and its network");
  const saved = (await cmd(page, {cmd: "save"})).text;
  const net = (await cmd(page, {cmd: "trainerNet", name: "nod"})).onnx;
  await cmd(page, {cmd: "new", template: "microDuck"});
  check(await until(async () => (await state(page)).motions.length === 0), "Lehrer: another level was not taught it");
  await cmd(page, {cmd: "open", text: saved, name: "taught.klevel"});
  s = await until(async () => { const t = await state(page); return t.motions.length === 1 ? t : null; });
  check(!!s && s.motions[0].name === "nod" && s.motions[0].keys === 3 && s.motions[0].bytes === trained, "Lehrer: saved and opened again, the level has the motion, its keyframes and its network");
  // In a level with a Micro Duck: the duck plays what its level was taught, by the motion's name
  // (the Blueprint node Robot Move makes the same call).
  await cmd(page, {cmd: "new", template: "microDuck"});
  const taken = await cmd(page, {cmd: "trainerImport", motions: [{name: "nod", duration: 1.2, onnx: net}]});
  check(taken.ok && taken.names[0] === "nod", "Lehrer: a network from elsewhere comes into the level as a motion");
  // The level's duck is the built one, and the packaged game carries the networks it walks on: it is opened as a file, where
  // nothing lies beside it, and its duck stands and goes.
  {
    const file = path.join(os.tmpdir(), `kern-duck-${process.pid}.html`);
    fs.writeFileSync(file, await page.evaluate(() => window.KernStudio.packageHtml("Micro Duck")));
    const alone = await ctx.newPage();
    await alone.goto("file://" + file);
    await alone.waitForFunction(() => window.KernGame?.engine, null, {timeout: 120000});
    const carried = await alone.evaluate(() => Object.keys(globalThis.KERN_NETWORKS || {}).filter(f => !(window.KernGame.engine.result(window.KernGame.engine.e.kern_studio_pending_policies()) || []).includes(f)));
    check(JSON.stringify(carried) === '["velocity_hd1910-chris.onnx","standup_hd1910.onnx"]', `a packaged Micro Duck carries the networks it walks on, and has them (${carried})`);
    await alone.close();
    fs.rmSync(file);
  }
  await page.click("#trainerBtn");
  check(await until(async () => !!(await state(page)).trainer && await row.locator("[data-level]").isEnabled()), "Lehrer: the workspace lists the motion of the Micro Duck level");
  await row.locator("[data-level]").click();
  // (Simulate waits while the page compiles the classes of the level's Blueprints, as playLevel above: the motion
  // asked for is played when it starts - asked again then, the duck is already at it)
  // (asked in the page's own turn that first sees the simulation: the motion lasts 1.2 s)
  const busy = await until(() => page.evaluate(() => {
    const t = window.KernStudio.state;
    return !t.trainer && t.play.state === "simulating" ? window.KernStudio.command({cmd: "trainerPlay", move: "nod"}) : null;
  }), 300000);
  check(!!busy, "Lehrer: In the level - the level is simulated");
  check(busy?.error === "a scripted move is already running", "Lehrer: the level's Micro Duck plays the motion" + (busy?.ok ? " (it was not playing it)" : busy?.error ? ` (${busy.error})` : ""));
  await cmd(page, {cmd: "stop"});
  check(errors.length === 0, "Lehrer: no page errors" + (errors.length ? ": " + errors.join(" | ") : ""));
  await ctx.close();
}

// ---- What the Lehrer's old page left on a device (its networks in IndexedDB "kern-lehrer", their
// names in localStorage) is offered to the open level, once. ------------------------------------------
{
  const ctx = await browser.newContext({viewport: {width: 1280, height: 800}});
  const page = await ctx.newPage();
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  await page.goto(base + "/generated/build.json");
  await page.evaluate(async () => {
    const bytes = await (await fetch("/kern/policies/jump.onnx")).arrayBuffer();
    localStorage.setItem("kern-lehrer.motion-skills.v1", JSON.stringify({"motion_wave.onnx": {name: "motion_wave", file: "motion_wave.onnx", duration: 1.5}}));
    await new Promise((resolve, reject) => {
      const open = indexedDB.open("kern-lehrer", 1);
      open.onupgradeneeded = () => open.result.createObjectStore("policies");
      open.onerror = () => reject(open.error);
      open.onsuccess = () => {
        const tx = open.result.transaction("policies", "readwrite");
        tx.objectStore("policies").put(bytes, "motion_wave.onnx");
        tx.objectStore("policies").put(bytes, "jump.onnx");
        tx.objectStore("policies").put(bytes, "stand.onnx");  // a quick test's network: not a move
        tx.oncomplete = () => { open.result.close(); resolve(); };
        tx.onerror = () => reject(tx.error);
      };
    });
  });
  await page.goto(base + "/generated/studio.html");
  await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 5, null, {timeout: 90000});
  const offer = page.locator("#toast");
  check(await until(async () => await offer.isVisible() && /: jump, motion_wave\. /.test(await offer.textContent()), 30000), "Lehrer: the old page's motions on this device are offered to the open level");
  check((await state(page)).motions.length === 0 && !(await state(page)).level.dirty, "Lehrer: nothing is imported before the answer");
  await offer.locator(".btn.primary").click();
  let s = await until(async () => { const t = await state(page); return t.motions.length === 2 ? t : null; });
  const wave = s?.motions.find(m => m.name === "motion_wave");
  check(!!wave && wave.duration === 1.5 && wave.bytes > 50000 && wave.keys === 0 && s.motions.some(m => m.name === "jump") && s.level.dirty,
        "Lehrer: Import takes them into the level, under the names the Blueprints know");
  check(await page.evaluate(() => localStorage.getItem("kern-studio.lehrer-import.v1")) === "1", "Lehrer: the offer is made once");
  // Another level on the same device: the workspace still has them to take.
  await cmd(page, {cmd: "new", template: "microDuck"});
  await page.click("#trainerBtn");
  check(await until(() => page.locator("#trLegacy").isVisible()) && /: jump, motion_wave$/.test(await page.locator("#trLegacyNote").textContent()), "Lehrer: the workspace offers them to a level that has not got them");
  await page.click("#trImport");
  check(await until(async () => (await state(page)).motions.length === 2) && await until(async () => !(await page.locator("#trLegacy").isVisible())), "Lehrer: taken into this level too, the offer is gone");
  check(await page.locator('#trLearned .tr-learned[data-move="motion_wave"] [data-edit]').isDisabled() && await page.locator('#trLearned .tr-learned[data-move="motion_wave"] [data-try]').isEnabled(),
        "Lehrer: an imported motion has its network and no keyframes");
  check(errors.length === 0, "Lehrer: no page errors with the old page's motions" + (errors.length ? ": " + errors.join(" | ") : ""));
  await ctx.close();
}

// ---- The Lehrer on a phone: the stage and its bar under the fingers, the panel as the sheet --------
{
  const ctx = await browser.newContext({viewport: {width: 390, height: 844}, hasTouch: true, isMobile: true});
  const page = await ctx.newPage();
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  await page.goto(base + "/generated/studio.html?train=1&lang=de");
  await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 3 && window.KernStudio.state.trainer, null, {timeout: 120000});
  const pose = async () => (await cmd(page, {cmd: "trainerPose"})).joints;
  const apart = (a, b) => a.reduce((sum, v, i) => sum + Math.abs(v - b[i]), 0);
  const reachable = sel => page.evaluate(sel => {
    const el = document.querySelector(sel), r = el?.getBoundingClientRect();
    if (!r || r.width < 36 || r.height < 36 || r.left < 0 || r.top < 0 || r.right > innerWidth + 0.5 || r.bottom > innerHeight + 0.5) return false;
    return !!document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2)?.closest(sel);
  }, sel);
  check(await until(() => reachable("#trCapture")) && await reachable("#trHome") && await reachable("#panelsBtn"), "Lehrer on a phone: + Keyframe, the home pose and the panel are touch-sized and one tap away");
  check(await until(async () => (await page.locator("#trCapture").textContent()) === "+ Keyframe" && (await page.locator("#trHome").textContent()) === "Grundpose"), "Lehrer on a phone: German like the rest of the Studio");
  // A finger takes a limb and poses it.
  const home = await pose();
  const finger = (type, x, y) => page.evaluate(([type, x, y]) => {
    const el = document.querySelectorAll("#viewArea .vp")[0], r = el.getBoundingClientRect();
    el.dispatchEvent(new PointerEvent(type, {pointerId: 41, pointerType: "touch", isPrimary: true, bubbles: true, cancelable: true, clientX: r.left + x, clientY: r.top + y, buttons: type === "pointerup" ? 0 : 1}));
  }, [type, x, y]);
  const r = await page.evaluate(() => window.KernStudio.viewportRect(0));
  let held = null;
  for (const [dx, dy] of [[0, -0.1], [0, -0.14], [0.03, -0.12], [-0.03, -0.12], [0, -0.07], [0.04, 0.1], [-0.04, 0.1], [0, 0.12]]) {
    const x = r.width / 2 + dx * r.height, y = r.height / 2 + dy * r.height;
    await finger("pointerdown", x, y);
    if (await until(async () => (await state(page)).play.grabbing, 1500)) { held = {x, y}; break; }
    await finger("pointerup", x, y);
  }
  check(!!held, "Lehrer on a phone: a finger takes a limb of the duck");
  if (held) {
    for (let i = 1; i <= 10; i++) { await finger("pointermove", held.x + 6 * i, held.y - 9 * i); await page.waitForTimeout(40); }
    await until(async () => apart(await pose(), home) > 0.05, 20000);
    await finger("pointerup", held.x + 60, held.y - 90);
  }
  check(apart(await pose(), home) > 0.05, "Lehrer on a phone: the finger poses real joints");
  await page.tap("#trCapture");
  check(await until(async () => (await state(page)).trainer.motion.keys.length === 2), "Lehrer on a phone: a tap on + Keyframe takes the pose");
  // The panel is a sheet docked below the stage: folded to its head while one poses, unfolded by the head's
  // fold button or the panels button - and the stage's bar stays under the fingers either way.
  check(await reachable("#trainerFold") && await reachable("#trainerClose") && !(await page.locator("#trainer").isVisible()), "Lehrer on a phone: the sheet is folded to its head, with its fold and close buttons");
  await page.tap("#trainerFold");
  check(await until(() => page.locator("#trainer").isVisible()) && await until(() => reachable("#trCapture")), "Lehrer on a phone: the fold button unfolds the sheet; + Keyframe stays reachable above it");
  await page.tap("#logBtn");
  check(await until(async () => await page.locator("#logPane").isVisible() && !(await page.locator("#trainer").isVisible())) && await reachable("#drawerClose"), "Lehrer on a phone: the Output Log folds the Lehrer's sheet; its close button is at hand");
  await page.tap("#drawerClose");
  check(await until(() => page.locator("#drawer").isHidden()) && await reachable("#trainerFold"), "Lehrer on a phone: closing the log leaves the folded sheet");
  await page.tap("#panelsBtn");
  check(await until(() => page.locator("#trainer").isVisible()), "Lehrer on a phone: the panels button opens the Lehrer's panel as a sheet");
  await page.locator("#trStart").scrollIntoViewIfNeeded();
  check(await until(() => reachable("#trStart")), "Lehrer on a phone: Start is touch-sized in the sheet");
  check(await page.locator("#trKeys .tr-key").count() === 2 && !(await page.locator("#sideTabs").isVisible()), "Lehrer on a phone: the sheet shows the Lehrer, not the editor's tabs");
  await page.tap("#trainerClose");
  check(await until(async () => !(await state(page)).trainer), "Lehrer on a phone: its close button leaves the workspace");
  check(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth + 1), "Lehrer on a phone: no horizontal page scroll");
  check(errors.length === 0, "Lehrer on a phone: no page errors" + (errors.length ? ": " + errors.join(" | ") : ""));
  await ctx.close();
}

// ---- The Lehrer and mag: a training for one's own robot (its servos, its weight), Pollen's recipes
// (walking, getting up), ending by mag's checks. mag itself is not here: its service
// (kern/tools/lehrer_remote.py, held to the same job by kern/tests/lehrer_remote_test.py) is stood in
// for by answers to the page's requests - what the panel offers, what it posts, what it shows. -------
{
  const MAG = "https://mag.test:8443";
  const walking = fs.readFileSync(new URL("../../policies/velocity_hd1910.onnx", import.meta.url));
  const earlier = "11111111-2222-4333-8444-555555555555";
  /** A mag as the page meets it: 56 workers, the trainer's servos and one of one's own, one earlier walking run. */
  async function fakeMag(ctx, page) {
    const mag = {requests: [], posted: null, job: null, refused: []};
    const build = () => page.evaluate(() => window.KERN_TRAINER_BUILD);
    await ctx.route(MAG + "/**", async route => {
      const request = route.request(), path = new URL(request.url()).pathname;
      const reply = (status, data) => route.fulfill({status, headers: {"Access-Control-Allow-Origin": "*", "Cache-Control": "no-store"},
        contentType: Buffer.isBuffer(data) ? "application/octet-stream" : "application/json", body: Buffer.isBuffer(data) ? data : JSON.stringify(data)});
      if (mag.down) return route.abort("connectionrefused");   // (mag is away: no answer at all)
      if (request.headers()["x-kern-lehrer"] !== "1") return reply(403, {error: "forbidden"});
      mag.requests.push(request.method() + " " + path);
      if (path === "/v1/info") return reply(200, {build: await build(), workers: 56, gpuRequired: true, tasks: ["jump", "stand", "velocity", "standup", "velstand"],
        checkedTasks: ["velocity", "standup", "velstand"], checkEvery: 500, balance: true, head: true, headPlace: true, servos: ["xl330", "hd1910", "hd1910-b"], ownServos: ["hd1910-chris"], envsMax: 73});
      if (path === "/v1/current") return mag.job ? reply(200, mag.job) : reply(404, {error: "no MAG training job"});
      if (path === "/v1/jobs" && request.method() === "GET") return reply(200, {jobs: [
        {id: earlier, state: "stopped", taskKind: "velocity", name: "velocity", total: 50000, iteration: 19500, network: true, current: false, started: 1765000000},
        {id: "99999999-2222-4333-8444-555555555555", state: "done", taskKind: "motion", name: "nod", total: 1500, iteration: 1500, network: true, current: false, started: 1764000000}]});
      if (path === "/v1/jobs" && request.method() === "POST") {
        // What the service's validate() takes of a job (lehrer_remote.py), as far as the panel sets it.
        const body = request.postDataJSON(), bad = [];
        if (Object.keys(body).some(k => !["id", "build", "task", "iterations", "envs", "seed", "initStd", "learningRate", "servo", "robotMass", "robotToes", "robotHead", "robotHeadForward", "robotHeadUp", "goOnFrom", "endAfterPasses", "endNotBefore"].includes(k))) bad.push("fields");
        for (const k of ["robotHeadForward", "robotHeadUp"]) if (body[k] !== undefined && !(typeof body[k] === "number" && Math.abs(body[k]) <= 0.06)) bad.push(k);
        if (body.build !== await build()) bad.push("build");
        if (!["jump", "stand", "velocity", "standup", "velstand"].includes(body.task) && !/^(motion|scenario):\{/.test(body.task)) bad.push("task");
        if (!Number.isInteger(body.envs) || body.envs < 1 || body.envs > 73) bad.push("envs");
        if (!Number.isInteger(body.iterations) || body.iterations < 1 || body.iterations > 100000) bad.push("iterations");
        if (body.servo !== undefined && !["xl330", "hd1910", "hd1910-b", "hd1910-chris"].includes(body.servo)) bad.push("servo");
        if (body.robotMass !== undefined && !(typeof body.robotMass === "number" && body.robotMass >= 0.3 && body.robotMass <= 2)) bad.push("robotMass");
        if (body.endAfterPasses !== undefined && !(Number.isInteger(body.endAfterPasses) && body.endAfterPasses >= 1 && body.endAfterPasses <= 100)) bad.push("endAfterPasses");
        if (body.goOnFrom !== undefined && !(Array.isArray(body.goOnFrom) && body.goOnFrom.length <= 32 && body.goOnFrom.every(j => /^[a-f0-9-]{36}$/.test(j)))) bad.push("goOnFrom");
        if (bad.length) { mag.refused.push(bad.join(",")); return reply(400, {error: "invalid " + bad[0]}); }
        mag.posted = body;
        const {id, build: _, goOnFrom, ...config} = body;
        if (goOnFrom?.includes(earlier)) config.goOnFrom = earlier;   // (the furthest of its task and servos)
        mag.job = {id, state: "running", message: "Learning on MAG", stats: null, report: null, network: null, networkIteration: 0, workers: 56, gpus: 2,
          total: body.iterations, envs: body.envs, taskKind: body.task.split(":", 1)[0], config, build: body.build, interrupted: false};
        return reply(200, mag.job);
      }
      const job = mag.job;
      if (job && path === "/v1/jobs/" + job.id) return reply(200, job);
      if (job && path === "/v1/jobs/" + job.id + "/history") return reply(200, {history: [{it: 19501, ret: 3.1, len: 18}, {it: 20000, ret: 3.4, len: 19, report: job.report}]});
      if (job && path === "/v1/jobs/" + job.id + "/network/" + job.network) return reply(200, walking);
      if (job && path === "/v1/jobs/" + job.id + "/stop") { job.state = "stopped"; job.message = "Stopped; latest network and checkpoint kept"; return reply(200, job); }
      return reply(404, {error: "not found"});
    });
    return mag;
  }
  /** mag chosen under Where, its address entered: the panel asks it what it trains. */
  const chooseMag = async page => {
    await page.selectOption("#trCompute", "mag");
    await page.fill("#trRemoteUrl", MAG);
    await page.locator("#trRemoteUrl").blur();
  };
  const options = (page, select) => page.locator(select + " option").evaluateAll(list => list.map(o => (o.disabled ? "-" : "") + o.value));

  const {ctx, page, errors} = await openStudio(base + "/generated/studio.html?train=1", {width: 1280, height: 800});
  const mag = await fakeMag(ctx, page);
  await until(() => page.locator("#trWhat").isVisible());
  check(JSON.stringify(await options(page, "#trWhat")) === '["motion","-velocity","-standup","-velstand"]' && !(await page.locator("#trRobot").isVisible()) && !(await page.locator("#trChecks").isVisible()),
        "Lehrer and mag: on this device the Lehrer offers the level's motion; no robot, no checks");
  check(/trained on mag/.test(await page.locator("#trWhatNote").textContent()), "Lehrer and mag: the panel says walking and getting up are mag's");
  await chooseMag(page);
  check(await until(async () => JSON.stringify(await options(page, "#trWhat")) === '["motion","velocity","standup","velstand"]'), "Lehrer and mag: once mag has answered, its recipes can be chosen");
  check(JSON.stringify(await options(page, "#trServo")) === '["hd1910-chris","xl330","hd1910","hd1910-b"]' && await page.inputValue("#trServo") === "hd1910-chris" && await page.locator("#trRobot").isVisible(),
        "Lehrer and mag: the robots are the ones mag names (/v1/info), the built duck first and chosen");
  check(!(await page.locator("#trChecks").isVisible()) && await page.inputValue("#trIterations") === "1500" && await page.locator('[data-tsec="motion"]').isVisible(),
        "Lehrer and mag: the level's motion stays what it was (1500 iterations, no end by checks)");
  await page.selectOption("#trWhat", "velocity");
  check(await page.inputValue("#trIterations") === "50000" && await page.inputValue("#trEnvs") === "73", "Lehrer and mag: walking proposes Pollen's upper bound and mag's ducks (4096 over its 56 workers: 73 each)");
  check(await page.locator("#trChecks").isVisible() && await page.isChecked("#trEndByChecks") && await page.inputValue("#trPasses") === "3" && await page.locator("#trGoOnRow").isVisible() && await page.isChecked("#trGoOn"),
        "Lehrer and mag: a recipe ends by mag's checks (3 passed in a row) and goes on from an earlier training, unless unticked");
  check(!(await page.locator('[data-tsec="motion"]').isVisible()) && !(await page.locator("#trainerBar").isVisible()), "Lehrer and mag: a recipe has no keyframes - the posing step and its bar are put away");
  check(/every 500 iterations/.test(await page.locator("#trChecksNote").textContent()), "Lehrer and mag: the panel says how often mag checks (mag's own number)");
  await page.selectOption("#trServo", "hd1910");
  await page.fill("#trMass", "3");
  await page.locator("#trMass").blur();
  check(await until(async () => /between 0\.3 and 2 kg/.test(await page.locator("#trPlan").textContent())), "Lehrer and mag: a weight no duck has is said before Start");
  await page.click("#trStart");
  check(await until(async () => /between 0\.3 and 2 kg/.test(await page.locator("#trStatus").textContent())) && !mag.posted && !(await page.evaluate(() => window.KernStudio.training)), "Lehrer and mag: Start does not send it");
  await page.fill("#trMass", "0,82");
  await page.locator("#trMass").blur();
  const plan = await until(async () => { const t = await page.locator("#trPlan").textContent(); return /hd1910, 0\.82 kg/.test(t) && t; });
  check(/^Walking \(Pollen's recipe\) for hd1910, 0\.82 kg: at most 50.000 iterations with 4.088 ducks \(56 workers × 73\)\. It ends when 3 checked networks in a row have passed\.$/.test(plan || ""),
        "Lehrer and mag: the plan says in a sentence what Start begins - the iterations are the most it may take" + (plan ? "" : ": " + await page.locator("#trPlan").textContent()));
  await page.click("#trStart");
  check(await until(() => !!mag.posted), "Lehrer and mag: Start posts the training to mag" + (mag.refused.length ? " (refused: " + mag.refused.join(" | ") + ")" : ""));
  const posted = mag.posted || {};
  check(posted.task === "velocity" && posted.servo === "hd1910" && posted.robotMass === 0.82 && posted.endAfterPasses === 3 && posted.iterations === 50000 && posted.envs === 73 && posted.seed === 1,
        "Lehrer and mag: the job carries the recipe, the servos, the weight, the end by checks and the upper bound: " + JSON.stringify({...posted, id: undefined, build: undefined}));
  check(JSON.stringify(posted.goOnFrom) === JSON.stringify([earlier]) && mag.requests.indexOf("GET /v1/jobs") < mag.requests.indexOf("POST /v1/jobs"),
        "Lehrer and mag: it may go on from mag's earlier trainings of the same task (the walking run, not the motion)");
  check(await until(async () => (await page.locator("#trNote").textContent()) === "Goes on from mag's training 11111111."), "Lehrer and mag: the panel says which training it goes on from");
  check(await page.locator("#trWhat").isDisabled() && await page.locator("#trServo").isDisabled() && await page.locator("#trMass").isDisabled() && await page.locator("#trEndByChecks").isDisabled(),
        "Lehrer and mag: what runs is not changed while it runs");
  // mag trains: progress, the check on the tiles, the network on the stage and at hand.
  const report = {stand: {speed: 0.01, rate: 0, touchdowns: 0}, forward: {speed: 0.24, rate: 0.01, touchdowns: 3.4}, turn: {speed: 0.02, rate: 0.79, touchdowns: 3.1}, falls: 0};
  Object.assign(mag.job, {stats: {iteration: 20000, steps: 5e8, episodes: 100, meanReturn: 3.4, meanLength: 950, meanStd: 0.4, collectSeconds: 10, learnSeconds: 5, sps: 6500}, report, network: "7", networkIteration: 20000});
  check(await until(async () => (await page.locator('[data-stat="fwd"] b').textContent()) === "0.24 m/s" && (await page.locator('[data-stat="it"] b').textContent()) === "20000", 20000),
        "Lehrer and mag: the run's progress and its walking check are on the tiles");
  check(await until(() => page.evaluate(() => window.KernStudio.trainer.onnx?.task === "velocity" && window.KernStudio.trainer.onnx.iteration === 20000), 20000) &&
        await until(async () => (await state(page)).trainer?.testing === "lehrer_walk", 30000), "Lehrer and mag: the run's walking network walks on the stage");
  check(await page.locator("#trDownload").isEnabled() && await page.locator("#trToDuck").isVisible(), "Lehrer and mag: the network can be downloaded, and sent to the real duck");
  const [net] = await Promise.all([page.waitForEvent("download"), page.click("#trDownload")]);
  check(net.suggestedFilename() === "velocity_kern.onnx" && fs.statSync(await net.path()).size === walking.length, "Lehrer and mag: the download is mag's network");
  // mag's check ends it (kern/tools/mag-bericht.sh asks the service to stop the job).
  Object.assign(mag.job, {state: "stopped", message: "Stopped; latest network and checkpoint kept"});
  check(await until(() => page.evaluate(() => !window.KernStudio.training), 20000) && /by its checks \(its last 3 checked networks passed\)/.test(await page.locator("#trStatus").textContent()),
        "Lehrer and mag: ended on mag, the panel says by what: " + await page.locator("#trStatus").textContent());
  check(await page.locator("#trRemoteContinue").isVisible() && await page.inputValue("#trWhat") === "velocity" && await page.inputValue("#trServo") === "hd1910",
        "Lehrer and mag: it can be continued, and the panel stays set to the robot");
  check(await page.evaluate(() => JSON.parse(localStorage.getItem("kern-lehrer.robot.v1"))?.servo) === "hd1910", "Lehrer and mag: the robot is remembered on this device");
  check(errors.length === 0, "Lehrer and mag: no page errors" + (errors.length ? ": " + errors.join(" | ") : ""));
  // The walking network to the real duck: handed to the Roboter panel (no duck is here to take it).
  const pageErrors = [];
  page.on("pageerror", e => pageErrors.push(e.message));
  await page.click("#trToDuck");
  check(await until(() => page.locator("#robotPanel").isVisible()) && await until(async () => /Connect to the duck first/.test(await page.locator("#toast").textContent())),
        "Lehrer and mag: To the real duck opens the Roboter panel, which asks for the duck first");
  check(pageErrors.length === 0, "Lehrer and mag: no page errors handing over" + (pageErrors.length ? ": " + pageErrors.join(" | ") : ""));
  await shot(page, "lehrer-mag.png");
  await ctx.close();

  // A duck in the level, its weights set in Details (Weight and centre of mass): its centre of mass over it in the
  // viewport, and the Lehrer set from there to train a fresh network on mag for this duck as it is set.
  {
    const {ctx, page, errors} = await openStudio(base + "/generated/studio.html", {width: 1280, height: 800});
    const mag = await fakeMag(ctx, page);
    await cmd(page, {cmd: "new", template: "microDuck"});
    const duck = (await until(async () => (await state(page)).outliner.rows.find(r => r.name === "Micro Duck")))?.id;
    await cmd(page, {cmd: "select", ids: [duck]});
    const weight = page.locator('[data-sec="duckBuild"]');
    check(await until(() => weight.isVisible()) && await weight.locator('input[type=range][data-path="duck.head"]').count() === 1,
          "a duck's weights: Details has its weight and centre of mass, with sliders");
    await weight.locator('input.num[data-path="duck.head"]').fill("420");
    await weight.locator('input.num[data-path="duck.head"]').blur();
    check(await until(async () => (await state(page)).details.sections.find(x => x.id === "duckBuild")?.fields.find(f => f.path === "duck.head")?.value === 420),
          "a duck's weights: its head is set to 420 g");
    await shot(page, "duck-weight.png");
    await weight.locator('[data-details-action="trainDuck"]').click();
    check(await until(() => page.locator("#trWhat").isVisible()), "a duck's weights: the button opens the Lehrer");
    await page.fill("#trRemoteUrl", MAG);
    await page.locator("#trRemoteUrl").blur();
    check(await until(async () => await page.inputValue("#trServo") === "hd1910-chris" && await page.inputValue("#trWhat") === "velocity"),
          "a duck's weights: the Lehrer trains walking (gait alpha) for mag's profile of the built duck");
    const headForwardMm = -5.9;  // The field is in mm. Converting it to m gives the adjacent double to the literal -0.0059.
    check(await page.inputValue("#trMass") === "0.782" && await page.inputValue("#trHead") === "0.42" && await page.inputValue("#trHeadFwd") === String(headForwardMm) &&
          await page.inputValue("#trHeadUp") === "0" && !(await page.isChecked("#trGoOn")),
          "a duck's weights: weight, head and where it sits come from the duck; fresh, not from an earlier training");
    await page.click("#trStart");
    check(await until(() => !!mag.posted), "a duck's weights: Start posts the training" + (mag.refused.length ? " (refused: " + mag.refused.join(" | ") + ")" : ""));
    const job = mag.posted || {};
    check(job.task === "velocity" && job.servo === "hd1910-chris" && job.robotMass === 0.782 && job.robotHead === 0.42 && job.robotHeadForward === headForwardMm / 1000 &&
          job.robotHeadUp === 0 && job.goOnFrom === undefined && job.envs === 73 && job.iterations === 50000, "a duck's weights: the job is for the duck as it is set: " + JSON.stringify({...job, id: undefined, build: undefined}));
    check(errors.length === 0, "a duck's weights: no page errors" + (errors.length ? ": " + errors.join(" | ") : ""));
    await ctx.close();
  }

  // A mag of before these fields (its /v1/info names no tasks, no robots): the panel offers what such
  // a mag takes - the level's motion for Pollen's servos - and says why.
  {
    const old = await openStudio(base + "/generated/studio.html?train=1", {width: 1280, height: 800});
    await old.ctx.route(MAG + "/**", route => new URL(route.request().url()).pathname === "/v1/info"
      ? route.fulfill({status: 200, headers: {"Access-Control-Allow-Origin": "*"}, contentType: "application/json", body: JSON.stringify({build: "0".repeat(40), workers: 56, gpuRequired: true})})
      : route.fulfill({status: 404, headers: {"Access-Control-Allow-Origin": "*"}, contentType: "application/json", body: JSON.stringify({error: "no MAG training job"})}));
    await chooseMag(old.page);
    check(await until(async () => /does not say yet what it trains/.test(await old.page.locator("#trWhatNote").textContent())) && JSON.stringify(await options(old.page, "#trWhat")) === '["motion","-velocity","-standup","-velstand"]' &&
          JSON.stringify(await options(old.page, "#trServo")) === '["xl330"]' && /does not say yet which robots/.test(await old.page.locator("#trRobotNote").textContent()),
          "Lehrer and mag: a mag that does not say what it trains gets the level's motion for Pollen's servos, and the panel says so");
    await old.ctx.close();
  }

  // A run on mag is followed: mag going away is a lost connection (said, and asked again until it is
  // back); a fault of the Studio's own is said as one, goes to the console, and is not tried again as
  // if mag were away.
  {
    const lost = await openStudio(base + "/generated/studio.html?train=1", {width: 1280, height: 800});
    const lmag = await fakeMag(lost.ctx, lost.page);
    const id = "22222222-2222-4333-8444-555555555555";
    const stats = iteration => ({iteration, steps: iteration * 1e4, episodes: 100, meanReturn: 3.4, meanLength: 950, meanStd: 0.4, collectSeconds: 10, learnSeconds: 5, sps: 6500});
    lmag.job = {id, state: "running", message: "Learning on MAG", stats: stats(100), report: null, network: null, networkIteration: 0, workers: 56, gpus: 2, total: 50000, envs: 73,
      taskKind: "velocity", config: {task: "velocity", iterations: 50000, envs: 73, seed: 1, servo: "hd1910"}, build: "0".repeat(40), interrupted: false};
    const text = () => lost.page.locator("#trStatus").textContent();
    const polls = () => lmag.requests.filter(r => r === "GET /v1/jobs/" + id).length;
    await chooseMag(lost.page);
    await lost.page.click("#trReconnect");
    check(await until(async () => await lost.page.evaluate(() => window.KernStudio.training) && (await lost.page.locator('[data-stat="it"] b').textContent()) === "100", 20000) && await lost.page.inputValue("#trServo") === "hd1910",
          "Lehrer and mag: a training found on mag is followed, with the robot it is for");
    const clean = lost.errors.length;
    lmag.down = true;
    check(await until(async () => /^MAG connection interrupted: .* Reconnecting \.\.\.$/.test(await text()), 20000) && await lost.page.evaluate(() => window.KernStudio.training),
          "Lehrer and mag: mag going away is a lost connection - the run stays attached: " + await text());
    lmag.down = false;
    lmag.job.stats = stats(125);
    check(await until(async () => (await lost.page.locator('[data-stat="it"] b').textContent()) === "125" && /^Learning/.test(await text()), 20000), "Lehrer and mag: when mag is back, the run goes on being followed");
    check(clean === 0, "Lehrer and mag: no page errors before mag went away" + (clean ? ": " + lost.errors.join(" | ") : ""));
    // (a fault of the Studio's own, put into the page: showing the next progress throws)
    const seen = lost.errors.length;
    await lost.page.evaluate(() => { window.KernStudio.trainer.stats = () => { throw new TypeError("e2e: a fault of the Studio"); }; });
    lmag.job.stats = stats(150);
    check(await until(async () => (await text()) === "Studio error: e2e: a fault of the Studio" && !(await lost.page.evaluate(() => window.KernStudio.training)), 20000) &&
          await lost.page.locator("#trStatus.err").count() === 1, "Lehrer and mag: a fault of the Studio is the panel's status, with its message: " + await text());
    check(lost.errors.slice(seen).some(e => /e2e: a fault of the Studio/.test(e)), "Lehrer and mag: the fault is in the console");
    const before = lmag.requests.length;
    await lost.page.waitForTimeout(7000);
    check(lmag.requests.length === before && polls() > 2 && (await text()) === "Studio error: e2e: a fault of the Studio", "Lehrer and mag: after the fault mag is not asked again by itself (7 s: " + (lmag.requests.length - before) + " requests)");
    await lost.ctx.close();
  }

  // On a phone, in German: the same choices in the sheet, touch-sized, inside the screen.
  {
    const pctx = await browser.newContext({viewport: {width: 390, height: 844}, hasTouch: true, isMobile: true});
    const phone = await pctx.newPage();
    const perrors = [];
    phone.on("pageerror", e => perrors.push(e.message));
    await phone.goto(base + "/generated/studio.html?train=1&lang=de");
    await phone.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 3 && window.KernStudio.state.trainer, null, {timeout: 120000});
    const pmag = await fakeMag(pctx, phone);
    await phone.tap("#panelsBtn");
    await until(() => phone.locator("#trainer").isVisible());
    await chooseMag(phone);
    check(await until(async () => JSON.stringify(await options(phone, "#trWhat")) === '["motion","velocity","standup","velstand"]'), "Lehrer and mag on a phone: mag's recipes can be chosen in the sheet");
    await phone.selectOption("#trWhat", "velocity");
    await phone.selectOption("#trServo", "hd1910-chris");
    await phone.fill("#trMass", "0,82");
    await phone.locator("#trMass").blur();
    /** Is the control inside the screen's width, tall enough for a finger, and not covered (once scrolled to)? */
    const usable = async (sel, height) => {
      await phone.locator(sel).scrollIntoViewIfNeeded();
      return phone.evaluate(([sel, height]) => {
        const el = document.querySelector(sel), r = el?.getBoundingClientRect();
        if (!r || r.width < 36 || r.height < height || r.left < 0 || r.right > innerWidth + 0.5 || r.top < 0 || r.bottom > innerHeight + 0.5) return false;
        const at = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
        return !!at && (el.contains(at) || at.contains(el));
      }, [sel, height]);
    };
    const sized = [];
    for (const [sel, height] of [["#trWhat", 30], ["#trServo", 30], ["#trMass", 30], ["#trPasses", 30], ["label.tr-check:has(#trEndByChecks)", 36], ["label.tr-check:has(#trGoOn)", 36], ["#trStart", 36]])
      if (!(await usable(sel, height))) sized.push(sel);
    check(sized.length === 0, "Lehrer and mag on a phone: what, robot, weight, the end by checks and Start are inside the screen and touch-sized" + (sized.length ? ": not " + sized.join(", ") : ""));
    const said = await phone.evaluate(() => ({what: document.querySelector("#trWhat").selectedOptions[0].textContent, servo: document.querySelector("#trServo").selectedOptions[0].textContent,
      ends: document.querySelector("label.tr-check:has(#trEndByChecks)").textContent.trim(), plan: document.querySelector("#trPlan").textContent, note: document.querySelector("#trChecksNote").textContent,
      group: document.querySelector("#trRobot .grp").textContent, robot: document.querySelector("#trRobotNote").textContent}));
    check(said.what === "Laufen (Pollens Rezept)" && said.servo === "hd1910-chris · die gebaute Micro Duck" && said.ends === "Endet, wenn seine Netze mags Prüfung bestehen" && said.group === "Roboter des Trainings" &&
          /^Laufen \(Pollens Rezept\) für hd1910-chris, 0\.82 kg: höchstens 50.000 Iterationen mit 4.088 Enten \(56 Worker × 73\)\. Es endet, wenn 3 geprüfte Netze in Folge bestanden haben\.$/.test(said.plan) &&
          /^mag prüft alle 500 Iterationen/.test(said.note) && /^Für Trainings auf mag/.test(said.robot),
          "Lehrer and mag on a phone: German like the rest of the Studio" + JSON.stringify(said));
    await phone.tap("label.tr-check:has(#trEndByChecks)");
    check(await until(async () => !(await phone.isChecked("#trEndByChecks")) && await phone.locator("#trPasses").isDisabled() && /Es läuft bis zu seiner letzten Iteration/.test(await phone.locator("#trPlan").textContent())),
          "Lehrer and mag on a phone: a tap on the sentence unticks the end by checks; the plan says it then runs to its last iteration");
    await phone.tap("label.tr-check:has(#trEndByChecks)");
    await phone.locator("#trStart").scrollIntoViewIfNeeded();
    await phone.tap("#trStart");
    check(await until(() => !!pmag.posted) && pmag.posted.servo === "hd1910-chris" && pmag.posted.robotMass === 0.82 && pmag.posted.endAfterPasses === 3 && pmag.posted.task === "velocity",
          "Lehrer and mag on a phone: Start posts the training for one's own measured servos" + (pmag.refused.length ? " (refused: " + pmag.refused.join(" | ") + ")" : ""));
    check(await phone.evaluate(() => document.documentElement.scrollWidth <= innerWidth + 1), "Lehrer and mag on a phone: no horizontal page scroll");
    await shot(phone, "lehrer-mag-phone.png");
    check(perrors.length === 0, "Lehrer and mag on a phone: no page errors" + (perrors.length ? ": " + perrors.join(" | ") : ""));
    await pctx.close();
  }
}

// ---- The Lehrer's old addresses (/lehrer/, /train/) lead into the workspace of the deployed editor -
for (const old of ["lehrer", "train"]) {
  const ctx = await browser.newContext({viewport: {width: 1024, height: 640}});
  const page = await ctx.newPage();
  await page.goto(base + `/_site/${old}/`);
  const opened = await page.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 3 && !!window.KernStudio.state.trainer, null, {timeout: 120000}).then(() => true, () => false);
  check(opened && new URL(page.url()).pathname.endsWith("/_site/editor/") && new URL(page.url()).searchParams.has("train"), `/${old}/ leads into the editor's Lehrer workspace`);
  await ctx.close();
}

await browser.close();
console.log(`${checks} checks, ${failures} failures (screenshots: ${shots})`);
process.exit(failures ? 1 : 0);
