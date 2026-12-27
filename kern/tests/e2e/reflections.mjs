// Serve the repository root, then run node reflections.mjs <base URL> [Wasm URL].
// The first scene has no city, sky lighting or direct light. Both sources are below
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
    const {KernRenderer, KernModule, loadKern} = await import("/kern/web/kern.mjs");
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
    const sample = (quality, roughness, pageHidden = true, normal = [0,0,1]) => {
      r.setAmbientOcclusion({enabled:quality !== "off", quality});
      quad("floor", [-12,-5,0, 12,-5,0, 12,3,0, -12,3,0], normal, {color:[.92,.92,.92,1], metalness:1, roughness});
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
    // Geometry and depth do not move. Only the shading normal changes.
    const level = sample("medium", .15);
    const tilted = sample("medium", .15, true, [.6,0,.8]);
    checks.normal = warm(level(165,40)) && cool(tilted(165,40)) && dark(tilted(135,40));
    const matte = sample("high", .95);
    checks.matte = dark(matte(140,40)) && dark(matte(260,40));
    panels(blue,red);
    const swapped = sample("high", .15);
    checks.swapped = cool(swapped(140,40)) && warm(swapped(260,40));
    // A black reflector hit must replace the bright environment even
    // when the AO computation is disabled. Compare against the same floor
    // after the controller sheds tracing, without changing its material.
    const environment = [.24,.24,.24];
    r.setLighting({envIntensity:1, envHorizon:environment, envZenith:environment, envGround:environment});
    quad("left", [-2,0,.2, -.25,0,.2, -.25,0,2.6, -2,0,2.6], [0,-1,0], {unlit:true, color:[0,0,0,1]});
    const noAO = sample("off", .15)(140,40);
    const withAO = sample("medium", .15)(140,40);
    r.setLighting({envIntensity:0});
    panels(blue,red);
    // Slow visible frames shed reflections without touching the actual emitters.
    let slow;
    for (let i = 0; i < 6; ++i) {
      await new Promise(resolve => setTimeout(resolve, 35));
      slow = sample("high", .15, false);
    }
    checks.overload = cool(slow(140,120)) && warm(slow(260,120)) && dark(slow(140,40)) && dark(slow(260,40));
    r.setLighting({envIntensity:1});
    const fallback = sample("off", .15)(140,40);
    checks.environment = fallback.every((c,i) => c > 100 && noAO[i] + 50 < c && withAO[i] + 50 < c);
    // Switching programs must reuse the WebGL handles, even if the
    // extension asks for its own uniforms again on every switch.
    const host = new KernModule();
    host.gl = r.gl;
    host.memory = new WebAssembly.Memory({initial:1});
    host.u8.set(new TextEncoder().encode("uTest"));
    const api = host.imports().kern_gl;
    const link = () => {
      const p = api.createProgram();
      for (const [type, code] of [
        [host.gl.VERTEX_SHADER, "uniform vec4 uTest; void main(){gl_Position=uTest;}"],
        [host.gl.FRAGMENT_SHADER, "precision mediump float; void main(){gl_FragColor=vec4(1.0);}"],
      ]) {
        const shader = host.gl.createShader(type);
        host.gl.shaderSource(shader,code);
        host.gl.compileShader(shader);
        host.gl.attachShader(host.objects[p],shader);
        host.gl.deleteShader(shader);
      }
      api.linkProgram(p);
      return p;
    };
    const a = link(), b = link(), slot = p => api.getUniformLocation(p,0,5);
    const x = slot(a), y = slot(b);
    for (let i=0; i<128; ++i) slot(i%2 ? a : b);
    checks.locations = x > 0 && y > 0 && x !== y && host.locations.length === 3;
    api.linkProgram(a);
    checks.relink = slot(a) > y && slot(b) === y;
    api.deleteProgram(a);
    api.deleteProgram(b);
    r.dispose();
    return checks;
  }, process.argv[3] || "/generated/kern_studio.wasm");
  for (const [name, ok] of Object.entries(checks)) assert(ok, name);
  console.log("WebGL reflections passed", checks);
} finally {
  await browser.close();
}
