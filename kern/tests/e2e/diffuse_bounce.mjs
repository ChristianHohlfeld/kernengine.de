// Browser test for the shared renderer. No studio, city extension, IBL,
// direct lights or glossy reflections. Panels are below bloom threshold.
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
    const r = new KernRenderer(document.createElement("canvas"), {width, height, grade:false, bloom:true}, await loadKern({url}));
    r.setCamera({eye:[0,-6,2.4], target:[0,0,1.05], fov:.96});
    r.setLighting({sunColor:[0,0,0], skyColor:[0,0,0], groundColor:[0,0,0], fogDensity:0, envIntensity:0});
    r.sky.clouds = false;
    const quad = (id, pos, n, material) => r.upsert(id, {
      positions:new Float32Array(pos), normals:new Float32Array([...n,...n,...n,...n]),
      indices:new Uint16Array([0,1,2,0,2,3]), material:{doubleSided:true, ...material},
    });
    const sample = (quality, swap, fullResolution = false, metalness = 0) => {
      r.setAmbientOcclusion({enabled:quality !== "off",quality,fullResolution,radius:2});
      const red = [.78,0,0], blue = [0,0,.78];
      quad("left", [-6,0,0, 0,0,0, 0,0,4, -6,0,4], [0,-1,0], {emissive:swap ? blue : red});
      quad("right", [0,0,0, 6,0,0, 6,0,4, 0,0,4], [0,-1,0], {emissive:swap ? red : blue});
      quad("floor", [-12,-5,0, 12,-5,0, 12,3,0, -12,3,0], [0,0,1],
        {color:[.88,.88,.88,1],roughness:1,metalness});
      const stats = r.render({pageHidden:true}), gl = r.gl;
      const pixels = new Uint8Array(width * height * 4);
      gl.readPixels(0,0,width,height,gl.RGBA,gl.UNSIGNED_BYTE,pixels);
      if (gl.getError() || gl.isContextLost() || stats.bloom !== "active" || stats.drawCalls !== 3)
        throw Error("Invalid WebGL frame");
      const mean = (x,y) => {
        const c = [0,0,0];
        for (let j=y-2;j<=y+2;++j) for (let i=x-6;i<=x+6;++i)
          for (let k=0;k<3;++k) c[k]+=pixels[(j*width+i)*4+k];
        return c.map(v=>Math.round(v/65));
      };
      return [mean(145,78),mean(255,78),mean(145,17)];
    };
    return {
      off:sample("off",false), medium:sample("medium",false),
      full:sample("high",true,true), metal:sample("medium",true,false,1),
      low:sample("low",true), restored:sample("medium",true),
    };
  }, process.argv[3] || "/generated/kern_studio.wasm");
  console.log("WebGL diffuse transport", checks);
  const dark = rgb => Math.max(...rgb) < 12;
  for (const key of ["off","low","metal"]) assert(checks[key].every(dark), key);
  for (const key of ["medium","full","restored"]) {
    const [left,right,far] = checks[key], red = key === "medium" ? left : right, blue = red === left ? right : left;
    assert(red[0] > Math.max(red[1],red[2]) + 25 && blue[2] > Math.max(blue[0],blue[1]) + 25, key);
    assert(dark(far), "light beyond the gather radius");
  }
} finally {
  await browser.close();
}
