// Serve the repository root, then run node reflections.mjs <base URL> [Wasm URL].
// No city, procedural facade, sky lighting or direct light. Both sources are below
// the bloom threshold, so their images in the floor must come from the depth trace.
import {createRequire} from "node:module";
import assert from "node:assert/strict";
const {chromium} = await import("playwright").catch(() => createRequire(import.meta.url)("playwright"));
const base = process.argv[2]?.replace(/\/$/, "");
assert(base, "missing repository URL");
const browser = await chromium.launch({executablePath: process.env.CHROMIUM,
  args: ["--use-gl=angle", "--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]});
try {
  const page = await browser.newPage();
  await page.goto(base + "/kern/tests/e2e/input_page.html");
  const checks = await page.evaluate(async url => {
    const {KernRenderer, loadKern} = await import("/kern/web/kern.mjs");
    const width = 400, height = 240;
    const r = new KernRenderer(document.createElement("canvas"), {width, height, bloom:true}, await loadKern({url}));
    r.setCamera({eye:[0,-6,2.4], target:[0,0,1.05], fov:.96});
    r.setLighting({sunColor:[0,0,0], skyColor:[0,0,0], groundColor:[0,0,0], fogDensity:0, envIntensity:0});
    r.sky.clouds = false;
    const quad = (id, pos, n, material) => r.upsert(id, {
      positions:new Float32Array(pos), normals:new Float32Array([...n,...n,...n,...n]),
      indices:new Uint16Array([0,1,2,0,2,3]), material:{doubleSided:true, ...material},
    });
    quad("wall", [-12,3,0, 12,3,0, 12,3,7, -12,3,7], [0,-1,0], {});
    const panels = (a,b) => {
      quad("left", [-2,0,.2, -.25,0,.2, -.25,0,2.6, -2,0,2.6], [0,-1,0], {emissive:a});
      quad("right", [.25,0,.2, 2,0,.2, 2,0,2.6, .25,0,2.6], [0,-1,0], {emissive:b});
    };
    const red = [.72,.01,.01], blue = [.01,.07,.72];
    const sample = (quality, roughness, pageHidden = true) => {
      r.setAmbientOcclusion({enabled:quality !== "off", quality});
      quad("floor", [-12,-5,0, 12,-5,0, 12,3,0, -12,3,0], [0,0,1], {color:[.92,.92,.92,1], metalness:1, roughness});
      // Pixel readbacks stall the test device. Exclude these samples from
      // adaptation, which has a separate deterministic timing test.
      const stats = r.render({pageHidden}), gl = r.gl;
      const pixels = new Uint8Array(width * height * 4);
      gl.readPixels(0,0,width,height,gl.RGBA,gl.UNSIGNED_BYTE,pixels);
      if (gl.getError() || gl.isContextLost() || stats.bloom !== "active" || stats.drawCalls !== 4)
        throw Error("Invalid WebGL frame");
      return (x,y) => pixels.slice((y * width + x) * 4, (y * width + x) * 4 + 3);
    };
    panels(red,blue);
    const dark = p => Math.max(...p) < 40;
    const warm = p => p[0] > 170 && p[2] < 60;
    const cool = p => p[2] > 170 && p[0] < 60;
    const checks = {};
    for (const q of ["off","low","medium","high","ultra"]) {
      const px = sample(q, .15);
      checks[q] = warm(px(140,120)) && cool(px(260,120)) && dark(px(200,40)) &&
        warm(px(140,40)) && cool(px(260,40));
    }
    const matte = sample("high", .95);
    checks.matte = dark(matte(140,40)) && dark(matte(260,40));
    panels(blue,red);
    const swapped = sample("high", .15);
    checks.swapped = cool(swapped(140,40)) && warm(swapped(260,40));
    // Slow visible frames shed reflections without touching the actual emitters.
    let slow;
    for (let i = 0; i < 6; ++i) {
      await new Promise(resolve => setTimeout(resolve, 35));
      slow = sample("high", .15, false);
    }
    checks.overload = cool(slow(140,120)) && warm(slow(260,120)) && dark(slow(140,40)) && dark(slow(260,40));
    r.dispose();
    return checks;
  }, process.argv[3] || "/generated/kern_studio.wasm");
  for (const [name, ok] of Object.entries(checks)) assert(ok, name);
  console.log("WebGL reflections passed", checks);
} finally {
  await browser.close();
}
