// Measures how many frames the editor draws while the classes of a changed Blueprint compile,
// and what the processes and threads of Chrome spend the CPU on meanwhile.
import {createRequire} from "node:module";
const {chromium} = await import("playwright").catch(() => createRequire(import.meta.url)("playwright"));
import {execSync} from "node:child_process";
import fs from "node:fs";
import os from "node:os";

const base = process.argv[2] || "http://127.0.0.1:8771";
const browser = await chromium.launch({...(process.env.CHROME ? {executablePath: process.env.CHROME} : {}),
  args: ["--use-gl=angle", "--use-angle=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"]});
const until = async (fn, ms = 20000) => { const end = Date.now() + ms; while (Date.now() < end) { if (await fn()) return true; await new Promise(r => setTimeout(r, 250)); } return false; };
const ctx = await browser.newContext({viewport: {width: 1280, height: 800}});
const sc = await ctx.newPage();
await sc.addInitScript(() => {
  // (the canvas's size, every frame: how often it changes, and to what)
  window.__sizes = [];
  const look = () => { const c = document.querySelector("canvas"); if (c) { const k = `${c.width}x${c.height}`; if (window.__sizes.at(-1)?.k !== k) window.__sizes.push({k, t: Math.round(performance.now())}); } requestAnimationFrame(look); };
  requestAnimationFrame(look);
});
await sc.addInitScript(() => {
  // what each frame asks of WebGL: draws by the framebuffer and the program they draw with, indices, instances, memory
  const fresh = () => ({draws: 0, indices: 0, instanced: 0, buffers: 0, bufferBytes: 0, textures: 0, by: {}});
  window.__gl = fresh(); window.__glFresh = fresh;
  let fb = "screen", prog = 0; const progs = new Map(); let next = 1;
  const add = (k, n) => { window.__gl[k] += n; };
  for (const C of [WebGL2RenderingContext, WebGLRenderingContext]) {
    const P = C.prototype, w = (name, f) => { const o = P[name]; if (o) P[name] = function (...a) { f(a, this); return o.apply(this, a); }; };
    const fbs = new Map(); let nf = 1;
    w("bindFramebuffer", a => { fb = a[1] ? (fbs.get(a[1]) ?? (fbs.set(a[1], "fb" + nf++), fbs.get(a[1]))) : "screen"; });
    w("useProgram", a => { prog = a[0] ? (progs.get(a[0]) ?? (progs.set(a[0], next++), progs.get(a[0]))) : 0; });
    const draw = n => { add("draws", 1); add("indices", n); const k = fb + "/p" + prog; window.__gl.by[k] = (window.__gl.by[k] || 0) + 1; };
    w("drawElements", a => draw(a[1]));
    w("drawElementsInstanced", a => { draw(a[1] * a[4]); add("instanced", a[4]); });
    w("drawArrays", a => draw(a[2]));
    w("drawArraysInstanced", a => { draw(a[2] * a[3]); add("instanced", a[3]); });
    w("bufferData", a => { add("buffers", 1); add("bufferBytes", typeof a[1] === "number" ? a[1] : (a[4] ?? a[1]?.byteLength ?? 0)); });
    w("texImage2D", () => add("textures", 1)); w("texStorage2D", () => add("textures", 1)); w("texSubImage2D", () => add("textures", 1));
  }
});
sc.on("pageerror", e => console.log("pageerror", e.message));
const status = () => sc.evaluate(() => window.KernStudio.status);
// (the compositor's layers: how often each was painted, and what DOM it is - LayerTree)
const cdp = await ctx.newCDPSession(sc);
let layers = [];
cdp.on("LayerTree.layerTreeDidChange", e => { if (e.layers) layers = e.layers; });
await cdp.send("DOM.enable"); await cdp.send("LayerTree.enable");
let paintsBefore = {};
const layerReport = async label => {
  const out = [];
  for (const l of layers) {
    const d = (l.paintCount || 0) - (paintsBefore[l.layerId] || 0);
    if (d <= 0) continue;
    let what = "";
    if (l.backendNodeId) { try { const n = (await cdp.send("DOM.describeNode", {backendNodeId: l.backendNodeId})).node; what = n.localName + (n.attributes ? "[" + n.attributes.filter((_, i) => i % 2 === 0).map((k, i) => k + "=" + String(n.attributes[i * 2 + 1]).slice(0, 30)).filter(x => /^(id|class)=/.test(x)).join(" ") + "]" : ""); } catch {} }
    out.push(`${l.layerId} ${Math.round(l.width)}x${Math.round(l.height)} painted ${d}x ${what}${l.drawsContent ? "" : " (no content)"}`);
  }
  paintsBefore = Object.fromEntries(layers.map(l => [l.layerId, l.paintCount || 0]));
  console.log(`  layers painted in ${label}: ${out.length ? out.slice(0, 12).join(" | ") : "none"} (layers ${layers.length})`);
};
const state = () => sc.evaluate(() => window.KernStudio.state);
const cmd = c => sc.evaluate(c => window.KernStudio.command(c), c);
const t0 = Date.now();
const at = () => ((Date.now() - t0) / 1000).toFixed(1);
await sc.goto(base + "/generated/studio.html?project=/kern/games/spawncity/level/spawncity.kproject");
await sc.waitForFunction(() => window.KernStudio && window.KernStudio.frames() > 2, null, {timeout: 240000});
console.log(at(), "frames run");
const native = async () => (await status()).worldPreview?.logic?.native || 0;
console.log(at(), "world as classes", await until(native, 240000));
console.log(at(), "logicOpen", (await cmd({cmd: "logicOpen", program: "spiel_cpp"})).ok);

