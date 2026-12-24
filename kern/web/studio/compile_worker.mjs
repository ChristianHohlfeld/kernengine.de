// Kern Studio's compiler, in a Web Worker - none of it on the editor's thread: a project's Blueprints as C++ classes,
// written here (classes.wasm: game::blueprint_classes, what the build and the projectClasses command write too, from the
// editor's documents - projectClassesInput) and compiled by LLVM - clang and wasm-ld as WebAssembly (@yowasp/clang, in
// llvm/) - into a module of classes (wasm-ld -shared), which the editor loads into itself (KernModule.loadClasses). The
// headers and the flags are those the editor and its example projects' classes are built with (compile_kit.tar.gz:
// tools/compile_kit.sh). Nothing is kept between two compilations but the tools themselves, as they were fetched.
//
//   postMessage({id, input})  ->  {id, ok: true, bytes, seconds} | {id, ok: false, error}
//   postMessage({warm: true})  ->  nothing: the compiler is fetched and ready before the first Blueprint changes
//   input: the JSON text projectClassesInput gives ({level, project, levelPath, declared})
//
// It lies in the compiler's folder (tools/build_compiler.sh) with compile_steps.mjs, llvm/, compile_kit.tar.gz,
// prelude.pch.gz and classes.wasm beside it.

import {compileArgs, gunzip, kPrelude, linkArgs, untar} from "./compile_steps.mjs";

let tools = null;   // {runClang, kit, flags, link, writer, pch}: fetched with the first compilation

/** What writes the classes' text: classes.wasm, compiled once, instantiated for each text and let go after it - its
 *  memory (the documents read, the graphs) is not kept beside the compiler's. It writes text from text and needs nothing
 *  of its host: WASI's calls and the engine's (kern_env) each answer "not here" (0, or ENOSYS for WASI); exiting is an
 *  error. */
async function writer(url) {
  const module = await WebAssembly.compileStreaming(fetch(url));
  const imports = {};
  for (const imp of WebAssembly.Module.imports(module)) {
    if (imp.kind !== "function") continue;
    const wasi = imp.module === "wasi_snapshot_preview1";
    (imports[imp.module] ??= {})[imp.name] = imp.name === "proc_exit" ? code => { throw new Error(`classes.wasm exited (${code})`); } : () => (wasi ? 52 : 0);
  }
  return async input => {
    const e = (await WebAssembly.instantiate(module, imports)).exports;
    e._initialize?.();
    const bytes = new TextEncoder().encode(input);
    const p = e.kern_classes_alloc(bytes.length);
    new Uint8Array(e.memory.buffer, p, bytes.length).set(bytes);
    const r = e.kern_classes_write(p, bytes.length);
    const text = new TextDecoder().decode(new Uint8Array(e.memory.buffer, r, Number(e.kern_classes_size())));
    if (text[0] !== "O") throw new Error(text.slice(1));
    return text.slice(1);
  };
}

// (once: a compilation asked for while the compiler is still being fetched waits for that fetch - no second one)
let loading = null;
function load() {
  return loading ??= fetched().catch(error => { loading = null; throw error; });
}
async function fetched() {
  const base = new URL("./", import.meta.url);
  const {runClang} = await import(new URL("llvm/bundle.js", base).href);
  // LLVM itself (104 MB), fetched here, before the first run: runClang's own first step (the driver, -###) would fetch it
  // without the caller's options and log each chunk to the console - over a thousand lines; the page says it compiles
  await runClang(null, {}, {fetchProgress: () => {}});
  const response = await fetch(new URL("compile_kit.tar.gz", base));
  if (!response.ok) throw new Error(`compile_kit.tar.gz: ${response.status}`);
  const kit = untar(await gunzip(response.body));
  // (the headers every class's text begins with, read once when the compiler was built - tools/compile_pch.mjs, with
  // this compiler, these headers and these flags: the same object, without reading the headers for every Blueprint.
  // Not there: the headers are read each time, as before)
  let pch = null;
  const precompiled = await fetch(new URL("prelude.pch.gz", base));
  if (precompiled.ok) pch = await gunzip(precompiled.body);
  else console.warn(`[kern] prelude.pch.gz: ${precompiled.status} - the classes are compiled from the headers' text (slower)`);
  const lines = name => new TextDecoder().decode(kit[name]).split("\n").filter(Boolean);
  const flags = lines("flags.txt"), link = lines("link.txt");
  delete kit["flags.txt"];
  delete kit["link.txt"];
  tools = {runClang, kit, flags, link, pch, write: await writer(new URL("classes.wasm", base))};
  return tools;
}

self.onmessage = async ({data: {id, input, warm}}) => {
  if (warm) { load().catch(() => {}); return; }   // (what failed fails again, and is said, when something is compiled)
  const started = performance.now();
  let log = "";
  const stderr = bytes => { if (bytes) log += new TextDecoder().decode(bytes); };
  try {
    const {runClang, kit, flags, link, pch, write} = await load();
    const files = {...kit, "classes.cpp": new TextEncoder().encode(await write(input))};
    if (pch) Object.assign(files, {"prelude.h": new TextEncoder().encode(kPrelude), "prelude.pch": pch});
    const compiled = await runClang(compileArgs(flags, !!pch), files, {stderr});
    const linked = await runClang(linkArgs(link), {"classes.o": compiled["classes.o"]}, {stderr});
    const bytes = linked["classes.wasm"];
    self.postMessage({id, ok: true, bytes, seconds: (performance.now() - started) / 1000}, [bytes.buffer]);
  } catch (error) {
    self.postMessage({id, ok: false, error: `${error.message}${log ? "\n" + log.slice(-4000) : ""}`});
  }
};
