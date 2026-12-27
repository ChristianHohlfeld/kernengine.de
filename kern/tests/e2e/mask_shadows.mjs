// The camera sees an opaque wall. A textured roof above it is visible
// only to the sun. Its cutouts must survive the shadow pass and tint edits.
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
    const r = new KernRenderer(document.createElement("canvas"), {width, height, grade:false, bloom:false}, await loadKern({url}));
    r.setCamera({eye:[0,-5,1], target:[0,4,1], near:.1, far:80, fov:.9});
    r.setAmbientOcclusion({enabled:false});
    r.setLighting({sunDirection:[0,-.8,.6],sunColor:[3,3,3],fogDensity:0,envIntensity:0,
                   skyColor:[0,0,0],groundColor:[0,0,0]});
    r.setShadows({extent:14,resolution:512});
    const indices = new Uint16Array([0,1,2,0,2,3]);
    r.upsert("wall",{positions:new Float32Array([-12,4,-9,12,4,-9,12,4,13,-12,4,13]),
      indices,normals:new Float32Array([0,-1,0,0,-1,0,0,-1,0,0,-1,0])});
    const mask = new ImageData(16, 2);
    for(let i=0;i<32;++i) mask.data[4*i+3]=i%16<8 ? 180 : 0;
    const texture = r.createTexture(mask,{mipmaps:false});
    const roof = alphaMode => r.upsert("roof",{indices,texture,
      positions:new Float32Array([-8,-7,4, 8,-7,4, 8,4,4, -8,4,4]),
      uvs:new Float32Array([0,0,1,0,1,1,0,1]),
      material:{alphaMode,color:[1,1,1,.9],alphaCutoff:.5,doubleSided:true}});
    const sample = () => {
      const stats=r.render({pageHidden:true}), gl=r.gl;
      const pixel=x=>{
        const rgba=new Uint8Array(4);
        gl.readPixels(x,120,1,1,gl.RGBA,gl.UNSIGNED_BYTE,rgba);
        return rgba[0];
      };
      const a=pixel(100),b=pixel(300);
      if (gl.getError() || gl.isContextLost()) throw Error("Invalid WebGL frame");
      return {a,b,cached:stats.shadowReused};
    };
    roof("mask");
    const first=sample(), cached=sample();
    r.updateInstances("roof",{tints:new Float32Array([1,1,1,.6])});
    const faint=sample();
    r.updateInstances("roof",{tints:new Float32Array([1,1,1,1])});
    const solid=sample();
    r.deleteTexture(texture);
    const removed=sample();
    r.remove("roof");
    return {first,cached,faint,solid,removed,open:sample()};
  },process.argv[3] || "/generated/kern_studio.wasm");
  console.log("WebGL cutout shadows", checks);
  const {first,cached,faint,solid,removed,open} = checks;
  for (const pair of [first,cached,solid]) assert(pair.a < 10 && pair.b > 140);
  assert(cached.cached && !faint.cached && !solid.cached && !removed.cached);
  assert(removed.a < 10 && removed.b < 10);
  for (const pair of [faint,open]) assert(pair.a > 140 && pair.b > 140);
} finally {
  await browser.close();
}
