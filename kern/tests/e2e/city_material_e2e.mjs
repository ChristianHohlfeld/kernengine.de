// Serve the repository root after tools/build_studio.sh, then run with Node and Playwright.
import assert from "node:assert/strict";
import {createRequire} from "node:module";
import {readFile} from "node:fs/promises";
const {chromium} = createRequire(import.meta.url)("playwright");
const base = process.argv[2] || "http://127.0.0.1:8771";
const browser = await chromium.launch({executablePath: process.env.KERN_CHROMIUM,
  args: ["--use-gl=angle", "--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]});

// Seed 1 makes four lots. The first crown is at (-26.8, -30.8), the second at (-30.8, -26.8).
const city = {seed: 1, blocks: 1, pitch: 80, street: 16, traffic: 0};
const level = {format: "kern-level", version: 1, name: "Paint", nextId: 2,
  actors: [{id: 1, name: "City", components: {city}}]};
const paints = text => JSON.parse(text).actors[0].components.city.materials ?? [];

async function run(touch) {
  const page = await browser.newPage({viewport: touch ? {width: 390, height: 844} : {width: 1100, height: 720},
    hasTouch: touch, isMobile: touch, deviceScaleFactor: touch ? 2 : 1});
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  page.on("console", m => { if (/GL_INVALID/.test(m.text())) errors.push(m.text()); });
  // Exercise the file download fallback, including the editor's saved-state update.
  await page.addInitScript(() => { delete window.showSaveFilePicker; });
  await page.goto(base + (touch ? "/kern/web/studio/index.html" : "/generated/studio.html"));
  await page.waitForFunction(() => window.KernStudio?.frames() > 1, null, {timeout: 90000});
  const command = (cmd, args = {}) => page.evaluate(c => window.KernStudio.command(c), {cmd, ...args});
  const open = async doc => assert.ok((await command("open", {text: JSON.stringify(doc)})).ok);
  const check = async (expected, index) => {
    assert.deepEqual(paints((await command("save")).text), expected);
    assert.equal(await page.evaluate(() => window.KernStudio.state.history.index), index);
  };
  await open(level);
  if (await page.locator("#drawer").isHidden()) await page.click("#drawerBtn");
  await page.click('#drawer [data-dtab="materials"]');
  await command("viewMode", {mode: "unlit"});
  await command("showFlag", {flag: "grid", value: false});
  const viewport = page.locator('.vp[data-index="0"]');
  const cdp = touch && await page.context().newCDPSession(page);
  async function drop(material, x, y, height) {
    await command("viewCamera", {position: [x, y - height * Math.tan(Math.PI / 180), height], yaw: 90, pitch: -89});
    const ball = page.locator(`#materialPane [data-material="${material}"] .mat-ball`);
    await ball.scrollIntoViewIfNeeded();
    if (!touch) return ball.dragTo(viewport);
    const b = await ball.boundingBox(), v = await viewport.boundingBox();
    const send = (type, x, y) => cdp.send("Input.dispatchTouchEvent", {type, touchPoints: type === "touchEnd" ? [] : [{x, y}]});
    await send("touchStart", b.x + b.width / 2, b.y + b.height / 2);
    await send("touchMove", b.x + b.width / 2, b.y - 20);
    await send("touchMove", v.x + v.width / 2, v.y + v.height / 2);
    await send("touchEnd");
  }

  // Read the rendered canvas in Studio's next frame, before WebGL discards the drawing buffer.
  const pixel = () => page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => {
    const canvas = document.querySelector("#gl"), rect = canvas.getBoundingClientRect();
    const v = window.KernStudio.viewportRect(0);
    const x = (v.left + v.width / 2 - rect.left) * canvas.width / rect.width;
    const y = (v.top + v.height / 2 - rect.top) * canvas.height / rect.height;
    const ctx = document.createElement("canvas").getContext("2d");
    ctx.drawImage(canvas, Math.floor(x), Math.floor(y), 1, 1, 0, 0, 1, 1);
    resolve([...ctx.getImageData(0, 0, 1, 1).data].slice(0, 3));
  })));
  const expected = [];
  for (const [part, material, x, y, z] of [
    [1, "plastic_red", -15, -15, 30], [2, "plastic_blue", 2, -42, 16],
    [4, "plastic_red", -26.6, -30.8, 12], [8, "plastic_blue", -30.6, -26.8, 12],
  ]) {
    await drop(material, x, y, z);
    expected.push([part, material]);
    await check(expected, expected.length);
    const rgb = await pixel();
    const [r, g, b] = rgb;
    assert.ok(material === "plastic_red" ? r > Math.max(g, b) + 20 : b > Math.max(r, g) + 20, `part ${part}: ${rgb}`);
    await command("undo");
    await check(expected.slice(0, -1), expected.length - 1);
    assert.notDeepEqual(await pixel(), rgb);
    await command("redo");
    await check(expected, expected.length);
    assert.deepEqual(await pixel(), rgb);
    console.log("ok", touch ? "touch" : "mouse", part, material, "undo/redo");
  }
  const download = page.waitForEvent("download");
  await command("ui", {action: "save"});
  const file = await download;
  const buffer = await readFile(await file.path());
  assert.deepEqual(paints(buffer), expected);
  await command("new", {template: "empty"});
  await page.locator("#fileOpen").setInputFiles({name: file.suggestedFilename(), mimeType: "application/json", buffer});
  await page.waitForFunction(() => window.KernStudio.state.level.name === "Paint");
  await check(expected, 0);
  await drop("gold", -26.6, -30.8, 12);
  await check([[1, "plastic_red"], [2, "plastic_blue"], [4, "gold"], [8, "plastic_blue"]], 1);
  console.log("ok file round trip, repainting a batched tree");

  if (!touch) {
    await open(level);
    await drop("gold", -15, -15, 2200);
    await check([[1, "gold"]], 1);
    await open({...level, nextId: 3, actors: [...level.actors, {id: 2, name: "Cover", locked: true,
      transform: {position: [2, -42, 3]}, components: {mesh: {shape: "box", size: [4, 4, 1]}}}]});
    await drop("gold", 2, -42, 16);
    await check([], 0);
    console.log("ok distant building and locked foreground");
  }
  assert.equal(await page.locator("#engineNotice").isVisible(), false);
  assert.deepEqual(errors, []);
  await page.close();
}

try {
  await run(false);
  await run(true);
} finally {
  await browser.close();
}
