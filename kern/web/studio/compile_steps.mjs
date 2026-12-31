// The steps of compiling a project's Blueprint classes with LLVM as WebAssembly (@yowasp/clang), said once: for the
// editor's compiler in its Web Worker (compile_worker.mjs) and for the build of the compiler's folder, which reads the
// headers once into a precompiled header with exactly these arguments (tools/compile_pch.mjs, tools/build_compiler.sh).
// The files the commands see: the kit at the root (compile_kit.tar.gz: /kern/include, /box3d/include, /sysroot),
// the text as classes.cpp, and with a precompiled header prelude.h and prelude.pch.

/** What every class's text begins with (tools/blueprint_cpp: the first lines of what it writes): the precompiled header
 *  is these two headers, so the text itself stays as it is - with the header they are already read. */
export const kPrelude = '#include "kern/logic/blueprint.h"\n#include "kern/logic/blueprint_class.h"\n';

// (libc++ first, as wasi-sdk's clang finds it beside its C library)
const kInclude = ["--sysroot=/sysroot", "-nostdinc++", "-isystem", "/sysroot/include/wasm32-wasip1/c++/v1", "-I/kern/include", "-I/box3d/include"];

/** prelude.h -> prelude.pch, with the flags the classes are compiled with (the kit's flags.txt). The templates the
 *  headers use are instantiated here, once (-fpch-instantiate-templates): without it every compilation that takes the
 *  header instantiates them all again at its end, whatever its own text is - measured under node on a file of one
 *  line, 1.7 s with kern/logic/blueprint_class.h precompiled, 0.25 s with its templates instantiated in it. */
export const pchArgs = flags => ["clang++", ...flags, ...kInclude, "-fpch-instantiate-templates", "-x", "c++-header", "prelude.h", "-o", "prelude.pch"];
/** classes.cpp -> classes.o. */
export const compileArgs = (flags, pch) => ["clang++", ...flags, ...kInclude, ...(pch ? ["-include-pch", "prelude.pch"] : []), "-c", "classes.cpp", "-o", "classes.o"];
/** classes.o -> classes.wasm (as tools/blueprint_module.sh links - the kit's link.txt). */
export const linkArgs = link => ["clang++", ...link, "classes.o", "-o", "classes.wasm"];

/** A gzip stream's bytes. */
export async function gunzip(stream) {
  return new Uint8Array(await new Response(stream.pipeThrough(new DecompressionStream("gzip"))).arrayBuffer());
}

/** The files of an (uncompressed) tar as a tree of {name: subtree | Uint8Array} - what YoWASP's commands take. */
export function untar(bytes) {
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

