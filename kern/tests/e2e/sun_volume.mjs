// No direct shading, GI or bloom on the black receiver. Moving the roof
// across the camera ray can change only the medium between eye and wall.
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
    r.setCamera({eye:[0,-6,2.4], target:[0,0,1.05], fov:.96});
    r.setLighting({sunColor:[0,0,0], skyColor:[0,0,0], groundColor:[0,0,0], fogDensity:0, envIntensity:0});
    r.sky.clouds = false;
    const quad = (id, pos, n, material) => r.upsert(id, {
      positions:new Float32Array(pos), normals:new Float32Array([...n,...n,...n,...n]),
      indices:new Uint16Array([0,1,2,0,2,3]), material:{doubleSided:true, ...material},
    });
    r.setCamera({eye:[0,-5,2], target:[0,5,2], near:.1, far:80});
    r.setAmbientOcclusion({enabled:false});
    r.setLighting({sunDirection:[0,0,1],sunColor:[5,4,3],fogDensity:.045,fogColor:[.42,.47,.54],
      atmosphere:{heightFalloff:.04,sunScatter:.8,horizon:.9}});
    r.setShadows({extent:24,resolution:512});
    const black = {color:[0,0,0,1],unlit:true};
    quad("wall", [-20,8,-9, 20,8,-9, 20,8,13, -20,8,13], [0,-1,0], black);
    const roof = x => quad("roof", [x,-7,6, x+12,-7,6, x+12,12,6, x,12,6], [0,0,1], black);
    const read = () => {
      const stats = r.render({pageHidden:true}), gl = r.gl;
      const column = x => {
        const pixels = new Uint8Array(4 * 21);
        gl.readPixels(x,110,1,21,gl.RGBA,gl.UNSIGNED_BYTE,pixels);
        return Array.from({length:21},(_,i)=>pixels[i*4]);
      };
      const left = column(100), right = column(300);
      if (gl.getError() || gl.isContextLost()) throw Error("Invalid WebGL frame");
      return {left:left[10],right:right[10],reused:stats.shadowReused,
        variation:Math.max(...left)-Math.min(...left)};
    };
    roof(-12);
    const a=read(), cached=read();
    roof(0);
    const moved=read();
    r.setShadows(null);
    const open=read();
    r.setLighting({fogDensity:0});
    return {a,cached,moved,open,clear:read()};
  },process.argv[3] || "/generated/kern_studio.wasm");
  console.log("WebGL sun volume", checks);
  const {a,cached,moved,open,clear} = checks;
  assert(a.right > a.left + 25 && a.variation < 6, "shadowed air");
  assert(cached.reused && cached.left === a.left && cached.right === a.right, "static volume");
  assert(!moved.reused && moved.left > moved.right + 25, "stale after moving the roof");
  assert(Math.abs(open.left-open.right) <= 1 && open.left >= moved.left-1, "disabled shadow");
  assert(clear.left === 0 && clear.right === 0, "zero density");
} finally {
  await browser.close();
}
