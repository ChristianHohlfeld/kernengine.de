// The precompiled header of Kern Studio's compiler (kern/docs/studio.md, "Klassen"): the headers every Blueprint
// class's text begins with (kPrelude), read once here - by the very compiler the page runs (@yowasp/clang), with the
// kit's headers and flags and the arguments the page compiles with (kern/web/studio/compile_steps.mjs). The page then
// compiles a changed Blueprint without reading the headers again: seconds less for each change.
//
//   node tools/compile_pch.mjs <llvm dir: bundle.js> <compile_kit.tar.gz> <probe classes.cpp> <out: prelude.pch.gz>
//
// It proves what it wrote before it writes it: the probe - the classes of a level, as tools/blueprint_cpp writes them -
// compiled with the header and without must be the same object, byte for byte. If not, there is no header (exit 1).
import {createReadStream, readFileSync, writeFileSync} from "node:fs";
import {resolve} from "node:path";
import {Readable} from "node:stream";
import {pathToFileURL} from "node:url";
import {gzipSync} from "node:zlib";
import {compileArgs, gunzip, kPrelude, pchArgs, untar} from "../kern/web/studio/compile_steps.mjs";

const [llvm, kitPath, probePath, out] = process.argv.slice(2);
if (!llvm || !kitPath || !probePath || !out) {
  console.error("usage: node tools/compile_pch.mjs <llvm dir> <compile_kit.tar.gz> <probe classes.cpp> <out: prelude.pch.gz>");
  process.exit(2);
}
const {runClang} = await import(pathToFileURL(resolve(llvm, "bundle.js")).href);
const kit = untar(await gunzip(Readable.toWeb(createReadStream(kitPath))));
const flags = new TextDecoder().decode(kit["flags.txt"]).split("\n").filter(Boolean);
delete kit["flags.txt"];
delete kit["link.txt"];
let log = "";
const run = async (what, args, files) => {
  const started = performance.now();
  try {
    const made = await runClang(args, files, {stderr: bytes => { if (bytes) log += new TextDecoder().decode(bytes); }});
    return {made, seconds: (performance.now() - started) / 1000};
  } catch (error) {
    console.error(`compile_pch: ${what}: ${error.message}\n${log.slice(-4000)}`);
    process.exit(1);
  }
};
await runClang(null, {}, {fetchProgress: () => {}});
const prelude = new TextEncoder().encode(kPrelude);
const header = await run("the precompiled header", pchArgs(flags), {...kit, "prelude.h": prelude});
const pch = header.made["prelude.pch"];
const probe = new Uint8Array(readFileSync(probePath));
const plain = await run("the probe from the headers", compileArgs(flags, false), {...kit, "classes.cpp": probe});
const quick = await run("the probe with the precompiled header", compileArgs(flags, true), {...kit, "classes.cpp": probe, "prelude.h": prelude, "prelude.pch": pch});
const a = plain.made["classes.o"], b = quick.made["classes.o"];
if (a.length !== b.length || !a.every((x, i) => x === b[i])) {
  console.error(`compile_pch: the probe's object with the precompiled header (${b.length} bytes) is not the one from the headers (${a.length} bytes) - no header written`);
  process.exit(1);
}
const packed = gzipSync(pch, {level: 6});
writeFileSync(out, packed);
console.log(`compile_pch: ${out} (${packed.length} bytes, ${pch.length} unpacked; written in ${header.seconds.toFixed(0)} s). The probe: ${plain.seconds.toFixed(1)} s from the headers, ` +
            `${quick.seconds.toFixed(1)} s with it, the same object (${a.length} bytes)`);
