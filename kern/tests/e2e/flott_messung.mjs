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
// (the compiler alone, in a worker of its own beside the editor: LLVM fetched and compiled, then a text that is no project)
await sc.evaluate(() => { const w = new Worker(new URL("../generated/compiler/compile_worker.mjs", location.href), {type: "module"}); w.onmessage = e => { window.__clangLoaded = performance.now(); }; w.postMessage({id: "x", input: "{}"}); window.__clangStarted = performance.now(); });
await window10("clang loading alone");
console.log(at(), "clang loaded after", await sc.evaluate(() => window.__clangLoaded ? Math.round(window.__clangLoaded - window.__clangStarted) + " ms" : "not yet"));
await window10("clang loading alone+10");
console.log(at(), "add", (await cmd({cmd: "logicAdd", type: "math.mul", params: {type: "f64"}, x: 0, y: 0})).ok);
await until(async () => (await state()).log.some(e => /^Compiling the classes of .*spiel_cpp/.test(e[1])), 60000);
console.log(at(), "compiling");
await window10("meanwhile");
await window10("meanwhile+10");
await window10("meanwhile+20");
console.log(at(), "classes", JSON.stringify((await status()).classes ?? null));
console.log(JSON.stringify((await state()).log.filter(e => /class|compil/i.test(e[1])).slice(-4)));
await browser.close();
