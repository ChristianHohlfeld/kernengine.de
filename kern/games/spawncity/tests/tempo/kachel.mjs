// A synthetic OpenMapTiles vector tile (MVT 2.1) as dense as a tile of a real town centre at z14 - for the measurement of
// tests/tempo (how long the city takes from a tile to standing, the project against the source). Written uncompressed
// (the page gunzips before it hands a tile to the game: host.mjs).
//
//   node kern/games/spawncity/tests/tempo/kachel.mjs <out.pbf> [step]      (step: the street grid in tile units, 4096 a
//                                                                            tile; smaller is denser - default 160)
import fs from "node:fs";

function varint(out, v) { v = BigInt(v); while (v >= 0x80n) { out.push(Number(v & 0x7fn) | 0x80); v >>= 7n; } out.push(Number(v)); }
const key = (out, field, wire) => varint(out, (field << 3) | wire);
const bytes = (out, field, data) => { key(out, field, 2); varint(out, data.length); for (const b of data) out.push(b); };
const zz = v => (v << 1) ^ (v >> 31);
const utf8 = s => [...new TextEncoder().encode(s)];
function layer(name, features) {
  const keys = [], values = [], l = [], keyAt = new Map(), valueAt = new Map();
  key(l, 15, 0); varint(l, 2);
  bytes(l, 1, utf8(name));
  for (const f of features) {
    const tags = [];
    for (const [k, v] of Object.entries(f.tags || {})) {
      if (!keyAt.has(k)) { keyAt.set(k, keys.length); keys.push(k); }
      const vk = JSON.stringify(v);
      if (!valueAt.has(vk)) { valueAt.set(vk, values.length); values.push(v); }
      varint(tags, keyAt.get(k)); varint(tags, valueAt.get(vk));
    }
    const g = []; let x = 0, y = 0;
    for (const part of f.parts) {
      varint(g, (1 << 3) | 1); varint(g, zz(part[0][0] - x)); varint(g, zz(part[0][1] - y)); [x, y] = part[0];
      varint(g, ((part.length - 1) << 3) | 2);
      for (const p of part.slice(1)) { varint(g, zz(p[0] - x)); varint(g, zz(p[1] - y)); [x, y] = p; }
      if (f.type === 3) varint(g, (1 << 3) | 7);
    }
    const fb = [];
    if (f.id) { key(fb, 1, 0); varint(fb, f.id); }
    bytes(fb, 2, tags); key(fb, 3, 0); varint(fb, f.type); bytes(fb, 4, g);
    bytes(l, 2, fb);
  }
  for (const k of keys) bytes(l, 3, utf8(k));
  for (const v of values) {
    const e = [];
    if (typeof v === "string") bytes(e, 1, utf8(v));
    else { key(e, 3, 1); const b = Buffer.alloc(8); b.writeDoubleLE(v); for (const x of b) e.push(x); }
    bytes(l, 4, e);
  }
  key(l, 5, 0); varint(l, 4096);
  const t = []; bytes(t, 3, l);
  return t;
}

const out = process.argv[2];
const step = Number(process.argv[3] || 160);
if (!out) { console.error("usage: kachel.mjs <out.pbf> [step]"); process.exit(1); }
const houses = [], roads = [];
let id = 1;
// streets every `step` units, each a polyline of many points (curved slightly), houses along every block's edges - each
// house a ring of 9 points (a footprint with bays), as OSM footprints of an old town are
for (let g = 0; g < 4096; g += step) {
  const cls = g % (step * 5) === 0 ? "primary" : g % (step * 2) === 0 ? "secondary" : "minor";
  const a = [], b = [];
  for (let t = -64; t <= 4160; t += 32) { a.push([g + Math.round(6 * Math.sin(t / 300)), t]); b.push([t, g + Math.round(6 * Math.cos(t / 280))]); }
  roads.push({type: 2, tags: {class: cls, name: "Strasse " + g}, parts: [a]});
  roads.push({type: 2, tags: {class: cls, name: "Weg " + g}, parts: [b]});
}
const w = Math.max(20, Math.floor((step - 40) / 4));
for (let bx = 0; bx < 4096; bx += step)
  for (let by = 0; by < 4096; by += step) {
    if ((bx / step + by / step) % 9 === 4) continue;  // squares
    for (let i = 0; i < 4; i++)
      for (const y0 of [by + 14, by + step - 14 - w]) {
        const x0 = bx + 14 + i * (w + 2), h = 8 + ((x0 * 7 + y0 * 13) % 7) * 2.6;
        const ring = [[x0, y0], [x0 + w, y0], [x0 + w, y0 + w / 2 - 3], [x0 + w + 2, y0 + w / 2 - 3], [x0 + w + 2, y0 + w / 2 + 3],
                      [x0 + w, y0 + w / 2 + 3], [x0 + w, y0 + w], [x0, y0 + w], [x0, y0]];
        houses.push({type: 3, id: id++, tags: {render_height: Math.round(h * 10) / 10, render_min_height: 0, colour: (i % 2) ? "#d8c7a8" : "#b99a7a"},
                     parts: [ring.map(p => p.map(Math.round))]});
      }
  }
const water = [{type: 3, tags: {class: "lake"}, parts: [[[0, 0], [4096, 0], [4096, 120], [0, 120], [0, 0]]]}];
const park = [{type: 3, tags: {class: "park"}, parts: [[[1230, 1230], [1570, 1230], [1570, 1570], [1230, 1570], [1230, 1230]]]}];
const tile = Buffer.from([...layer("building", houses), ...layer("transportation", roads), ...layer("water", water), ...layer("park", park)]);
fs.writeFileSync(out, tile);
console.log(`kachel.mjs: ${houses.length} houses, ${roads.length} roads, ${tile.length} bytes`);