// CPU per thread of every chrome process, from /proc: ticks over a window
// (the browser's processes: it and every process below it)
const pids = () => {
  const parent = {};
  for (const d of fs.readdirSync("/proc")) { if (!/^\d+$/.test(d)) continue; try { const st = fs.readFileSync(`/proc/${d}/stat`, "utf8"); parent[d] = st.slice(st.lastIndexOf(")") + 2).split(" ")[1]; } catch {} }
  const root = String(process.pid), out = [root];
  for (let grew = true; grew;) { grew = false; for (const [p, pp] of Object.entries(parent)) if (out.includes(pp) && !out.includes(p)) { out.push(p); grew = true; } }
  return out;
};
const ticks = () => {
  const out = {};
  for (const p of pids()) {
    let tasks = []; try { tasks = fs.readdirSync(`/proc/${p}/task`); } catch { continue; }
    for (const t of tasks) {
      try {
        const st = fs.readFileSync(`/proc/${p}/task/${t}/stat`, "utf8");
        const comm = st.slice(st.indexOf("(") + 1, st.lastIndexOf(")"));
        const f = st.slice(st.lastIndexOf(")") + 2).split(" ");
        const k = `${p} ${comm}`;
        out[k] = (out[k] || 0) + Number(f[11]) + Number(f[12]);
      } catch {}
    }
  }
  return out;
};
const types = () => {
  const m = {};
  for (const p of pids()) { try { const c = fs.readFileSync(`/proc/${p}/cmdline`, "utf8"); m[p] = (c.match(/--type=([a-z-]+)/) || [, "browser"])[1] + ((c.match(/--utility-sub-type=([\w.]+)/) || [, ""])[1] ? ":" + c.match(/--utility-sub-type=([\w.]+)/)[1] : ""); } catch {} }
  return m;
};
const window10 = async label => {
  const a = await sc.evaluate(() => window.KernStudio.frames()); const ta = ticks();
  await sc.waitForTimeout(10000);
  const b = await sc.evaluate(() => window.KernStudio.frames()); const tb = ticks(); const ty = types();
  const gl = await sc.evaluate(() => { const g = window.__gl; window.__gl = window.__glFresh(); return g; });
  const st = await sc.evaluate(() => ({render: window.KernStudio.status.render, cam: window.KernStudio.state?.camera ?? window.KernStudio.status.camera ?? null}));
  const pf = k => ((gl[k] || 0) / Math.max(1, b - a)).toFixed(0);
  await layerReport(label);
  console.log("   canvas sizes:", JSON.stringify(await sc.evaluate(() => { const s = window.__sizes; window.__sizes = s.slice(-1); return s.slice(-12); })));
  console.log(`   per frame: draws ${pf("draws")}, indices ${pf("indices")}, instances ${pf("instanced")}, buffers ${pf("buffers")} (${pf("bufferBytes")} bytes), textures ${pf("textures")}; draws by framebuffer/program ${Object.entries(gl.by).sort((x, y) => y[1] - x[1]).slice(0, 10).map(([k, v]) => k + " " + (v / Math.max(1, b - a)).toFixed(0)).join(", ")}; render ${JSON.stringify(st.render)}; camera ${JSON.stringify(st.cam)?.slice(0, 160)}`);
  const by = Object.entries(tb).map(([k, v]) => [k, v - (ta[k] || 0)]).filter(([, d]) => d > 20).sort((x, y) => y[1] - x[1]).slice(0, 14);
  console.log(at(), label, "frames", b - a, "cores", os.cpus().length, "load", os.loadavg()[0].toFixed(2));
  for (const [k, d] of by) console.log("   ", (d / 100).toFixed(1) + " s", ty[k.split(" ")[0]], k);
  return b - a;
};

