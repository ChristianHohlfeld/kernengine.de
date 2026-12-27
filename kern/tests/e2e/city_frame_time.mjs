// Run against two built Studio pages. The A/B order reverses every pair.
// Readback synchronises GPU completion. Times include that cost; they are not vsync FPS.
import {createRequire} from "node:module";
import assert from "node:assert/strict";
const {chromium} = await import("playwright").catch(() => createRequire(import.meta.url)("playwright"));
const [before, after, scene = "night"] = process.argv.slice(2);
assert(before && after && ["night","day"].includes(scene),
  "node city_frame_time.mjs <baseline Studio URL> <candidate Studio URL> [night|day]");
const lights = scene === "night" ? 16 : 0;
const level = {
  format:"kern-level", version:1, name:"Avenue", nextId:2+lights,
  camera:{position:[1,-162,9], yaw:89, pitch:3},
  world:{timeOfDay:scene === "night" ? .763 : .48, dayLength:0, sunAzimuth:210, fogDensity:.002, exposure:1, aoRadius:1.6,
    shadowDistance:80, clouds:true, ground:true, groundColor:"#304526"},
  actors:[{id:1, name:"City", components:{city:{seed:1, blocks:6, pitch:80, street:16,
    maxHeight:84, trees:true, traffic:24, nightWindows:true}}}],
};
for (let i=0; i<lights; ++i) {
  const right = i%2 === 1;
  level.actors.push({id:i+2, name:"Light "+(i+1),
    transform:{position:[right ? 7 : -7, (right ? -143 : -147)+23*Math.floor(i/2), 4.4]},
    components:{light:{color:right ? "#ff6b2e" : "#14adff", intensity:9, range:20}}});
}

const browser = await chromium.launch({executablePath:process.env.CHROMIUM,
  args:["--use-gl=angle","--use-angle=swiftshader","--enable-unsafe-swiftshader","--ignore-gpu-blocklist"]});
try {
  const pages = [], errors = [];
  for (const url of [before,after]) {
    const page = await browser.newPage({viewport:{width:984,height:450}});
    page.on("pageerror", e => errors.push(e.message));
    // Keep only one renderer active during each measurement.
    await page.addInitScript(() => {
      const request = window.requestAnimationFrame.bind(window), pending = new Map();
      const cancel = window.cancelAnimationFrame.bind(window);
      let next = -1;
      window.requestAnimationFrame = fn => {
        if (!window.controlled) return request(fn);
        pending.set(next,fn);
        return next--;
      };
      window.cancelAnimationFrame = id => id < 0 ? pending.delete(id) : cancel(id);
      window.ready = () => pending.size > 0;
      window.step = () => {
        const now = performance.now(), work = [...pending.keys()];
        for (const id of work) {
          const fn = pending.get(id);
          if (fn) { pending.delete(id); fn(now); }
        }
      };
    });
    await page.goto(url);
    await page.waitForFunction(() => window.KernStudio?.frames() > 1, null, {timeout:90000});
    await page.evaluate(async level => {
      const s = window.KernStudio;
      if (!s.command({cmd:"open",text:JSON.stringify(level)}).ok) throw Error("City load failed");
      s.command({cmd:"showFlag",flag:"grid",value:false});
      if (!s.state.viewports?.[0]?.gameView) s.command({cmd:"gameView",viewport:0});
      const canvas = document.querySelector("#gl"), gl = canvas.getContext("webgl2"), pixel = new Uint8Array(4);
      await new Promise(resolve => requestAnimationFrame(resolve));
      window.controlled = true;
      window.measure = () => {
        const frame = s.frames(), start = performance.now();
        window.step();
        gl.readPixels(0,0,1,1,gl.RGBA,gl.UNSIGNED_BYTE,pixel);
        const elapsed = performance.now() - start;
        if (s.frames() !== frame+1 || gl.getError() || gl.isContextLost() ||
            canvas.width !== 640 || canvas.height !== 360) throw Error("Invalid 640x360 frame");
        return elapsed;
      };
    },level);
    await page.waitForFunction(() => window.ready(), null, {polling:100});
    for (let i=0; i<13; ++i) await page.evaluate(() => window.measure());
    pages.push(page);
  }
  const times = [[],[]];
  for (let i=0; i<36; ++i)
    for (const j of (i%2 ? [1,0] : [0,1])) times[j].push(await pages[j].evaluate(() => window.measure()));
  assert.deepEqual(errors,[]);
  function summary(values) {
    const sorted = [...values].sort((a,b) => a-b), n = sorted.length;
    return {median:(sorted[n/2-1]+sorted[n/2])/2, p95:sorted[Math.ceil(n*.95)-1]};
  }
  console.log(JSON.stringify({scene,lights,before:summary(times[0]),after:summary(times[1]),milliseconds:times}));
} finally {
  await browser.close();
}
