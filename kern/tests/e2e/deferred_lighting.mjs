// Serve the repository root, then run node deferred_lighting.mjs <base URL> [Wasm URL].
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
    const r = new KernRenderer(document.createElement("canvas"), {width,height,bloom:true}, await loadKern({url}));
    const gl = r.gl;
    r.sky.clouds = false;
    r.setCamera({eye:[0,-9,0],target:[0,0,0],near:.2,far:100,fov:.65});
    r.setAmbientOcclusion({enabled:true,quality:"low"});
    r.setLighting({sunDirection:[.25,-1,.2],sunColor:[.6,.6,.6],fogDensity:0,envIntensity:.2});
    const add = (i, material) => {
      const x = (i-1)*5;
      r.upsert("m"+i,{
        positions:new Float32Array([x-2,0,-2,x+2,0,-2,x+2,0,2,x-2,0,2]),
        normals:new Float32Array([0,-1,0,0,-1,0,0,-1,0,0,-1,0]),
        indices:new Uint16Array([0,1,2,0,2,3]),material,
      });
    };
    // Black backing isolates display conversion from bloom of the bright sky.
    r.upsert("background",{
      positions:new Float32Array([-20,4,-10,20,4,-10,20,4,10,-20,4,10]),
      normals:new Float32Array([0,-1,0,0,-1,0,0,-1,0,0,-1,0]),
      indices:new Uint16Array([0,1,2,0,2,3]),material:{unlit:true,color:[0,0,0,1]},
    });
    add(0,{color:[.6,.75,.9,1],roughness:.7});
    add(1,{color:[.9,.45,.2,1],roughness:.75,metalness:.8});
    add(2,{color:[.02,.08,.23,1],unlit:true,emissive:[.03,.05,.22]});
    const lights = {count:1,posRange:new Float32Array(64),colorIntensity:new Float32Array(64)};
    lights.posRange.set([-5,-1,0,3]);
    lights.colorIntensity.set([1,.01,.01,8]);
    r.setPointLights(lights);
    let lit = 0;
    const draw = gl.drawArrays.bind(gl);
    gl.drawArrays = (...args) => {
      const program = gl.getParameter(gl.CURRENT_PROGRAM);
      if (gl.getUniformLocation(program, "uEmission") !== null) ++lit;
      draw(...args);
    };
    const read = () => {
      lit = 0;
      const stats = r.render();
      const colors = [48,128,208].flatMap(x=>{
        const pixel = new Uint8Array(4);
        gl.readPixels(x,48,1,1,gl.RGBA,gl.UNSIGNED_BYTE,pixel);
        return [...pixel.slice(0,3)];
      });
      if (gl.getError() || gl.isContextLost()) throw Error("Invalid WebGL frame");
      return {colors,lit,bloom:stats.bloom};
    };
    const forward = read();
    let deferred;
    for (let i=0; i<12; ++i) {
      await new Promise(resolve=>setTimeout(resolve,35));
      deferred = read();
      if (deferred.lit) break;
    }
    r.setPointLights({...lights,count:0});
    const off = read();
    // Slow frames must not be mistaken for a hidden tab. The last tier
    // writes to the canvas from lighting, with no separate bloom composite.
    let direct = off;
    for (let i=0; i<24 && direct.bloom === "active"; ++i) {
      await new Promise(resolve=>setTimeout(resolve,220));
      direct = read();
    }
    add(2,{alphaMode:"blend",color:[.4,.4,.4,.8]});
    const transparent = read();
    r.dispose();
    return {forward,deferred,off,direct,transparent};
  }, process.argv[3] || "/generated/kern_studio.wasm");
  console.log("WebGL lighting paths", checks);
  const {forward,deferred,off,direct,transparent} = checks;
  assert(direct.lit === 1 && direct.bloom === "glow-off-slow-device", "direct display path");
  assert(off.colors.every((v,i)=>Math.abs(v-direct.colors[i]) <= 4), "direct display changed the material");
  assert(forward.lit === 0 && deferred.lit === 1 && off.lit === 1 && transparent.lit === 0, "pass selection");
  assert(forward.colors.every((v,i)=>Math.abs(v-deferred.colors[i]) <= 4), "material or light mismatch");
  assert(deferred.colors[0] > off.colors[0]+20 && off.colors[8] > 80, "point light or unlit emitter lost");
} finally {
  await browser.close();
}