const traced = async (label, act) => {
  const path = `/tmp/flott_${label.replace(/\W+/g, "_")}.json`;
  await browser.startTracing(sc, {path, categories: ["toplevel", "gpu", "gpu.angle", "cc", "viz", "blink", "devtools.timeline", "disabled-by-default-gpu.service", "v8.execute", "skia", "shaders"]});
  if (act) await act();
  const frames = await window10(label);
  await browser.stopTracing();
  const ev = JSON.parse(fs.readFileSync(path, "utf8")).traceEvents;
  const names = {};
  for (const e of ev) if (e.ph === "M" && e.name === "thread_name") names[`${e.pid}/${e.tid}`] = e.args.name;
  const sum = {}, cnt = {};
  for (const e of ev) if (e.ph === "X") { const t = names[`${e.pid}/${e.tid}`] || e.tid; if (!/CrGpuMain|CrRendererMain|VizCompositor|Thread</.test(t)) continue; const k = `${t} | ${e.name}`; sum[k] = (sum[k] || 0) + (e.dur || 0); cnt[k] = (cnt[k] || 0) + 1; }
  const want = /(Pipeline|Program|Shader|Compile|Link|SkSL|Spirv|SPIRV)|^(CrGpuMain \| (WebGL|RasterDecoderImpl::DoEndRasterCHROMIUM|GLContextEGL::MakeCurrent|GPUTask|RenderWorker|CommandBufferStub::PerformWork|SharedImage.*|.*Swap.*)|CrRendererMain \| (FireAnimationFrame|GLES2.*|ImplementationBase::WaitForCmd|Paint|Layout|UpdateLayoutTree|Commit|V8.GC.*|MajorGC|MinorGC|FunctionCall)|VizCompositorThread \| (DirectRenderer::DrawFrame|Display::DrawAndSwap))$/;
  console.log(`  trace ${label}:`, Object.entries(sum).filter(([k]) => want.test(k)).sort((a, b) => b[1] - a[1]).slice(0, 30).map(([k, v]) => `${k.split(" | ")[0]}:${k.split(" | ")[1]} ${(v / 1000).toFixed(0)}ms/${cnt[k]}`).join(", "));
  fs.unlinkSync(path);
  return frames;
};
await traced("quick");
// (the compiler at work in a worker of its own, on the editor's real input - the work of a compilation without an edit)
await traced("compiling without edit", () => sc.evaluate(() => {
  const given = window.KernStudio.command({cmd: "projectClassesInput"});
  const w = new Worker(new URL("../generated/compiler/compile_worker.mjs", location.href), {type: "module"});
  window.__soloWorker = w; w.onmessage = e => { window.__soloDone = e.data.ok ? "ok" : String(e.data.error).slice(0, 200); };
  const input = JSON.parse(given.input); input.declared = []; w.postMessage({id: "solo", input: JSON.stringify(input)});
}));
await traced("compiling without edit+10");
console.log(at(), "solo compile:", await sc.evaluate(() => window.__soloDone ?? "still compiling"));
await sc.evaluate(() => window.__soloWorker.terminate());
await window10("after solo");
// (an edit undone at once: the editor's reaction to a change of the project, nothing left to compile)
await traced("edit and undo", async () => { await cmd({cmd: "logicAdd", type: "math.mul", params: {type: "f64"}, x: 0, y: 0}); await cmd({cmd: "undo"}); });
console.log(at(), "classes after undo", JSON.stringify((await status()).classes ?? null));
await traced("meanwhile", async () => { console.log(at(), "add", (await cmd({cmd: "logicAdd", type: "math.mul", params: {type: "f64"}, x: 0, y: 0})).ok); });
await traced("meanwhile+10");
await window10("meanwhile+20");
console.log(at(), "classes", JSON.stringify((await status()).classes ?? null));
console.log(JSON.stringify((await state()).log.filter(e => /class|compil/i.test(e[1])).slice(-4)));
await browser.close();
