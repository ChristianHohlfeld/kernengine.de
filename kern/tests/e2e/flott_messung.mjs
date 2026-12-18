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
sc.on("pageerror", e => console.log("pageerror", e.message));
const status = () => sc.evaluate(() => window.KernStudio.status);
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
  const by = Object.entries(tb).map(([k, v]) => [k, v - (ta[k] || 0)]).filter(([, d]) => d > 20).sort((x, y) => y[1] - x[1]).slice(0, 14);
  console.log(at(), label, "frames", b - a, "cores", os.cpus().length, "load", os.loadavg()[0].toFixed(2));
  for (const [k, d] of by) console.log("   ", (d / 100).toFixed(1) + " s", ty[k.split(" ")[0]], k);
  return b - a;
};
await window10("quick");
if (process.env.WARM) {
  console.log(at(), "warm", await sc.evaluate(() => window.KernStudio.command({cmd: "noop"}) && true));
}
// (a trace of the window after the edit: what the processes draw and run, by event)
const tracePath = process.env.TRACE || "/tmp/flott_trace.json";
await browser.startTracing(sc, {path: tracePath, categories: ["toplevel", "gpu", "cc", "viz", "blink", "devtools.timeline", "disabled-by-default-gpu.service", "disabled-by-default-devtools.timeline", "v8.execute", "benchmark"]});
console.log(at(), "add", (await cmd({cmd: "logicAdd", type: "math.mul", params: {type: "f64"}, x: 0, y: 0})).ok);
await until(async () => (await state()).log.some(e => /^Compiling the classes of .*spiel_cpp/.test(e[1])), 60000);
console.log(at(), "compiling");
await window10("meanwhile");
await browser.stopTracing();
{
  const tr = JSON.parse(fs.readFileSync(tracePath, "utf8"));
  const ev = tr.traceEvents || tr;
  const names = {};
  for (const e of ev) if (e.ph === "M" && e.name === "thread_name") names[`${e.pid}/${e.tid}`] = e.args.name;
  for (const e of ev) if (e.ph === "M" && e.name === "process_name") names[`${e.pid}`] = e.args.name;
  const sum = {}, cnt = {};
  const open = {};
  for (const e of ev) {
    const k = `${names[e.pid] || e.pid} | ${names[`${e.pid}/${e.tid}`] || e.tid} | ${e.name}`;
    if (e.ph === "X") { sum[k] = (sum[k] || 0) + (e.dur || 0); cnt[k] = (cnt[k] || 0) + 1; }
    else if (e.ph === "B") (open[`${e.pid}/${e.tid}`] ??= []).push(e);
    else if (e.ph === "E") { const b = open[`${e.pid}/${e.tid}`]?.pop(); if (b) { const kb = `${names[b.pid] || b.pid} | ${names[`${b.pid}/${b.tid}`] || b.tid} | ${b.name}`; sum[kb] = (sum[kb] || 0) + (e.ts - b.ts); cnt[kb] = (cnt[kb] || 0) + 1; } }
  }
  console.log("trace: events by time (ms, count)");
  for (const [k, v] of Object.entries(sum).sort((a, b) => b[1] - a[1]).slice(0, 45)) console.log("   ", (v / 1000).toFixed(0).padStart(7), String(cnt[k]).padStart(6), k);
  // the frames: when each BeginFrame / draw happened in the window
  const draws = ev.filter(e => /DrawFrame|SubmitCompositorFrame|Graphics.Pipeline|Display::DrawAndSwap|SwapBuffers/.test(e.name) && e.ph !== "M").map(e => `${e.name}@${Math.round(e.ts / 1000)}+${Math.round((e.dur || 0) / 1000)}`);
  console.log("draws", draws.length, draws.slice(0, 40).join(" "));
}
await window10("meanwhile+10");
await window10("meanwhile+20");
console.log(at(), "classes", JSON.stringify((await status()).classes ?? null));
console.log(JSON.stringify((await state()).log.filter(e => /class|compil/i.test(e[1])).slice(-4)));
await browser.close();
