// Serve the repository root, then run node forward_lights.mjs <base URL> [Wasm URL].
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
    const {loadKern, KernRenderer} = await import("/kern/web/kern.mjs");
    const width = 256, height = 96;
    const r = new KernRenderer(document.createElement("canvas"), {width, height, bloom: false}, await loadKern({url}));
    const gl = r.gl;
    r.sky.clouds = false;
    r.setAmbientOcclusion({enabled: false});
    r.setCamera({eye: [0,-9,0], target: [0,0,0], fov: .65});
    r.setLighting({sunColor: [0,0,0], skyColor: [.05,.05,.05], groundColor: [.02,.02,.02]});
    const frame = count => ({count, posRange: new Float32Array(count * 4), colorIntensity: new Float32Array(count * 4)});
    const full = frame(16), legacy = frame(6);
    for (const f of [full, legacy]) {
      f.posRange.set([-5,-1,0,2]);
      f.colorIntensity.set([1,.1,.1,65]);
      f.posRange.set([5,-1,0,2], 4 * (f.count - 1));
      f.colorIntensity.set([.1,.1,1,65], 4 * (f.count - 1));
    }
    const render = (lights, frustumCulled) => {
      for (const x of [-5,0,5]) {
        r.upsert('panel' + x, {
          positions: new Float32Array([x-1,0,-1,x+1,0,-1,x+1,0,1,x-1,0,1]),
          normals: new Float32Array([0,-1,0,0,-1,0,0,-1,0,0,-1,0]), indices: new Uint16Array([0,1,2,0,2,3]),
          material: {frustumCulled, doubleSided:true, alphaMode:x === 5 ? "blend" : "opaque", viewmodel:x === 0},
        });
      }
      r.setPointLights(lights);
      r.render();
      const p = new Uint8Array(width * height * 4);
      gl.readPixels(0,0,width,height,gl.RGBA,gl.UNSIGNED_BYTE,p);
      if (gl.getError() !== gl.NO_ERROR || gl.isContextLost()) throw Error("WebGL readback failed");
      return p;
    };
    const same = (a,b) => a.every((v,i) => v === b[i]);
    const reference = render(full, false);  // all view lights
    const compact = render(full, true);
    const old = render(legacy, true);
    const off = render({...legacy, count:0}, true);
    full.posRange[60] = 0;
    const moved = render(full, true);
    const movedReference = render(full, false);
    let rejected = false;
    try { r.setPointLights({...legacy, count:7}); } catch { rejected = true; }
    // A single large panel sees all 16 lights. Four disjoint groups of four
    // use the unbinned loop and give an independent reference at every pixel.
    for (const x of [-5,0,5]) r.remove("panel" + x);
    r.upsert('wide', {
      positions:new Float32Array([-9,0,-3,9,0,-3,9,0,3,-9,0,3]),
      normals:new Float32Array([0,-1,0,0,-1,0,0,-1,0,0,-1,0]),
      indices:new Uint16Array([0,1,2,0,2,3]), material:{doubleSided:true,frustumCulled:false},
    });
    const read = lights => {
      r.setPointLights(lights);
      r.render();
      const p = new Uint8Array(width * height * 4);
      gl.readPixels(0,0,width,height,gl.RGBA,gl.UNSIGNED_BYTE,p);
      if (gl.getError() || gl.isContextLost()) throw Error("Invalid range readback");
      return p;
    };
    const field = frame(16);
    for (let i=0; i<16; ++i) {
      const group = i >> 2, j = i & 3;
      field.posRange.set([-5.25+3.5*group+.12*j, -.42, (j-1.5)*.8, 1.29], 4*i);
      field.colorIntensity.set([.12+.05*i,.8,.82-.04*i,2], 4*i);
    }
    const ambient = read({...frame(16), count:0});
    const compare = () => {
      const all = read(field);
      const groups = Array.from({length:4}, (_,i) => {
        const subset = frame(16);
        subset.count = 4;
        subset.posRange.set(field.posRange.subarray(i*16,i*16+16));
        subset.colorIntensity.set(field.colorIntensity.subarray(i*16,i*16+16));
        return read(subset);
      });
      const expected = ambient.slice();
      for (const group of groups) {
        if (same(group, ambient)) throw Error("Missing light group");
        for (let i=0; i<group.length; ++i) if (group[i] !== ambient[i]) {
          if (expected[i] !== ambient[i]) throw Error("Overlapping reference groups");
          expected[i] = group[i];
        }
      }
      return same(all, expected);
    };
    const ranges = compare();
    for (let i=0; i<16; ++i) field.posRange[4*i] += .35;
    const shifted = compare();
    r.dispose();
    return {ranges,shifted,parity:same(reference,compact), legacy:same(compact,old), lit:!same(off,old),
      moved:!same(moved,compact) && same(moved,movedReference), rejected};
  }, process.argv[3] || "/generated/kern_studio.wasm");
  for (const [name, ok] of Object.entries(checks)) assert(ok, name);
  console.log("WebGL forward lights passed", checks);
} finally {
  await browser.close();
}
