// Kern Studio's compiler, in a Web Worker: a project's Blueprints as C++ classes (the projectClasses command:
// game::blueprint_classes, what the build writes too) compiled by LLVM - clang and wasm-ld as WebAssembly (@yowasp/clang,
// beside the editor in llvm/) - into a module of classes (wasm-ld -shared), which the editor loads into itself
// (KernModule.loadClasses). The headers and the flags are those the editor and its example projects' classes are built
// with (compile_kit.tar.gz: tools/compile_kit.sh). Nothing is kept between two compilations but the compiler itself and
// the kit, as they were fetched: every compilation compiles the whole text.
//
//   postMessage({id, text})  ->  {id, ok: true, bytes, seconds} | {id, ok: false, error}
//
// It lies in the compiler's folder (tools/build_compiler.sh) with llvm/ and compile_kit.tar.gz beside it.

let tools = null;   // {runClang, kit}: fetched with the first compilation

/** The files of an (uncompressed) tar as a tree of {name: subtree | Uint8Array} - what YoWASP's commands take. */
function untar(bytes) {
  const tree = {};
  const text = (at, n) => new TextDecoder().decode(bytes.subarray(at, at + n)).replace(/\0.*$/s, "");
  for (let at = 0; at + 512 <= bytes.length;) {
    const name = text(at, 100), prefix = text(at + 345, 155);
    if (!name) break;
    const size = parseInt(text(at + 124, 12).trim() || "0", 8);
    const type = text(at + 156, 1);
    const path = (prefix ? prefix + "/" : "") + name;
    if (type === "0" || type === "") {
      const parts = path.replace(/^\.\//, "").split("/");
      let dir = tree;
      for (const p of parts.slice(0, -1)) dir = dir[p] ??= {};
      dir[parts.at(-1)] = bytes.slice(at + 512, at + 512 + size);
    }
    at += 512 + Math.ceil(size / 512) * 512;
  }
  return tree;
}

async function load() {
  if (tools) return tools;
  const base = new URL("./", import.meta.url);
  const {runClang} = await import(new URL("llvm/bundle.js", base).href);
  const response = await fetch(new URL("compile_kit.tar.gz", base));
  if (!response.ok) throw new Error(`compile_kit.tar.gz: ${response.status}`);
  const tar = new Uint8Array(await new Response(response.body.pipeThrough(new DecompressionStream("gzip"))).arrayBuffer());
  const kit = untar(tar);
  const flags = new TextDecoder().decode(kit["flags.txt"]).split("\n").filter(Boolean);
  delete kit["flags.txt"];
  tools = {runClang, kit, flags};
  return tools;
}

self.onmessage = async ({data: {id, text}}) => {
  const started = performance.now();
  let log = "";
  const stderr = bytes => { if (bytes) log += new TextDecoder().decode(bytes); };
  try {
    const {runClang, kit, flags} = await load();
    const files = {...kit, "classes.cpp": new TextEncoder().encode(text)};
    // (the kit lies at the root of the compiler's files; libc++ first, as wasi-sdk's clang finds it beside its C library)
    const compiled = await runClang(["clang++", ...flags, "--sysroot=/sysroot", "-nostdinc++", "-isystem", "/sysroot/include/wasm32-wasip1/c++/v1",
                                     "-I/kern/include", "-I/box3d/include", "-c", "classes.cpp", "-o", "classes.o"],
                                    files, {stderr});
    // (as tools/blueprint_module.sh links: memory, table and stack are the editor's; what the classes call stays an import)
    const linked = await runClang(["clang++", "--target=wasm32-wasip1", "-nostdlib", "-shared", "-fPIC", "classes.o", "-o", "classes.wasm",
                                   "-Wl,--allow-undefined", "-Wl,--no-entry", "-Wl,--export=__wasm_call_ctors", "-Wl,--export-dynamic"],
                                  {"classes.o": compiled["classes.o"]}, {stderr});
    const bytes = linked["classes.wasm"];
    self.postMessage({id, ok: true, bytes, seconds: (performance.now() - started) / 1000}, [bytes.buffer]);
  } catch (error) {
    self.postMessage({id, ok: false, error: `${error.message}${log ? "\n" + log.slice(-4000) : ""}`});
  }
};
