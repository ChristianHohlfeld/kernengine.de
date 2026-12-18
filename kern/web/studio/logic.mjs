// ---------------------------------------------------------------------------
// Kern Logic editor: the Blueprint editor of Kern Studio.
//
// The graph lives in the engine (C++): every change is a Studio command (logicAdd,
// logicConnect, logicMove...) and one undo step. This module only draws what the
// engine describes (state.logic) and turns gestures into commands.
//
// It follows Unreal Engine's Blueprint editor:
//   * layout      toolbar (Compile, Save, Find), My Blueprint (graphs, variables,
//                 functions, events), the graph with tabs, Details, Compiler
//                 Results / Find.
//   * graph       grey grid, nodes with coloured title bars by kind, compact
//                 operator and variable nodes, spline wires coloured by type,
//                 reroute knots, comment boxes, live execution while playing.
//   * hands       right-click (or a wire dropped in empty space) opens the
//                 context-sensitive action menu; Alt+click breaks wires, Ctrl+drag
//                 moves them, double-click a wire adds a knot, C comments the
//                 selection, Q straightens, B / S / D / N / O / G + click place
//                 Branch / Sequence / Delay / Do N / Do Once / Gate, F7 compiles.
//   * touch       one finger pans and drags, two fingers zoom, a long press is the
//                 right click, tapping a pin offers the nodes that fit it; panels
//                 become sheets on a phone.

import {wheelPixels} from "../kern.mjs";

// (the number types of C++ - kern/logic/numbers.h: a whole number green-blue, a floating one green; the name is the
// type's own, and a pin of a number says it beside its circle - "f32", "u8". The editor's defaults: "Float" is f32,
// "Int" is i64 - first in every menu of types, the other widths below them. A wire between two types gets the node
// that converts it, in the open: the engine puts it there (logic_edit.cpp connect) and says what it can lose.)
const LG_TYPE_COLORS = {exec: "#ffffff", bool: "#d93b3b", vector: "#f6c12b", vector2: "#e0a81f", text: "#f06bc8", actor: "#2aa7f5"};
const LG_TYPE_NAMES = {exec: "Exec", bool: "bool", vector: "Vector", vector2: "Vector2", text: "Text", actor: "Actor"};
const LG_NUMBER_TYPES = ["i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f32", "f64"];
for (const t of LG_NUMBER_TYPES) { LG_TYPE_COLORS[t] = t[0] === "f" ? "#9be36b" : "#1fe0b0"; LG_TYPE_NAMES[t] = t; }
// A list of values of one type ("float_list"): the colour of its items, a pin of its own shape.
// (An Int64 is its 64 bits: in the document the text of their u64 - more than a number of JSON
// holds -, so here a text too: "18446744073709551615", "0x1f".)
const LG_VALUE_TYPES = ["bool", ...LG_NUMBER_TYPES, "vector", "vector2", "text", "actor"];
const lgIsNumber = t => LG_NUMBER_TYPES.includes(t);
/** The family of a number type, for its colour and its chip: "f" floating, "i" whole, "b" bool. */
const lgFamily = t => t === "bool" ? "b" : t[0] === "f" ? "f" : "i";
/** How a menu names a type: the two defaults by what they are for, every other number by its C++ name. */
const lgTypeLabel = t => t === "f32" ? "Float (f32)" : t === "i64" ? "Int (i64)" : t === "f32_list" ? "Float List (f32)" : t === "i64_list" ? "Int List (i64)" : lgTypeName(t);
/** The menus' order: the defaults, then the other widths. */
const LG_DEFAULT_NUMBERS = ["f32", "i64"], LG_OTHER_NUMBERS = ["f64", "i32", "u32", "u64", "i16", "u16", "i8", "u8"];
/** The chip of a number's type beside its pin ("f32", a list "f32[]"); "" for other types. */
const lgTypeChip = t => {
  const item = lgIsList(t) ? lgItemType(t) : t;
  if (!lgIsNumber(item) && item !== "bool") return "";
  return `<span class="lg-pt ${lgFamily(item)}">${item}${lgIsList(t) ? "[]" : ""}</span>`;
};
/** A number as its type writes it: an f32 the shortest decimal that is that f32 again (Math.fround), an f64 the
 *  shortest that is that double; a whole number of 64 bits beyond 2^53 comes as its digits - a text, never a double. */
const lgNumText = (v, type) => {
  if (typeof v === "string") return v;
  if (typeof v !== "number") return String(v ?? "");
  if (type === "f32" && Number.isFinite(v))
    for (let p = 1; p <= 9; ++p) { const t = String(+v.toPrecision(p)); if (Math.fround(+t) === v) return t; }
  return String(v);
};
/** What is sent for a value typed in: a number as the text typed (the engine reads it in the pin's type, exactly,
 *  and says why where it is none - logic_edit.cpp read_literal); a text as it is. */
/** A field whose value was refused: marked, the reason on it (until a value is taken). */
const lgMark = (f, r) => { if (!f) return; const bad = r?.ok === false; f.classList.toggle("lg-bad", bad); if (bad) f.title = r.error || "refused"; };
const lgLiteral = (type, text) => lgIsNumber(type) ? String(text).trim() : type === "text" ? text : (+text || 0);
for (const t of LG_VALUE_TYPES) { LG_TYPE_COLORS[t + "_list"] = LG_TYPE_COLORS[t]; LG_TYPE_NAMES[t + "_list"] = LG_TYPE_NAMES[t] + " List"; }
const LG_DATA_TYPES = [...LG_VALUE_TYPES, ...LG_VALUE_TYPES.map(t => t + "_list")];
const lgIsList = t => typeof t === "string" && t.endsWith("_list");
const lgItemType = t => t.slice(0, -5);
// An enum of the Blueprint is a type by its name - "Mode", a list of its values "Mode_list" (no
// enum's name ends in _list). The engine sends {type: "enum" | "enum_list", of: "Mode"}; here a
// type is that one name, as a node's Type setting holds it. A value of an enum is its place among
// the enum's values.
const LG_ENUM_COLOR = "#a58bff";
// A struct of the Blueprint is a type by its name too - "Weapon", a list of them "Weapon_list".
// The engine sends {type: "struct" | "struct_list", of: "Weapon"}. A value of a struct is an
// object of its fields by their names: {Name: "Knife", Damage: 25}.
const LG_STRUCT_COLOR = "#3f6fd6";
let lgStructNames = new Set();  // the structs of the Blueprint that is shown (lgNormalize)
const lgBuiltin = t => t in LG_TYPE_NAMES;
const lgIsStruct = t => lgStructNames.has(lgIsList(t) ? lgItemType(t) : t);
const lgColor = t => LG_TYPE_COLORS[t] || (lgIsObject(lgIsList(t) ? lgItemType(t) : t) ? LG_OBJECT_COLOR : lgIsCallback(t) ? LG_CALLBACK_COLOR : lgIsKeyed(t) ? LG_MAP_COLOR : lgIsStruct(t) ? LG_STRUCT_COLOR : t ? LG_ENUM_COLOR : "#aaa");
const lgTypeName = t => LG_TYPE_NAMES[t] || (lgIsObject(t) ? (lgObjectOf(t) ? lgObjectOf(t) + " Object" : "Object") : lgIsList(t) && lgIsObject(lgItemType(t)) ? lgObjectOf(lgItemType(t)) + " Object List" : lgIsKeyed(t) ? lgKeyedName(t) : lgIsList(t) ? lgItemType(t) + " List" : String(t ?? ""));
const lgTyped = x => {
  if (x && (x.type === "map" || x.type === "set")) { x.type = x.type + "<" + (x.of || "i64") + ">"; return; }  // (a map, a set: "map<i64>f32>", as the engine names it)
  if (x && x.type === "callback") { x.type = "callback<" + (x.of || "()") + ">"; return; }  // (a Callback: "callback<float(float,float)>" - only its own signature fits it)
  if (x && (x.type === "object" || x.type === "object_list")) { x.type = "object<" + (x.of || "") + ">" + (x.type === "object_list" ? "_list" : ""); return; }  // (an object of the engine: "object<App>" - kern/docs/engine_object.md)
  if (x?.of && ["enum", "enum_list", "struct", "struct_list"].includes(x.type)) x.type = x.type.endsWith("_list") ? x.of + "_list" : x.of;
};
// A map of values under keys, a set of keys - in the order the keys came: a type by the engine's
// name for it, "map<int>float>", "map<enum:Kind>struct_list:Cell>", "set<text>". Its keys and
// values are named here as every other type is ("Kind", "Cell_list") - lgKeyed takes one apart,
// lgKeyedType puts one together.
const LG_MAP_COLOR = "#c77d2a";
const LG_KEY_TYPES = ["i64", ...LG_OTHER_NUMBERS.filter(t => t[0] !== "f"), "text", "bool"];  // (and the Blueprint's enums)
const lgIsKeyed = t => typeof t === "string" && /^(map|set)<.*>$/.test(t);
/** A Callback: a function of a library the engine calls - "callback<float(float,float)>" (Make Callback). */
const LG_CALLBACK_COLOR = "#8f6bd8";
const lgIsCallback = t => typeof t === "string" && /^callback<.*>$/.test(t);
/** An object of the engine of a class: "object<App>" (Object<kern::App>) - it goes where an object of that class goes, nowhere else. */
const LG_OBJECT_COLOR = "#4fc3c9";
const lgIsObject = t => typeof t === "string" && /^object<.*>$/.test(t);
const lgObjectOf = t => t.slice(7, -1);
const lgFromNamed = s => { const [kind, of] = String(s).split(":"); return of === undefined ? kind : kind.endsWith("_list") ? of + "_list" : of; };
const lgKeyed = t => {
  const inner = t.slice(4, -1), at = inner.indexOf(">");
  return {kind: t.slice(0, 3), key: lgFromNamed(at < 0 ? inner : inner.slice(0, at)), value: at < 0 ? null : lgFromNamed(inner.slice(at + 1))};
};
const lgToNamed = (t, enums) => {
  if (lgBuiltin(t)) return t;
  const list = lgIsList(t), name = list ? lgItemType(t) : t;
  const kind = lgStructNames.has(name) ? "struct" : (enums || []).some(e => e.name === name) ? "enum" : null;
  return kind ? kind + (list ? "_list" : "") + ":" + name : t;
};
const lgKeyedType = (kind, key, value, enums) => kind + "<" + lgToNamed(key, enums) + (kind === "map" ? ">" + lgToNamed(value || "f32", enums) : "") + ">";
const lgKeyedName = t => { const k = lgKeyed(t); return k.kind === "map" ? "Map of " + lgTypeName(k.key) + " to " + lgTypeName(k.value) : "Set of " + lgTypeName(k.key); };
const lgEnumOf = (enums, type) => lgBuiltin(type) ? null : (enums || []).find(e => e.name === (lgIsList(type) ? lgItemType(type) : type)) || null;
const lgStructOf = (structs, type) => lgBuiltin(type) ? null : (structs || []).find(s => s.name === (lgIsList(type) ? lgItemType(type) : type)) || null;
/** Every pin, variable, function pin and struct field of the editor's data with its type as one name. */
function lgNormalize(data) {
  for (const n of data.nodes || []) { (n.inputs || []).forEach(lgTyped); (n.outputs || []).forEach(lgTyped); }
  (data.variables || []).forEach(lgTyped);
  for (const f of data.functions || []) { (f.inputs || []).forEach(lgTyped); (f.outputs || []).forEach(lgTyped); }
  for (const s of data.structs || []) (s.fields || []).forEach(lgTyped);
  lgStructNames = new Set((data.structs || []).map(s => s.name));
}
const LG_KIND_COLORS = {event: "#8f1d1d", action: "#1f4e8c", pure: "#3c7a3c", flow: "#5c5c5c"};
const LG_GRID = 16;
const LG_SNAP = 16;
const LG_ZOOMS = [0.1, 0.125, 0.15, 0.175, 0.2, 0.25, 0.3, 0.375, 0.5, 0.625, 0.75, 0.875, 1, 1.25, 1.5, 1.75, 2];
const LG_ZOOM_ONE = LG_ZOOMS.indexOf(1);
const LG_QUICK = {b: "flow.branch", s: "flow.sequence", d: "flow.delay", n: "flow.do_n", o: "flow.do_once", g: "flow.gate", l: "flow.for"};
const LG_COMMENT_COLORS = [0, 0x2f4f7f, 0x2f6f4f, 0x7f6a2f, 0x7f2f2f, 0x5f3f7f];
const lgEsc = s => String(s ?? "").replace(/[&<>"']/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"}[c]));
const lgHex = n => "#" + (n >>> 0).toString(16).padStart(6, "0");
const lgNum = v => (typeof v === "number" ? (Math.abs(v) >= 1e4 || Number.isInteger(v) ? String(v) : String(+v.toFixed(4))) : String(v ?? ""));
const lgSnap = v => Math.round(v / LG_SNAP) * LG_SNAP;
/** A value as text. `data`: the editor's data - its enums and structs say what a value of theirs is. */
const lgValueText = (v, type, data) => {
  if (lgIsKeyed(type)) {  // a map: {key: value, ...}; a set: {key, ...} - in the order of the entries
    const k = lgKeyed(type), entries = Array.isArray(v) ? v : [];
    const key = x => k.key === "text" ? JSON.stringify(x ?? "") : lgValueText(x, k.key, data);
    return "{" + entries.map(e => k.kind === "map" ? key(e?.[0]) + ": " + (k.value === "text" ? JSON.stringify(e?.[1] ?? "") : lgValueText(e?.[1], k.value, data)) : key(e)).join(", ") + "}";
  }
  const e = lgEnumOf(data?.enums, type), s = lgStructOf(data?.structs, type);
  if (e) return lgIsList(type) ? "[" + (Array.isArray(v) ? v : []).map(x => e.values[x] ?? "?").join(", ") + "]" : e.values[v] ?? "?";  // (an enum's value by its name)
  if (s) {
    // a struct: its fields by their names
    const one = x => "{" + s.fields.map(f => f.name + ": " + (f.type === "text" ? JSON.stringify(x?.[f.name] ?? "") : lgValueText(x?.[f.name], f.type, data))).join(", ") + "}";
    return lgIsList(type) ? "[" + (Array.isArray(v) ? v : []).map(one).join(", ") + "]" : one(v);
  }
  return lgIsList(type) ? "[" + (Array.isArray(v) ? v : []).map(x => lgIsVec(lgItemType(type)) ? "(" + lgValueText(x, lgItemType(type)) + ")" : lgValueText(x, lgItemType(type))).join(", ") + "]"
    : Array.isArray(v) ? v.map(x => lgNumText(x, "f32")).join(", ") : typeof v === "boolean" ? (v ? "true" : "false") : lgIsNumber(type) ? lgNumText(v, type) : lgNum(v);
};
/** A struct's value in short, as a node shows it: its first fields, the rest in the tooltip. */
const lgStructSummary = (v, type, data) => {
  const s = lgStructOf(data?.structs, type);
  if (!s) return "";
  const parts = s.fields.slice(0, 2).map(f => lgStructOf(data?.structs, f.type) || lgIsList(f.type) ? f.name : lgValueText(v?.[f.name], f.type, data));
  return "{" + parts.join(", ") + (s.fields.length > 2 ? ", …" : "") + "}";
};
// (a vector: a Vector - X, Y, Z - or a Vector2 - X, Y; f32 each)
const lgIsVec = t => t === "vector" || t === "vector2";
const lgVecZero = t => t === "vector2" ? [0, 0] : [0, 0, 0];
const lgItemZero = item => item === "bool" ? false : lgIsVec(item) ? lgVecZero(item) : item === "text" ? "" : lgIsKeyed(item) ? [] : lgStructNames.has(item) ? {} : 0;
// (a vector typed in: its X, Y (, Z) as typed - the engine reads each as an f32 and says which one is none)
const lgVector = (text, t = "vector") => { const n = String(text).split(/[,\s]+/).filter(Boolean); return lgVecZero(t).map((_, i) => n[i] ?? "0"); };

/** The editor of a list's items (the default of a variable or a function input, a list typed
 *  into a node): one row per item with the field of its type, × takes it out, + adds one. */
function lgListEditor(type, value, data) {
  const item = lgItemType(type), items = Array.isArray(value) ? value : [];
  if (item === "actor") return `<span class="lg-dim">${items.length ? items.length + " actors" : "empty (filled while playing)"}</span>`;
  const of = lgEnumOf(data?.enums, type);
  const field = (v, i) => of ? `<select data-li="${i}">${of.values.map((name, k) => `<option value="${k}"${k === v ? " selected" : ""}>${lgEsc(name)}</option>`).join("")}</select>`
    : item === "bool" ? `<input type="checkbox" data-li="${i}"${v ? " checked" : ""}>`
    : `<input data-li="${i}" value="${lgEsc(lgIsVec(item) ? (Array.isArray(v) ? v : lgVecZero(item)).map(lgNum).join(", ") : item === "text" ? (v ?? "") : lgNumText(v, item))}" spellcheck="false"${item === "text" ? "" : ` inputmode="decimal" title="${lgEsc(lgTypeLabel(item))}"`}>`;
  return `<div class="lg-list" data-list="${lgEsc(type)}">${items.map((v, i) => `<div class="lg-li"><em>${i}</em>${field(v, i)}<button data-lx="${i}" title="Remove this item">×</button></div>`).join("")}
    <button class="lg-ladd" data-ladd title="Add an item at the end">+ Item</button></div>`;
}
/** The items a list editor shows now. */
function lgListValue(box) {
  const item = lgItemType(box.dataset.list);
  return [...box.querySelectorAll("[data-li]")].map(f => item === "bool" ? f.checked : lgIsVec(item) ? lgVector(f.value, item) : lgLiteral(item, f.value));
}
/** Every change of a list editor gives `send` the whole list. */
function lgListBind(box, send) {
  if (!box) return;
  const item = lgItemType(box.dataset.list);
  for (const f of box.querySelectorAll("[data-li]")) f.onchange = () => send(lgListValue(box));
  for (const x of box.querySelectorAll("[data-lx]")) x.onclick = () => send(lgListValue(box).filter((_, i) => i !== +x.dataset.lx));
  const add = box.querySelector("[data-ladd]");
  if (add) add.onclick = () => send([...lgListValue(box), lgItemZero(item)]);
}

/** The editor of a value by its parts: a struct field by field - a struct inside it too -, a list
 *  item by item. Every field carries the path to its part (data-vp: the fields' names and the
 *  items' places from the value down); lgValueBind gives the whole value with that part changed. */
function lgValueEditor(type, value, data, path = []) {
  const at = p => lgEsc(JSON.stringify(p));
  if (lgIsKeyed(type)) {
    // A map: a row for each entry, its key and its value; a set: a row for each key - in the order
    // of the entries. A key is changed where it stands; one said twice is the first (the engine
    // keeps that one).
    const k = lgKeyed(type), entries = Array.isArray(value) ? value : [], map = k.kind === "map";
    const rows = entries.map((e, i) => `<div class="lg-li lg-lis"><em>${i}</em>${lgValueEditor(k.key, map ? e?.[0] : e, data, map ? [...path, i, 0] : [...path, i])}${map ? `<span class="lg-dim">→</span>${lgValueEditor(k.value, e?.[1], data, [...path, i, 1])}` : ""}<button data-vx="${at([...path, i])}" title="Remove this entry">×</button></div>`).join("");
    return `<div class="lg-list">${rows}<button class="lg-ladd" data-vkadd="${at(path)}" data-vt="${lgEsc(type)}" title="Add an entry at the end">+ ${map ? "Entry" : "Key"}</button></div>`;
  }
  const st = lgStructOf(data?.structs, type), en = lgEnumOf(data?.enums, type);
  if (lgIsList(type)) {
    const item = lgItemType(type), items = Array.isArray(value) ? value : [];
    if (item === "actor") return `<span class="lg-dim">${items.length ? items.length + " actors" : "empty (filled while playing)"}</span>`;
    if (st && !path.length) {
      // A list of structs is a table: a row for each item, a column for each field. A field that
      // is a struct or a list itself has no cell: it stands under its row.
      const cell = f => !lgStructOf(data?.structs, f.type) && !lgIsList(f.type);
      const cols = st.fields.filter(cell), deep = st.fields.filter(f => !cell(f));
      return `<div class="lg-tablebox"><table class="lg-table"><thead><tr><th></th>${cols.map(f => `<th title="${lgEsc(lgTypeName(f.type))}"><i class="lg-pill" style="--c:${lgColor(f.type)}"></i>${lgEsc(f.name)}</th>`).join("")}<th></th></tr></thead>
        <tbody>${items.map((v, i) => `<tr data-row="${i}"><td class="n">${i}</td>${cols.map(f => `<td>${lgValueEditor(f.type, v?.[f.name], data, [i, f.name])}</td>`).join("")}<td><button data-vx="${at([i])}" title="Remove this row">×</button></td></tr>` +
          (deep.length ? `<tr class="deep"><td></td><td colspan="${cols.length + 1}">${deep.map(f => `<div class="lg-sf wide"><label title="${lgEsc(lgTypeName(f.type))}"><i class="lg-pill" style="--c:${lgColor(f.type)}"></i>${lgEsc(f.name)}</label>${lgValueEditor(f.type, v?.[f.name], data, [i, f.name])}</div>`).join("")}</td></tr>` : "")).join("")}</tbody></table>
        <button class="lg-ladd" data-vadd="${at(path)}" data-vt="${lgEsc(item)}" title="Add a row at the end">+ Row</button></div>`;
    }
    return `<div class="lg-list">${items.map((v, i) => `<div class="lg-li${st ? " lg-lis" : ""}"><em>${i}</em>${lgValueEditor(item, v, data, [...path, i])}<button data-vx="${at([...path, i])}" title="Remove this item">×</button></div>`).join("")}
      <button class="lg-ladd" data-vadd="${at(path)}" data-vt="${lgEsc(item)}" title="Add an item at the end">+ Item</button></div>`;
  }
  if (st) return `<div class="lg-struct">${st.fields.map(f => `<div class="lg-sf${lgStructOf(data?.structs, f.type) || lgIsList(f.type) ? " wide" : ""}"><label title="${lgEsc(lgTypeName(f.type))}"><i class="lg-pill" style="--c:${lgColor(f.type)}"></i>${lgEsc(f.name)}</label>${lgValueEditor(f.type, value?.[f.name], data, [...path, f.name])}</div>`).join("")}</div>`;
  if (en) return `<select data-vp="${at(path)}" data-vt="enum">${en.values.map((name, k) => `<option value="${k}"${k === value ? " selected" : ""}>${lgEsc(name)}</option>`).join("")}</select>`;
  if (type === "bool") return `<input type="checkbox" data-vp="${at(path)}" data-vt="bool"${value ? " checked" : ""}>`;
  if (type === "actor") return `<span class="lg-dim">none (set it while playing)</span>`;
  return `<input data-vp="${at(path)}" data-vt="${lgEsc(type)}" value="${lgEsc(lgIsVec(type) ? (Array.isArray(value) ? value : lgVecZero(type)).map(lgNum).join(", ") : type === "text" ? (value ?? "") : lgNumText(value, type))}" spellcheck="false"${type === "text" ? "" : ` inputmode="decimal" title="${lgEsc(lgTypeLabel(type))}"`}>`;
}
/** A key a map or a set does not have yet (its entries: `entries`), of the keys' type. */
function lgFreshKey(type, entries, data) {
  const k = lgKeyed(type), keys = entries.map(e => k.kind === "map" ? e?.[0] : e);
  const en = lgEnumOf(data?.enums, k.key);
  if (en) { const free = en.values.findIndex((_, i) => !keys.includes(i)); return free < 0 ? null : free; }
  if (k.key === "bool") return !keys.includes(false) ? false : !keys.includes(true) ? true : null;
  for (let n = keys.length; ; ++n) {
    const key = k.key === "text" ? "key" + n : n;
    if (!keys.some(x => String(x) === String(key))) return key;
  }
}
/** Every change in a value editor gives `send` the whole value (`value`: what the editor shows). */
function lgValueBind(box, current, send) {
  if (!box) return;
  // the value with the part at `path` being `part` (the value as it is now: the editor stays as
  // it is while one types in it, and an earlier entry must not be undone by a later one)
  const put = (path, part) => {
    if (!path.length) return part;
    const whole = JSON.parse(JSON.stringify(current() ?? (typeof path[0] === "number" ? [] : {})));
    let o = whole;
    for (const k of path.slice(0, -1)) o = o[k] ??= {};
    o[path[path.length - 1]] = part;
    return whole;
  };
  const part = path => path.reduce((o, k) => o?.[k], current());
  for (const f of box.querySelectorAll("[data-vp]")) {
    const t = f.dataset.vt;
    f.onchange = () => send(put(JSON.parse(f.dataset.vp), t === "bool" ? f.checked : t === "enum" ? +f.value : lgIsVec(t) ? lgVector(f.value, t) : lgLiteral(t, f.value)));
  }
  for (const add of box.querySelectorAll("[data-vkadd]")) {
    // (a new entry of a map or a set: a key it does not have, a map's value at its zero)
    const path = JSON.parse(add.dataset.vkadd), type = add.dataset.vt, k = lgKeyed(type);
    add.onclick = () => {
      const entries = part(path) || [];
      const key = lgFreshKey(type, entries, box.lgData);
      if (key === null) return;
      send(put(path, [...entries, k.kind === "map" ? [key, lgItemZero(k.value)] : key]));
    };
  }
  for (const x of box.querySelectorAll("[data-vx]")) {
    const path = JSON.parse(x.dataset.vx), list = path.slice(0, -1);
    x.onclick = () => send(put(list, (part(list) || []).filter((_, i) => i !== path[path.length - 1])));
  }
  for (const add of box.querySelectorAll("[data-vadd]")) {
    const path = JSON.parse(add.dataset.vadd);
    add.onclick = () => send(put(path, [...(part(path) || []), lgItemZero(add.dataset.vt)]));
  }
}

function lgPinIcon(type, linked) {
  const c = lgColor(type);
  if (type === "exec")
    return `<svg class="lg-pin exec" viewBox="0 0 14 14"><path d="M2 1.8h5.2l5 5.2-5 5.2H2z" fill="${linked ? c : "none"}" stroke="${c}" stroke-width="1.5" stroke-linejoin="round"/></svg>`;
  if (lgIsKeyed(type)) {
    // a map, a set: a key beside a box
    return `<svg class="lg-pin list" viewBox="0 0 14 14"><circle cx="4" cy="7" r="2.6" fill="${linked ? c : "none"}" stroke="${c}" stroke-width="1.3"/><path d="M6.6 7h3.2M8.6 7v2" stroke="${c}" stroke-width="1.3"/><rect x="9.6" y="3.4" width="3.4" height="7.2" rx=".8" fill="${linked ? c : "none"}" stroke="${c}" stroke-width="1.1"/></svg>`;
  }
  if (lgIsList(type)) {
    // a list: a grid of its items
    let cells = "";
    for (let y = 0; y < 3; y++) for (let x = 0; x < 3; x++) cells += `<rect x="${1.2 + x * 3.6}" y="${2.2 + y * 3.6}" width="2.6" height="2.6" rx=".5" fill="${linked || (x === 1 && y === 1) ? c : "none"}" stroke="${c}" stroke-width=".9"/>`;
    return `<svg class="lg-pin list" viewBox="0 0 14 14">${cells}</svg>`;
  }
  return `<svg class="lg-pin" viewBox="0 0 14 14"><circle cx="6" cy="7" r="4.2" fill="${linked ? c : "none"}" stroke="${c}" stroke-width="1.7"/><path d="M11 4.6l2.4 2.4L11 9.4z" fill="${c}"/></svg>`;
}

const LG_ICONS = {
  event: '<path d="M8 1.5l6.5 6.5L8 14.5 1.5 8z" fill="currentColor"/>',
  action: '<path d="M3 2h8l3 3v9H3z" fill="none" stroke="currentColor" stroke-width="1.5"/><path d="M5 7h6M5 10h6" stroke="currentColor" stroke-width="1.3"/>',
  pure: '<path d="M11 2.5c-2.4-.6-3.6.4-4 2.6L5.4 13.5M4.5 6.5h5" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round"/>',
  flow: '<path d="M2 8h5l3-4h4M7 8l3 4h4" fill="none" stroke="currentColor" stroke-width="1.6"/>',
  latent: '<circle cx="8" cy="8" r="6" fill="none" stroke="currentColor" stroke-width="1.5"/><path d="M8 4.5V8l2.5 1.8" fill="none" stroke="currentColor" stroke-width="1.5"/>',
  graph: '<rect x="1.5" y="2.5" width="5" height="4" rx="1" fill="none" stroke="currentColor" stroke-width="1.4"/><rect x="9.5" y="9.5" width="5" height="4" rx="1" fill="none" stroke="currentColor" stroke-width="1.4"/><path d="M6.5 4.5h3a1.5 1.5 0 011.5 1.5v3.5" fill="none" stroke="currentColor" stroke-width="1.4"/>',
  machine: '<circle cx="4" cy="4.5" r="2.5" fill="none" stroke="currentColor" stroke-width="1.4"/><circle cx="12" cy="11.5" r="2.5" fill="none" stroke="currentColor" stroke-width="1.4"/><path d="M6 6l4 4" stroke="currentColor" stroke-width="1.4"/>',
  ok: '<circle cx="8" cy="8" r="7" fill="#3fa34d"/><path d="M4.5 8.2l2.3 2.3 4.7-4.8" fill="none" stroke="#fff" stroke-width="1.8"/>',
  warn: '<path d="M8 1.5l7 12.5H1z" fill="#e0a526"/><path d="M8 6v4M8 11.6v.8" stroke="#1b1b1b" stroke-width="1.7"/>',
  error: '<circle cx="8" cy="8" r="7" fill="#d23b3b"/><path d="M5.3 5.3l5.4 5.4M10.7 5.3l-5.4 5.4" stroke="#fff" stroke-width="1.8"/>',
  back: '<path d="M10 3L5 8l5 5" fill="none" stroke="currentColor" stroke-width="1.8"/>',
  save: '<path d="M2.5 2.5h9l2 2v9h-11z" fill="none" stroke="currentColor" stroke-width="1.4"/><path d="M5 2.5v4h5v-4M5 13.5v-4h6v4" fill="none" stroke="currentColor" stroke-width="1.3"/>',
  find: '<circle cx="7" cy="7" r="4.5" fill="none" stroke="currentColor" stroke-width="1.6"/><path d="M10.5 10.5L14 14" stroke="currentColor" stroke-width="1.8"/>',
  plus: '<path d="M8 3v10M3 8h10" stroke="currentColor" stroke-width="1.8"/>',
  menu: '<path d="M2.5 4h11M2.5 8h11M2.5 12h11" stroke="currentColor" stroke-width="1.6"/>',
  info: '<circle cx="8" cy="8" r="6.5" fill="none" stroke="currentColor" stroke-width="1.5"/><path d="M8 7v4.5M8 4.4v.9" stroke="currentColor" stroke-width="1.7"/>',
  box: '<rect x="2" y="2" width="12" height="12" rx="1.5" fill="none" stroke="currentColor" stroke-width="1.4" stroke-dasharray="2.5 2"/>',
  code: '<path d="M5.5 4L2 8l3.5 4M10.5 4L14 8l-3.5 4" fill="none" stroke="currentColor" stroke-width="1.6"/>',
  tpl: '<rect x="2" y="2" width="5" height="5" fill="none" stroke="currentColor" stroke-width="1.4"/><rect x="9" y="2" width="5" height="5" fill="none" stroke="currentColor" stroke-width="1.4"/><rect x="2" y="9" width="12" height="5" fill="none" stroke="currentColor" stroke-width="1.4"/>',
  help: '<circle cx="8" cy="8" r="6.5" fill="none" stroke="currentColor" stroke-width="1.5"/><path d="M6 6.2a2 2 0 113 1.7c-.7.4-1 .8-1 1.6M8 11.6v.8" fill="none" stroke="currentColor" stroke-width="1.5"/>',
  chevron: '<path d="M4 6l4 4 4-4" fill="none" stroke="currentColor" stroke-width="1.6"/>',
  close: '<path d="M4 4l8 8M12 4l-8 8" stroke="currentColor" stroke-width="1.7"/>',
  frame: '<path d="M2 5V2h3M11 2h3v3M14 11v3h-3M5 14H2v-3" fill="none" stroke="currentColor" stroke-width="1.6"/>',
};
const lgIco = (name, cls = "") => `<svg class="lg-i ${cls}" viewBox="0 0 16 16" aria-hidden="true">${LG_ICONS[name] || ""}</svg>`;

export class LogicEditor {
  /** host: element to fill; studio: {engine, state(), flushUi(), openMenu(entries, x, y), toast(text), uiAction(a)} */
  constructor(host, studio) {
    this.host = host;
    this.studio = studio;
    this.engine = studio.engine;
    this.data = null;
    this.key = "";
    this.views = new Map();          // owner:view -> {x, y, zoom, fitted}
    this.selection = new Set();      // node / comment / state ids
    this.selLink = null;             // selected wire [from, out, to, in]
    this.selVar = null;              // variable shown in Details
    this.selFn = null;               // function shown in Details
    this.selEnum = null;             // enum shown in Details
    this.selStruct = null;           // struct shown in Details
    this.selTransition = null;
    this.drag = null;
    this.palette = null;
    this.ranAt = new Map();          // node id -> time it last ran
    this.pins = new Map();           // "node:dir:pin" -> {dx, dy} offset from the node's corner
    this.nodePos = new Map();        // node id -> {x, y, w, h} (graph px)
    this.collapsed = new Set();      // My Blueprint sections
    this.keysDown = new Set();       // quick place keys held
    this.touches = new Map();
    this.panel = "";                 // phone: "my" | "details" | ""
    this.results = "compiler";       // bottom tab
    this.resultsOpen = false;
    this.findQuery = "";
    this.build();
  }

  get view() {
    const k = `${this.data?.owner ?? 0}:${this.data?.view ?? "graph"}:${this.data?.sheet ?? ""}`;
    if (!this.views.has(k)) this.views.set(k, {x: 120, y: 120, zoom: 1, fitted: false});
    return this.views.get(k);
  }
  get machine() { return this.data?.view?.startsWith("m:") ? this.data.machines?.find(m => "m:" + m.id === this.data.view) : null; }
  get phone() { return this.host.clientWidth < 760; }

  cmd(c) {
    const r = this.engine.command(c);
    this.studio.flushUi();
    if (r && r.ok === false && r.error) this.studio.toast(r.error);
    return r;
  }

  // ===========================================================================
  // skeleton
  build() {
    this.host.innerHTML = `
      <div class="lg-bar">
        <button class="lg-tb lg-back" title="Back to the level viewport (Esc)">${lgIco("back")}<span>Viewport</span></button>
        <button class="lg-tb lg-panelbtn lg-mybtn" title="My Blueprint">${lgIco("menu")}</button>
        <span class="lg-sep"></span>
        <button class="lg-tb lg-compile" title="Compile (F7): checks the graph; Play runs it as compiled machine code">${lgIco("ok", "lg-cstate")}<span>Compile</span></button>
        <button class="lg-tb lg-save" title="Save the level (Ctrl+S)">${lgIco("save")}<span>Save</span></button>
        <button class="lg-tb lg-findbtn" title="Find in Blueprint (Ctrl+F)">${lgIco("find")}<span>Find</span></button>
        <span class="lg-sep"></span>
        <label class="lg-ownerbox" title="Whose Blueprint: the level's or an actor's">${lgIco("graph")}<select class="lg-owner"></select></label>
        <div class="lg-spacer"></div>
        <button class="lg-tb lg-templates" title="Ready-made graphs">${lgIco("tpl")}<span>Templates</span>${lgIco("chevron", "lg-dd")}</button>
        <button class="lg-tb lg-cpp" title="The Blueprint as C++: the same thing in its second notation - read it, change it, apply it">${lgIco("code")}<span>C++</span></button>
        <button class="lg-tb lg-boxbtn" title="Box select (touch)">${lgIco("box")}</button>
        <button class="lg-tb lg-help" title="Shortcuts and how it works">${lgIco("help")}</button>
        <button class="lg-tb lg-panelbtn lg-detbtn" title="Details">${lgIco("info")}</button>
      </div>
      <div class="lg-main">
        <aside class="lg-my">
          <div class="lg-ph"><span>My Blueprint</span><button class="lg-x" data-close-panel>${lgIco("close")}</button></div>
          <div class="lg-search">${lgIco("find")}<input class="lg-myq" placeholder="Search" spellcheck="false"></div>
          <div class="lg-mylist"></div>
        </aside>
        <section class="lg-center">
          <div class="lg-tabs"></div>
          <div class="lg-canvas" tabindex="0">
            <div class="lg-water"></div>
            <div class="lg-world"><div class="lg-cboxes"></div><svg class="lg-wires"></svg><div class="lg-nodes"></div></div>
            <svg class="lg-temp"></svg>
            <div class="lg-marquee" hidden></div>
            <div class="lg-crumb"></div>
            <div class="lg-zoom"></div>
            <div class="lg-empty" hidden></div>
            <div class="lg-debug" hidden><span class="lg-dbg-t"></span><button class="lg-resume">Resume</button><button class="lg-step" title="Advance one simulation step">Step</button><button class="lg-clearbp" title="Remove all breakpoints">Clear Breakpoints</button></div>
            <button class="lg-fab" title="Add a node">${lgIco("plus")}</button>
            <button class="lg-fit" title="Frame everything (Home)">${lgIco("frame")}</button>
          </div>
          <div class="lg-results">
            <div class="lg-rtabs">
              <button data-r="compiler">Compiler Results <b class="lg-rcount"></b></button>
              <button data-r="find">Find Results</button>
              <div class="lg-spacer"></div>
              <button class="lg-rtoggle" title="Show / hide">${lgIco("chevron")}</button>
            </div>
            <div class="lg-rbody">
              <div class="lg-rfind"><div class="lg-search">${lgIco("find")}<input class="lg-findq" placeholder="Find nodes, pins, variables, comments" spellcheck="false"></div></div>
              <div class="lg-rlist"></div>
            </div>
          </div>
          <div class="lg-cppview" hidden>
            <div class="lg-cpphead">
              <b>C++</b><span class="lg-cppname"></span><span class="lg-cppstate"></span><span class="lg-cppnative"></span>
              <div class="lg-spacer"></div>
              <button class="lg-tb lg-cppapply" title="The Blueprint becomes what this text says (Ctrl+Enter). One undo step.">Apply</button>
              <button class="lg-tb lg-cppreset" title="Drop the changes: the text of the Blueprint as it is">Reset</button>
              <button class="lg-tb lg-cppdl" title="Download the source a game build compiles for this Blueprint">Download</button>
              <button class="lg-tb lg-cppclose" title="Back to the graph (Esc)">Graph</button>
            </div>
            <textarea class="lg-cpptext" spellcheck="false" autocapitalize="off" autocomplete="off" autocorrect="off" wrap="off"></textarea>
            <button class="lg-cpperr" hidden></button>
          </div>
        </section>
        <aside class="lg-details">
          <div class="lg-ph"><span>Details</span><button class="lg-x" data-close-panel>${lgIco("close")}</button></div>
          <div class="lg-dbody"></div>
        </aside>
      </div>
      <div class="lg-scrim"></div>`;
    const $ = s => this.host.querySelector(s);
    this.el = {
      owner: $(".lg-owner"), tabs: $(".lg-tabs"), my: $(".lg-my"), mylist: $(".lg-mylist"), myq: $(".lg-myq"), details: $(".lg-details"), dbody: $(".lg-dbody"),
      canvas: $(".lg-canvas"), world: $(".lg-world"), cboxes: $(".lg-cboxes"), wires: $(".lg-wires"), nodes: $(".lg-nodes"), temp: $(".lg-temp"),
      marquee: $(".lg-marquee"), crumb: $(".lg-crumb"), water: $(".lg-water"), zoom: $(".lg-zoom"), empty: $(".lg-empty"), compile: $(".lg-compile"),
      results: $(".lg-results"), rlist: $(".lg-rlist"), rcount: $(".lg-rcount"), findq: $(".lg-findq"), boxbtn: $(".lg-boxbtn"),
    };
    $(".lg-back").onclick = () => this.cmd({cmd: "logicClose"});
    this.el.owner.onchange = () => this.cmd({cmd: "logicOpen", owner: +this.el.owner.value});
    this.el.compile.onclick = () => this.compile();
    $(".lg-save").onclick = () => this.studio.uiAction?.({action: "save"});
    $(".lg-findbtn").onclick = () => this.openFind();
    $(".lg-templates").onclick = e => this.templatesMenu(e.currentTarget);
    $(".lg-cpp").onclick = () => (this.cppOpen ? this.closeCpp(true) : this.openCpp());
    this.el.cpp = $(".lg-cppview");
    this.el.cppText = $(".lg-cpptext");
    this.el.cppErr = $(".lg-cpperr");
    $(".lg-cppapply").onclick = () => this.applyCpp();
    $(".lg-cppreset").onclick = () => this.loadCpp();
    $(".lg-cppdl").onclick = () => this.exportCpp();
    $(".lg-cppclose").onclick = () => this.closeCpp(true);
    this.el.cppErr.onclick = () => this.cppJump();
    this.el.cppText.oninput = () => this.cppState();
    this.el.cppText.onkeydown = e => {
      e.stopPropagation();  // (the graph's shortcuts are not for the text)
      if (e.key === "Tab") {
        e.preventDefault();
        this.el.cppText.setRangeText("  ", this.el.cppText.selectionStart, this.el.cppText.selectionEnd, "end");
        this.cppState();
      } else if (e.key === "Enter" && (e.ctrlKey || e.metaKey)) {
        e.preventDefault();
        this.applyCpp();
      } else if (e.key === "Escape") {
        e.preventDefault();
        this.closeCpp(false);
      }
    };
    $(".lg-help").onclick = () => this.showHelp();
    $(".lg-mybtn").onclick = () => this.togglePanel("my");
    $(".lg-detbtn").onclick = () => this.togglePanel("details");
    $(".lg-scrim").onclick = () => this.togglePanel("");
    for (const b of this.host.querySelectorAll("[data-close-panel]")) b.onclick = () => this.togglePanel("");
    this.el.boxbtn.onclick = () => { this.boxMode = !this.boxMode; this.el.boxbtn.classList.toggle("on", this.boxMode); };
    $(".lg-fab").onclick = () => { const r = this.el.canvas.getBoundingClientRect(); this.openPalette(r.left + r.width / 2, r.top + r.height / 2, null, true); };
    $(".lg-fit").onclick = () => this.frame(false);
    $(".lg-resume").onclick = () => this.cmd({cmd: "pause", value: false});
    $(".lg-step").onclick = () => this.cmd({cmd: "stepFrame"});
    $(".lg-clearbp").onclick = () => this.cmd({cmd: "logicBreakpoint", node: 0, on: false, clearAll: true});
    this.el.myq.oninput = () => { this.myKey = ""; this.renderMy(this.data); };
    for (const b of this.host.querySelectorAll(".lg-rtabs [data-r]")) b.onclick = () => { this.results = b.dataset.r; this.resultsOpen = true; this.renderResults(); if (this.results === "find") this.el.findq.focus(); };
    $(".lg-rtoggle").onclick = () => { this.resultsOpen = !this.resultsOpen; this.renderResults(); };
    this.el.findq.oninput = () => { this.findQuery = this.el.findq.value; this.renderResults(); };
    this.el.findq.onkeydown = e => { e.stopPropagation(); if (e.key === "Escape") this.el.canvas.focus(); };
    this.el.myq.onkeydown = e => e.stopPropagation();
    this.initCanvas();
  }

  togglePanel(which) {
    this.panel = this.panel === which ? "" : which;
    this.host.classList.toggle("show-my", this.panel === "my");
    this.host.classList.toggle("show-details", this.panel === "details");
  }

  showHelp() {
    this.studio.toast("Right-click (long press): add a node · drag a pin: wire it, drop it in empty space for the nodes that fit · Alt+click: break wires · Ctrl+drag a pin: move its wires · " +
      "double-click a wire: reroute knot · C: comment · Q: straighten · Shift+W/A/S/D: align · B/S/D/N/O/G + click: Branch, Sequence, Delay, Do N, Do Once, Gate · " +
      "Ctrl+C/X/V/D: copy, cut, paste, duplicate · Del: delete · F: frame selection · Home: frame all · Ctrl+F: find · F7: compile · Ctrl+Z: undo. " +
      "Graphs compile to machine code when you press Play and run on the host; what they change reaches every player.", [], 20000);
  }

  templatesMenu(btn) {
    const r = btn.getBoundingClientRect();
    const t = (label, template) => ({label, run: () => this.cmd({cmd: "logicTemplate", template})});
    this.studio.openMenu([
      {header: "Add to this graph"},
      t("Door that opens on Interact", "door"),
      t("Score zone (overlap +10)", "score_zone"),
      t("Spawner (a cube every 3 s)", "spawner"),
      t("Traffic light (state machine)", "traffic_light"),
      t("Robot: walk and turn away with its ToF", "robot_avoid"),
    ], r.left, r.bottom + 2);
  }

  // ---- the Blueprint as C++ (kern/docs/blueprint_cpp.md) ------------------------
  // The graph and this text are one thing in two notations: the engine writes the text from the
  // graph (logicCpp) and reads a changed text back as the graph (logicCppApply).
  openCpp() {
    this.cppOpen = true;
    this.el.cpp.hidden = false;
    this.host.classList.add("show-cpp");
    this.loadCpp();
    this.el.cppText.focus();
  }

  /// The text of the Blueprint as it is now (drops what was typed).
  loadCpp() {
    const r = this.engine.command({cmd: "logicCpp"});
    this.cppBase = r?.ok ? r.text : "";
    this.el.cppText.value = this.cppBase;
    this.el.cppText.readOnly = !r?.ok;
    this.el.cpp.querySelector(".lg-cppname").textContent = r?.name ? " · " + r.name : "";
    // Does a C++ compiler run this text as it stands, or is a node not yet a function there?
    const native = this.el.cpp.querySelector(".lg-cppnative");
    native.textContent = !r?.ok ? "" : r.native ? "runs as compiled C++" : "runs in the interpreter for now";
    native.title = !r?.ok ? "" : r.native ? "A game build compiles this text as it stands: every node is a function, nothing is looked up at run time." : (r.nativeWhy || "");
    native.classList.toggle("ready", !!(r?.ok && r.native));
    this.cppProblem(r?.ok ? "" : (r?.error || "This Blueprint cannot be written as C++ yet.") + " Fix it in the graph (Compiler Results).");
    this.cppState();
  }

  cppDirty() { return this.cppOpen && this.el.cppText.value !== this.cppBase; }

  cppState() {
    const dirty = this.cppDirty();
    const st = this.el.cpp.querySelector(".lg-cppstate");
    st.textContent = dirty ? "changed - Apply makes it the Blueprint" : "the Blueprint as it is";
    st.classList.toggle("dirty", dirty);
    this.el.cpp.querySelector(".lg-cppapply").disabled = !dirty;
    this.el.cpp.querySelector(".lg-cppreset").disabled = !dirty;
  }

  cppProblem(text) {
    this.el.cppErr.hidden = !text;
    this.el.cppErr.textContent = text || "";
  }

  /// Puts the cursor where the error is ("line 12, column 5: ...").
  cppJump() {
    const m = /^line (\d+), column (\d+)/.exec(this.el.cppErr.textContent || "");
    if (!m) return;
    const lines = this.el.cppText.value.split("\n");
    const line = Math.min(+m[1], lines.length);
    let at = 0;
    for (let i = 0; i < line - 1; i++) at += lines[i].length + 1;
    at += Math.max(0, Math.min(+m[2] - 1, lines[line - 1].length));
    this.el.cppText.focus();
    this.el.cppText.setSelectionRange(at, Math.min(at + 1, this.el.cppText.value.length));
    const lh = parseFloat(getComputedStyle(this.el.cppText).lineHeight) || 18;
    this.el.cppText.scrollTop = Math.max(0, (line - 4) * lh);
  }

  applyCpp() {
    if (!this.cppDirty()) return;
    const r = this.engine.command({cmd: "logicCppApply", text: this.el.cppText.value});
    this.studio.flushUi();
    if (!r?.ok) {
      this.cppProblem(r?.error || "The text could not be read.");
      this.cppJump();
      return;
    }
    this.loadCpp();  // (as the engine writes it: the one canonical form)
    this.studio.toast("Applied: the Blueprint is what the C++ says.");
  }

  /// Back to the graph. With changes not applied, Esc asks once; the Graph button drops them.
  closeCpp(force) {
    if (!force && this.cppDirty() && !this.cppAsked) {
      this.cppAsked = true;
      this.studio.toast("The C++ has changes that are not applied. Ctrl+Enter applies them; Esc again drops them.");
      return;
    }
    this.cppAsked = false;
    this.cppOpen = false;
    this.el.cpp.hidden = true;
    this.host.classList.remove("show-cpp");
    this.el.canvas.focus();
  }

  exportCpp() {
    const r = this.cmd({cmd: "logicExportCpp"});
    if (!r?.text) return;  // (a Blueprint that does not compile has no C++: cmd has said why)
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([r.text], {type: "text/x-c++src"}));
    a.download = r.file || "logic.cpp";
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 2000);
    this.studio.toast("C++ source downloaded: add it to your game's build (kern/build.sh ... " + (r.file || "logic.cpp") + ") and the Blueprint runs as this compiled class.");
  }

  compile() {
    const r = this.engine.command({cmd: "logicCompile"});
    const issues = r?.issues || [];
    const errors = issues.filter(i => i.error).length;
    this.results = "compiler";
    this.resultsOpen = issues.length > 0;
    this.renderResults();
    this.el.compile.classList.add("pulse");
    setTimeout(() => this.el.compile.classList.remove("pulse"), 500);
    this.studio.toast(errors ? `Compile: ${errors} error${errors > 1 ? "s" : ""} - see Compiler Results` : issues.length ? `Compiled with ${issues.length} warning${issues.length > 1 ? "s" : ""}` : "Compiled: ready to play");
  }

  openFind() {
    this.results = "find";
    this.resultsOpen = true;
    this.renderResults();
    this.el.findq.focus();
    this.el.findq.select();
  }

  // ===========================================================================
  // render
  render(data) {
    this.data = data;
    if (!data) return;
    lgNormalize(data);
    this.host.classList.toggle("machine-view", data.view !== "graph");
    const owners = data.owners || [];
    const ownerKey = JSON.stringify(owners) + data.owner;
    if (ownerKey !== this.ownerKey) {
      this.ownerKey = ownerKey;
      const current = owners.some(o => o.id === data.owner) ? "" : `<option value="${data.owner}">${lgEsc(data.ownerName)} (new)</option>`;
      this.el.owner.innerHTML = current + owners.map(o => `<option value="${o.id}"${o.id === data.owner ? " selected" : ""}>${lgEsc(o.name)}</option>`).join("");
    }
    if (data.view !== "graph" && !this.machine) data.view = "graph";
    this.renderTabs(data);
    this.renderMy(data);
    const key = JSON.stringify([data.owner, data.view, data.sheet, data.nodes, data.links, data.machines, data.comments, data.issues]);
    if (key !== this.key) {
      this.key = key;
      // Drop selections that no longer exist.
      const ids = new Set([...(data.nodes || []).map(n => n.id), ...(data.comments || []).map(c => c.id), ...(this.machine?.states || []).map(s => s.id)]);
      for (const id of [...this.selection]) if (!ids.has(id)) this.selection.delete(id);
      if (this.selLink && !(data.links || []).some(l => l.join() === this.selLink.join())) this.selLink = null;
      if (data.view === "graph") this.renderGraph(data);
      else this.renderMachine(data, this.machine);
      // (a sheet was opened for a node - openSheet, focusNode: now that it is drawn, show the node)
      if (this.focusAfter) {
        const id = this.focusAfter;
        if (this.el.nodes.querySelector(`.lg-node[data-id="${id}"]`)) this.focusNode(id);
        this.focusAfter = 0;
      }
    }
    // The C++ view shows this Blueprint: it follows (undo, a renamed variable, another Blueprint)
    // unless its text is being changed.
    if (this.cppOpen && !this.cppDirty()) {
      const r = this.engine.command({cmd: "logicCpp"});
      if ((r?.ok ? r.text : "") !== this.cppBase) this.loadCpp();
    }
    this.applyView();
    this.renderStatus(data);
    this.renderResults();
    this.renderDetails();
    this.renderDebug(data);
    // Focus work queued by an edit runs once the engine's answer is drawn (a render would replace it).
    const after = this.afterRender;
    this.afterRender = null;
    after?.();
  }

  renderTabs(data) {
    const machines = data.machines || [];
    // (a Blueprint with sheets: beside the events' sheet, the functions whose graphs were opened - each stays a tab,
    // as in any Blueprint editor, until its x closes it; the one shown is active)
    const key = `${data.owner}:${data.program ? "p" : "l"}`;
    const opened = (this.openedSheets ??= new Map()).get(key) || [];
    if (data.sheets && data.sheet && !opened.includes(data.sheet)) opened.push(data.sheet);
    const names = new Set((data.sheets || []).map(f => f.name));
    const kept = opened.filter(n => names.has(n));   // (a function renamed or removed: its tab goes)
    this.openedSheets.set(key, kept);
    const tabs = [{id: "graph", label: "Event Graph", icon: "graph"}, ...kept.map(n => ({id: "f:" + n, label: n, icon: "pure", close: true})),
      ...machines.map(m => ({id: "m:" + m.id, label: m.name, icon: "machine"}))];
    const active = data.view === "graph" && data.sheets && data.sheet ? "f:" + data.sheet : data.view;
    const k = JSON.stringify([tabs, active]);
    if (k === this.tabKey) return;
    this.tabKey = k;
    this.el.tabs.innerHTML = tabs.map(t => `<button class="lg-tab${t.id === active ? " active" : ""}" data-view="${lgEsc(t.id)}">${lgIco(t.icon)}<span>${lgEsc(t.label)}</span>${t.close ? `<i class="lg-tabx" data-close title="Close the tab">×</i>` : ""}</button>`).join("") +
      `<button class="lg-tab add" title="Add a state machine">${lgIco("plus")}</button>`;
    for (const b of this.el.tabs.querySelectorAll("[data-view]")) {
      b.onclick = e => {
        if (e.target.closest("[data-close]")) return this.closeSheetTab(key, b.dataset.view.slice(2));
        this.openView(b.dataset.view);
      };
      if (b.dataset.view.startsWith("m:")) {
        const id = +b.dataset.view.slice(2);
        b.ondblclick = () => this.renameMachine(id);
        b.oncontextmenu = e => { e.preventDefault(); this.machineMenu(id, e.clientX, e.clientY); };
      }
    }
    this.el.tabs.querySelector(".add").onclick = () => this.addMachine();
  }

  /** Closes a function's tab; when it is the one shown, the events' sheet shows. */
  closeSheetTab(key, name) {
    this.openedSheets.set(key, (this.openedSheets.get(key) || []).filter(n => n !== name));
    this.tabKey = "";
    if (this.data?.sheet === name) this.openSheet("");
    else this.renderTabs(this.data);
  }

  openView(view) {
    if (view.startsWith("f:")) return view.slice(2) === this.data?.sheet && this.data?.view === "graph" ? undefined : this.focusFunction(view.slice(2));
    if (view === "graph" && this.data?.sheets && this.data.view === "graph") return this.openSheet("");
    if (view === "graph" && this.data?.sheets) this.cmd({cmd: "logicSheet", function: ""});
    this.selection.clear();
    this.selLink = null;
    this.selTransition = null;
    this.cmd({cmd: "logicView", view});
  }

  addMachine() {
    const r = this.cmd({cmd: "logicMachine", op: "add"});
    if (r?.id) this.openView("m:" + r.id);
  }

  machineMenu(id, x, y) {
    this.studio.openMenu([{label: "Open", run: () => this.openView("m:" + id)}, {label: "Rename...", run: () => this.renameMachine(id)},
      {label: "Delete State Machine", run: () => this.cmd({cmd: "logicMachine", op: "remove", machine: id})}], x, y);
  }

  renderStatus(data) {
    const issues = data.issues || [];
    const errors = issues.filter(i => i.error).length, warns = issues.length - errors;
    const state = errors ? "error" : warns ? "warn" : "ok";
    const icon = this.el.compile.querySelector(".lg-cstate");
    if (icon.dataset.s !== state) { icon.dataset.s = state; icon.innerHTML = LG_ICONS[state]; }
    this.el.compile.title = errors ? `${errors} error${errors > 1 ? "s" : ""}: Play refuses graphs with errors (F7 lists them)` : warns ? `${warns} warning${warns > 1 ? "s" : ""}` : "Up to date: the graph is checked and ready";
    this.el.rcount.textContent = issues.length ? issues.length : "";
    this.el.rcount.className = "lg-rcount " + state;
    if (this.trace?.tier) {
      this.el.compile.querySelector("span").textContent = this.trace.disabled ? "Stopped" : this.trace.tier === "compiled (WebAssembly)" ? "Running · native" : "Running";
    } else this.el.compile.querySelector("span").textContent = "Compile";
  }

  // ---- My Blueprint ---------------------------------------------------------
  renderMy(data) {
    const live = this.trace?.variables || {};
    const q = this.el.myq.value.trim().toLowerCase();
    const k = JSON.stringify([data.owner, data.view, data.variables, data.functions, data.otherFunctions, data.otherTypes, data.enums, data.structs, data.library, data.uses, data.libraries, data.events, data.machines?.map(m => [m.id, m.name]), live, q, [...this.collapsed], this.selVar, this.selFn, this.selEnum, this.selStruct]);
    if (k === this.myKey) return;
    this.myKey = k;
    const match = s => !q || s.toLowerCase().includes(q);
    const section = (id, title, add, body) => `<div class="lg-sec${this.collapsed.has(id) ? " closed" : ""}" data-sec="${id}">
        <div class="lg-sec-h"><button class="lg-sec-t">${lgIco("chevron", "lg-car")}${title}</button>${add ? `<button class="lg-add" data-add="${id}" title="${add}">${lgIco("plus")}</button>` : ""}</div>
        <div class="lg-sec-b">${body}</div></div>`;
    const graphs = [`<div class="lg-item${data.view === "graph" ? " on" : ""}" data-graph="graph">${lgIco("graph")}<span>Event Graph</span></div>`,
      ...(data.machines || []).filter(m => match(m.name)).map(m => `<div class="lg-item${data.view === "m:" + m.id ? " on" : ""}" data-graph="m:${m.id}">${lgIco("machine")}<span>${lgEsc(m.name)}</span></div>`)].join("");
    const vars = (data.variables || []).filter(v => match(v.name)).map(v => `
        <div class="lg-item lg-var${this.selVar === v.name ? " on" : ""}" draggable="true" data-var="${lgEsc(v.name)}" title="Drag into the graph: Ctrl = Get, Alt = Set">
          <i class="lg-pill" style="--c:${lgColor(v.type)}"></i><span class="lg-vn">${lgEsc(v.name)}</span>
          ${v.name in live ? `<span class="lg-live" title="Value while playing">${lgEsc(lgValueText(live[v.name], v.type, data))}</span>` : lgTypeChip(v.type) || `<span class="lg-vt">${lgEsc(lgTypeName(v.type))}</span>`}
          <span class="lg-acts"><button data-get title="Add a Get node">Get</button>${v.const ? "" : `<button data-set title="Add a Set node">Set</button>`}</span>
        </div>`).join("") || `<div class="lg-none">No variables${q ? " match" : " yet: + adds one"}</div>`;
    // a function's signature in short: (x, y) -> result
    const named = p => p.name + (lgIsNumber(p.type) || lgIsNumber(lgIsList(p.type) ? lgItemType(p.type) : "") ? ": " + (lgIsList(p.type) ? lgItemType(p.type) + "[]" : p.type) : "");
    const sig = f => `(${f.inputs.map(named).join(", ")})${f.outputs.length ? " → " + f.outputs.map(named).join(", ") : ""}`;
    const fns = (data.functions || []).filter(f => match(f.name)).map(f => `
        <div class="lg-item lg-fn${this.selFn === f.name ? " on" : ""}" draggable="true" data-fn="${lgEsc(f.name)}" title="${lgEsc(f.help || "Double-click: open its graph · drag into the graph: a call of the function")}">
          <i class="lg-fni"${f.external ? ' title="A function of another Blueprint: called on an actor"' : f.from ? ` title="A function of the library ${lgEsc(f.from)}: called directly, changed there"` : ""}>${f.external ? "↗" : f.from ? "L" : "ƒ"}</i><span class="lg-vn">${lgEsc(f.name)}</span><span class="lg-vt">${lgEsc(sig(f))}</span>
          <span class="lg-acts"><button data-call title="${f.external ? "Add a call of the function on an actor" : "Add a call of the function"}">Call</button>${f.external || f.from ? "" : `<button data-ret title="Add a Return node">Return</button>`}</span>
        </div>`).join("") || `<div class="lg-none">No functions${q ? " match" : " yet: + adds one"}</div>`;
    // the functions of the level's other Blueprints: declared here, this Blueprint calls them on an actor
    const others = (data.otherFunctions || []).filter(f => match(f.name));
    const declare = others.length ? `<div class="lg-declare"><select data-declare title="Declares a function of another Blueprint of this level here, as it is there: this Blueprint can then call it on an actor">
        <option value="">+ A function of another Blueprint…</option>${others.map(f => `<option value="${f.owner}:${lgEsc(f.name)}">${lgEsc(f.ownerName)}: ${lgEsc(f.name)}</option>`).join("")}</select></div>` : "";
    // an enum: a type of this Blueprint with named values
    const enums = (data.enums || []).filter(e => match(e.name)).map(e => `
        <div class="lg-item lg-enum${this.selEnum === e.name ? " on" : ""}" data-enum="${lgEsc(e.name)}" title="${lgEsc(e.help || (e.project ? "An enum of the project: the same in every Blueprint of the level that has it" : "An enum: a type of this Blueprint with named values"))}">
          <i class="lg-pill" style="--c:${LG_ENUM_COLOR}"></i><span class="lg-vn">${lgEsc(e.name)}</span>${e.project ? '<i class="lg-proj" title="A type of the project">P</i>' : ""}${e.from ? `<i class="lg-proj" title="A type of the library ${lgEsc(e.from)}: this Blueprint has it because it uses the library - it is changed there">L</i>` : ""}<span class="lg-vt">${lgEsc(e.values.join(", "))}</span>
          <span class="lg-acts"><button data-switch title="Add a Switch on the enum">Switch</button></span>
        </div>`).join("") || `<div class="lg-none">No enums${q ? " match" : " yet: + adds one"}</div>`;
    // a struct: a type of this Blueprint with named fields
    const structs = (data.structs || []).filter(s => match(s.name)).map(s => `
        <div class="lg-item lg-st${this.selStruct === s.name ? " on" : ""}" data-struct="${lgEsc(s.name)}" title="${lgEsc(s.help || (s.project ? "A struct of the project: the same in every Blueprint of the level that has it" : "A struct: a type of this Blueprint with named fields"))}">
          <i class="lg-pill" style="--c:${LG_STRUCT_COLOR}"></i><span class="lg-vn">${lgEsc(s.name)}</span>${s.project ? '<i class="lg-proj" title="A type of the project">P</i>' : ""}${s.from ? `<i class="lg-proj" title="A type of the library ${lgEsc(s.from)}: this Blueprint has it because it uses the library - it is changed there">L</i>` : ""}<span class="lg-vt">${lgEsc(s.fields.map(f => f.name).join(", "))}</span>
          <span class="lg-acts"><button data-make title="Add a Make node of the struct">Make</button><button data-break title="Add a Break node of the struct">Break</button></span>
        </div>`).join("") || `<div class="lg-none">No structs${q ? " match" : " yet: + adds one"}</div>`;
    // the types of the level's other Blueprints: had here too, they are types of the project
    const adopt = kind => {
      const types = (data.otherTypes || []).filter(t => t.kind === kind && match(t.name));
      return types.length ? `<div class="lg-declare"><select data-adopt="${kind}" title="This Blueprint gets a type another Blueprint of this level has. It is a type of the project then: the same in both, and changed in both at once">
        <option value="">+ ${kind === "enum" ? "An enum" : "A struct"} of another Blueprint…</option>${types.map(t => `<option value="${t.owner}:${lgEsc(t.name)}">${lgEsc(t.ownerName)}: ${lgEsc(t.name)}</option>`).join("")}</select></div>` : "";
    };
    const events = (data.events || []).filter(match).map(e => `
        <div class="lg-item lg-ev" draggable="true" data-ev="${lgEsc(e)}" title="Drag into the graph: the event; Ctrl = Call">${lgIco("event", "red")}<span class="lg-vn">${lgEsc(e)}</span>
          <span class="lg-acts"><button data-on title="Add the event node">Event</button><button data-call title="Add a Call node">Call</button></span></div>`).join("") ||
      `<div class="lg-none">Custom events you add appear here</div>`;
    // libraries: is this Blueprint one (it keeps nothing: types and functions), and which does it use
    const engineLib = new Set(data.engineLibraries || []);   // (the engine's own libraries: read-only, no level holds them)
    const canUse = [...(data.libraries || []), ...[...engineLib].filter(n => !(data.uses || []).includes(n))].filter(match);
    const libs = `<label class="lg-item lg-libflag" title="A library keeps nothing - no variables, no events: it has types and functions. Other Blueprints of the level use it: they have its types and call its functions directly (in C++ it is one of their bases).">
          <input type="checkbox" data-library${data.library ? " checked" : ""}${data.owner ? "" : " disabled"}><span class="lg-vn">This Blueprint is a library</span></label>` +
      (data.uses || []).filter(match).map(n => `
        <div class="lg-item lg-lib" data-lib="${lgEsc(n)}" title="This Blueprint uses the library ${lgEsc(n)}${engineLib.has(n) ? " of the engine (read-only: the engine's own, made from its headers - no level holds it)" : ""}: it has its types, and its functions are in the node menu (${lgEsc(n)}::…)">
          <i class="lg-fni">${engineLib.has(n) ? "E" : "L"}</i><span class="lg-vn">${lgEsc(n)}${engineLib.has(n) ? " (engine, read-only)" : ""}</span><span class="lg-acts"><button data-unuse title="Do not use this library any more">×</button></span>
        </div>`).join("") +
      (canUse.length ? `<div class="lg-declare"><select data-use title="This Blueprint uses a library of this level: it has its types and calls its functions directly">
        <option value="">+ Use a library…</option>${canUse.filter(n => !engineLib.has(n)).map(n => `<option value="${lgEsc(n)}">${lgEsc(n)}</option>`).join("")}${canUse.some(n => engineLib.has(n)) ? `<optgroup label="Engine (read-only)">${canUse.filter(n => engineLib.has(n)).map(n => `<option value="${lgEsc(n)}">${lgEsc(n)}</option>`).join("")}</optgroup>` : ""}</select></div>` : "") +
      // the interface of the engine it is the object of: the engine calls its functions of the interface's names
      `<div class="lg-declare"><select data-implements title="The engine calls this Blueprint as an object of one of its interfaces: its functions of the names of the interface's (a name with ? it may leave out - the interface's own runs there)">
        <option value=""${data.implements ? "" : " selected"}>Implements no interface of the engine</option>${(data.interfaces || []).map(i =>
          `<option value="${lgEsc(i.name)}"${i.name === data.implements ? " selected" : ""} title="${lgEsc(i.functions.join(", "))}">Implements ${lgEsc(i.name)}</option>`).join("")}</select></div>`;
    this.el.mylist.innerHTML = section("graphs", "Graphs", "Add a state machine", graphs) + section("libs", "Libraries", "", libs) + section("vars", "Variables", "Add a variable", vars) +
      section("fns", "Functions", "Add a function", fns + declare) + section("enums", "Enums", "Add an enum", enums + adopt("enum")) + section("structs", "Structures", "Add a struct", structs + adopt("struct")) +
      section("events", "Events", "Add a custom event", events);
    for (const s of this.el.mylist.querySelectorAll(".lg-sec")) {
      s.querySelector(".lg-sec-t").onclick = () => { const id = s.dataset.sec; if (this.collapsed.has(id)) this.collapsed.delete(id); else this.collapsed.add(id); this.myKey = ""; this.renderMy(this.data); };
      const add = s.querySelector("[data-add]");
      if (add) add.onclick = () => s.dataset.sec === "graphs" ? this.addMachine() : s.dataset.sec === "vars" ? this.addVariable() : s.dataset.sec === "fns" ? this.addFunction() : s.dataset.sec === "enums" ? this.addEnum()
        : s.dataset.sec === "structs" ? this.addStruct() : this.addCustomEvent();
    }
    for (const it of this.el.mylist.querySelectorAll("[data-graph]")) {
      it.onclick = () => { this.openView(it.dataset.graph); if (this.phone) this.togglePanel(""); };
      if (it.dataset.graph.startsWith("m:")) it.oncontextmenu = e => { e.preventDefault(); this.machineMenu(+it.dataset.graph.slice(2), e.clientX, e.clientY); };
    }
    for (const row of this.el.mylist.querySelectorAll(".lg-var")) {
      const name = row.dataset.var;
      row.onclick = e => { if (e.target.closest("button")) return; this.selectVariable(name); };
      row.querySelector("[data-get]").onclick = () => this.addAtCenter("var.get", {variable: name});
      const set = row.querySelector("[data-set]");
      if (set) set.onclick = () => this.addAtCenter("var.set", {variable: name});
      row.ondragstart = e => { e.dataTransfer.setData("text/x-kern-var", name); e.dataTransfer.effectAllowed = "copy"; };
      row.oncontextmenu = e => { e.preventDefault(); this.variableMenu(name, e.clientX, e.clientY); };
    }
    for (const row of this.el.mylist.querySelectorAll(".lg-fn")) {
      const name = row.dataset.fn;
      row.onclick = e => { if (e.target.closest("button")) return; this.selectFunction(name); };
      row.ondblclick = () => this.focusFunction(name);
      row.querySelector("[data-call]").onclick = () => this.addCall(name);
      const ret = row.querySelector("[data-ret]");
      if (ret) ret.onclick = () => this.addAtCenter("func.return", {function: name});
      row.ondragstart = e => { e.dataTransfer.setData("text/x-kern-function", name); e.dataTransfer.effectAllowed = "copy"; };
      row.oncontextmenu = e => { e.preventDefault(); this.functionMenu(name, e.clientX, e.clientY); };
    }
    for (const sel of this.el.mylist.querySelectorAll("[data-adopt]")) sel.onchange = () => {
      const at = sel.value.indexOf(":");
      if (at < 0) return;
      const name = sel.value.slice(at + 1), kind = sel.dataset.adopt;
      const r = this.cmd({cmd: kind === "enum" ? "logicEnum" : "logicStruct", op: "adopt", name, from: +sel.value.slice(0, at)});
      sel.value = "";
      if (r?.ok !== false) { if (kind === "enum") this.selectEnum(name); else this.selectStruct(name); }
    };
    const libFlag = this.el.mylist.querySelector("[data-library]");
    if (libFlag) libFlag.onchange = () => {
      const r = this.cmd({cmd: "logicLibrary", op: "library", value: libFlag.checked});  // (what is in the way, the command says)
      if (r && r.ok === false) libFlag.checked = !libFlag.checked;
    };
    for (const row of this.el.mylist.querySelectorAll(".lg-lib")) row.querySelector("[data-unuse]").onclick = () => this.cmd({cmd: "logicLibrary", op: "unuse", name: row.dataset.lib});
    const implSel = this.el.mylist.querySelector("[data-implements]");
    if (implSel) implSel.onchange = () => {
      const r = this.cmd({cmd: "logicImplements", name: implSel.value});
      if (r && r.ok === false) implSel.value = data.implements || "";
    };
    const useSel = this.el.mylist.querySelector("[data-use]");
    if (useSel) useSel.onchange = () => {
      if (!useSel.value) return;
      this.cmd({cmd: "logicLibrary", op: "use", name: useSel.value});
      useSel.value = "";
    };
    const declareSel = this.el.mylist.querySelector("[data-declare]");
    if (declareSel) declareSel.onchange = () => {
      const at = declareSel.value.indexOf(":");
      if (at < 0) return;
      const name = declareSel.value.slice(at + 1);
      const r = this.cmd({cmd: "logicFunction", op: "declare", name, from: +declareSel.value.slice(0, at)});
      declareSel.value = "";
      if (r?.ok !== false) this.selectFunction(name);
    };
    for (const row of this.el.mylist.querySelectorAll(".lg-enum")) {
      const name = row.dataset.enum;
      row.onclick = e => { if (e.target.closest("button")) return; this.selectEnum(name); };
      row.querySelector("[data-switch]").onclick = () => this.addAtCenter("flow.switch_enum", {enum: name});
      row.oncontextmenu = e => { e.preventDefault(); this.enumMenu(name, e.clientX, e.clientY); };
    }
    for (const row of this.el.mylist.querySelectorAll(".lg-st")) {
      const name = row.dataset.struct;
      row.onclick = e => { if (e.target.closest("button")) return; this.selectStruct(name); };
      row.querySelector("[data-make]").onclick = () => this.addAtCenter("struct.make", {struct: name});
      row.querySelector("[data-break]").onclick = () => this.addAtCenter("struct.break", {struct: name});
      row.oncontextmenu = e => { e.preventDefault(); this.structMenu(name, e.clientX, e.clientY); };
    }
    for (const row of this.el.mylist.querySelectorAll(".lg-ev")) {
      const name = row.dataset.ev;
      row.querySelector("[data-on]").onclick = () => this.addAtCenter("event.custom", {name});
      row.querySelector("[data-call]").onclick = () => this.addAtCenter("flow.call", {name});
      row.ondragstart = e => { e.dataTransfer.setData("text/x-kern-event", name); e.dataTransfer.effectAllowed = "copy"; };
      row.ondblclick = () => this.findText(name);
    }
  }

  // ---- functions ---------------------------------------------------------------
  fn(name) { return (this.data?.functions || []).find(f => f.name === name) || null; }

  selectFunction(name) {
    this.selFn = name;
    this.selVar = this.selEnum = this.selStruct = null;
    this.selection.clear();
    this.selLink = null;
    this.markSelection();
    this.myKey = "";
    this.renderMy(this.data);
    this.renderDetails();
    if (this.phone) this.togglePanel("details");
  }

  /** A call of the function: a pure function as a value node, any other with exec pins. */
  addCall(name) { this.addAtCenter(this.fn(name)?.external ? "func.call_on" : this.fn(name)?.pure ? "func.pure" : "func.call", {function: name}); }

  /** Shows where the function starts. */
  focusFunction(name) {
    // (a Blueprint with sheets: the function's own sheet, at its entry)
    const sheet = (this.data?.sheets || []).find(s => s.name === name);
    if (sheet) return this.openSheet(name, sheet.entry);
    const entry = (this.data?.nodes || []).find(n => n.type === "func.entry" && (n.params || []).some(p => p.key === "function" && p.value === name));
    if (entry) this.focusNode(entry.id);
  }

  functionMenu(name, x, y) {
    this.studio.openMenu([
      {header: name},
      {label: "Call " + name, run: () => this.addCall(name)},
      {label: "Add Return Node", run: () => this.addAtCenter("func.return", {function: name})},
      {label: "Open Graph", run: () => this.focusFunction(name)},
      {label: "Find References", run: () => this.findText(name)},
      {label: "Rename / Edit...", run: () => this.selectFunction(name)},
      {separator: true},
      {label: "Delete Function", run: () => { if (this.selFn === name) this.selFn = null; this.cmd({cmd: "logicFunction", op: "remove", name}); }},
    ], x, y);
  }

  /** A new function: its entry and a Return node at the middle of the view; Details names it. */
  addFunction() {
    const r = this.addAtCenter("func.entry", {});
    if (r?.function) {
      this.selectFunction(r.function);
      this.afterRender = () => { const f = this.el.dbody.querySelector("[data-fk='name']"); f?.focus(); f?.select(); };
    }
  }

  selectVariable(name) {
    this.selVar = name;
    this.selFn = this.selEnum = this.selStruct = null;
    this.selection.clear();
    this.selLink = null;
    this.markSelection();
    this.myKey = "";
    this.renderMy(this.data);
    this.renderDetails();
    if (this.phone) this.togglePanel("details");
  }

  variableMenu(name, x, y) {
    this.studio.openMenu([
      {header: name},
      {label: "Get " + name, run: () => this.addAtCenter("var.get", {variable: name})},
      {label: "Set " + name, run: () => this.addAtCenter("var.set", {variable: name})},
      {label: "Find References", run: () => this.findText(name)},
      {label: "Rename / Edit...", run: () => this.selectVariable(name)},
      {separator: true},
      {label: "Delete Variable", run: () => { if (this.selVar === name) this.selVar = null; this.cmd({cmd: "logicVariable", op: "remove", name}); }},
    ], x, y);
  }

  addVariable(type = "f32") {
    const r = this.cmd({cmd: "logicVariable", op: "add", name: "NewVar", type});
    if (r?.name) {
      this.selectVariable(r.name);
      this.afterRender = () => { const f = this.el.dbody.querySelector("[data-vk='name']"); f?.focus(); f?.select(); };
    }
  }

  // ---- enums ------------------------------------------------------------------------
  enumNamed(name) { return (this.data?.enums || []).find(e => e.name === name) || null; }
  /** The enum a type is of ("Mode", "Mode_list"), or null. */
  enumOf(type) { return lgEnumOf(this.data?.enums, type); }
  /** The types a variable, a function's pin or a struct's field can have: the value types, this
   *  Blueprint's enums and structs (`without`: the structs that are none of them), and a list of each. */
  typeOptions(current, without = [], keyed = true) {
    // (the defaults Float (f32) and Int (i64) first, the other widths below them; then the other values, the
    // Blueprint's enums and structs; a list of each; a map or a set - its keys and values are chosen beside it)
    const declared = [...(this.data?.enums || []).map(e => e.name), ...(this.data?.structs || []).map(s => s.name).filter(n => !without.includes(n))];
    const others = ["bool", "vector", "vector2", "text", "actor", ...declared];
    const groups = [["Numbers", LG_DEFAULT_NUMBERS], ["Other number types", LG_OTHER_NUMBERS], ["Values", others],
      ["Lists", [...LG_DEFAULT_NUMBERS, ...LG_OTHER_NUMBERS, ...others].map(t => t + "_list")]];
    if (keyed) groups.push(["Maps and sets", [lgIsKeyed(current) && current.startsWith("map") ? current : "map<i64>f32>", lgIsKeyed(current) && current.startsWith("set") ? current : "set<i64>"]]);
    if (current && !groups.some(([, ts]) => ts.includes(current))) groups[2][1] = [current, ...others];   // (an object of the engine, a callback: the one it is)
    const option = t => `<option value="${lgEsc(t)}"${t === current ? " selected" : ""}>${lgEsc(lgIsKeyed(t) ? (t.startsWith("map") ? "Map…" : "Set…") : lgTypeLabel(t))}</option>`;
    return groups.map(([label, ts]) => `<optgroup label="${lgEsc(label)}">${ts.map(option).join("")}</optgroup>`).join("");
  }
  /** The types a map's or a set's keys can be: Integer, Int64, Text, Boolean and the Blueprint's enums. */
  keyOptions(current) {
    return [...LG_KEY_TYPES, ...(this.data?.enums || []).map(e => e.name)].map(t => `<option value="${lgEsc(t)}"${t === current ? " selected" : ""}>${lgEsc(lgTypeLabel(t))}</option>`).join("");
  }
  /** Beside the type of a map or a set: what its keys and (of a map) its values are. `attr`: the data attribute of the selects ("vk", "pf", "sf"). */
  keyedChoices(type, attr, without = []) {
    if (!lgIsKeyed(type)) return "";
    const k = lgKeyed(type);
    return `<select data-${attr}="mapkey" title="Keys">${this.keyOptions(k.key)}</select>` + (k.kind === "map" ? `<select data-${attr}="mapvalue" title="Values">${this.typeOptions(k.value, without, false)}</select>` : "");
  }
  /** The type of a map or a set with other keys (`which` "mapkey") or values ("mapvalue"). */
  keyedWith(type, which, to) {
    const k = lgKeyed(type);
    return lgKeyedType(k.kind, which === "mapkey" ? to : k.key, which === "mapvalue" ? to : k.value, this.data?.enums);
  }

  selectEnum(name) {
    this.selEnum = name;
    this.selVar = this.selFn = this.selStruct = null;
    this.selection.clear();
    this.selLink = null;
    this.markSelection();
    this.myKey = "";
    this.renderMy(this.data);
    this.renderDetails();
    if (this.phone) this.togglePanel("details");
  }

  enumMenu(name, x, y) {
    this.studio.openMenu([
      {header: name},
      {label: "Switch on " + name, run: () => this.addAtCenter("flow.switch_enum", {enum: name})},
      {label: "All Values of " + name, run: () => this.addAtCenter("enum.values", {enum: name})},
      {label: "New Variable of " + name, run: () => this.addVariable(name)},
      {label: "Find References", run: () => this.findText(name)},
      {label: "Rename / Edit...", run: () => this.selectEnum(name)},
      {separator: true},
      {label: "Delete Enum", run: () => { if (this.cmd({cmd: "logicEnum", op: "remove", name})?.ok !== false && this.selEnum === name) this.selEnum = null; }},
    ], x, y);
  }

  addEnum() {
    const r = this.cmd({cmd: "logicEnum", op: "add"});
    if (r?.name) {
      this.selectEnum(r.name);
      this.afterRender = () => { const f = this.el.dbody.querySelector("[data-ek='name']"); f?.focus(); f?.select(); };
    }
  }

  // ---- structs ----------------------------------------------------------------------
  structNamed(name) { return (this.data?.structs || []).find(s => s.name === name) || null; }
  /** The struct a type is of ("Weapon", "Weapon_list"), or null. */
  structOf(type) { return lgStructOf(this.data?.structs, type); }
  /** The structs that hold the struct `name` in a field, directly or through others (a struct does not contain itself: none of them can be a field's type in it). */
  structsHolding(name) {
    const holds = (s, seen = new Set()) => s.fields.some(f => {
      const of = this.structOf(f.type);
      if (!of || seen.has(of.name)) return false;
      seen.add(of.name);
      return of.name === name || holds(of, seen);
    });
    return (this.data?.structs || []).filter(s => s.name !== name && holds(s)).map(s => s.name);
  }
  /** The editor of a struct's value or of a list of structs, field by field ("": the type is neither). */
  partsEditor(type, value) { return this.structOf(type) || lgIsKeyed(type) ? lgValueEditor(type, value, this.data) : ""; }

  selectStruct(name) {
    this.selStruct = name;
    this.selVar = this.selFn = this.selEnum = null;
    this.selection.clear();
    this.selLink = null;
    this.markSelection();
    this.myKey = "";
    this.renderMy(this.data);
    this.renderDetails();
    if (this.phone) this.togglePanel("details");
  }

  structMenu(name, x, y) {
    this.studio.openMenu([
      {header: name},
      {label: "Make " + name, run: () => this.addAtCenter("struct.make", {struct: name})},
      {label: "Break " + name, run: () => this.addAtCenter("struct.break", {struct: name})},
      {label: "New Variable of " + name, run: () => this.addVariable(name)},
      {label: "Find References", run: () => this.findText(name)},
      {label: "Rename / Edit...", run: () => this.selectStruct(name)},
      {separator: true},
      {label: "Delete Struct", run: () => { if (this.cmd({cmd: "logicStruct", op: "remove", name})?.ok !== false && this.selStruct === name) this.selStruct = null; }},
    ], x, y);
  }

  addStruct() {
    const r = this.cmd({cmd: "logicStruct", op: "add"});
    if (r?.name) {
      this.selectStruct(r.name);
      this.afterRender = () => { const f = this.el.dbody.querySelector("[data-stk='name']"); f?.focus(); f?.select(); };
    }
  }

  addCustomEvent() {
    const used = new Set(this.data.events || []);
    let name = "MyEvent";
    for (let i = 2; used.has(name); i++) name = "MyEvent" + i;
    this.addAtCenter("event.custom", {name});
  }

  // ---- event graph ------------------------------------------------------------
  renderGraph(data) {
    const nodes = data.nodes || [];
    this.el.empty.hidden = nodes.length > 0 || (data.comments || []).length > 0;
    // (the events' sheet is empty, the Blueprint's logic is in its functions - a library: they are its graphs, one click
    // away; never "no logic" for a Blueprint that has some)
    const bodies = !data.sheet ? (data.sheets || []).filter(f => f.nodes > 0) : [];
    const starts = `<div class="lg-starts"><button data-t="event.begin">Begin Play</button><button data-t="game.interact">On Interact</button><button data-t="game.overlap_begin">On Begin Overlap</button><button data-t="event.tick">Event Tick</button><button data-tpl>Templates…</button></div>`;
    this.el.empty.innerHTML = bodies.length
      ? `<div class="lg-e1"><b>${lgEsc(data.ownerName)}</b>: its logic is in its ${bodies.length} ${bodies.length === 1 ? "function" : "functions"}</div><div class="lg-e2">Open one - each function is a graph of its own (My Blueprint › Functions: double-click)</div>
        <div class="lg-fnstarts">${bodies.slice(0, 24).map(f => `<button data-sheet="${lgEsc(f.name)}" data-entry="${f.entry}" title="${f.nodes} nodes">${lgIco("pure")}<span>${lgEsc(f.name)}</span></button>`).join("")}</div>
        ${bodies.length > 24 ? `<div class="lg-e2">… and ${bodies.length - 24} more in My Blueprint › Functions</div>` : ""}
        <div class="lg-e2">or add an event here: right-click (long press), or start with</div>${starts}`
      : `<div class="lg-e1"><b>${lgEsc(data.ownerName)}</b> has no logic yet</div><div class="lg-e2">Right-click (long press) anywhere to add a node, or start with</div>${starts}`;
    for (const b of this.el.empty.querySelectorAll("[data-sheet]")) b.onclick = () => this.openSheet(b.dataset.sheet, +b.dataset.entry);
    for (const b of this.el.empty.querySelectorAll("[data-t]")) b.onclick = () => this.addAtCenter(b.dataset.t);
    this.el.empty.querySelector("[data-tpl]").onclick = () => this.templatesMenu(this.host.querySelector(".lg-templates"));
    // (where one is: the events' sheet, or a function's own graph)
    this.el.crumb.innerHTML = `${lgEsc(data.ownerName)} <span>›</span> ${data.sheet ? lgEsc(data.sheet) : "Event Graph"}`;
    this.el.water.textContent = data.sheet ? "FUNCTION" : "EVENT GRAPH";
    const actors = this.studio.state()?.actors || [];
    this.el.cboxes.innerHTML = (data.comments || []).map(c => this.commentHtml(c)).join("");
    this.el.nodes.innerHTML = nodes.map(n => this.nodeHtml(n, actors)).join("");
    this.bindNodeInputs();
    this.measure();
    this.markSelection();
    this.drawWires();
    const v = this.view;
    if (!v.fitted && (nodes.length || data.comments?.length)) { v.fitted = true; this.frame(false); }
  }

  nodeTitle(n) { return n.title; }

  nodeHtml(n, actors) {
    const pinRow = (p, dir, compact) => {
      let lit = "";
      if (dir === "in" && p.type !== "exec" && !p.linked) lit = this.literalHtml(n, p, actors);
      const label = p.label && !compact ? `<span class="lg-pl">${lgEsc(p.label)}</span>` : "";
      const tip = `${lgTypeLabel(p.type)}${p.label ? " · " + p.label : ""}`;
      // (a number's pin says its type beside it: "f32", "u8", a list "f32[]")
      const chip = lgTypeChip(p.type);
      return `<div class="lg-row ${dir}" data-pin="${lgEsc(p.id)}" data-dir="${dir}" data-type="${lgEsc(p.type)}"${p.generic ? ` data-generic="${lgEsc(p.generic)}"` : ""} title="${lgEsc(tip)}">${dir === "in" ? lgPinIcon(p.type, p.linked) + chip + label + lit : label + chip + lgPinIcon(p.type, p.linked)}</div>`;
    };
    const cls = `lg-node k-${n.kind}${n.error ? " error" : n.issues ? " warn" : ""}${n.breakpoint ? " bp" : ""}${n.hit ? " hit" : ""}`;
    const tip = lgEsc((n.issues ? n.issues.join("\n") + "\n\n" : "") + (n.loss ? "Can change a value: " + n.loss + "\n\n" : "") + (n.help || ""));
    const bubble = (n.comment ? `<div class="lg-bubble">${lgEsc(n.comment)}</div>` : "") + (n.breakpoint ? `<i class="lg-bpdot" title="Breakpoint (F9)"></i>` : "");
    const badge = n.error ? `<div class="lg-badge err">ERROR</div>` : n.issues ? `<div class="lg-badge warn">WARNING</div>` : "";
    const pos = `left:${n.x}px;top:${n.y}px`;
    if (n.compact === "reroute") {
      const t = n.inputs[0]?.type || "exec";
      return `<div class="lg-node knot" data-id="${n.id}" style="${pos};--c:${lgColor(t)}" title="Reroute node">
        <div class="lg-row in" data-pin="${lgEsc(n.inputs[0]?.id || "in")}" data-dir="in" data-type="${lgEsc(t)}"></div><i class="lg-knot"></i>
        <div class="lg-row out" data-pin="${lgEsc(n.outputs[0]?.id || "out")}" data-dir="out" data-type="${lgEsc(t)}"></div></div>`;
    }
    if (n.compact === "get") {
      const o = n.outputs[0];
      const name = (n.params || []).find(p => p.key === "variable")?.value || n.title;
      return `<div class="${cls} compact var" data-id="${n.id}" style="${pos};--c:${o ? lgColor(o.type) : "#888"}" title="${tip}">${bubble}
        <span class="lg-vname">${lgEsc(name)}</span>${o ? pinRow(o, "out", true) : ""}${badge}</div>`;
    }
    if (n.compact) {
      const sym = n.compact;
      return `<div class="${cls} compact op" data-id="${n.id}" style="${pos}" title="${lgEsc(n.title)}\n${tip}">${bubble}
        <div class="lg-col in">${n.inputs.map(p => pinRow(p, "in", true)).join("")}</div>
        <div class="lg-sym${sym.length > 2 ? " word" : ""}">${lgEsc(sym)}${n.numberType ? `<small class="lg-symt ${lgFamily(n.numberType)}" title="Type: ${lgEsc(lgTypeLabel(n.numberType))} - changed in Details">${lgEsc(n.numberType)}</small>` : ""}</div>
        <div class="lg-col out">${n.outputs.map(p => pinRow(p, "out", true)).join("")}</div>${badge}</div>`;
    }
    const head = n.color ? lgHex(n.color) : LG_KIND_COLORS[n.kind] || LG_KIND_COLORS.action;
    const icon = n.kind === "event" ? "event" : n.latent ? "latent" : n.kind === "pure" ? "pure" : n.kind === "flow" ? "flow" : "action";
    const params = (n.params || []).map(p => `<div class="lg-param"><span>${lgEsc(p.label)}</span>${this.paramHtml(n, p)}</div>`).join("");
    // Exec pins first (UE: the exec row sits under the title), then data.
    const ins = n.inputs.map(p => pinRow(p, "in")).join(""), outs = n.outputs.map(p => pinRow(p, "out")).join("");
    return `<div class="${cls}" data-id="${n.id}" style="${pos};--h:${head}" title="${tip}">${bubble}
      <div class="lg-nh">${lgIco(icon, "lg-ki")}<span class="lg-title">${lgEsc(n.title)}</span>${n.latent ? `<span class="lg-clock" title="Latent: waits">${lgIco("latent")}</span>` : ""}</div>
      ${params ? `<div class="lg-params">${params}</div>` : ""}
      ${n.loss ? `<div class="lg-loss" title="${lgEsc(n.loss)}">${lgIco("warn")}<span>can change a value</span></div>` : ""}
      <div class="lg-pins"><div class="lg-col in">${ins}</div><div class="lg-col out">${outs}</div></div>${badge}
    </div>`;
  }

  literalHtml(n, p, actors) {
    const v = p.value;
    const attr = `data-lit="${lgEsc(p.id)}" data-node="${n.id}" data-t="${lgEsc(p.type)}"`;
    const of = this.enumOf(p.type);
    // an enum's value: one of its values, by name
    if (of && !lgIsList(p.type)) return `<select class="lg-lit enm" ${attr}>${of.values.map((name, k) => `<option value="${k}"${k === v ? " selected" : ""}>${lgEsc(name)}</option>`).join("")}</select>`;
    switch (p.type) {
      case "bool": return `<input type="checkbox" class="lg-lit chk" ${attr}${v ? " checked" : ""}>`;
      // a number: in its type, as the engine read it (an f32 the shortest text that gives it, 64 bits beyond 2^53
      // as their digits); what is typed goes as text, and a value the type does not hold is marked here, with the reason
      case "i8": case "i16": case "i32": case "i64": case "u8": case "u16": case "u32": case "u64": case "f32": case "f64": {
        const bad = this.fieldErrors?.get(n.id + ":" + p.id);
        return `<input class="lg-lit num${bad ? " lg-bad" : ""}" ${attr} value="${lgEsc(bad ? bad.text : lgNumText(v, p.type))}" spellcheck="false" inputmode="decimal" title="${lgEsc(bad ? bad.error : lgTypeLabel(p.type))}">`;
      }
      case "text": return `<input class="lg-lit txt" ${attr} value="${lgEsc(v)}" spellcheck="false">`;
      case "vector": case "vector2": return `<span class="lg-vec" ${attr}>${(p.type === "vector2" ? ["X", "Y"] : ["X", "Y", "Z"]).map((a, i) => `<label><i>${a}</i><input class="lg-lit num v" data-i="${i}" value="${lgEsc(lgNumText(Array.isArray(v) ? v[i] : 0, "f32"))}" spellcheck="false" inputmode="decimal"></label>`).join("")}</span>`;
      // an actor comes from its world (Self, Find Actor by Name, Spawn Actor, an event) - never typed in as a number
      // (kern/docs/project.md 7): unwired, the input means what the node says of an empty one
      case "actor": return `<span class="lg-dim" title="Wire an actor in: Self, Find Actor by Name, Spawn Actor, an event">${p.id === "target" || p.id === "a" || p.id === "this" ? "Self" : "None"}</span>`;
      default:
        // a list that is not wired: how many items are typed in (they are edited in Details); a struct: its first fields
        if (lgIsList(p.type)) return `<span class="lg-lcount" title="${lgEsc(lgValueText(v, p.type, this.data))}">${Array.isArray(v) && v.length ? v.length + (v.length === 1 ? " item" : " items") : "empty"}</span>`;
        if (lgIsKeyed(p.type)) return `<span class="lg-lcount">${Array.isArray(v) && v.length ? v.length + (v.length === 1 ? " entry" : " entries") : "empty"}</span>`;
        return this.structOf(p.type) ? `<span class="lg-lcount lg-scount" title="${lgEsc(lgValueText(v, p.type, this.data))}">${lgEsc(lgStructSummary(v, p.type, this.data))}</span>` : "";
    }
  }

  paramHtml(n, p) {
    const attr = `data-param="${lgEsc(p.key)}" data-node="${n.id}"`;
    // (its choices: its own, or a list every node of the Blueprint shares - data.choices)
    const choices = p.choices || this.data?.choices?.[p.list] || [];
    if (p.kind === "scope") return `<span class="lg-dim" title="A local variable of this function">${lgEsc(p.value)}</span>`;
    if (["choice", "type", "variable", "field", "machine", "state", "sound", "function", "template"].includes(p.kind)) {
      // (a long shared list - the functions of a large Blueprint - is written into the box when it is opened:
      // hundreds of options on every node are what made a large graph slow to draw)
      if (p.list && choices.length > 40) {
        const now = choices.find(([v]) => v === p.value);
        return `<select class="lg-par" ${attr} data-list="${lgEsc(p.list)}"><option value="${lgEsc(p.value)}" selected>${lgEsc(now ? now[1] : p.value || "(none)")}</option></select>`;
      }
      const has = choices.some(([v]) => v === p.value);
      return `<select class="lg-par" ${attr}>${has ? "" : `<option value="${lgEsc(p.value)}" selected>${lgEsc(p.value || "(none)")}</option>`}${choices.map(([v, l]) => `<option value="${lgEsc(v)}"${v === p.value ? " selected" : ""}>${lgEsc(l)}</option>`).join("")}</select>`;
    }
    // the path from the node's variable to the place it means: fields and list entries (each [] gets an index pin)
    if (p.kind === "path") return `<input class="lg-par lg-path" ${attr} value="${lgEsc(p.value)}" spellcheck="false" placeholder=".Field[]" title="From the variable to the place: fields and list entries, e.g. .Wheels[].Slip - every [] has an index pin">`;
    if (p.kind === "event") {
      const list = `lgev-${n.id}-${p.key}`;
      return `<input class="lg-par" ${attr} value="${lgEsc(p.value)}" list="${list}" spellcheck="false"><datalist id="${list}">${choices.map(([v]) => `<option value="${lgEsc(v)}">`).join("")}</datalist>`;
    }
    return `<input class="lg-par" ${attr} value="${lgEsc(p.value)}" spellcheck="false"${p.kind === "integer" ? ' inputmode="numeric"' : ""}>`;
  }

  /** Edits of inline values (on nodes and in Details) go to the engine on change. */
  bindInputs(root) {
    const send = (node, pin, value) => this.cmd({cmd: "logicValue", node, pin, value});
    for (const el of root.querySelectorAll(".lg-lit")) {
      el.addEventListener("pointerdown", e => e.stopPropagation());
      el.addEventListener("keydown", e => { e.stopPropagation(); if (e.key === "Enter") el.blur(); });
      if (el.classList.contains("v")) {
        el.onchange = () => {
          const box = el.closest(".lg-vec");
          lgMark(el, send(+box.dataset.node, box.dataset.lit, [...box.querySelectorAll("input")].map(i => i.value.trim() || "0")));
        };
        continue;
      }
      const node = +el.dataset.node, pin = el.dataset.lit;
      if (el.type === "checkbox") el.onchange = () => send(node, pin, el.checked);
      else if (el.tagName === "SELECT") el.onchange = () => send(node, pin, +el.value);
      else el.onchange = () => {
        // (a value its type does not hold stays in the field, marked, with the reason - after the node is drawn again too)
        const text = el.value, r = send(node, pin, lgLiteral(el.dataset.t, text)), key = node + ":" + pin;
        this.fieldErrors ??= new Map();
        if (r?.ok === false) this.fieldErrors.set(key, {text, error: r.error}); else this.fieldErrors.delete(key);
        lgMark(el, r);
      };
    }
    for (const el of root.querySelectorAll(".lg-par")) {
      // (a long shared list is written into its box when the box is first opened: paramHtml)
      const fill = () => {
        if (!el.dataset.list) return;
        const now = el.value, choices = this.data?.choices?.[el.dataset.list] || [];
        delete el.dataset.list;
        el.innerHTML = (choices.some(([v]) => v === now) ? "" : `<option value="${lgEsc(now)}" selected>${lgEsc(now || "(none)")}</option>`) +
          choices.map(([v, l]) => `<option value="${lgEsc(v)}"${v === now ? " selected" : ""}>${lgEsc(l)}</option>`).join("");
      };
      el.addEventListener("pointerdown", e => { e.stopPropagation(); fill(); });
      el.addEventListener("focus", fill);
      el.addEventListener("keydown", e => { e.stopPropagation(); if (e.key === "Enter") el.blur(); });
      el.onchange = () => {
        // (refused - another Type while wires of another type hang on the node: the setting goes back, marked with the reason)
        const was = (this.data?.nodes || []).find(x => x.id === +el.dataset.node)?.params?.find(q => q.key === el.dataset.param)?.value;
        const r = this.cmd({cmd: "logicParam", node: +el.dataset.node, key: el.dataset.param, value: el.value});
        if (r?.ok === false && was !== undefined && el.tagName === "SELECT") el.value = was;
        lgMark(el, r);
      };
    }
  }
  bindNodeInputs() { this.bindInputs(this.el.nodes); }

  commentHtml(c) {
    const color = c.color ? lgHex(c.color) : "#5a5a5a";
    return `<div class="lg-cbox${this.selection.has(c.id) ? " selected" : ""}" data-cid="${c.id}" style="left:${c.x}px;top:${c.y}px;width:${c.w}px;height:${c.h}px;--c:${color}">
      <div class="lg-ch">${lgEsc(c.text)}</div><div class="lg-cres" title="Resize"></div></div>`;
  }

  // ---- geometry ---------------------------------------------------------------
  /** Pin offsets from each node's corner, measured once after a render (moves reuse them). */
  measure() {
    this.pins.clear();
    this.nodePos.clear();
    const z = this.view.zoom;
    for (const el of this.el.nodes.querySelectorAll(".lg-node")) {
      const id = +el.dataset.id;
      const x = parseFloat(el.style.left), y = parseFloat(el.style.top);
      const nr = el.getBoundingClientRect();
      this.nodePos.set(id, {x, y, w: el.offsetWidth, h: el.offsetHeight});
      if (el.classList.contains("knot")) {
        const k = el.querySelector(".lg-knot").getBoundingClientRect();
        const c = {dx: (k.left + k.width / 2 - nr.left) / z, dy: (k.top + k.height / 2 - nr.top) / z};
        for (const row of el.querySelectorAll(".lg-row")) this.pins.set(`${id}:${row.dataset.dir}:${row.dataset.pin}`, c);
        continue;
      }
      for (const row of el.querySelectorAll(".lg-row")) {
        const pin = row.querySelector(".lg-pin");
        if (!pin) continue;
        const r = pin.getBoundingClientRect();
        const cx = row.dataset.dir === "out" ? r.left + r.width * (row.dataset.type === "exec" ? 0.62 : 0.5) : r.left + r.width * 0.42;
        this.pins.set(`${id}:${row.dataset.dir}:${row.dataset.pin}`, {dx: (cx - nr.left) / z, dy: (r.top + r.height / 2 - nr.top) / z});
      }
    }
  }

  pinPoint(node, pin, dir) {
    const off = this.pins.get(`${node}:${dir}:${pin}`), p = this.nodePos.get(node);
    if (!off || !p) return null;
    return {x: p.x + off.dx, y: p.y + off.dy};
  }

  /** Unreal's spline: horizontal tangents that grow with the distance; backward wires loop out. */
  wirePath(a, b) {
    const dx = b.x - a.x, dy = b.y - a.y;
    const t = dx >= 0 ? Math.min(320, Math.max(36, dx * 0.55)) : Math.min(420, Math.max(90, -dx * 0.9 + Math.abs(dy) * 0.25));
    return `M${a.x.toFixed(1)},${a.y.toFixed(1)}C${(a.x + t).toFixed(1)},${a.y.toFixed(1)} ${(b.x - t).toFixed(1)},${b.y.toFixed(1)} ${b.x.toFixed(1)},${b.y.toFixed(1)}`;
  }

  drawWires() {
    if (!this.data || this.data.view !== "graph") return;
    const types = {};
    for (const n of this.data.nodes || []) for (const p of n.outputs) types[n.id + ":" + p.id] = p.type;
    const now = performance.now();
    const sel = this.selLink?.join();
    let lines = "", hits = "";
    (this.data.links || []).forEach(([from, out, to, inp], k) => {
      const a = this.pinPoint(from, out, "out"), b = this.pinPoint(to, inp, "in");
      if (!a || !b) return;
      const t = types[from + ":" + out] || "exec";
      const d = this.wirePath(a, b);
      const ran = t === "exec" && (this.ranAt.get(to) || 0) > now - 600;
      const hot = this.selection.has(from) || this.selection.has(to);
      const selected = sel === [from, out, to, inp].join();
      lines += `<path class="lg-wire${t === "exec" ? " exec" : ""}${ran ? " ran" : ""}${hot ? " hot" : ""}${selected ? " sel" : ""}" d="${d}" stroke="${lgColor(t)}"/>`;
      hits += `<path class="lg-hit" data-k="${k}" d="${d}"/>`;
    });
    this.el.wires.innerHTML = lines + hits;
  }

  // ---- state machine (Unreal's state machine graph) ----------------------------
  renderMachine(data, m) {
    this.el.crumb.innerHTML = `${lgEsc(data.ownerName)} <span>›</span> ${lgEsc(m?.name || "")}`;
    this.el.water.textContent = "STATE MACHINE";
    this.el.cboxes.innerHTML = "";
    this.el.empty.hidden = !!m?.states?.length;
    this.el.empty.innerHTML = `<div class="lg-e2">Double-click (or long press) to add a state</div>`;
    if (!m) { this.el.nodes.innerHTML = ""; this.el.wires.innerHTML = ""; return; }
    const current = this.trace?.states?.[m.name];
    const initial = m.states.find(s => s.initial);
    const out = {};
    for (const t of m.transitions) (out[t.from] ||= []).push(t);
    let html = initial ? `<div class="lg-entry" style="left:${initial.x - 150}px;top:${initial.y + 10}px">Entry</div>` : "";
    html += m.states.map(s => `
      <div class="lg-state${s.initial ? " initial" : ""}${current === s.name ? " current" : ""}" data-state="${s.id}" style="left:${s.x}px;top:${s.y}px">
        <div class="lg-sh">${lgEsc(s.name)}</div>
        <div class="lg-sb">${(out[s.id] || []).length} transition${(out[s.id] || []).length === 1 ? "" : "s"}</div>
        <div class="lg-handle" title="Drag to another state: a transition (into empty space: a new state)">${lgIco("plus")}</div>
      </div>`).join("");
    if (m.transitions.some(t => !t.from)) html += `<div class="lg-state any" data-state="0" style="left:-260px;top:-60px"><div class="lg-sh">Any State</div><div class="lg-sb">transitions from every state</div><div class="lg-handle">${lgIco("plus")}</div></div>`;
    this.el.nodes.innerHTML = html;
    this.markSelection();
    this.drawTransitions(m);
    const v = this.view;
    if (!v.fitted && m.states.length) { v.fitted = true; this.frame(false); }
  }

  stateRect(id) {
    const el = this.el.nodes.querySelector(`[data-state="${id}"]`);
    if (!el) return null;
    return {x: parseFloat(el.style.left), y: parseFloat(el.style.top), w: el.offsetWidth, h: el.offsetHeight};
  }

  triggerText(t) {
    switch (t.trigger) {
      case "timer": return `after ${t.seconds} s`;
      case "condition": return `when ${t.variable}`;
      case "auto": return "immediately";
      default: return `on ${t.event}`;
    }
  }

  drawTransitions(m) {
    // Straight arrows between the state boxes with a round transition icon in the middle; a pair of
    // opposite transitions runs side by side.
    const edge = (r, from, to) => {
      const cx = r.x + r.w / 2, cy = r.y + r.h / 2, dx = to.x - from.x, dy = to.y - from.y;
      const sx = dx ? (r.w / 2) / Math.abs(dx) : Infinity, sy = dy ? (r.h / 2) / Math.abs(dy) : Infinity, s = Math.min(sx, sy);
      return {x: cx + dx * s, y: cy + dy * s};
    };
    let svg = `<defs><marker id="lgArrow" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="8" markerHeight="8" orient="auto"><path d="M0 0L10 5L0 10z" fill="#e6e6e6"/></marker></defs>`;
    let icons = "";
    const sel = this.selTransition;
    for (const t of m.transitions) {
      const a = this.stateRect(t.from), b = this.stateRect(t.to);
      if (!a || !b) continue;
      const ca = {x: a.x + a.w / 2, y: a.y + a.h / 2}, cb = {x: b.x + b.w / 2, y: b.y + b.h / 2};
      const len = Math.hypot(cb.x - ca.x, cb.y - ca.y) || 1, nx = -(cb.y - ca.y) / len * 9, ny = (cb.x - ca.x) / len * 9;
      const twin = m.transitions.some(o => o.from === t.to && o.to === t.from);
      const oa = twin ? {x: ca.x + nx, y: ca.y + ny} : ca, ob = twin ? {x: cb.x + nx, y: cb.y + ny} : cb;
      const p1 = edge(a, oa, ob), p2 = edge(b, ob, oa);
      svg += `<path class="lg-trans${sel === t.id ? " sel" : ""}" d="M${p1.x},${p1.y}L${p2.x},${p2.y}" marker-end="url(#lgArrow)"/>`;
      const mid = {x: (p1.x + p2.x) / 2, y: (p1.y + p2.y) / 2};
      const glyph = t.trigger === "timer" ? "⏱" : t.trigger === "condition" ? "✓" : t.trigger === "auto" ? "→" : "⚡";
      icons += `<div class="lg-tico${sel === t.id ? " sel" : ""}" data-t="${t.id}" style="left:${mid.x}px;top:${mid.y}px" title="${lgEsc(t.label || this.triggerText(t))}">${glyph}<span>${lgEsc(t.label || this.triggerText(t))}</span></div>`;
    }
    this.el.wires.innerHTML = svg;
    for (const e of this.el.nodes.querySelectorAll(".lg-tico")) e.remove();
    this.el.nodes.insertAdjacentHTML("beforeend", icons);
  }

  // ---- selection --------------------------------------------------------------
  markSelection() {
    for (const n of this.el.nodes.querySelectorAll(".lg-node, .lg-state")) n.classList.toggle("selected", this.selection.has(+(n.dataset.id ?? n.dataset.state)));
    for (const c of this.el.cboxes.querySelectorAll(".lg-cbox")) c.classList.toggle("selected", this.selection.has(+c.dataset.cid));
  }

  select(ids, add = false) {
    if (!add) this.selection.clear();
    for (const id of ids) this.selection.add(id);
    this.selLink = null;
    this.selTransition = null;
    if (ids.length) this.selVar = this.selFn = this.selEnum = this.selStruct = null;
    this.markSelection();
    if (this.data?.view === "graph") this.drawWires();
    else if (this.machine) this.drawTransitions(this.machine);
    this.renderDetails();
  }

  // ---- details ------------------------------------------------------------------
  renderDetails() {
    const d = this.data;
    if (!d) return;
    const ids = [...this.selection];
    const node = ids.length === 1 ? d.nodes?.find(n => n.id === ids[0]) : null;
    const box = ids.length === 1 ? d.comments?.find(c => c.id === ids[0]) : null;
    const m = this.machine;
    const state = ids.length === 1 && m ? m.states.find(s => s.id === ids[0]) : null;
    const trans = this.selTransition && m ? m.transitions.find(t => t.id === this.selTransition) : null;
    const variable = this.selVar ? d.variables?.find(v => v.name === this.selVar) : null;
    const fn = this.selFn ? this.fn(this.selFn) : null;
    const en = this.selEnum ? this.enumNamed(this.selEnum) : null;
    const st = this.selStruct ? this.structNamed(this.selStruct) : null;
    const k = JSON.stringify([node, box, state, trans, variable, fn, en, st, d.enums, d.structs, ids.length, this.selLink, d.variables?.length, d.events, this.trace?.variables?.[this.selVar]]);
    if (k === this.detKey) return;
    // Do not rebuild under the user's typing.
    if (this.el.dbody.contains(document.activeElement) && document.activeElement.matches("input, textarea") && this.detSame?.(node, box, state, trans, variable, fn, en, st)) return;
    this.detKey = k;
    this.detSame = (n2, b2, s2, t2, v2, f2, e2, st2) => (st2?.name ?? "") === (st?.name ?? "") && (st2?.fields.length ?? 0) === (st?.fields.length ?? 0) && (e2?.name ?? "") === (en?.name ?? "") && (e2?.values.length ?? 0) === (en?.values.length ?? 0) && (n2?.id ?? -1) === (node?.id ?? -1) && (b2?.id ?? -1) === (box?.id ?? -1) && (s2?.id ?? -1) === (state?.id ?? -1) && (t2?.id ?? -1) === (trans?.id ?? -1) && (v2?.name ?? "") === (variable?.name ?? "") &&
      (f2?.name ?? "") === (fn?.name ?? "") && (f2 ? f2.inputs.length + ":" + f2.outputs.length : "") === (fn ? fn.inputs.length + ":" + fn.outputs.length : "");
    const b = this.el.dbody;
    if (node) b.innerHTML = this.nodeDetails(node);
    else if (box) b.innerHTML = this.commentDetails(box);
    else if (trans) b.innerHTML = this.transitionDetails(m, trans);
    else if (state) b.innerHTML = this.stateDetails(m, state);
    else if (variable) b.innerHTML = this.variableDetails(variable);
    else if (fn) b.innerHTML = this.functionDetails(fn);
    else if (en) b.innerHTML = this.enumDetails(en);
    else if (st) b.innerHTML = this.structDetails(st);
    else if (ids.length > 1) b.innerHTML = `<div class="lg-dh">${ids.length} selected</div><div class="lg-dsec"><div class="lg-dtxt">Drag one to move them all. C puts a comment around them; Q straightens their wires; the context menu aligns them.</div>
      <div class="lg-dacts"><button data-act="comment">Comment</button><button data-act="straighten">Straighten</button><button data-act="delete" class="danger">Delete</button></div></div>`;
    else b.innerHTML = this.graphDetails();
    this.bindDetails(node, box, m, state, trans, variable, fn, en, st);
  }

  nodeDetails(n) {
    const actors = this.studio.state()?.actors || [];
    const head = n.color ? lgHex(n.color) : LG_KIND_COLORS[n.kind] || LG_KIND_COLORS.action;
    const inputs = n.inputs.filter(p => p.type !== "exec");
    const rows = inputs.map(p => `<div class="lg-drow"><label>${lgPinIcon(p.type, p.linked)}${lgTypeChip(p.type)}${lgEsc(p.label || p.id)}</label><div>${p.linked ? `<span class="lg-dim">wired</span>` : this.literalHtml(n, p, actors)}</div></div>` +
      (p.linked ? "" : this.structOf(p.type) || lgIsKeyed(p.type) ? `<div class="lg-lsub lg-vsub" data-node="${n.id}" data-pin="${lgEsc(p.id)}">${this.partsEditor(p.type, p.value)}</div>`
        : lgIsList(p.type) ? `<div class="lg-lsub" data-node="${n.id}" data-pin="${lgEsc(p.id)}">${lgListEditor(p.type, p.value, this.data)}</div>` : "")).join("");
    const params = (n.params || []).map(p => `<div class="lg-drow"><label>${lgEsc(p.label)}</label><div>${this.paramHtml(n, p)}</div></div>`).join("");
    const issues = (n.issues || []).map(t => `<div class="lg-dissue ${n.error ? "err" : "warn"}">${lgIco(n.error ? "error" : "warn")}${lgEsc(t)}</div>`).join("");
    return `<div class="lg-dh"><i class="lg-dhc" style="background:${head}"></i>${lgEsc(n.title)}</div>
      <div class="lg-dsub">${lgEsc(n.category || "")}${n.kind ? " · " + lgEsc({event: "Event", action: "Function", pure: "Pure function", flow: "Flow control"}[n.kind] || n.kind) : ""}</div>
      ${issues}
      ${n.help ? `<div class="lg-dtxt">${lgEsc(n.help)}</div>` : ""}
      ${params ? `<div class="lg-dsec"><div class="lg-dst">Settings</div>${params}</div>` : ""}
      ${n.type === "math.formula" ? this.formulaDetails(n) : ""}
      ${n.loss ? `<div class="lg-dissue warn">${lgIco("warn")}Can change a value: ${lgEsc(n.loss)}</div>` : ""}
      ${rows ? `<div class="lg-dsec"><div class="lg-dst">Inputs</div>${rows}</div>` : ""}
      <div class="lg-dsec"><div class="lg-dst">Comment</div><textarea class="lg-dcomment" rows="2" placeholder="A note shown above the node">${lgEsc(n.comment || "")}</textarea></div>
      <div class="lg-dacts"><button data-act="duplicate">Duplicate</button><button data-act="break">Break Links</button><button data-act="delete" class="danger">Delete</button></div>`;
  }

  /** A formula's inputs with their types (the setting Types, one for each name in the order they first appear) and
   *  what it gives; its error marked at its place in the text (the engine says where: formulaAt). */
  formulaDetails(n) {
    const text = (n.params || []).find(p => p.key === "formula")?.value || "";
    const at = n.formulaAt || 0;
    const err = n.formulaError ? `<div class="lg-ferr" data-ferr>${at ? lgEsc(text.slice(0, at - 1)) + `<mark>${lgEsc(text[at - 1] || " ")}</mark>` + lgEsc(text.slice(at)) + "\n" : ""}${lgEsc(n.formulaError)}${at ? ` (at ${at})` : ""}</div>` : "";
    const options = t => [...LG_DEFAULT_NUMBERS, ...LG_OTHER_NUMBERS, "bool"].map(x => `<option value="${x}"${x === t ? " selected" : ""}>${lgEsc(lgTypeLabel(x))}</option>`).join("");
    const ins = n.inputs.filter(p => p.type !== "exec");
    const rows = ins.map((p, i) => `<div class="lg-drow"><label>${lgTypeChip(p.type)}${lgEsc(p.id)}</label><div><select data-ftype="${i}" title="The type of ${lgEsc(p.id)}">${options(p.type)}</select></div></div>`).join("");
    const out = n.outputs[0]?.type;
    return `<div class="lg-dsec"><div class="lg-dst">Formula</div>${err}${rows}
      ${out && !n.formulaError ? `<div class="lg-drow"><label>Gives</label><div>${lgTypeChip(out) || lgEsc(lgTypeLabel(out))}</div></div>` : ""}
      <div class="lg-dtxt">Each name is an input of its type; values of two types never meet - num_cast&lt;To, From&gt;(x) converts. 0.5f is an f32, 0.5 an f64.</div></div>`;
  }

  commentDetails(c) {
    return `<div class="lg-dh"><i class="lg-dhc" style="background:${c.color ? lgHex(c.color) : "#5a5a5a"}"></i>Comment</div>
      <div class="lg-dsec"><div class="lg-dst">Text</div><textarea class="lg-dctext" rows="3">${lgEsc(c.text)}</textarea></div>
      <div class="lg-dsec"><div class="lg-dst">Color</div><div class="lg-swatches">${LG_COMMENT_COLORS.map(col => `<button data-col="${col}" class="${(c.color || 0) === col ? "on" : ""}" style="background:${col ? lgHex(col) : "#5a5a5a"}"></button>`).join("")}</div></div>
      <div class="lg-dtxt">Moving the comment moves the nodes inside it. Drag its corner to resize.</div>
      <div class="lg-dacts"><button data-act="delete" class="danger">Delete Comment</button></div>`;
  }

  variableDetails(v) {
    const live = this.trace?.variables?.[v.name];
    const list = lgIsList(v.type), of = this.enumOf(v.type), parts = this.partsEditor(v.type, v.value);
    const val = list ? `<span class="lg-dim">${Array.isArray(v.value) && v.value.length ? v.value.length + (v.value.length === 1 ? " item" : " items") : "empty"}</span>`
      : lgIsKeyed(v.type) ? `<span class="lg-dim">${Array.isArray(v.value) && v.value.length ? v.value.length + (v.value.length === 1 ? " entry" : " entries") : "empty"}</span>`
      : parts ? `<span class="lg-dim">${lgEsc(lgTypeName(v.type))}: its fields</span>`
      : of ? `<select data-vk="value">${of.values.map((name, k) => `<option value="${k}"${k === v.value ? " selected" : ""}>${lgEsc(name)}</option>`).join("")}</select>`
      : v.type === "bool" ? `<input type="checkbox" data-vk="value"${v.value ? " checked" : ""}>`
      : lgIsVec(v.type) ? `<input data-vk="value" value="${lgEsc((v.value || lgVecZero(v.type)).join(", "))}">`
      : v.type === "actor" ? `<span class="lg-dim">none (set it while playing)</span>`
      : (bad => `<input data-vk="value"${bad ? ' class="lg-bad"' : ""} value="${lgEsc(bad ? bad.text : lgNumText(v.value, v.type))}" title="${lgEsc(bad ? bad.error : lgTypeLabel(v.type))}" spellcheck="false">`)(this.fieldErrors?.get("var:" + v.name));
    const refs = this.data.counts?.variables?.[v.name] || 0;
    return `<div class="lg-dh"><i class="lg-pill big" style="--c:${lgColor(v.type)}"></i>${lgEsc(v.name)}</div><div class="lg-dsub">Variable</div>
      <div class="lg-dsec"><div class="lg-dst">Variable</div>
        <div class="lg-drow"><label>Name</label><div><input data-vk="name" value="${lgEsc(v.name)}" spellcheck="false"></div></div>
        <div class="lg-drow"><label>Type</label><div><select data-vk="type">${this.typeOptions(v.type)}</select></div></div>
        ${lgIsKeyed(v.type) ? `<div class="lg-drow"><label title="A map holds a value under each key, a set holds keys - in the order the keys came (in C++: Map&lt;Int, Float&gt;, Set&lt;Text&gt;)">${v.type.startsWith("map") ? "Keys, Values" : "Keys"}</label><div>${this.keyedChoices(v.type, "vk")}</div></div>` : ""}
        ${lgIsList(v.type) ? `<div class="lg-drow"><label>Length</label><div><input data-vk="count" type="number" min="0" max="65536" step="1" value="${v.count || 0}" title="A list of a fixed length always has that many entries (in C++: Fixed&lt;Float, 16&gt; - std::array). 0: a list of any length."></div></div>` : ""}
        <div class="lg-drow"><label>Constant</label><div><label class="lg-check" title="A constant is read like a variable and never changed: no Set, no Add, no step that changes a list (in C++: KERN_CONST). A library has only constants."><input type="checkbox" data-vk="const"${v.const ? " checked" : ""}></label></div></div>
      </div>
      <div class="lg-dsec"><div class="lg-dst">Default Value</div><div class="lg-drow"><label>${lgEsc(v.name)}</label><div>${val}</div></div>
        ${parts ? `<div class="lg-lsub lg-vsub" data-var="${lgEsc(v.name)}">${parts}</div>` : list ? `<div class="lg-lsub" data-var="${lgEsc(v.name)}">${lgListEditor(v.type, v.value, this.data)}</div>` : ""}
        ${live !== undefined ? `<div class="lg-drow"><label>While playing</label><div class="lg-live">${lgEsc(lgValueText(live, v.type, this.data))}</div></div>` : ""}</div>
      <div class="lg-dsec"><div class="lg-dst">References</div><div class="lg-dtxt">${refs} node${refs === 1 ? "" : "s"} use${refs === 1 ? "s" : ""} ${lgEsc(v.name)}.</div></div>
      <div class="lg-dacts"><button data-act="get">Add Get</button><button data-act="set">Add Set</button><button data-act="refs">Find</button><button data-act="delete" class="danger">Delete</button></div>`;
  }

  functionDetails(f) {
    const value = p => this.enumOf(p.type) && !lgIsList(p.type) ? `<select data-pf="value" class="lg-fval" title="Default">${this.enumOf(p.type).values.map((name, k) => `<option value="${k}"${k === p.value ? " selected" : ""}>${lgEsc(name)}</option>`).join("")}</select>`
      : lgIsList(p.type) ? `<span class="lg-dim lg-fval" title="Default">${Array.isArray(p.value) && p.value.length ? p.value.length + " it." : "empty"}</span>`
      : this.structOf(p.type) ? `<span class="lg-dim lg-fval" title="Default: ${lgEsc(lgValueText(p.value, p.type, this.data))}">fields</span>`
      : p.type === "bool" ? `<input type="checkbox" data-pf="value"${p.value ? " checked" : ""} title="Default">`
      : p.type === "actor" ? `<span class="lg-dim">none</span>`
      : `<input data-pf="value" class="lg-fval" value="${lgEsc(lgIsVec(p.type) ? (p.value || lgVecZero(p.type)).join(", ") : p.type === "text" ? (p.value ?? "") : lgNumText(p.value, p.type))}" title="Default (${lgEsc(lgTypeLabel(p.type))})" spellcheck="false">`;
    const rows = (list, side) => list.map((p, i) => `<div class="lg-frow" data-side="${side}" data-pin="${lgEsc(p.name)}">
        <i class="lg-pill" style="--c:${lgColor(p.type)}"></i><input data-pf="name" class="lg-fname" value="${lgEsc(p.name)}" spellcheck="false" title="Name">
        <select data-pf="type" title="Type">${this.typeOptions(p.type)}</select>${this.keyedChoices(p.type, "pf")}${lgIsList(p.type) ? `<input data-pf="count" class="lg-fcount" type="number" min="0" max="65536" step="1" value="${p.count || 0}" title="Length. A list of a fixed length always has that many entries (in C++: Fixed&lt;Float, 16&gt; - std::array). 0: a list of any length.">` : ""}${side === "in" ? `<select data-pf="ref" class="lg-fref" title="How the function takes it: its value - or the place the call names, to change it (&amp;) or to read it where it stands (const &amp;). Nothing is copied for a reference.">${[["", "value"], ["ref", "&"], ["const", "const &"]].map(([v, l]) => `<option value="${v}"${v === (p.ref === "const" ? "const" : p.ref ? "ref" : "") ? " selected" : ""}>${l}</option>`).join("")}</select>` : ""}${side === "in" && p.ref ? "" : value(p)}
        ${side === "local" || (side === "in" && p.ref) ? `<button data-pf="get" title="Add a Get node">Get</button>${side === "in" && p.ref === "const" ? "" : `<button data-pf="set" title="Add a Set node">Set</button>`}` : ""}<button data-pf="up" title="Move up"${i === 0 ? " disabled" : ""}>↑</button><button data-pf="remove" title="Remove">×</button></div>` +
        (this.structOf(p.type) || lgIsKeyed(p.type) ? `<div class="lg-lsub lg-vsub" data-side="${side}" data-fpin="${lgEsc(p.name)}">${this.partsEditor(p.type, p.value)}</div>`
          : lgIsList(p.type) ? `<div class="lg-lsub" data-side="${side}" data-fpin="${lgEsc(p.name)}">${lgListEditor(p.type, p.value, this.data)}</div>` : "")).join("") ||
      `<div class="lg-none">${side === "in" ? "No inputs" : side === "out" ? "No outputs" : "No local variables"}</div>`;
    const refs = this.data.counts?.calls?.[f.name] || 0;
    const ext = !!f.external;
    return `<div class="lg-dh"><i class="lg-dhc" style="background:#6d3fc4"></i>${lgEsc(f.name)}</div><div class="lg-dsub">${ext ? "Function of another Blueprint" : "Function"}</div>
      <div class="lg-dsec"><div class="lg-dst">Function</div>
        <div class="lg-drow"><label>Name</label><div><input data-fk="name" value="${lgEsc(f.name)}" spellcheck="false"></div></div>
        <div class="lg-drow"><label title="A function another actor's Blueprint (or the Level's) has: this Blueprint only says what it looks like and calls it on an actor. It has no body here.">Of another Blueprint</label><div><input type="checkbox" data-fk="external"${ext ? " checked" : ""}></div></div>
        ${ext ? "" : `<div class="lg-drow"><label title="A pure function only computes: it has no exec pins where it is called and runs whenever its outputs are read">Pure</label><div><input type="checkbox" data-fk="pure"${f.pure ? " checked" : ""}></div></div>`}
        ${ext || !(f.overrides || this.data?.implements) ? "" : `<div class="lg-drow"><label title="A function of the interface of the engine this Blueprint implements (KERN_OVERRIDE): the engine calls it. A function of the interface's name must say so.">Overrides ${lgEsc(this.data?.implements || "")}</label><div><input type="checkbox" data-fk="overrides"${f.overrides ? " checked" : ""}></div></div>`}
        <div class="lg-drow"><label>Description</label><div><input data-fk="help" value="${lgEsc(f.help || "")}"></div></div>
      </div>
      <div class="lg-dsec"><div class="lg-dst">Inputs</div>${rows(f.inputs, "in")}<div class="lg-dacts"><button data-act="fn-in">+ Input</button></div></div>
      <div class="lg-dsec"><div class="lg-dst">Outputs</div>${rows(f.outputs, "out")}<div class="lg-dacts"><button data-act="fn-out">+ Output</button></div></div>
      ${ext ? "" : `<div class="lg-dsec"><div class="lg-dst" title="Variables of the function alone: every call starts with their defaults">Local Variables</div>${rows(f.locals || [], "local")}<div class="lg-dacts"><button data-act="fn-local">+ Local Variable</button></div></div>`}
      <div class="lg-dsec"><div class="lg-dst">References</div><div class="lg-dtxt">${refs} call${refs === 1 ? "" : "s"} of ${lgEsc(f.name)} in this Blueprint. ${ext ? "The function is another Blueprint's: Call on Actor runs it on Target's Blueprint, or on the Level's when Target is empty."
        : "The function starts at its Function Entry node and ends at a Return node."}</div></div>
      <div class="lg-dacts">${ext ? "" : `<button data-act="fn-call">Add Call</button>`}<button data-act="fn-call-on" title="Calls this function on another actor's Blueprint">Call on Actor</button>${ext ? "" : `<button data-act="fn-return">Add Return</button><button data-act="fn-entry" title="Its graph: the function's own sheet, at its entry">Open Graph</button>`}<button data-act="delete" class="danger">Delete</button></div>`;
  }

  enumDetails(e) {
    const of = t => t === e.name || t === e.name + "_list";
    const vars = (this.data.variables || []).filter(v => of(v.type)).length;
    const nodes = (this.data.counts?.types?.[e.name] || 0) + (this.data.counts?.types?.[e.name + "_list"] || 0);
    const rows = e.values.map((name, i) => `<div class="lg-frow lg-erow" data-index="${i}"><em>${i}</em>
        <input data-ev="name" class="lg-fname" value="${lgEsc(name)}" spellcheck="false" title="The value's name">
        <button data-ev="up" title="Move up"${i === 0 ? " disabled" : ""}>↑</button><button data-ev="down" title="Move down"${i === e.values.length - 1 ? " disabled" : ""}>↓</button>
        <button data-ev="remove" title="Remove this value"${e.values.length === 1 ? " disabled" : ""}>×</button></div>`).join("");
    return `<div class="lg-dh"><i class="lg-pill big" style="--c:${LG_ENUM_COLOR}"></i>${lgEsc(e.name)}</div><div class="lg-dsub">${e.project ? "Enum of the project" : "Enum"}</div>
      <div class="lg-dsec"><div class="lg-dst">Enum</div>
        <div class="lg-drow"><label>Name</label><div><input data-ek="name" value="${lgEsc(e.name)}" spellcheck="false"></div></div>
        <div class="lg-drow"><label>Description</label><div><input data-ek="help" value="${lgEsc(e.help || "")}"></div></div>
        <div class="lg-drow"><label title="A type of the project: every Blueprint of this level that has it has it the same, and a change here changes it in all of them. A function another Blueprint calls can take and give it.">Of the project</label><div><input type="checkbox" data-ek="project"${e.project ? " checked" : ""}></div></div>
      </div>
      <div class="lg-dsec"><div class="lg-dst">Values</div>${rows}<div class="lg-dacts"><button data-act="enum-value">+ Value</button></div>
        <div class="lg-dtxt">A variable or a pin of this enum holds one of these values. Moving a value keeps what is set and wired with it; removing one turns what was that value into the first.</div></div>
      <div class="lg-dsec"><div class="lg-dst">References</div><div class="lg-dtxt">${vars} variable${vars === 1 ? "" : "s"} and ${nodes} node${nodes === 1 ? "" : "s"} are of ${lgEsc(e.name)}.</div></div>
      <div class="lg-dacts"><button data-act="enum-switch">Add Switch</button><button data-act="enum-var">New Variable</button><button data-act="enum-refs">Find</button><button data-act="delete" class="danger">Delete</button></div>`;
  }

  structDetails(s) {
    const of = t => t === s.name || t === s.name + "_list";
    const vars = (this.data.variables || []).filter(v => of(v.type)).length;
    const nodes = (this.data.counts?.types?.[s.name] || 0) + (this.data.counts?.types?.[s.name + "_list"] || 0);
    const without = [s.name, ...this.structsHolding(s.name)];
    // a field's default: in the row for a plain value, below it for a list or a struct
    const value = f => this.enumOf(f.type) && !lgIsList(f.type) ? `<select data-sf="value" class="lg-fval" title="Default">${this.enumOf(f.type).values.map((name, k) => `<option value="${k}"${k === f.value ? " selected" : ""}>${lgEsc(name)}</option>`).join("")}</select>`
      : lgIsList(f.type) ? `<span class="lg-dim lg-fval" title="Default">${Array.isArray(f.value) && f.value.length ? f.value.length + " it." : "empty"}</span>`
      : this.structOf(f.type) ? `<span class="lg-dim lg-fval" title="Default: ${lgEsc(lgValueText(f.value, f.type, this.data))}">fields</span>`
      : f.type === "bool" ? `<input type="checkbox" data-sf="value"${f.value ? " checked" : ""} title="Default">`
      : f.type === "actor" ? `<span class="lg-dim">none</span>`
      : `<input data-sf="value" class="lg-fval" value="${lgEsc(lgIsVec(f.type) ? (f.value || lgVecZero(f.type)).join(", ") : f.type === "text" ? (f.value ?? "") : lgNumText(f.value, f.type))}" title="Default (${lgEsc(lgTypeLabel(f.type))})" spellcheck="false">`;
    const rows = s.fields.map((f, i) => `<div class="lg-frow lg-srow" data-field="${lgEsc(f.name)}">
        <i class="lg-pill" style="--c:${lgColor(f.type)}"></i><input data-sf="name" class="lg-fname" value="${lgEsc(f.name)}" spellcheck="false" title="The field's name">
        <select data-sf="type" title="Type">${this.typeOptions(f.type, without)}</select>${this.keyedChoices(f.type, "sf", without)}${lgIsList(f.type) ? `<input data-sf="count" class="lg-fcount" type="number" min="0" max="65536" step="1" value="${f.count || 0}" title="Length. A list of a fixed length always has that many entries (in C++: Fixed&lt;Float, 16&gt; - std::array). 0: a list of any length.">` : ""}${value(f)}
        <button data-sf="up" title="Move up"${i === 0 ? " disabled" : ""}>↑</button><button data-sf="down" title="Move down"${i === s.fields.length - 1 ? " disabled" : ""}>↓</button>
        <button data-sf="remove" title="Remove this field"${s.fields.length === 1 ? " disabled" : ""}>×</button></div>` +
        (this.structOf(f.type) || lgIsKeyed(f.type) ? `<div class="lg-lsub lg-vsub" data-sfield="${lgEsc(f.name)}">${this.partsEditor(f.type, f.value)}</div>`
          : lgIsList(f.type) ? `<div class="lg-lsub" data-sfield="${lgEsc(f.name)}">${lgListEditor(f.type, f.value, this.data)}</div>` : "")).join("");
    return `<div class="lg-dh"><i class="lg-pill big" style="--c:${LG_STRUCT_COLOR}"></i>${lgEsc(s.name)}</div><div class="lg-dsub">${s.project ? "Struct of the project" : "Struct"}</div>
      <div class="lg-dsec"><div class="lg-dst">Struct</div>
        <div class="lg-drow"><label>Name</label><div><input data-stk="name" value="${lgEsc(s.name)}" spellcheck="false"></div></div>
        <div class="lg-drow"><label>Description</label><div><input data-stk="help" value="${lgEsc(s.help || "")}"></div></div>
        <div class="lg-drow"><label title="A type of the project: every Blueprint of this level that has it has it the same, and a change here changes it in all of them. A function another Blueprint calls can take and give it.">Of the project</label><div><input type="checkbox" data-stk="project"${s.project ? " checked" : ""}></div></div>
      </div>
      <div class="lg-dsec"><div class="lg-dst">Fields</div>${rows}<div class="lg-dacts"><button data-act="struct-field">+ Field</button></div>
        <div class="lg-dtxt">A variable or a pin of this struct holds a value for each field. Make gives one from its fields, Break gives its fields, Set Field changes one of a variable. A renamed field keeps its values and wires; a removed one takes them along.</div></div>
      <div class="lg-dsec"><div class="lg-dst">References</div><div class="lg-dtxt">${vars} variable${vars === 1 ? "" : "s"} and ${nodes} node${nodes === 1 ? "" : "s"} are of ${lgEsc(s.name)}.</div></div>
      <div class="lg-dacts"><button data-act="struct-make">Add Make</button><button data-act="struct-break">Add Break</button><button data-act="struct-var">New Variable</button><button data-act="struct-refs">Find</button><button data-act="delete" class="danger">Delete</button></div>`;
  }

  transitionDetails(m, t) {
    const vars = (this.data.variables || []).filter(v => v.type === "bool");
    return `<div class="lg-dh">Transition</div><div class="lg-dsub">${lgEsc(m.states.find(s => s.id === t.from)?.name || "Any State")} → ${lgEsc(m.states.find(s => s.id === t.to)?.name || "?")}</div>
      <div class="lg-dsec"><div class="lg-dst">Rule</div>
        <div class="lg-drow"><label>When</label><div><select data-tk="trigger">${[["event", "an event is called"], ["timer", "time in the state passed"], ["condition", "a bool variable is true"], ["auto", "immediately"]]
          .map(([v, l]) => `<option value="${v}"${v === t.trigger ? " selected" : ""}>${l}</option>`).join("")}</select></div></div>
        ${t.trigger === "event" ? `<div class="lg-drow"><label>Event</label><div><input data-tk="event" value="${lgEsc(t.event || "")}" list="lgTrEv"><datalist id="lgTrEv">${(this.data.events || []).map(e => `<option value="${lgEsc(e)}">`).join("")}</datalist></div></div>` : ""}
        ${t.trigger === "timer" ? `<div class="lg-drow"><label>Seconds</label><div><input data-tk="seconds" value="${t.seconds ?? 1}" inputmode="decimal"></div></div>` : ""}
        ${t.trigger === "condition" ? `<div class="lg-drow"><label>Variable</label><div><select data-tk="variable">${vars.map(v => `<option${v.name === t.variable ? " selected" : ""}>${lgEsc(v.name)}</option>`).join("")}</select></div></div>` : ""}
        <div class="lg-drow"><label>Label</label><div><input data-tk="label" value="${lgEsc(t.label || "")}" placeholder="(automatic)"></div></div>
      </div>
      <div class="lg-dacts"><button data-act="delete" class="danger">Delete Transition</button></div>`;
  }

  stateDetails(m, s) {
    return `<div class="lg-dh">${lgEsc(s.name)}</div><div class="lg-dsub">State of ${lgEsc(m.name)}</div>
      <div class="lg-dsec"><div class="lg-drow"><label>Name</label><div><input data-sk="name" value="${lgEsc(s.name)}" spellcheck="false"></div></div>
        <div class="lg-drow"><label>Initial state</label><div><input type="checkbox" data-sk="initial"${s.initial ? " checked disabled" : ""}></div></div></div>
      <div class="lg-dtxt">Graph events On State Entered / On State Left run when the machine switches. Drag the + handle to another state for a transition.</div>
      <div class="lg-dacts"><button data-act="anyto">From Any State</button><button data-act="delete" class="danger">Delete State</button></div>`;
  }

  graphDetails() {
    const d = this.data;
    const m = this.machine;
    if (m) return `<div class="lg-dh">${lgEsc(m.name)}</div><div class="lg-dsub">State machine</div>
      <div class="lg-dtxt">${m.states.length} states, ${m.transitions.length} transitions. Double-click empty space for a new state; select a transition arrow to edit its rule.</div>
      <div class="lg-dacts"><button data-act="rename-m">Rename</button><button data-act="delete-m" class="danger">Delete</button></div>`;
    return `<div class="lg-dh">${lgEsc(d.ownerName)}</div><div class="lg-dsub">${d.program ? (d.library ? "Function Library of the project" : "Blueprint of the project" + (d.implements ? " · " + lgEsc(d.implements) : "")) : d.owner ? (d.library ? "Function Library (actor)" : "Actor Blueprint") : "Level Blueprint"}</div>
      <div class="lg-dtxt">${d.counts?.nodes ?? (d.nodes || []).length} nodes · ${d.counts?.links ?? (d.links || []).length} wires · ${(d.variables || []).length} variables. Select a node, a variable or a comment to edit it here.</div>
      <div class="lg-dsec"><div class="lg-dst">Shortcuts</div><table class="lg-keys">
        <tr><td>Right-click / long press</td><td>Add node</td></tr><tr><td>Drag pin</td><td>Wire (empty space: nodes that fit)</td></tr>
        <tr><td>Alt+click</td><td>Break wire</td></tr><tr><td>Ctrl+drag pin</td><td>Move wires</td></tr><tr><td>Double-click wire</td><td>Reroute knot</td></tr>
        <tr><td>B / S / D + click</td><td>Branch / Sequence / Delay</td></tr><tr><td>C</td><td>Comment selection</td></tr><tr><td>Q</td><td>Straighten</td></tr>
        <tr><td>F / Home</td><td>Frame selection / all</td></tr><tr><td>Ctrl+F</td><td>Find</td></tr><tr><td>F7</td><td>Compile</td></tr></table></div>`;
  }

  bindDetails(node, box, m, state, trans, variable, fn, en, st) {
    const b = this.el.dbody;
    this.bindInputs(b);
    for (const f of b.querySelectorAll("input, select, textarea")) f.addEventListener("keydown", e => { e.stopPropagation(); if (e.key === "Enter" && f.tagName !== "TEXTAREA") f.blur(); });
    const act = (name, fn) => { const x = b.querySelector(`[data-act="${name}"]`); if (x) x.onclick = fn; };
    const ids = [...this.selection];
    act("delete", () => {
      if (variable && !node && !box) { this.selVar = null; this.cmd({cmd: "logicVariable", op: "remove", name: variable.name}); return; }
      if (fn && !node && !box) { this.selFn = null; this.cmd({cmd: "logicFunction", op: "remove", name: fn.name}); return; }
      if (en && !node && !box) { if (this.cmd({cmd: "logicEnum", op: "remove", name: en.name})?.ok !== false) this.selEnum = null; return; }
      if (st && !node && !box) { if (this.cmd({cmd: "logicStruct", op: "remove", name: st.name})?.ok !== false) this.selStruct = null; return; }
      if (trans) { this.selTransition = null; this.cmd({cmd: "logicMachine", op: "removeTransition", machine: m.id, transition: trans.id}); return; }
      this.deleteSelection();
    });
    act("duplicate", () => this.duplicate());
    // (a formula's input types: the setting Types, written again from the menus)
    for (const f of b.querySelectorAll("[data-ftype]")) f.onchange = () => {
      const types = [...b.querySelectorAll("[data-ftype]")].map(x => x.value).join(" ");
      lgMark(f, this.cmd({cmd: "logicParam", node: node.id, key: "types", value: types}));
    };
    act("break", () => this.breakAll(node));
    act("comment", () => this.commentSelection());
    act("straighten", () => this.straighten());
    act("get", () => this.addAtCenter("var.get", {variable: variable.name}));
    act("set", () => this.addAtCenter("var.set", {variable: variable.name}));
    act("refs", () => this.findText(variable.name));
    // The items of lists and the fields of structs: a variable's default, a function pin's
    // default, a struct field's default, a value typed into a node. (`shown`: the value there is now.)
    for (const sub of b.querySelectorAll(".lg-lsub")) {
      const d = sub.dataset;
      const send = d.var ? value => this.cmd({cmd: "logicVariable", op: "value", name: d.var, value})
        : d.fpin && fn ? value => this.cmd({cmd: "logicFunction", name: fn.name, op: "pinValue", side: d.side, pin: d.fpin, value})
        : d.sfield && st ? value => this.cmd({cmd: "logicStruct", name: st.name, op: "fieldValue", field: d.sfield, value})
        : d.node ? value => this.cmd({cmd: "logicValue", node: +d.node, pin: d.pin, value}) : null;
      if (!send) continue;
      if (!sub.classList.contains("lg-vsub")) { lgListBind(sub.querySelector(".lg-list"), send); continue; }
      const shown = () => d.var ? this.data.variables?.find(v => v.name === d.var)?.value
        : d.fpin ? (d.side === "in" ? this.fn(fn.name)?.inputs : d.side === "local" ? this.fn(fn.name)?.locals : this.fn(fn.name)?.outputs)?.find(p => p.name === d.fpin)?.value
        : d.sfield ? this.structNamed(st.name)?.fields.find(f => f.name === d.sfield)?.value
        : this.data.nodes?.find(n => n.id === +d.node)?.inputs.find(p => p.id === d.pin)?.value;
      sub.lgData = this.data;  // (the enums of the Blueprint: a new key of a map is a value of one it does not have yet)
      lgValueBind(sub, shown, send);
    }
    if (fn) {
      const edit = c => this.cmd({cmd: "logicFunction", name: fn.name, ...c});
      act("fn-in", () => edit({op: "pinAdd", side: "in"}));
      act("fn-out", () => edit({op: "pinAdd", side: "out"}));
      act("fn-local", () => edit({op: "pinAdd", side: "local"}));
      act("fn-call", () => this.addCall(fn.name));
      act("fn-call-on", () => this.addAtCenter("func.call_on", {function: fn.name}));
      act("fn-return", () => this.addAtCenter("func.return", {function: fn.name}));
      act("fn-entry", () => this.focusFunction(fn.name));
      for (const f of b.querySelectorAll("[data-fk]")) {
        f.onchange = () => {
          const k = f.dataset.fk;
          if (k === "name") { const to = f.value.trim(); if (edit({op: "rename", to})?.ok !== false) this.selFn = to; }
          else if (k === "pure") edit({op: "pure", value: f.checked});
          else if (k === "overrides") edit({op: "overrides", value: f.checked});
          else if (k === "external") { const p = this.centerWorld(); edit({op: "external", value: f.checked, x: p.x, y: p.y}); }
          else edit({op: "help", text: f.value});
        };
      }
      for (const row of b.querySelectorAll(".lg-frow")) {
        const side = row.dataset.side, pin = row.dataset.pin;
        const def = (side === "in" ? fn.inputs : side === "local" ? fn.locals || [] : fn.outputs).find(p => p.name === pin);
        for (const f of row.querySelectorAll("[data-pf]")) {
          const k = f.dataset.pf;
          if (k === "get" || k === "set") f.onclick = () => this.addAtCenter(k === "get" ? "var.get" : "var.set", {variable: pin, scope: fn.name});
          else if (k === "remove") f.onclick = () => edit({op: "pinRemove", side, pin});
          else if (k === "up") f.onclick = () => edit({op: "pinMove", side, pin, by: -1});
          else f.onchange = () => {
            if (k === "name") edit({op: "pinRename", side, pin, to: f.value.trim()});
            else if (k === "type") edit({op: "pinType", side, pin, type: f.value});
            else if (k === "mapkey" || k === "mapvalue") edit({op: "pinType", side, pin, type: this.keyedWith(def.type, k, f.value)});
            else if (k === "count") edit({op: "pinType", side, pin, type: def.type, count: Math.max(0, Math.floor(+f.value || 0))});
            else if (k === "ref") edit({op: "pinRef", side, pin, ref: f.value});
            else lgMark(f, edit({op: "pinValue", side, pin, value: f.type === "checkbox" ? f.checked : lgIsVec(def.type) ? lgVector(f.value, def.type) : lgLiteral(def.type, f.value)}));
          };
        }
      }
    }
    if (en) {
      const edit = c => this.cmd({cmd: "logicEnum", name: en.name, ...c});
      act("enum-value", () => edit({op: "addValue"}));
      act("enum-switch", () => this.addAtCenter("flow.switch_enum", {enum: en.name}));
      act("enum-var", () => this.addVariable(en.name));
      act("enum-refs", () => this.findText(en.name));
      for (const f of b.querySelectorAll("[data-ek]")) {
        f.onchange = () => {
          if (f.dataset.ek === "help") { edit({op: "help", text: f.value}); return; }
          if (f.dataset.ek === "project") { if (edit({op: f.checked ? "share" : "local"})?.ok === false) f.checked = !f.checked; return; }
          const to = f.value.trim();
          if (edit({op: "rename", to})?.ok !== false) this.selEnum = to;
          else f.value = en.name;
        };
      }
      for (const row of b.querySelectorAll(".lg-erow")) {
        const index = +row.dataset.index;
        for (const f of row.querySelectorAll("[data-ev]")) {
          const k = f.dataset.ev;
          if (k === "name") f.onchange = () => { if (edit({op: "renameValue", index, to: f.value.trim()})?.ok === false) f.value = en.values[index]; };
          else f.onclick = () => edit(k === "remove" ? {op: "removeValue", index} : {op: "moveValue", index, by: k === "up" ? -1 : 1});
        }
      }
    }
    if (st) {
      const edit = c => this.cmd({cmd: "logicStruct", name: st.name, ...c});
      act("struct-field", () => edit({op: "addField"}));
      act("struct-make", () => this.addAtCenter("struct.make", {struct: st.name}));
      act("struct-break", () => this.addAtCenter("struct.break", {struct: st.name}));
      act("struct-var", () => this.addVariable(st.name));
      act("struct-refs", () => this.findText(st.name));
      for (const f of b.querySelectorAll("[data-stk]")) {
        f.onchange = () => {
          if (f.dataset.stk === "help") { edit({op: "help", text: f.value}); return; }
          if (f.dataset.stk === "project") { if (edit({op: f.checked ? "share" : "local"})?.ok === false) f.checked = !f.checked; return; }
          const to = f.value.trim();
          if (edit({op: "rename", to})?.ok !== false) this.selStruct = to;
          else f.value = st.name;
        };
      }
      for (const row of b.querySelectorAll(".lg-srow")) {
        const field = row.dataset.field, def = st.fields.find(x => x.name === field);
        for (const f of row.querySelectorAll("[data-sf]")) {
          const k = f.dataset.sf;
          if (k === "remove") f.onclick = () => edit({op: "removeField", field});
          else if (k === "up" || k === "down") f.onclick = () => edit({op: "moveField", field, by: k === "up" ? -1 : 1});
          else f.onchange = () => {
            if (k === "name") { if (edit({op: "renameField", field, to: f.value.trim()})?.ok === false) f.value = field; }
            else if (k === "type") { if (edit({op: "fieldType", field, type: f.value})?.ok === false) f.value = def.type; }
            else if (k === "mapkey" || k === "mapvalue") edit({op: "fieldType", field, type: this.keyedWith(def.type, k, f.value)});
            else if (k === "count") { if (edit({op: "fieldType", field, type: def.type, count: Math.max(0, Math.floor(+f.value || 0))})?.ok === false) f.value = def.count || 0; }
            else lgMark(f, edit({op: "fieldValue", field, value: f.type === "checkbox" ? f.checked : f.tagName === "SELECT" ? +f.value : lgIsVec(def.type) ? lgVector(f.value, def.type) : lgLiteral(def.type, f.value)}));
          };
        }
      }
    }
    act("anyto", () => this.cmd({cmd: "logicMachine", op: "addTransition", machine: m.id, from: 0, to: state.id}));
    act("rename-m", () => this.renameMachine(m.id));
    act("delete-m", () => this.cmd({cmd: "logicMachine", op: "remove", machine: m.id}));
    const comment = b.querySelector(".lg-dcomment");
    if (comment) comment.onchange = () => this.cmd({cmd: "logicComment", node: node.id, text: comment.value});
    const ctext = b.querySelector(".lg-dctext");
    if (ctext) ctext.onchange = () => this.cmd({cmd: "logicCommentBox", op: "edit", id: box.id, text: ctext.value});
    for (const s of b.querySelectorAll("[data-col]")) s.onclick = () => this.cmd({cmd: "logicCommentBox", op: "edit", id: box.id, color: +s.dataset.col});
    for (const f of b.querySelectorAll("[data-vk]")) {
      f.onchange = () => {
        const k = f.dataset.vk;
        if (k === "name") { if (this.cmd({cmd: "logicVariable", op: "rename", name: variable.name, to: f.value.trim()})?.ok !== false) this.selVar = f.value.trim(); }
        else if (k === "type") this.cmd({cmd: "logicVariable", op: "type", name: variable.name, type: f.value});
        else if (k === "mapkey" || k === "mapvalue") this.cmd({cmd: "logicVariable", op: "type", name: variable.name, type: this.keyedWith(variable.type, k, f.value)});
        else if (k === "count") this.cmd({cmd: "logicVariable", op: "type", name: variable.name, type: variable.type, count: Math.max(0, Math.floor(+f.value || 0))});
        else if (k === "const") this.cmd({cmd: "logicVariable", op: "constant", name: variable.name, value: f.checked});
        else {
          const value = f.type === "checkbox" ? f.checked : lgIsVec(variable.type) ? lgVector(f.value, variable.type) : lgLiteral(variable.type, f.value);
          // (refused: the field keeps what was typed, marked with the reason - also when Details is drawn again)
          const r = this.cmd({cmd: "logicVariable", op: "value", name: variable.name, value});
          this.fieldErrors ??= new Map();
          if (r?.ok === false) this.fieldErrors.set("var:" + variable.name, {text: f.value, error: r.error}); else this.fieldErrors.delete("var:" + variable.name);
          lgMark(f, r);
        }
      };
    }
    for (const f of b.querySelectorAll("[data-tk]")) {
      f.onchange = () => {
        const c = {cmd: "logicMachine", op: "editTransition", machine: m.id, transition: trans.id};
        c[f.dataset.tk] = f.dataset.tk === "seconds" ? (+f.value || 0) : f.value;
        this.cmd(c);
      };
    }
    for (const f of b.querySelectorAll("[data-sk]")) {
      f.onchange = () => {
        if (f.dataset.sk === "name") this.cmd({cmd: "logicMachine", op: "renameState", machine: m.id, state: state.id, name: f.value.trim()});
        else if (f.checked) this.cmd({cmd: "logicMachine", op: "initial", machine: m.id, state: state.id});
      };
    }
    void ids;
  }

  // ---- results (Compiler Results, Find Results) -----------------------------
  renderResults() {
    const d = this.data;
    if (!d) return;
    this.el.results.classList.toggle("open", this.resultsOpen);
    for (const b of this.host.querySelectorAll(".lg-rtabs [data-r]")) b.classList.toggle("on", b.dataset.r === this.results);
    this.host.querySelector(".lg-rfind").hidden = this.results !== "find";
    const k = JSON.stringify([this.results, this.resultsOpen, d.issues, this.results === "find" ? [this.findQuery, this.studio?.revision, d.nodes?.length, d.variables, d.comments] : 0]);
    if (k === this.resKey) return;
    this.resKey = k;
    let html = "";
    if (this.results === "compiler") {
      const issues = d.issues || [];
      html = issues.map((i, n) => `<div class="lg-res ${i.error ? "err" : "warn"}" data-node="${i.node || 0}" data-n="${n}">${lgIco(i.error ? "error" : "warn")}<span>${lgEsc(i.text)}</span></div>`).join("") ||
        `<div class="lg-res ok">${lgIco("ok")}<span>No problems. Play runs this graph as compiled machine code.</span></div>`;
    } else {
      const q = this.findQuery.trim().toLowerCase();
      if (q) {
        const hits = [];
        // (the engine finds in the whole Blueprint - also on the sheets that are not shown)
        const found = this.engine.command({cmd: "logicFind", query: q}) || {};
        for (const h of found.hits || [])
          hits.push(`<div class="lg-res" data-node="${h.node}">${lgIco(h.kind === "event" ? "event" : h.kind === "pure" ? "pure" : "action")}<span>${lgEsc(h.title)}</span><em>${lgEsc(h.sheet ? h.sheet + " · " : "")}${lgEsc(h.category || "")}</em></div>`);
        if (found.more) hits.push(`<div class="lg-res none">More than ${(found.hits || []).length} nodes match: type more</div>`);
        for (const c of d.comments || []) if (c.text.toLowerCase().includes(q)) hits.push(`<div class="lg-res" data-node="${c.id}">${lgIco("box")}<span>Comment: ${lgEsc(c.text)}</span></div>`);
        for (const v of d.variables || []) if (v.name.toLowerCase().includes(q)) hits.push(`<div class="lg-res" data-var="${lgEsc(v.name)}"><i class="lg-pill" style="--c:${lgColor(v.type)}"></i><span>Variable ${lgEsc(v.name)}</span><em>${lgEsc(lgTypeName(v.type))}</em></div>`);
        html = hits.join("") || `<div class="lg-res none">Nothing found for "${lgEsc(this.findQuery)}"</div>`;
      } else html = `<div class="lg-res none">Type to find nodes, values, comments and variables</div>`;
    }
    this.el.rlist.innerHTML = html;
    for (const r of this.el.rlist.querySelectorAll("[data-node]")) r.onclick = () => { const id = +r.dataset.node; if (id) this.focusNode(id); };
    for (const r of this.el.rlist.querySelectorAll("[data-var]")) r.onclick = () => this.selectVariable(r.dataset.var);
  }

  findText(text) {
    this.findQuery = text;
    this.el.findq.value = text;
    this.results = "find";
    this.resultsOpen = true;
    this.renderResults();
  }

  // ---- view ---------------------------------------------------------------------
  applyView() {
    const v = this.view;
    this.el.world.style.transform = `translate(${v.x}px,${v.y}px) scale(${v.zoom})`;
    const g = LG_GRID * v.zoom;
    this.el.canvas.style.backgroundSize = `${g}px ${g}px, ${g}px ${g}px, ${g * 8}px ${g * 8}px, ${g * 8}px ${g * 8}px`;
    this.el.canvas.style.backgroundPosition = `${v.x}px ${v.y}px`;
    this.el.canvas.classList.toggle("far", v.zoom < 0.5);
    const zi = LG_ZOOMS.reduce((best, z, i) => Math.abs(z - v.zoom) < Math.abs(LG_ZOOMS[best] - v.zoom) ? i : best, 0);
    this.el.zoom.textContent = zi === LG_ZOOM_ONE ? "Zoom 1:1" : `Zoom ${zi > LG_ZOOM_ONE ? "+" : ""}${zi - LG_ZOOM_ONE}`;
  }

  setZoom(z, cx, cy) {
    const v = this.view, r = this.el.canvas.getBoundingClientRect();
    z = Math.max(LG_ZOOMS[0], Math.min(LG_ZOOMS[LG_ZOOMS.length - 1], z));
    const mx = cx - r.left, my = cy - r.top;
    v.x = mx - (mx - v.x) * (z / v.zoom);
    v.y = my - (my - v.y) * (z / v.zoom);
    v.zoom = z;
    this.applyView();
  }

  toWorld(clientX, clientY) {
    const r = this.el.canvas.getBoundingClientRect(), v = this.view;
    return {x: (clientX - r.left - v.x) / v.zoom, y: (clientY - r.top - v.y) / v.zoom};
  }

  /** Frames the selection (or everything). */
  frame(selection = true) {
    const r = this.el.canvas.getBoundingClientRect();
    if (!r.width) return;
    let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    const take = (x, y, w, h) => { x0 = Math.min(x0, x); y0 = Math.min(y0, y); x1 = Math.max(x1, x + w); y1 = Math.max(y1, y + h); };
    const sel = selection && this.selection.size;
    for (const e of this.el.nodes.querySelectorAll(".lg-node, .lg-state")) {
      if (sel && !this.selection.has(+(e.dataset.id ?? e.dataset.state))) continue;
      take(parseFloat(e.style.left), parseFloat(e.style.top), e.offsetWidth, e.offsetHeight);
    }
    for (const c of this.el.cboxes.querySelectorAll(".lg-cbox")) {
      if (sel && !this.selection.has(+c.dataset.cid)) continue;
      take(parseFloat(c.style.left), parseFloat(c.style.top), c.offsetWidth, c.offsetHeight);
    }
    if (x0 > x1) return;
    const v = this.view;
    const fit = Math.min((r.width - 100) / (x1 - x0 + 1), (r.height - 100) / (y1 - y0 + 1));
    // On a phone a readable zoom wins over seeing everything: start at the graph's top left.
    v.zoom = Math.max(this.phone ? 0.75 : 0.2, Math.min(1, fit));
    const w = (x1 - x0) * v.zoom, h = (y1 - y0) * v.zoom;
    v.x = w <= r.width - 40 ? (r.width - w) / 2 - x0 * v.zoom : 24 - x0 * v.zoom;
    v.y = h <= r.height - 40 ? (r.height - h) / 2 - y0 * v.zoom : 48 - y0 * v.zoom;
    this.applyView();
  }

  /** Shows a function's sheet ("" = the events) and, once it is drawn, the node. */
  openSheet(name, node = 0) {
    this.selection.clear();
    this.selLink = null;
    this.focusAfter = node;
    this.cmd({cmd: "logicSheet", function: name});
  }

  focusNode(id) {
    const el = this.el.nodes.querySelector(`.lg-node[data-id="${id}"]`) || this.el.cboxes.querySelector(`[data-cid="${id}"]`);
    if (!el && this.data?.sheets && this.focusAfter !== id) {
      // (it stands on a sheet that is not shown: the engine shows that one, then this runs again)
      this.focusAfter = id;
      this.cmd({cmd: "logicReveal", node: id});
      return;
    }
    if (!el) return;
    const r = this.el.canvas.getBoundingClientRect(), v = this.view;
    v.zoom = 1;
    v.x = r.width / 2 - parseFloat(el.style.left) - el.offsetWidth / 2;
    v.y = r.height / 2 - parseFloat(el.style.top) - el.offsetHeight / 2;
    this.select([id]);
    this.applyView();
    el.classList.add("flash");
    setTimeout(() => el.classList.remove("flash"), 900);
  }

  centerWorld() {
    const r = this.el.canvas.getBoundingClientRect();
    return this.toWorld(r.left + r.width / 2 - 90, r.top + r.height / 2 - 40);
  }

  addAt(type, p, params, from) {
    const r = this.cmd({cmd: "logicAdd", type, x: lgSnap(p.x), y: lgSnap(p.y), params, from: from || undefined});
    if (r?.id) { this.selection = new Set([r.id]); this.selVar = this.selFn = this.selEnum = this.selStruct = null; this.selLink = null; this.markSelection(); this.renderDetails(); }
    return r;
  }

  addAtCenter(type, params) {
    const p = this.centerWorld();
    // Do not stack new nodes on top of each other.
    this.stagger = ((this.stagger || 0) + 32) % 160;
    return this.addAt(type, {x: p.x + this.stagger, y: p.y + this.stagger}, params);
  }

  // ===========================================================================
  // input
  initCanvas() {
    const c = this.el.canvas;
    c.addEventListener("wheel", e => {
      e.preventDefault();
      const px = wheelPixels(e);  // (the wheel in pixels, as every Kern page reads it)
      if (e.ctrlKey && Math.abs(px) < 50) { this.setZoom(this.view.zoom * Math.pow(1.01, -px), e.clientX, e.clientY); return; }  // pinch on a trackpad
      const v = this.view;
      let i = LG_ZOOMS.reduce((best, z, k) => Math.abs(z - v.zoom) < Math.abs(LG_ZOOMS[best] - v.zoom) ? k : best, 0);
      i = Math.max(0, Math.min(LG_ZOOMS.length - 1, i + (px < 0 ? 1 : -1)));
      this.setZoom(LG_ZOOMS[i], e.clientX, e.clientY);
    }, {passive: false});
    c.addEventListener("contextmenu", e => e.preventDefault());
    c.addEventListener("pointerdown", e => this.onDown(e));
    c.addEventListener("pointermove", e => this.onMove(e));
    c.addEventListener("pointerup", e => this.onUp(e));
    c.addEventListener("pointercancel", e => this.onUp(e, true));
    c.addEventListener("dragover", e => { if (["text/x-kern-var", "text/x-kern-event", "text/x-kern-function"].some(t => e.dataTransfer.types.includes(t))) e.preventDefault(); });
    c.addEventListener("drop", e => {
      const v = e.dataTransfer.getData("text/x-kern-var"), ev = e.dataTransfer.getData("text/x-kern-event"), fn = e.dataTransfer.getData("text/x-kern-function");
      if (!v && !ev && !fn) return;
      e.preventDefault();
      const p = this.toWorld(e.clientX, e.clientY);
      if (fn) { this.addAt(this.fn(fn)?.pure ? "func.pure" : "func.call", p, {function: fn}); return; }
      if (ev) { this.addAt(e.ctrlKey || e.metaKey ? "flow.call" : "event.custom", p, {name: ev}); return; }
      if (e.ctrlKey || e.metaKey) this.addAt("var.get", p, {variable: v});
      else if (e.altKey) this.addAt("var.set", p, {variable: v});
      else this.studio.openMenu([{header: v}, {label: "Get " + v, run: () => this.addAt("var.get", p, {variable: v})}, {label: "Set " + v, run: () => this.addAt("var.set", p, {variable: v})}], e.clientX, e.clientY);
    });
    c.addEventListener("keydown", e => this.onKey(e, true));
    c.addEventListener("keyup", e => this.onKey(e, false));
    c.addEventListener("blur", () => this.keysDown.clear());
    new ResizeObserver(() => { if (this.data && !this.host.hidden) this.applyView(); }).observe(c);
  }

  onKey(e, down) {
    if (e.target.matches("input, select, textarea")) return;
    const k = e.key.toLowerCase();
    if (!down) { this.keysDown.delete(k); return; }
    // Typing while the action menu is open goes into its search.
    if (this.palette && e.key.length === 1 && !e.ctrlKey && !e.metaKey) {
      const q = this.palette.querySelector(".lg-pal-q");
      q.focus();
      q.value += e.key;
      q.dispatchEvent(new Event("input"));
      e.preventDefault();
      return;
    }
    const mod = e.ctrlKey || e.metaKey;
    const ids = [...this.selection];
    const machine = this.machine;
    if (!mod && !e.altKey && !e.shiftKey && LG_QUICK[k] && !machine) { this.keysDown.add(k); e.preventDefault(); return; }  // B / S / D ... + click
    if (k === "delete" || k === "backspace") {
      if (this.selLink) { this.cmd({cmd: "logicDisconnect", link: this.selLink}); this.selLink = null; }
      else if (this.selTransition && machine) { this.cmd({cmd: "logicMachine", op: "removeTransition", machine: machine.id, transition: this.selTransition}); this.selTransition = null; }
      else if (ids.length) this.deleteSelection();
    } else if (mod && (k === "c" || k === "x") && ids.length && !machine) {
      const r = this.engine.command({cmd: "logicCopy", ids});
      if (r?.text) { this.clip = r.text; navigator.clipboard?.writeText(r.text).catch(() => {}); }
      if (k === "x") this.deleteSelection();
    } else if (mod && k === "v" && !machine) {
      const paste = text => { const p = this.lastPointer || this.centerWorld(); const r = this.cmd({cmd: "logicPaste", text, x: p.x, y: p.y}); if (r?.ids) this.select(r.ids); };
      if (navigator.clipboard?.readText) navigator.clipboard.readText().then(t => paste(t?.includes("kern-logic") ? t : this.clip || "")).catch(() => this.clip && paste(this.clip));
      else if (this.clip) paste(this.clip);
    } else if (mod && (k === "d" || k === "w") && ids.length && !machine) {
      this.duplicate();
    } else if (mod && k === "a") {
      this.select(machine ? machine.states.map(s => s.id) : [...(this.data.nodes || []).map(n => n.id), ...(this.data.comments || []).map(c => c.id)]);
    } else if (mod && k === "f") {
      this.openFind();
    } else if (k === "f7") {
      this.compile();
    } else if (k === "f9" && ids.length && !machine) {
      for (const id of ids) if (this.data.nodes?.some(n => n.id === id)) this.engine.command({cmd: "logicBreakpoint", node: id});
      this.studio.flushUi();
    } else if ((k === "f5" || k === "f8") && this.data.paused) {
      this.cmd({cmd: "pause", value: false});
    } else if (k === "f" && !mod) {
      this.frame(true);
    } else if (k === "home") {
      this.frame(false);
    } else if (k === "c" && !mod && !machine) {
      this.commentSelection();
    } else if (k === "q" && !mod && !machine) {
      this.straighten();
    } else if (e.shiftKey && !mod && ["w", "a", "s", "d"].includes(k) && ids.length > 1) {
      this.align({w: "top", a: "left", s: "bottom", d: "right"}[k]);
    } else if (k === "escape") {
      if (this.palette) this.closePalette();
      else if (this.selection.size || this.selLink) this.select([]);
      else this.cmd({cmd: "logicClose"});
    } else return;
    e.preventDefault();
    e.stopPropagation();
  }

  // ---- pointer ----------------------------------------------------------------
  onDown(e) {
    // Controls on the canvas keep their own clicks.
    if (e.target.closest(".lg-palette, .lg-empty button, .lg-fab, .lg-fit, button, input, select, textarea, label.lg-ownerbox")) return;
    this.el.canvas.focus({preventScroll: true});
    this.closePalette();
    this.touches.set(e.pointerId, {x: e.clientX, y: e.clientY});
    const touch = e.pointerType === "touch" || e.pointerType === "pen";
    if (this.touches.size === 2) {
      // Second finger: pinch zoom and two-finger pan replace what the first one started.
      this.cancelDrag();
      const [a, b] = [...this.touches.values()];
      this.drag = {kind: "pinch", d0: Math.hypot(a.x - b.x, a.y - b.y), z0: this.view.zoom, cx: (a.x + b.x) / 2, cy: (a.y + b.y) / 2, vx: this.view.x, vy: this.view.y};
      return;
    }
    if (this.touches.size > 2) return;
    // Double click / double tap (detected here: re-rendering between the two clicks replaces the
    // element under the pointer, so the browser's dblclick would not fire reliably).
    const now = performance.now(), last = this.lastDown;
    this.lastDown = {t: now, x: e.clientX, y: e.clientY, button: e.button};
    if (last && e.button === 0 && last.button === 0 && now - last.t < 380 && Math.hypot(e.clientX - last.x, e.clientY - last.y) < (touch ? 18 : 6)) {
      this.lastDown = null;
      this.drag = null;
      this.onDouble(e);
      return;
    }
    const p = this.toWorld(e.clientX, e.clientY);
    this.lastPointer = p;
    this.el.canvas.setPointerCapture?.(e.pointerId);
    const row = e.target.closest(".lg-row");
    const nodeEl = e.target.closest(".lg-node");
    const stateEl = e.target.closest(".lg-state");
    const cbox = e.target.closest(".lg-cbox");
    const hit = e.target.closest(".lg-hit");
    const tico = e.target.closest(".lg-tico");
    const quick = [...this.keysDown].find(k => LG_QUICK[k]);
    if (e.button === 0 && quick && !row && !nodeEl) {
      this.addAt(LG_QUICK[quick], p);
      return;
    }
    if (e.button === 0 && row && nodeEl) {
      const node = +nodeEl.dataset.id, dir = row.dataset.dir, pin = row.dataset.pin;
      if (e.altKey) { this.cmd({cmd: "logicDisconnect", node, pin, output: dir === "out"}); return; }
      // Ctrl+drag: pick up the pin's existing wires and move them (Blueprint).
      if ((e.ctrlKey || e.metaKey) && this.pickUpWires(node, pin, dir, e)) return;
      this.drag = {kind: "wire", node, pin, out: dir === "out", type: row.dataset.type, generic: row.dataset.generic, x0: e.clientX, y0: e.clientY, touch};
      this.highlightTargets(this.drag);
      return;
    }
    if (e.button === 0 && tico) {
      this.selTransition = +tico.dataset.t;
      this.selection.clear();
      this.markSelection();
      this.drawTransitions(this.machine);
      this.renderDetails();
      return;
    }
    if (e.button === 0 && hit) {
      const link = this.data.links[+hit.dataset.k];
      if (e.altKey) { this.cmd({cmd: "logicDisconnect", link}); return; }
      this.selection.clear();
      this.selLink = link;
      this.markSelection();
      this.drawWires();
      this.renderDetails();
      this.drag = {kind: "link", x0: e.clientX, y0: e.clientY, link, touch};
      if (touch) this.armLongPress(e, () => this.linkMenu(link, e.clientX, e.clientY));
      return;
    }
    if (stateEl && e.target.closest(".lg-handle") && e.button === 0) {
      this.drag = {kind: "transition", from: +stateEl.dataset.state, x0: e.clientX, y0: e.clientY};
      return;
    }
    if ((nodeEl || stateEl || (cbox && (e.target.closest(".lg-ch") || e.target.closest(".lg-cres")))) && e.button === 0) {
      const id = +(nodeEl ? nodeEl.dataset.id : stateEl ? stateEl.dataset.state : cbox.dataset.cid);
      if (cbox && e.target.closest(".lg-cres")) {
        const c = this.data.comments.find(x => x.id === id);
        this.select([id]);
        this.drag = {kind: "resize", id, el: cbox, w: c.w, h: c.h, x0: e.clientX, y0: e.clientY, transaction: "lgres" + Date.now()};
        return;
      }
      if (e.shiftKey || e.ctrlKey || e.metaKey) {
        if (this.selection.has(id)) this.selection.delete(id); else this.selection.add(id);
        this.select([...this.selection]);
      } else if (!this.selection.has(id)) this.select([id]);
      this.drag = {kind: "nodes", items: this.dragItems(), x0: e.clientX, y0: e.clientY, moved: false, transaction: "lgmove" + Date.now(), touch, id};
      if (touch) this.armLongPress(e, () => this.contextMenu({clientX: e.clientX, clientY: e.clientY, target: e.target}));
      return;
    }
    const pan = e.button === 1 || e.button === 2 || (touch && !this.boxMode) || (e.button === 0 && e.altKey);
    if (pan) {
      this.drag = {kind: "pan", x0: e.clientX, y0: e.clientY, vx: this.view.x, vy: this.view.y, moved: false, button: e.button, target: e.target, touch};
      if (touch) this.armLongPress(e, () => { this.drag = null; this.contextMenu({clientX: e.clientX, clientY: e.clientY, target: e.target}); });
      return;
    }
    if (e.button === 0) {
      if (!e.shiftKey && !e.ctrlKey) this.select([]);
      this.drag = {kind: "marquee", x0: e.clientX, y0: e.clientY, base: new Set(this.selection)};
    }
  }

  armLongPress(e, fn) {
    clearTimeout(this.longTimer);
    const d = this.drag;
    this.longTimer = setTimeout(() => {
      if (this.drag !== d || (d && d.moved)) return;
      if (d?.kind === "nodes") this.drag = null;
      navigator.vibrate?.(12);
      fn();
    }, 520);
  }

  cancelDrag() {
    clearTimeout(this.longTimer);
    const d = this.drag;
    this.drag = null;
    this.el.temp.innerHTML = "";
    this.el.marquee.hidden = true;
    this.clearTargets();
    if (d?.kind === "nodes" && d.moved) this.render(this.data);  // put them back
  }

  dragItems() {
    // Nodes, states and comments that move; a comment carries the nodes inside it.
    const items = new Map();
    const add = (id) => {
      if (items.has(id)) return;
      const n = this.el.nodes.querySelector(`.lg-node[data-id="${id}"], .lg-state[data-state="${id}"]`);
      if (n) { items.set(id, {id, el: n, x: parseFloat(n.style.left), y: parseFloat(n.style.top)}); return; }
      const c = this.el.cboxes.querySelector(`[data-cid="${id}"]`);
      if (!c) return;
      const cx = parseFloat(c.style.left), cy = parseFloat(c.style.top), cw = c.offsetWidth, ch = c.offsetHeight;
      items.set(id, {id, el: c, x: cx, y: cy});
      for (const [nid, p] of this.nodePos) if (p.x >= cx && p.y >= cy && p.x + p.w <= cx + cw && p.y + p.h <= cy + ch) add(nid);
    };
    for (const id of this.selection) add(id);
    return [...items.values()];
  }

  pickUpWires(node, pin, dir, e) {
    const links = (this.data.links || []).filter(([f, o, t, i]) => dir === "in" ? t === node && i === pin : f === node && o === pin);
    if (!links.length) return false;
    // Keep the far ends; the wires follow the pointer until dropped on another pin.
    const ends = links.map(([f, o, t, i]) => dir === "in" ? {node: f, pin: o, out: true} : {node: t, pin: i, out: false});
    const transaction = "lgrewire" + Date.now();
    for (const l of links) this.engine.command({cmd: "logicDisconnect", link: l, transaction});
    this.studio.flushUi();
    const type = (this.data.nodes.find(n => n.id === ends[0].node)?.[ends[0].out ? "outputs" : "inputs"] || []).find(p => p.id === ends[0].pin)?.type || "exec";
    this.drag = {kind: "wire", node: ends[0].node, pin: ends[0].pin, out: ends[0].out, type, ends, transaction, x0: e.clientX, y0: e.clientY};
    this.highlightTargets(this.drag);
    return true;
  }

  onMove(e) {
    if (this.touches.has(e.pointerId)) this.touches.set(e.pointerId, {x: e.clientX, y: e.clientY});
    const d = this.drag;
    this.lastPointer = this.toWorld(e.clientX, e.clientY);
    if (!d) return;
    const z = this.view.zoom;
    const far = Math.abs(e.clientX - (d.x0 ?? e.clientX)) + Math.abs(e.clientY - (d.y0 ?? e.clientY)) > (d.touch ? 8 : 3);
    if (far) clearTimeout(this.longTimer);
    if (d.kind === "pinch") {
      const [a, b] = [...this.touches.values()];
      if (!a || !b) return;
      const dist = Math.hypot(a.x - b.x, a.y - b.y), cx = (a.x + b.x) / 2, cy = (a.y + b.y) / 2;
      const v = this.view, r = this.el.canvas.getBoundingClientRect();
      const z1 = Math.max(LG_ZOOMS[0], Math.min(LG_ZOOMS[LG_ZOOMS.length - 1], d.z0 * dist / Math.max(1, d.d0)));
      // Keep the world point under the first centre under the current centre.
      const wx = (d.cx - r.left - d.vx) / d.z0, wy = (d.cy - r.top - d.vy) / d.z0;
      v.zoom = z1;
      v.x = cx - r.left - wx * z1;
      v.y = cy - r.top - wy * z1;
      this.applyView();
    } else if (d.kind === "pan") {
      if (far) d.moved = true;
      this.view.x = d.vx + e.clientX - d.x0;
      this.view.y = d.vy + e.clientY - d.y0;
      this.applyView();
    } else if (d.kind === "nodes") {
      if (!far && !d.moved) return;
      d.moved = true;
      const dx = (e.clientX - d.x0) / z, dy = (e.clientY - d.y0) / z;
      for (const it of d.items) {
        const nx = lgSnap(it.x + dx), ny = lgSnap(it.y + dy);
        it.el.style.left = nx + "px";
        it.el.style.top = ny + "px";
        const p = this.nodePos.get(it.id);
        if (p) { p.x = nx; p.y = ny; }
      }
      if (this.data.view === "graph") this.drawWires();
      else if (this.machine) this.drawTransitions(this.machine);
    } else if (d.kind === "resize") {
      d.moved = true;
      d.el.style.width = Math.max(96, lgSnap(d.w + (e.clientX - d.x0) / z)) + "px";
      d.el.style.height = Math.max(64, lgSnap(d.h + (e.clientY - d.y0) / z)) + "px";
    } else if (d.kind === "link") {
      if (far) d.moved = true;
    } else if (d.kind === "wire" || d.kind === "transition") {
      if (far) d.moved = true;
      const r = this.el.canvas.getBoundingClientRect(), v = this.view;
      const b = {x: e.clientX - r.left, y: e.clientY - r.top};
      let path = "";
      if (d.kind === "wire") {
        const starts = d.ends ? d.ends : [{node: d.node, pin: d.pin, out: d.out}];
        for (const s of starts) {
          const pt = this.pinPoint(s.node, s.pin, s.out ? "out" : "in");
          const a = pt ? {x: pt.x * z + v.x, y: pt.y * z + v.y} : {x: d.x0 - r.left, y: d.y0 - r.top};
          path += `<path d="${s.out ? this.wirePath(a, b) : this.wirePath(b, a)}" stroke="${lgColor(d.type)}" class="lg-wire${d.type === "exec" ? " exec" : ""} temp"/>`;
        }
        const target = document.elementFromPoint(e.clientX, e.clientY)?.closest?.(".lg-row");
        for (const h of this.el.nodes.querySelectorAll(".lg-row.hover")) h.classList.remove("hover");
        if (target && this.fits(d, target)) target.classList.add("hover");
      } else {
        const sr = this.stateRect(d.from);
        const a = sr ? {x: (sr.x + sr.w / 2) * z + v.x, y: (sr.y + sr.h / 2) * z + v.y} : {x: d.x0 - r.left, y: d.y0 - r.top};
        path = `<path d="M${a.x},${a.y}L${b.x},${b.y}" class="lg-trans temp"/>`;
      }
      this.el.temp.innerHTML = path;
    } else if (d.kind === "marquee") {
      const r = this.el.canvas.getBoundingClientRect();
      const x = Math.min(d.x0, e.clientX) - r.left, y = Math.min(d.y0, e.clientY) - r.top, w = Math.abs(e.clientX - d.x0), h = Math.abs(e.clientY - d.y0);
      Object.assign(this.el.marquee.style, {left: x + "px", top: y + "px", width: w + "px", height: h + "px"});
      this.el.marquee.hidden = w + h < 4;
    }
  }

  fits(d, row) {
    if (!row || row.dataset.dir === (d.out ? "out" : "in")) return false;
    const other = +row.closest(".lg-node")?.dataset.id;
    if (!other || other === d.node) return false;
    const from = d.out ? d.type : row.dataset.type, to = d.out ? row.dataset.type : d.type;
    if ((from === "exec") !== (to === "exec")) return false;
    if (from === to) return true;
    // an object of the engine goes where one of its class is wanted (from === to, above) - nowhere else
    if (lgIsObject(from) || lgIsObject(to)) return false;
    // a generic node nothing is wired to yet takes the wire's type (Select, Reroute, the list nodes)
    const takes = (generic, t) => !!generic && generic.split(" ").includes(t);
    if (takes(d.out ? row.dataset.generic : d.generic, from) || takes(d.out ? d.generic : row.dataset.generic, to)) return true;
    if (!lgBuiltin(from) || !lgBuiltin(to)) return false;  // an enum's value goes where its own enum is wanted, nowhere else (a map, a set: where its own keys and values are)
    // (no wire converts: a value goes where its own type is wanted. Where a node converts it - Cast, To Text, List to
    // Text, Make Vector -, the pin lights in its own way: dropped there, the engine puts that node on the wire)
    const number = t => lgIsNumber(t) || t === "bool";
    if ((number(from) && number(to)) || (number(from) && to === "text") || (lgIsList(from) && to === "text") || (lgIsNumber(from) && lgIsVec(to))) return "convert";
    return false;
  }

  /** What a wire did, said: the node the engine put on it to convert ("f32 → i64"), and what that can change. */
  saidConnect(r) {
    if (r?.ok === false && r.error) this.studio.toast(r.error);
    else if (r?.inserted) this.studio.toast("On the wire: " + r.title + (r.loss ? " - can change a value: " + r.loss : ""));
  }

  highlightTargets(d) {
    this.el.nodes.classList.add("wiring");
    for (const row of this.el.nodes.querySelectorAll(".lg-row")) { const f = this.fits(d, row); row.classList.toggle("can", !!f); row.classList.toggle("conv", f === "convert"); }
  }
  clearTargets() {
    this.el.nodes.classList.remove("wiring");
    for (const row of this.el.nodes.querySelectorAll(".lg-row.can, .lg-row.hover, .lg-row.conv")) row.classList.remove("can", "hover", "conv");
  }

  onUp(e, cancelled = false) {
    this.touches.delete(e.pointerId);
    clearTimeout(this.longTimer);
    const d = this.drag;
    if (d?.kind === "pinch") { if (this.touches.size === 0) this.drag = null; return; }
    this.drag = null;
    this.el.temp.innerHTML = "";
    this.el.marquee.hidden = true;
    this.clearTargets();
    if (!d || cancelled) return;
    if (d.kind === "pan") {
      if (!d.moved && d.button === 2) this.contextMenu({clientX: e.clientX, clientY: e.clientY, target: d.target});
      else if (!d.moved && d.touch) { if (this.selection.size || this.selLink) this.select([]); }
      return;
    }
    if (d.kind === "nodes") {
      if (d.moved) {
        const moves = d.items.map(it => ({id: it.id, x: parseFloat(it.el.style.left), y: parseFloat(it.el.style.top)}));
        this.cmd({cmd: "logicMove", moves, transaction: d.transaction});
      } else if (!e.shiftKey && !e.ctrlKey && !e.metaKey) {
        this.select([d.id]);  // a click on one of several selected nodes selects only it
        if (this.phone && d.touch) this.renderDetails();
      }
      return;
    }
    if (d.kind === "resize") {
      if (d.moved) {
        const c = this.data.comments.find(x => x.id === d.id);
        this.cmd({cmd: "logicMove", moves: [{id: d.id, x: c.x, y: c.y, w: parseFloat(d.el.style.width), h: parseFloat(d.el.style.height)}], transaction: d.transaction});
      }
      return;
    }
    if (d.kind === "link") return;
    if (d.kind === "wire") {
      const row = document.elementFromPoint(e.clientX, e.clientY)?.closest?.(".lg-row");
      const starts = d.ends || [{node: d.node, pin: d.pin, out: d.out}];
      if (row && row.closest(".lg-node") && this.fits(d, row)) {
        const other = +row.closest(".lg-node").dataset.id;
        for (const s of starts) {
          const r = s.out ? this.engine.command({cmd: "logicConnect", from: s.node, out: s.pin, to: other, in: row.dataset.pin, transaction: d.transaction})
            : this.engine.command({cmd: "logicConnect", from: other, out: row.dataset.pin, to: s.node, in: s.pin, transaction: d.transaction});
          this.saidConnect(r);
        }
        this.studio.flushUi();
        return;
      }
      // (a pin it does not fit: the engine says why - no node converts the one into the other)
      if (row && row.closest(".lg-node") && +row.closest(".lg-node").dataset.id !== d.node && d.moved && row.dataset.dir !== (d.out ? "out" : "in")) {
        const other = +row.closest(".lg-node").dataset.id;
        this.cmd(d.out ? {cmd: "logicConnect", from: d.node, out: d.pin, to: other, in: row.dataset.pin} : {cmd: "logicConnect", from: other, out: row.dataset.pin, to: d.node, in: d.pin});
        return;
      }
      if (d.ends) return;  // picked-up wires dropped in empty space: they stay broken (Blueprint)
      // A wire dropped into empty space (or a tap on a pin): the nodes that fit.
      if (d.moved || d.touch) this.openPalette(e.clientX, e.clientY, {node: d.node, pin: d.pin, output: d.out});
      return;
    }
    if (d.kind === "transition") {
      const machine = this.machine;
      const st = document.elementFromPoint(e.clientX, e.clientY)?.closest?.(".lg-state");
      if (st && +st.dataset.state !== d.from) this.cmd({cmd: "logicMachine", op: "addTransition", machine: machine.id, from: d.from, to: +st.dataset.state});
      else if (!st && d.moved) {
        const p = this.toWorld(e.clientX, e.clientY);
        this.cmd({cmd: "logicMachine", op: "addState", machine: machine.id, from: d.from, x: lgSnap(p.x - 90), y: lgSnap(p.y - 30)});
      }
      return;
    }
    if (d.kind === "marquee") {
      const x0 = Math.min(d.x0, e.clientX), x1 = Math.max(d.x0, e.clientX), y0 = Math.min(d.y0, e.clientY), y1 = Math.max(d.y0, e.clientY);
      if (x1 - x0 + y1 - y0 < 4) { if (this.boxMode) this.select([]); return; }
      const ids = new Set(d.base);
      for (const n of this.el.nodes.querySelectorAll(".lg-node, .lg-state")) {
        const r = n.getBoundingClientRect();
        if (r.right > x0 && r.left < x1 && r.bottom > y0 && r.top < y1) ids.add(+(n.dataset.id ?? n.dataset.state));
      }
      for (const c of this.el.cboxes.querySelectorAll(".lg-cbox")) {
        const r = c.getBoundingClientRect();
        if (r.left >= x0 && r.right <= x1 && r.top >= y0 && r.bottom <= y1) ids.add(+c.dataset.cid);
      }
      this.select([...ids]);
    }
  }

  onDouble(ev) {
    // Pointer capture retargets the double click to the canvas: look at what is under the pointer.
    const e = {clientX: ev.clientX, clientY: ev.clientY, target: document.elementFromPoint(ev.clientX, ev.clientY) || ev.target};
    const machine = this.machine;
    if (machine) {
      const st = e.target.closest(".lg-state");
      if (st) this.renameState(+st.dataset.state);
      else if (!e.target.closest(".lg-tico")) {
        const p = this.toWorld(e.clientX, e.clientY);
        this.cmd({cmd: "logicMachine", op: "addState", machine: machine.id, x: lgSnap(p.x - 90), y: lgSnap(p.y - 30)});
      }
      return;
    }
    const hit = e.target.closest(".lg-hit");
    if (hit) {
      // Double-click on a wire: a reroute knot at that point.
      const p = this.toWorld(e.clientX, e.clientY);
      this.cmd({cmd: "logicInsertReroute", link: this.data.links[+hit.dataset.k], x: p.x - 8, y: p.y - 8});
      return;
    }
    const ch = e.target.closest(".lg-ch");
    if (ch) { this.editCommentTitle(+ch.closest(".lg-cbox").dataset.cid); return; }
    const node = e.target.closest(".lg-node");
    if (node && !e.target.closest(".lg-row, input, select")) {
      const n = this.data.nodes.find(x => x.id === +node.dataset.id);
      const variable = (n?.params || []).find(p => p.key === "variable")?.value;
      // (a call of a function: its graph opens, as in Unreal - the function's own sheet, or the library that has it, on
      // that function; a function of another actor's Blueprint has no body here)
      const called = ["func.call", "func.pure", "func.call_on"].includes(n?.type) ? (n.params || []).find(p => p.key === "function")?.value : null;
      const fn = called ? this.fn(called) : null;
      if (variable) this.selectVariable(variable);
      else if (fn?.from) this.cmd({cmd: "logicOpen", program: fn.from, function: called});
      else if (fn && !fn.external) this.focusFunction(called);
      else if (this.phone) this.togglePanel("details");
    }
  }

  editCommentTitle(id) {
    const box = this.el.cboxes.querySelector(`[data-cid="${id}"]`), c = this.data.comments.find(x => x.id === id);
    if (!box || !c) return;
    const h = box.querySelector(".lg-ch");
    h.innerHTML = `<input class="lg-cedit" value="${lgEsc(c.text)}" spellcheck="false">`;
    const input = h.querySelector("input");
    input.focus();
    input.select();
    const done = ok => { if (ok && input.value !== c.text) this.cmd({cmd: "logicCommentBox", op: "edit", id, text: input.value}); else h.textContent = c.text; };
    input.onkeydown = ev => { ev.stopPropagation(); if (ev.key === "Enter") input.blur(); if (ev.key === "Escape") { input.onblur = null; done(false); } };
    input.onblur = () => done(true);
    input.onpointerdown = ev => ev.stopPropagation();
  }

  // ---- menus ----------------------------------------------------------------------
  contextMenu(e) {
    const machine = this.machine;
    const nodeEl = e.target.closest?.(".lg-node"), stateEl = e.target.closest?.(".lg-state"), row = e.target.closest?.(".lg-row"), cbox = e.target.closest?.(".lg-cbox");
    const hit = e.target.closest?.(".lg-hit");
    if (row && nodeEl) { this.pinMenu(+nodeEl.dataset.id, row, e.clientX, e.clientY); return; }
    if (hit) { this.linkMenu(this.data.links[+hit.dataset.k], e.clientX, e.clientY); return; }
    if (nodeEl) {
      const id = +nodeEl.dataset.id;
      if (!this.selection.has(id)) this.select([id]);
      const n = this.data.nodes.find(x => x.id === id);
      const many = this.selection.size > 1;
      this.studio.openMenu([
        {header: many ? `${this.selection.size} nodes` : n?.title || "Node"},
        {label: "Delete", shortcut: "Del", run: () => this.deleteSelection()},
        {label: "Cut", shortcut: "Ctrl+X", run: () => this.onKey(new KeyboardEvent("keydown", {key: "x", ctrlKey: true}), true)},
        {label: "Copy", shortcut: "Ctrl+C", run: () => this.onKey(new KeyboardEvent("keydown", {key: "c", ctrlKey: true}), true)},
        {label: "Duplicate", shortcut: "Ctrl+W", run: () => this.duplicate()},
        {separator: true},
        {label: "Break Node Link(s)", run: () => { for (const nid of this.selection) this.breakAll(this.data.nodes.find(x => x.id === nid)); }},
        {label: n?.comment ? "Edit Node Comment" : "Add Node Comment", run: () => { this.renderDetails(); if (this.phone) this.togglePanel("details"); setTimeout(() => this.el.dbody.querySelector(".lg-dcomment")?.focus(), 30); }},
        {label: "Create Comment from Selection", shortcut: "C", run: () => this.commentSelection()},
        {label: "Straighten Connections", shortcut: "Q", run: () => this.straighten()},
        {label: n?.breakpoint ? "Remove Breakpoint" : "Add Breakpoint", shortcut: "F9", run: () => { for (const nid of this.selection) this.engine.command({cmd: "logicBreakpoint", node: nid, on: !n?.breakpoint}); this.studio.flushUi(); }},
        {label: "Alignment", disabled: !many, submenu: [
          {label: "Align Top", shortcut: "Shift+W", run: () => this.align("top")}, {label: "Align Middle", run: () => this.align("middle")},
          {label: "Align Bottom", shortcut: "Shift+S", run: () => this.align("bottom")}, {label: "Align Left", shortcut: "Shift+A", run: () => this.align("left")},
          {label: "Align Center", run: () => this.align("center")}, {label: "Align Right", shortcut: "Shift+D", run: () => this.align("right")},
          {separator: true}, {label: "Distribute Horizontally", run: () => this.distribute("x")}, {label: "Distribute Vertically", run: () => this.distribute("y")}]},
      ], e.clientX, e.clientY);
      return;
    }
    if (cbox) {
      const id = +cbox.dataset.cid;
      this.select([id]);
      this.studio.openMenu([{header: "Comment"}, {label: "Rename", run: () => this.editCommentTitle(id)},
        {label: "Color", submenu: LG_COMMENT_COLORS.map((c, i) => ({label: ["Grey", "Blue", "Green", "Yellow", "Red", "Purple"][i], run: () => this.cmd({cmd: "logicCommentBox", op: "edit", id, color: c})}))},
        {label: "Delete Comment", run: () => this.cmd({cmd: "logicDelete", ids: [id]})}], e.clientX, e.clientY);
      return;
    }
    if (stateEl && machine) {
      const id = +stateEl.dataset.state;
      this.studio.openMenu([
        {label: "Set as Initial State", run: () => this.cmd({cmd: "logicMachine", op: "initial", machine: machine.id, state: id})},
        {label: "Rename...", run: () => this.renameState(id)},
        {label: "Transition from Any State", run: () => this.cmd({cmd: "logicMachine", op: "addTransition", machine: machine.id, from: 0, to: id})},
        {label: "Delete State", run: () => this.cmd({cmd: "logicMachine", op: "removeState", machine: machine.id, state: id})},
      ], e.clientX, e.clientY);
      return;
    }
    if (machine) {
      const p = this.toWorld(e.clientX, e.clientY);
      this.studio.openMenu([{label: "Add State", run: () => this.cmd({cmd: "logicMachine", op: "addState", machine: machine.id, x: lgSnap(p.x), y: lgSnap(p.y)})}], e.clientX, e.clientY);
      return;
    }
    this.openPalette(e.clientX, e.clientY, null);
  }

  pinMenu(node, row, x, y) {
    const n = this.data.nodes.find(k => k.id === node);
    const out = row.dataset.dir === "out", pin = row.dataset.pin;
    const p = (out ? n?.outputs : n?.inputs)?.find(q => q.id === pin);
    const links = (this.data.links || []).filter(([f, o, t, i]) => out ? f === node && o === pin : t === node && i === pin);
    const label = p?.label || pin;
    const entries = [{header: `${label} (${lgTypeName(p?.type)})`},
      {label: links.length > 1 ? `Break All Pin Links (${links.length})` : "Break Link", disabled: !links.length, run: () => this.cmd({cmd: "logicDisconnect", node, pin, output: out})}];
    for (const l of links.length > 1 ? links : []) {
      const other = this.data.nodes.find(k => k.id === (out ? l[2] : l[0]));
      entries.push({label: `Break link to ${other?.title || "?"}`, run: () => this.cmd({cmd: "logicDisconnect", link: l})});
    }
    entries.push({label: "Add Nodes That Fit…", run: () => this.openPalette(x, y, {node, pin, output: out})});
    if (p && p.type !== "exec") entries.push({label: "Promote to Variable", run: () => { const r = this.cmd({cmd: "logicPromote", node, pin, output: out}); if (r?.variable) this.studio.toast(`New variable ${r.variable}`); }});
    if (p && !out && p.type !== "exec" && !p.linked) entries.push({label: "Reset to Default", run: () => this.cmd({cmd: "logicValue", node, pin, value: lgIsList(p.type) || lgIsKeyed(p.type) ? [] : lgIsVec(p.type) ? lgVecZero(p.type) : p.type === "text" ? "" : p.type === "bool" ? false : 0})});
    this.studio.openMenu(entries, x, y);
  }

  linkMenu(link, x, y) {
    this.studio.openMenu([{header: "Wire"}, {label: "Break This Link", run: () => this.cmd({cmd: "logicDisconnect", link})},
      {label: "Add Reroute Node", run: () => { const p = this.toWorld(x, y); this.cmd({cmd: "logicInsertReroute", link, x: p.x - 8, y: p.y - 8}); }}], x, y);
  }

  // ---- edits ----------------------------------------------------------------------
  deleteSelection() {
    const ids = [...this.selection];
    const machine = this.machine;
    if (!ids.length) return;
    if (machine) for (const id of ids) this.cmd({cmd: "logicMachine", op: "removeState", machine: machine.id, state: id});
    else this.cmd({cmd: "logicDelete", ids});
    this.select([]);
  }

  duplicate() {
    const ids = [...this.selection];
    if (!ids.length || this.machine) return;
    const r = this.engine.command({cmd: "logicCopy", ids});
    let x = 1e9, y = 1e9;
    for (const id of ids) { const p = this.nodePos.get(id) || this.data.comments?.find(c => c.id === id); if (p) { x = Math.min(x, p.x); y = Math.min(y, p.y); } }
    if (r?.text && x < 1e9) { const p = this.cmd({cmd: "logicPaste", text: r.text, x: x + 32, y: y + 32}); if (p?.ids) this.select(p.ids); }
  }

  breakAll(n) {
    if (!n) return;
    const transaction = "lgbreak" + Date.now() + Math.random();
    for (const l of (this.data.links || []).filter(([f, , t]) => f === n.id || t === n.id)) this.engine.command({cmd: "logicDisconnect", link: l, transaction});
    this.studio.flushUi();
  }

  commentSelection() {
    let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (const id of this.selection) {
      const p = this.nodePos.get(id);
      if (!p) continue;
      x0 = Math.min(x0, p.x); y0 = Math.min(y0, p.y); x1 = Math.max(x1, p.x + p.w); y1 = Math.max(y1, p.y + p.h);
    }
    if (x0 > x1) { const p = this.lastPointer || this.centerWorld(); x0 = p.x; y0 = p.y; x1 = p.x + 400; y1 = p.y + 160; }
    const r = this.cmd({cmd: "logicCommentBox", op: "add", x: lgSnap(x0 - 32), y: lgSnap(y0 - 64), w: lgSnap(x1 - x0 + 64), h: lgSnap(y1 - y0 + 96), text: "Comment"});
    if (r?.id) { this.select([r.id]); this.afterRender = () => this.editCommentTitle(r.id); }
  }

  /** Q: every selected node moves so that its first wired input runs straight from its source. */
  straighten() {
    const moves = [];
    for (const id of this.selection) {
      const n = this.data.nodes?.find(x => x.id === id);
      if (!n) continue;
      const links = (this.data.links || []).filter(l => l[2] === id);
      const l = links.find(k => (n.inputs.find(p => p.id === k[3])?.type === "exec")) || links[0];
      if (!l) continue;
      const a = this.pinPoint(l[0], l[1], "out"), b = this.pinPoint(id, l[3], "in"), p = this.nodePos.get(id);
      if (!a || !b || !p) continue;
      moves.push({id, x: p.x, y: Math.round(p.y + (a.y - b.y))});
    }
    if (moves.length) this.cmd({cmd: "logicMove", moves});
  }

  align(how) {
    const items = [...this.selection].map(id => ({id, p: this.nodePos.get(id)})).filter(i => i.p);
    if (items.length < 2) return;
    const top = Math.min(...items.map(i => i.p.y)), bottom = Math.max(...items.map(i => i.p.y + i.p.h));
    const left = Math.min(...items.map(i => i.p.x)), right = Math.max(...items.map(i => i.p.x + i.p.w));
    const moves = items.map(({id, p}) => {
      let x = p.x, y = p.y;
      if (how === "top") y = top;
      if (how === "bottom") y = bottom - p.h;
      if (how === "middle") y = (top + bottom) / 2 - p.h / 2;
      if (how === "left") x = left;
      if (how === "right") x = right - p.w;
      if (how === "center") x = (left + right) / 2 - p.w / 2;
      return {id, x: Math.round(x), y: Math.round(y)};
    });
    this.cmd({cmd: "logicMove", moves});
  }

  distribute(axis) {
    const items = [...this.selection].map(id => ({id, p: this.nodePos.get(id)})).filter(i => i.p).sort((a, b) => a.p[axis] - b.p[axis]);
    if (items.length < 3) return;
    const size = axis === "x" ? "w" : "h";
    const total = items.reduce((s, i) => s + i.p[size], 0);
    const span = items[items.length - 1].p[axis] + items[items.length - 1].p[size] - items[0].p[axis];
    const gap = (span - total) / (items.length - 1);
    let at = items[0].p[axis];
    const moves = items.map(({id, p}) => { const m = {id, x: p.x, y: p.y}; m[axis] = Math.round(at); at += p[size] + gap; return m; });
    this.cmd({cmd: "logicMove", moves});
  }

  renameState(id) {
    const s = this.machine?.states.find(x => x.id === id);
    if (!s) return;
    this.select([id]);
    if (this.phone) this.togglePanel("details");
    setTimeout(() => { const f = this.el.dbody.querySelector("[data-sk='name']"); f?.focus(); f?.select(); }, 30);
  }

  renameMachine(id) {
    const m = this.data.machines.find(x => x.id === id);
    const name = m && prompt("State machine name", m.name);
    if (name && name !== m.name) this.cmd({cmd: "logicMachine", op: "rename", machine: id, name});
  }

  // ---- action menu (Blueprint's "All Actions for this Blueprint") ---------------
  openPalette(x, y, from, center = false) {
    this.closePalette();
    const where = this.toWorld(x, y);
    const box = document.createElement("div");
    box.className = "lg-palette";
    box.innerHTML = `<div class="lg-pal-h"><span>${from ? "Actions taking this pin" : "All Actions for this Blueprint"}</span>
        ${from ? `<label class="lg-pal-ctx"><input type="checkbox" checked> Context Sensitive</label>` : ""}</div>
      <div class="lg-search">${lgIco("find")}<input class="lg-pal-q" placeholder="Search" spellcheck="false" autocomplete="off"></div>
      ${from ? "" : `<div class="lg-pal-extra"><button data-extra="comment">${lgIco("box")}Add Comment</button></div>`}
      <div class="lg-pal-list"></div><div class="lg-pal-help"></div>`;
    this.el.canvas.append(box);
    const r = this.el.canvas.getBoundingClientRect();
    if (this.phone) box.classList.add("sheet");
    else {
      const w = 340, h = Math.min(460, r.height - 16);
      box.style.left = (center ? r.width / 2 - w / 2 : Math.min(r.width - w - 8, Math.max(8, x - r.left))) + "px";
      box.style.top = (center ? Math.max(8, r.height / 2 - h / 2) : Math.min(r.height - h - 8, Math.max(8, y - r.top))) + "px";
      box.style.maxHeight = h + "px";
    }
    const q = box.querySelector(".lg-pal-q"), list = box.querySelector(".lg-pal-list"), help = box.querySelector(".lg-pal-help"), ctx = box.querySelector(".lg-pal-ctx input");
    let items = [], active = 0;
    const closedCats = this.paletteClosed ||= new Set();
    const show = () => {
      const res = this.engine.command({cmd: "logicPalette", query: q.value, from: from && (!ctx || ctx.checked) ? from : undefined});
      items = res?.items || [];
      active = 0;
      let html = "", cat = "";
      const word = q.value.trim().toLowerCase();
      const mark = s => { if (!word) return lgEsc(s); const i = s.toLowerCase().indexOf(word); return i < 0 ? lgEsc(s) : lgEsc(s.slice(0, i)) + "<b>" + lgEsc(s.slice(i, i + word.length)) + "</b>" + lgEsc(s.slice(i + word.length)); };
      items.forEach((it, i) => {
        if (it.category !== cat) {
          cat = it.category;
          html += `<div class="lg-pal-cat${!word && closedCats.has(cat) ? " closed" : ""}" data-cat="${lgEsc(cat)}">${lgIco("chevron", "lg-car")}${lgEsc(cat)}</div>`;
        }
        if (!word && closedCats.has(cat)) return;
        const kind = it.type.startsWith("event.") || it.type === "game.interact" || it.type.includes("overlap") ? "event" : "";
        html += `<div class="lg-pal-it" data-i="${i}">${lgIco(kind || (it.type.startsWith("math.") || it.type.startsWith("vector.") || it.type.startsWith("vector2.") || it.type.startsWith("logic.") ? "pure" : it.type.startsWith("flow.") ? "flow" : "action"), kind ? "red" : "")}<span>${mark(it.label)}</span></div>`;
      });
      list.innerHTML = html || `<div class="lg-none">Nothing matches</div>`;
      for (const c of list.querySelectorAll(".lg-pal-cat")) c.onclick = () => { const k = c.dataset.cat; if (closedCats.has(k)) closedCats.delete(k); else closedCats.add(k); show(); };
      markActive();
    };
    const visible = () => [...list.querySelectorAll(".lg-pal-it")].map(el => +el.dataset.i);
    const markActive = () => {
      const vis = visible();
      if (!vis.includes(active)) active = vis[0] ?? 0;
      for (const el of list.querySelectorAll(".lg-pal-it")) el.classList.toggle("active", +el.dataset.i === active);
      list.querySelector(".lg-pal-it.active")?.scrollIntoView({block: "nearest"});
      help.textContent = items[active]?.help || "";
    };
    const pick = i => {
      const it = items[i];
      if (!it) return;
      this.closePalette();
      this.addAt(it.type, where, it.params, from && (!ctx || ctx.checked) ? from : from);
      this.el.canvas.focus({preventScroll: true});
    };
    q.oninput = show;
    if (ctx) ctx.onchange = show;
    q.onkeydown = e => {
      e.stopPropagation();
      const vis = visible(), k = vis.indexOf(active);
      if (e.key === "ArrowDown") { active = vis[Math.min(vis.length - 1, k + 1)] ?? active; markActive(); e.preventDefault(); }
      else if (e.key === "ArrowUp") { active = vis[Math.max(0, k - 1)] ?? active; markActive(); e.preventDefault(); }
      else if (e.key === "Enter") { pick(active); e.preventDefault(); }
      else if (e.key === "Escape") { this.closePalette(); this.el.canvas.focus(); e.preventDefault(); }
    };
    list.onpointermove = e => { const it = e.target.closest(".lg-pal-it"); if (it && +it.dataset.i !== active) { active = +it.dataset.i; markActive(); } };
    // The click that follows the tap which opened the menu must not pick an action under the finger.
    const opened = performance.now();
    list.onclick = e => { const it = e.target.closest(".lg-pal-it"); if (it && performance.now() - opened > 350) pick(+it.dataset.i); };
    box.querySelector("[data-extra='comment']")?.addEventListener("click", () => { this.closePalette(); this.lastPointer = where; this.selection.clear(); this.commentSelection(); });
    box.onpointerdown = e => e.stopPropagation();
    box.onwheel = e => e.stopPropagation();
    this.palette = box;
    show();
    if (!this.phone) {
      q.focus({preventScroll: true});
      setTimeout(() => { if (this.palette === box && document.activeElement !== q) q.focus({preventScroll: true}); }, 0);
    }
  }

  closePalette() {
    this.palette?.remove();
    this.palette = null;
  }

  // ---- debugging ------------------------------------------------------------------
  renderDebug(data) {
    const bar = this.host.querySelector(".lg-debug");
    const hit = (data.nodes || []).find(n => n.hit);
    const show = !!data.playing && (data.paused || data.breakpoints > 0);
    bar.hidden = !show;
    if (!show) return;
    bar.classList.toggle("paused", !!data.paused);
    this.host.querySelector(".lg-dbg-t").textContent = hit ? `Breakpoint: ${hit.title}` : data.paused ? "Paused" : `${data.breakpoints} breakpoint${data.breakpoints === 1 ? "" : "s"} armed`;
    this.host.querySelector(".lg-resume").hidden = !data.paused;
    this.host.querySelector(".lg-step").hidden = !data.paused;
  }

  /** The engine stopped at a breakpoint: show the node. */
  onBreak(node) {
    this.afterRender = () => this.focusNode(node);
    if (this.data?.nodes?.some(n => n.id === node)) { this.focusNode(node); this.afterRender = null; }
  }

  // ---- live (while playing) --------------------------------------------------------
  setTrace(trace) {
    this.trace = trace || null;
    if (!this.data) return;
    const now = performance.now();
    for (const id of trace?.ran || []) this.ranAt.set(id, now);
    let any = false;
    for (const el of this.el.nodes.querySelectorAll(".lg-node")) {
      const ran = (this.ranAt.get(+el.dataset.id) || 0) > now - 600;
      if (el.classList.contains("ran") !== ran) { el.classList.toggle("ran", ran); any = true; }
    }
    if (any) this.drawWires();
    if (this.data.view !== "graph" && trace?.states) {
      const m = this.machine;
      const cur = m && trace.states[m.name];
      for (const el of this.el.nodes.querySelectorAll(".lg-state")) {
        const s = m?.states.find(x => x.id === +el.dataset.state);
        el.classList.toggle("current", !!s && s.name === cur);
      }
    }
    this.renderMy(this.data);
    this.renderStatus(this.data);
    if (this.selVar) this.renderDetails();
  }
}

export const LOGIC_STYLE = `
#logicEditor{position:absolute;inset:0;z-index:5;display:flex;flex-direction:column;background:#151515;color:#d6d6d6;font-size:12px;--lg-acc:#0f6fd6;--lg-sel:#f2a32b;--lg-panel:#1e1e1e;--lg-line:#0c0c0c;--lg-hi:#2b2b2b}
#logicEditor .lg-i{width:16px;height:16px;flex:none;display:block}
#logicEditor .lg-i.red{color:#d5483f}
#logicEditor button{font:inherit;color:inherit;cursor:pointer}
.lg-bar{display:flex;align-items:center;gap:2px;height:40px;padding:0 6px;background:#1a1a1a;border-bottom:1px solid var(--lg-line);flex:none;overflow-x:auto;scrollbar-width:none}
.lg-bar::-webkit-scrollbar{display:none}
.lg-tb{display:flex;align-items:center;gap:6px;height:30px;padding:0 9px;border:1px solid transparent;border-radius:4px;background:transparent;white-space:nowrap}
.lg-tb:hover{background:#2a2a2a;border-color:#3a3a3a}
.lg-tb.on{background:#2d3f58;border-color:#3d5f8f}
.lg-tb .lg-dd{width:12px;height:12px;opacity:.7}
.lg-compile{font-weight:600}.lg-compile.pulse{background:#203a20}
.lg-sep{width:1px;height:22px;background:#333;margin:0 4px;flex:none}
.lg-spacer{flex:1}
.lg-ownerbox{display:flex;align-items:center;gap:6px;height:30px;padding:0 8px;border-radius:4px;background:#111;border:1px solid #333}
.lg-owner{background:transparent;color:#e8e8e8;border:0;max-width:180px;font:inherit;font-weight:600;outline:none}
.lg-owner option{background:#1e1e1e}
.lg-panelbtn,.lg-boxbtn,.lg-fab{display:none!important}
.lg-main{flex:1;display:flex;min-height:0;position:relative;overflow:hidden}
.lg-my,.lg-details{width:250px;flex:none;display:flex;flex-direction:column;background:var(--lg-panel);min-height:0}
.lg-my{border-right:1px solid var(--lg-line)}.lg-details{width:290px;border-left:1px solid var(--lg-line)}
.lg-ph{display:flex;align-items:center;justify-content:space-between;height:30px;padding:0 10px;background:#242424;border-bottom:1px solid var(--lg-line);font-weight:600;color:#eee;flex:none}
.lg-x{display:none;border:0;background:transparent;padding:4px}
.lg-search{display:flex;align-items:center;gap:6px;margin:6px;padding:0 8px;height:28px;border-radius:4px;background:#0f0f0f;border:1px solid #333}
.lg-search .lg-i{width:13px;height:13px;opacity:.6}
.lg-search input{flex:1;min-width:0;background:transparent;border:0;outline:none;color:#eee;font:inherit}
.lg-search:focus-within{border-color:var(--lg-acc)}
.lg-mylist{flex:1;overflow:auto;padding-bottom:12px}
.lg-sec-h{display:flex;align-items:center;height:28px;padding:0 4px 0 2px;background:#262626;border-top:1px solid #303030;border-bottom:1px solid #141414}
.lg-sec-t{flex:1;display:flex;align-items:center;gap:4px;height:100%;border:0;background:transparent;font-weight:700!important;text-transform:uppercase;letter-spacing:.06em;font-size:11px!important;color:#cfcfcf;text-align:left}
.lg-car{width:12px!important;height:12px!important;transition:transform .12s}
.lg-sec.closed .lg-car,.lg-pal-cat.closed .lg-car{transform:rotate(-90deg)}
.lg-sec.closed .lg-sec-b{display:none}
.lg-add{display:flex;align-items:center;justify-content:center;width:24px;height:22px;border:1px solid #3a3a3a;border-radius:3px;background:#1a1a1a}
.lg-add:hover{background:#2f6f2f;border-color:#4c9c4c}
.lg-add .lg-i{width:12px;height:12px}
.lg-sec-b{padding:3px 0}
.lg-item{position:relative;display:flex;align-items:center;gap:7px;min-height:26px;padding:2px 10px 2px 14px;cursor:pointer;user-select:none}
.lg-item:hover{background:var(--lg-hi)}.lg-item.on{background:#24384f}
.lg-item .lg-i{width:14px;height:14px;opacity:.85}
.lg-vn{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.lg-vt{color:#8a8a8a;font-size:11px}
.lg-live{font:11px ui-monospace,Menlo,monospace;color:#f2c94c;max-width:90px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.lg-pill{display:inline-block;width:20px;height:9px;border-radius:5px;background:var(--c);flex:none;box-shadow:inset 0 0 0 1px rgba(0,0,0,.4)}
.lg-pill.big{width:26px;height:12px;margin-right:6px}
.lg-acts{display:none;gap:3px}
/* (the row keeps its size under the pointer: its buttons lie over the hint, which stays in the layout - a hint of several
   lines taken out made the row lower, the list moved under the pointer, the next row took the hover: the list shook) */
.lg-item:hover .lg-acts{display:flex;position:absolute;right:10px;top:50%;transform:translateY(-50%);padding-left:6px;background:inherit}
.lg-item:hover .lg-vt,.lg-item:hover .lg-live{visibility:hidden}
.lg-acts button{height:20px;padding:0 6px;border:1px solid #444;border-radius:3px;background:#161616;font-size:11px!important}
.lg-acts button:hover{border-color:var(--lg-acc)}
.lg-none{padding:4px 14px;color:#808080;font-size:11.5px}
.lg-declare{padding:3px 12px 5px 14px}.lg-declare select{width:100%;height:22px;background:#161616;color:#9a9a9a;border:1px solid #333;border-radius:3px;font-size:11.5px}
.lg-declare select:hover{border-color:var(--lg-acc);color:#ddd}
.lg-center{flex:1;display:flex;flex-direction:column;min-width:0;min-height:0;position:relative}
.lg-cppview{position:absolute;inset:0;z-index:6;display:flex;flex-direction:column;background:#181818}
.lg-cppview[hidden]{display:none}
.lg-cpphead{display:flex;align-items:center;gap:6px;height:34px;padding:0 8px 0 12px;background:#1a1a1a;border-bottom:1px solid var(--lg-line);flex:none;color:#eee}
.lg-cppname{color:#9aa0a6}.lg-cppstate{margin-left:10px;color:#7f8790}.lg-cppstate.dirty{color:var(--lg-sel)}
.lg-cppnative{margin-left:10px;color:#7f8790;cursor:help}.lg-cppnative.ready{color:#6fbf73}
.lg-cpphead .lg-tb:disabled{opacity:.4;pointer-events:none}
.lg-cpptext{flex:1;min-height:0;width:100%;box-sizing:border-box;border:0;outline:none;resize:none;padding:12px 14px;background:#161616;color:#d8dade;
  font:12.5px/1.55 ui-monospace,SFMono-Regular,Menlo,Consolas,"Liberation Mono",monospace;tab-size:2;white-space:pre;overflow:auto}
.lg-cpptext[readonly]{color:#8a8f96}
.lg-cpperr{flex:none;display:block;width:100%;text-align:left;border:0;border-top:1px solid #5a1d1d;background:#3a1717;color:#ffb4a8;padding:8px 14px;font:12px/1.4 inherit;cursor:pointer;white-space:pre-wrap}
.lg-cpperr[hidden]{display:none}
.show-cpp .lg-cpp{background:var(--lg-hi)}
.lg-tabs{display:flex;align-items:flex-end;gap:2px;height:32px;padding:0 6px;background:#1a1a1a;border-bottom:1px solid var(--lg-line);flex:none;overflow-x:auto;scrollbar-width:none}
.lg-tab{display:flex;align-items:center;gap:6px;height:27px;padding:0 12px;border:1px solid transparent;border-bottom:0;border-radius:5px 5px 0 0;background:transparent;color:#a8a8a8;white-space:nowrap}
.lg-tab .lg-i{width:13px;height:13px}
.lg-tab.active{background:#262626;border-color:#333;color:#fff;box-shadow:inset 0 2px 0 var(--lg-acc)}
.lg-tab:hover:not(.active){color:#ddd;background:#222}
.lg-tab.add{padding:0 8px}
.lg-canvas{position:relative;flex:1;overflow:hidden;outline:none;cursor:default;touch-action:none;background-color:#262626;
  background-image:linear-gradient(#2c2c2c 1px,transparent 1px),linear-gradient(90deg,#2c2c2c 1px,transparent 1px),linear-gradient(#1c1c1c 1px,transparent 1px),linear-gradient(90deg,#1c1c1c 1px,transparent 1px)}
.lg-canvas.far{background-image:linear-gradient(transparent 1px,transparent 1px),linear-gradient(90deg,transparent 1px,transparent 1px),linear-gradient(#1c1c1c 1px,transparent 1px),linear-gradient(90deg,#1c1c1c 1px,transparent 1px)}
.lg-world{position:absolute;left:0;top:0;transform-origin:0 0}
.lg-wires{position:absolute;left:0;top:0;width:1px;height:1px;overflow:visible;pointer-events:none}
.lg-temp{position:absolute;inset:0;width:100%;height:100%;pointer-events:none;overflow:visible;z-index:2}
.lg-wire{fill:none;stroke-width:2;stroke-linecap:round;opacity:.92}
.lg-wire.exec{stroke-width:2.8}
.lg-wire.hot{stroke-width:3.2;opacity:1;filter:drop-shadow(0 0 3px rgba(255,255,255,.35))}
.lg-wire.exec.hot{stroke-width:3.8}
.lg-wire.sel{stroke:#f2a32b!important;stroke-width:3.6;opacity:1}
.lg-wire.temp{stroke-width:2.6;opacity:1}
.lg-wire.ran{stroke-dasharray:3 9;animation:lgflow .35s linear infinite;stroke-width:4;filter:drop-shadow(0 0 4px #9bd2ff)}
@keyframes lgflow{to{stroke-dashoffset:-12}}
.lg-hit{fill:none;stroke:transparent;stroke-width:14;pointer-events:stroke;cursor:pointer}
.lg-hit:hover{stroke:rgba(255,255,255,.07)}
.lg-nodes{position:absolute;left:0;top:0}
.lg-cboxes{position:absolute;left:0;top:0}
.lg-crumb{position:absolute;left:12px;top:8px;font-size:13px;color:#bdbdbd;font-weight:600;pointer-events:none;text-shadow:0 1px 2px #000}
.lg-crumb span{color:#777;margin:0 4px}
.lg-water{position:absolute;right:18px;bottom:12px;font-size:34px;font-weight:800;letter-spacing:.04em;color:rgba(255,255,255,.09);pointer-events:none;user-select:none}
.lg-zoom{position:absolute;right:18px;top:8px;font-size:15px;font-weight:700;color:rgba(255,255,255,.28);pointer-events:none}
.lg-fit{position:absolute;right:10px;bottom:60px;width:34px;height:34px;border-radius:50%;border:1px solid #444;background:#1c1c1c;display:grid;place-items:center;opacity:.75}
.lg-fit:hover{opacity:1}
.lg-fab{position:absolute;right:14px;bottom:110px;width:52px;height:52px;border-radius:50%;border:0;background:var(--lg-acc);color:#fff;place-items:center;box-shadow:0 6px 20px rgba(0,0,0,.5)}
.lg-fab .lg-i{width:24px;height:24px}
/* nodes */
.lg-node{position:absolute;min-width:150px;max-width:340px;border-radius:7px;background:rgba(14,14,14,.9);border:1px solid #050505;box-shadow:0 4px 14px rgba(0,0,0,.55);user-select:none;-webkit-user-select:none}
.lg-node.selected{box-shadow:0 0 0 2px var(--lg-sel),0 4px 14px rgba(0,0,0,.55)}
.lg-node.flash{animation:lgflash .9s ease}
@keyframes lgflash{30%{box-shadow:0 0 0 4px #fff}}
.lg-node.error{box-shadow:0 0 0 2px #d23b3b,0 4px 14px rgba(0,0,0,.55)}
.lg-node.warn:not(.selected){box-shadow:0 0 0 1px #c9921e,0 4px 14px rgba(0,0,0,.55)}
.lg-node.ran{box-shadow:0 0 0 2px #8fd0ff,0 0 22px rgba(120,190,255,.55)}
.lg-nh{display:flex;align-items:center;gap:7px;height:28px;padding:0 10px 0 8px;border-radius:6px 6px 0 0;background:linear-gradient(90deg,var(--h) 0%,color-mix(in srgb,var(--h) 55%,#101010) 100%);color:#fff;font-weight:700;cursor:move;border-bottom:1px solid rgba(0,0,0,.5)}
.lg-ki{width:14px!important;height:14px!important;opacity:.95}
.k-event .lg-nh{border-radius:12px 6px 0 0}
.lg-title{white-space:nowrap;overflow:hidden;text-overflow:ellipsis;text-shadow:0 1px 1px rgba(0,0,0,.6)}
.lg-clock{margin-left:auto;opacity:.8}
.lg-params{padding:6px 10px 2px;display:flex;flex-direction:column;gap:4px;border-bottom:1px solid #1d1d1d}
.lg-param{display:flex;align-items:center;justify-content:space-between;gap:8px;color:#a9a9a9;font-size:11.5px}
.lg-pins{display:flex;justify-content:space-between;gap:16px;padding:5px 0 7px}
.lg-col{display:flex;flex-direction:column;gap:2px;min-width:0}.lg-col.out{align-items:flex-end}
.lg-row{display:flex;align-items:center;gap:5px;min-height:22px;padding:0 8px 0 4px;color:#d9d9d9;cursor:crosshair;border-radius:3px;white-space:nowrap}
.lg-row.out{padding:0 4px 0 8px}
.lg-row:hover .lg-pin{filter:drop-shadow(0 0 3px #fff)}
.lg-pin{width:15px;height:15px;flex:none;display:block}
.lg-pin.exec{width:16px;height:16px}
.lg-pl{font-size:12px}
.lg-pt{font:600 9.5px/1 ui-monospace,Menlo,Consolas,monospace;padding:1px 3px;border-radius:3px;margin:0 3px;background:#1d3b33;color:#7ff0d2}
.lg-pt.f{background:#2a3d1f;color:#b9f08f}.lg-pt.b{background:#3d1f1f;color:#f09a9a}
.lg-symt{display:block;font:600 10px/1.1 ui-monospace,Menlo,Consolas,monospace;color:#7ff0d2;letter-spacing:0}.lg-symt.f{color:#b9f08f}.lg-symt.b{color:#f09a9a}
.lg-loss{display:flex;align-items:center;gap:4px;padding:2px 8px;font-size:11px;color:#e0b45a;background:rgba(224,165,38,.1)}.lg-loss .lg-i{width:12px;height:12px}
.lg-bad,.lg-lit.lg-bad,input.lg-bad{border-color:#e04848!important;background:#2a0f0f!important;color:#ffb3b3!important}
.lg-ferr{margin:4px 0;padding:4px 6px;border-radius:3px;background:#2a0f0f;color:#ffb3b3;font:12px/1.4 ui-monospace,Menlo,Consolas,monospace;white-space:pre-wrap;word-break:break-all}
.lg-ferr mark{background:#e04848;color:#fff;border-radius:2px}
.wiring .lg-row:not(.can){opacity:.35}
.wiring .lg-row.can .lg-pin{filter:drop-shadow(0 0 4px #fff)}
.wiring .lg-row.conv .lg-pin{filter:drop-shadow(0 0 4px #e0b45a)}
.lg-row.hover{background:rgba(255,255,255,.12)}
.lg-lit,.lg-par{height:20px;background:#0a0a0a;border:1px solid #3c3c3c;border-radius:3px;color:#f0f0f0;font:11.5px/1 inherit;padding:0 5px;min-width:0;outline:none}
.lg-lit:focus,.lg-par:focus{border-color:var(--lg-acc)}
.lg-lit.num{width:56px}.lg-lit.txt{width:120px}.lg-lit.act,.lg-lit.enm,.lg-par{max-width:150px}
select.lg-par,select.lg-lit{padding:0 2px}
.lg-lit.chk{width:15px;height:15px;accent-color:#d93b3b;margin:0 2px}
.lg-vec{display:flex;gap:3px}.lg-vec label{display:flex;align-items:center;gap:2px}.lg-vec i{font-style:normal;font-size:10px;color:#888}
.lg-vec .lg-lit.v{width:42px}
.lg-badge{position:absolute;left:50%;bottom:-11px;transform:translateX(-50%);padding:1px 8px;border-radius:3px;font-size:10px;font-weight:800;letter-spacing:.06em}
.lg-badge.err{background:#c62c2c;color:#fff}.lg-badge.warn{background:#c9921e;color:#111}
.lg-bubble{position:absolute;left:0;bottom:calc(100% + 8px);max-width:300px;padding:4px 9px;border-radius:5px;background:#e8e8e8;color:#111;font-size:11.5px;white-space:pre-wrap;pointer-events:none}
.lg-bubble:after{content:"";position:absolute;left:14px;top:100%;border:6px solid transparent;border-top-color:#e8e8e8}
/* compact nodes */
.lg-node.compact{min-width:0;display:flex;align-items:center;border-radius:12px;padding:4px 2px;background:rgba(18,18,18,.92);cursor:move}
.lg-node.compact.var{border-radius:14px;padding:3px 0 3px 12px;border-left:3px solid var(--c);gap:4px}
.lg-vname{font-weight:700;color:#f0f0f0;white-space:nowrap}
.lg-node.compact.op{gap:2px;padding:4px 0}
.lg-node.compact.op .lg-row{min-height:24px}
.lg-sym{min-width:34px;padding:0 6px;text-align:center;font-size:26px;font-weight:300;color:#cfcfcf;line-height:1}
.lg-sym.word{font-size:14px;font-weight:800;letter-spacing:.04em}
.lg-node.knot{min-width:0;width:24px;height:24px;border:0;background:transparent;box-shadow:none;cursor:move}
.lg-knot{position:absolute;left:6px;top:6px;width:12px;height:12px;border-radius:50%;background:var(--c);box-shadow:0 0 0 2px rgba(0,0,0,.5);pointer-events:none}
.lg-node.knot.selected{box-shadow:none}.lg-node.knot.selected .lg-knot{box-shadow:0 0 0 3px var(--lg-sel)}
.lg-node.knot .lg-row{position:absolute;top:0;height:24px;min-height:0;padding:0;width:12px}
.lg-node.knot .lg-row.in{left:-2px}.lg-node.knot .lg-row.out{right:-2px}
/* comments */
.lg-cbox{position:absolute;border-radius:5px;background:color-mix(in srgb,var(--c) 22%,transparent);border:1px solid color-mix(in srgb,var(--c) 60%,#000)}
.lg-cbox.selected{border-color:var(--lg-sel);box-shadow:0 0 0 1px var(--lg-sel)}
.lg-ch{height:30px;line-height:30px;padding:0 10px;border-radius:4px 4px 0 0;background:color-mix(in srgb,var(--c) 70%,#111);color:#fff;font-size:15px;font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;cursor:move}
.lg-cedit{width:100%;height:24px;background:#0a0a0a;border:1px solid var(--lg-acc);color:#fff;font:inherit;padding:0 6px}
.lg-cres{position:absolute;right:0;bottom:0;width:18px;height:18px;cursor:nwse-resize;background:linear-gradient(135deg,transparent 50%,rgba(255,255,255,.35) 50%,rgba(255,255,255,.35) 60%,transparent 60%,transparent 70%,rgba(255,255,255,.35) 70%,rgba(255,255,255,.35) 80%,transparent 80%)}
/* state machines */
.lg-state{position:absolute;min-width:170px;border-radius:12px;background:#1d2a38;border:2px solid #3e5c7a;box-shadow:0 4px 14px rgba(0,0,0,.55);user-select:none;cursor:move}
.lg-state.initial{border-color:#5aa0e6}
.lg-state.current{box-shadow:0 0 0 3px #4cc06e,0 0 24px rgba(76,192,110,.55)}
.lg-state.selected{border-color:var(--lg-sel)}
.lg-state.any{background:#262626;border-style:dashed;border-color:#666}
.lg-sh{padding:10px 30px 2px 14px;font-size:14px;font-weight:700;color:#fff}
.lg-sb{padding:0 14px 10px;font-size:11px;color:#9cb0c6}
.lg-handle{position:absolute;right:-12px;top:50%;margin-top:-12px;width:24px;height:24px;border-radius:50%;background:#5aa0e6;color:#0d1622;display:grid;place-items:center;cursor:crosshair;opacity:.8}
.lg-handle .lg-i{width:13px;height:13px}
.lg-state:hover .lg-handle{opacity:1}
.lg-entry{position:absolute;padding:6px 14px;border-radius:14px;background:#3b3b3b;color:#ddd;font-weight:700;border:1px solid #555}
.lg-entry:after{content:"";position:absolute;left:100%;top:50%;width:62px;border-top:2px solid #bbb}
.lg-trans{fill:none;stroke:#e6e6e6;stroke-width:2.2}.lg-trans.sel{stroke:var(--lg-sel)}.lg-trans.temp{stroke:#5aa0e6;stroke-dasharray:6 4}
.lg-tico{position:absolute;transform:translate(-50%,-50%);width:24px;height:24px;border-radius:50%;background:#2b2b2b;border:2px solid #bbb;display:grid;place-items:center;font-size:12px;cursor:pointer;z-index:1}
.lg-tico span{position:absolute;left:28px;top:50%;transform:translateY(-50%);padding:2px 7px;border-radius:4px;background:rgba(0,0,0,.8);white-space:nowrap;font-size:11px;color:#ddd;pointer-events:none}
.lg-tico.sel{border-color:var(--lg-sel)}
.lg-marquee{position:absolute;border:1px solid #6fb2ff;background:rgba(80,150,255,.12);pointer-events:none;z-index:3}
.lg-empty{position:absolute;left:50%;top:42%;transform:translate(-50%,-50%);text-align:center;color:#a8a8a8;line-height:1.8;max-width:90%}
.lg-e1{font-size:16px;color:#ddd}.lg-e1 b{color:#fff}
.lg-starts{display:flex;gap:6px;justify-content:center;margin-top:10px;flex-wrap:wrap}
.lg-starts button{height:32px;padding:0 14px;border-radius:5px;border:1px solid #6a2020;background:#3a1414;color:#fff}
.lg-starts button:hover{background:#5a1c1c}
.lg-starts button[data-tpl]{border-color:#444;background:#222}
.lg-fnstarts{display:flex;gap:6px;justify-content:center;margin:10px auto 4px;flex-wrap:wrap;max-width:720px;max-height:40vh;overflow:auto}
.lg-fnstarts button{display:inline-flex;align-items:center;gap:6px;height:30px;padding:0 12px;border-radius:5px;border:1px solid #2f5a3a;background:#16301d;color:#fff}
.lg-fnstarts button:hover{background:#1f4429}
.lg-tabx{font-style:normal;margin-left:6px;padding:0 3px;border-radius:3px;color:#888;line-height:1}
.lg-tabx:hover{background:#333;color:#fff}
/* action menu */
.lg-palette{position:absolute;width:340px;display:flex;flex-direction:column;border-radius:6px;background:#1c1c1c;border:1px solid #444;box-shadow:0 16px 44px rgba(0,0,0,.7);z-index:6}
.lg-pal-h{display:flex;align-items:center;justify-content:space-between;gap:8px;padding:8px 10px 2px;font-weight:700;color:#eee}
.lg-pal-ctx{display:flex;align-items:center;gap:4px;font-weight:400;font-size:11px;color:#aaa}
.lg-pal-extra{padding:0 6px 4px}.lg-pal-extra button{display:flex;align-items:center;gap:6px;width:100%;height:26px;padding:0 8px;border:0;border-radius:3px;background:transparent;text-align:left}
.lg-pal-extra button:hover{background:#2a2a2a}
.lg-pal-list{flex:1;min-height:120px;overflow:auto;padding:0 4px 4px;border-top:1px solid #2a2a2a}
.lg-pal-cat{display:flex;align-items:center;gap:4px;padding:5px 6px 3px;font-weight:700;color:#e0e0e0;cursor:pointer;user-select:none}
.lg-pal-it{display:flex;align-items:center;gap:7px;padding:3px 8px 3px 22px;border-radius:3px;cursor:pointer;color:#cfcfcf}
.lg-pal-it .lg-i{width:13px;height:13px;opacity:.75}
.lg-pal-it b{color:#f2c94c}
.lg-pal-it.active{background:var(--lg-acc);color:#fff}
.lg-pal-help{min-height:36px;padding:6px 10px;font-size:11px;color:#a8a8a8;border-top:1px solid #2a2a2a;line-height:1.4}
/* results */
.lg-results{flex:none;display:flex;flex-direction:column;background:var(--lg-panel);border-top:1px solid var(--lg-line)}
.lg-rtabs{display:flex;align-items:center;height:28px;padding:0 4px;background:#1a1a1a}
.lg-rtabs [data-r]{height:24px;padding:0 10px;border:0;border-radius:3px;background:transparent;color:#aaa}
.lg-rtabs [data-r].on{color:#fff;background:#2a2a2a}
.lg-rcount{margin-left:4px;padding:0 5px;border-radius:7px;font-size:10px}.lg-rcount.error{background:#c62c2c;color:#fff}.lg-rcount.warn{background:#c9921e;color:#111}
.lg-rtoggle{border:0;background:transparent;padding:4px}.lg-rtoggle .lg-i{transform:rotate(180deg)}
.lg-results.open .lg-rtoggle .lg-i{transform:none}
.lg-rbody{display:none;height:140px;overflow:auto}
.lg-results.open .lg-rbody{display:block}
.lg-res{display:flex;align-items:center;gap:8px;padding:4px 10px;cursor:pointer;border-bottom:1px solid #1a1a1a}
.lg-res:hover{background:var(--lg-hi)}.lg-res .lg-i{width:14px;height:14px}
.lg-res em{margin-left:auto;color:#808080;font-style:normal;font-size:11px}
.lg-res.none,.lg-res.ok{cursor:default;color:#9a9a9a}
/* details */
.lg-dbody{flex:1;overflow:auto;padding:8px 10px 20px}
.lg-dh{display:flex;align-items:center;gap:8px;font-size:14px;font-weight:700;color:#fff;margin:2px 0}
.lg-dhc{width:12px;height:12px;border-radius:3px;flex:none}
.lg-dsub{color:#8c8c8c;margin-bottom:8px}
.lg-dtxt{color:#b4b4b4;line-height:1.5;margin:6px 0}
.lg-dsec{margin:10px 0;border-top:1px solid #2c2c2c;padding-top:6px}
.lg-dst{font-size:11px;font-weight:700;letter-spacing:.06em;text-transform:uppercase;color:#9a9a9a;margin-bottom:4px}
.lg-drow{display:flex;align-items:center;justify-content:space-between;gap:8px;min-height:28px}
.lg-drow label{display:flex;align-items:center;gap:5px;color:#c8c8c8;min-width:0}
.lg-drow>div{display:flex;justify-content:flex-end;min-width:0}
.lg-drow input:not([type=checkbox]),.lg-drow select{width:150px;height:24px;background:#0f0f0f;border:1px solid #3c3c3c;border-radius:3px;color:#fff;padding:0 6px;font:inherit}
.lg-drow .lg-lit.num{width:80px}.lg-drow .lg-vec .lg-lit.v{width:46px}
.lg-dbody textarea{width:100%;box-sizing:border-box;background:#0f0f0f;border:1px solid #3c3c3c;border-radius:3px;color:#fff;padding:5px 6px;font:inherit;resize:vertical}
.lg-dim{color:#808080}
.lg-dissue{display:flex;gap:6px;align-items:flex-start;padding:5px 7px;border-radius:4px;margin:4px 0;line-height:1.4}
.lg-dissue.err{background:rgba(210,59,59,.15);color:#ffb3ae}.lg-dissue.warn{background:rgba(201,146,30,.14);color:#f5d27f}
.lg-fni{width:14px;text-align:center;font:italic 600 13px Georgia,serif;color:#b79cff;flex:none}
.lg-libflag{gap:6px;cursor:pointer}.lg-libflag input{margin:0;flex:none}
.lg-proj{font:600 9px/14px var(--lg-font,system-ui,sans-serif);font-style:normal;width:14px;height:14px;border-radius:3px;text-align:center;background:#2c4a6e;color:#9fd0ff;flex:none;margin-left:4px}
.lg-frow{display:flex;align-items:center;gap:4px;min-height:28px}
.lg-frow input:not([type=checkbox]),.lg-frow select{height:24px;min-width:0;background:#0f0f0f;border:1px solid #3c3c3c;border-radius:3px;color:#fff;padding:0 5px;font:inherit}
.lg-frow .lg-fname{flex:1 1 0}
.lg-frow select{flex:0 0 74px}
.lg-frow .lg-fval{flex:0 0 56px}
.lg-frow .lg-fcount{flex:0 0 46px}
.lg-frow input[type=checkbox]{flex:0 0 56px;margin:0}
.lg-frow .lg-dim{flex:0 0 56px}
.lg-frow button{flex:none;width:22px;height:24px;padding:0;border:1px solid #444;border-radius:3px;background:#262626}
.lg-frow button:disabled{opacity:.3}
.lg-lsub{margin:2px 0 8px 14px;padding-left:8px;border-left:2px solid #3a3a3a}
.lg-list{display:flex;flex-direction:column;gap:3px}
.lg-li{display:flex;align-items:center;gap:5px;min-height:26px}
.lg-li em{flex:0 0 18px;text-align:right;color:#808080;font-style:normal;font-size:11px}
.lg-li input:not([type=checkbox]){flex:1 1 0;min-width:0;width:auto;height:24px;background:#0f0f0f;border:1px solid #3c3c3c;border-radius:3px;color:#fff;padding:0 6px;font:inherit}
.lg-li input[type=checkbox]{margin:0 auto 0 0}
.lg-li select{flex:1 1 0;min-width:0;height:24px;background:#0f0f0f;border:1px solid #3c3c3c;border-radius:3px;color:#fff;padding:0 4px;font:inherit}
.lg-erow em{flex:0 0 16px;text-align:right;color:#808080;font-style:normal;font-size:11px}
.lg-struct{display:flex;flex-direction:column;gap:3px;flex:1 1 0;min-width:0}
.lg-sf{display:flex;align-items:center;gap:6px;min-width:0}
.lg-sf.wide{flex-direction:column;align-items:stretch;gap:2px}
.lg-sf.wide>.lg-struct,.lg-sf.wide>.lg-list{margin-left:10px;padding-left:8px;border-left:2px solid #3a3a3a}
.lg-sf>label{flex:0 0 84px;display:flex;align-items:center;gap:5px;color:#b8b8b8;font-size:11.5px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.lg-sf.wide>label{flex:none}
.lg-sf>input:not([type=checkbox]),.lg-sf>select{flex:1 1 0;min-width:0;width:auto;height:24px;background:#0f0f0f;border:1px solid #3c3c3c;border-radius:3px;color:#fff;padding:0 6px;font:inherit}
.lg-sf>input[type=checkbox]{margin:0 auto 0 0}
.lg-li.lg-lis{align-items:flex-start}
.lg-tablebox{overflow-x:auto;padding-bottom:4px}
.lg-table{border-collapse:collapse;font-size:11.5px}
.lg-table th{padding:2px 6px 4px 2px;text-align:left;color:#b8b8b8;font-weight:500;white-space:nowrap}
.lg-table th .lg-pill{margin-right:5px}
.lg-table td{padding:1px 2px;vertical-align:top}
.lg-table td.n{color:#808080;text-align:right;padding-right:5px;line-height:24px}
.lg-table td>input:not([type=checkbox]),.lg-table td>select{width:86px;height:24px;background:#0f0f0f;border:1px solid #3c3c3c;border-radius:3px;color:#fff;padding:0 5px;font:inherit}
.lg-table td>input[type=checkbox]{margin:5px 0 0}
.lg-table td>button{width:22px;height:24px;padding:0;border:1px solid #444;border-radius:3px;background:#262626}
.lg-table tr.deep td{padding-bottom:6px}
.lg-scount{max-width:150px;overflow:hidden;text-overflow:ellipsis}
.lg-li button{flex:none;width:22px;height:24px;padding:0;border:1px solid #444;border-radius:3px;background:#262626}
.lg-ladd{align-self:flex-start;height:24px;padding:0 10px;margin-left:23px;border:1px solid #444;border-radius:3px;background:#262626}
.lg-lcount{color:#9a9a9a;font-size:11px;padding:0 4px;white-space:nowrap}
.lg-pin.list{width:15px;height:15px}
.lg-dacts{display:flex;flex-wrap:wrap;gap:6px;margin-top:12px}
.lg-dacts button{height:28px;padding:0 12px;border:1px solid #444;border-radius:4px;background:#262626}
.lg-dacts button:hover{border-color:var(--lg-acc)}
.lg-dacts button.danger{border-color:#6a2626;background:#3a1717}
.lg-swatches{display:flex;gap:6px}.lg-swatches button{width:26px;height:26px;border-radius:5px;border:2px solid transparent}.lg-swatches button.on{border-color:#fff}
.lg-keys{width:100%;border-collapse:collapse;font-size:11.5px}.lg-keys td{padding:3px 0;color:#bbb;vertical-align:top}.lg-keys td:first-child{color:#e8e8e8;padding-right:8px;white-space:nowrap}
.lg-scrim{display:none}
.lg-bpdot{position:absolute;left:-7px;top:-7px;width:14px;height:14px;border-radius:50%;background:#e03131;box-shadow:0 0 0 2px #111;z-index:1}
.lg-node.hit{box-shadow:0 0 0 3px #e03131,0 0 26px rgba(224,49,49,.7)!important}
.lg-debug{position:absolute;left:50%;top:10px;transform:translateX(-50%);display:flex;align-items:center;gap:8px;padding:5px 6px 5px 12px;border-radius:6px;background:#2a1414;border:1px solid #7a2424;z-index:4;white-space:nowrap}
.lg-debug:not(.paused){background:#1f1f1f;border-color:#444}
.lg-debug button{height:26px;padding:0 12px;border-radius:4px;border:1px solid #555;background:#262626}
.lg-debug .lg-resume{background:#2f6f2f;border-color:#4c9c4c}
.lg-debug [hidden]{display:none}
/* tablets: Details on demand */
@media (max-width:1100px){
  .lg-details{position:absolute;right:0;top:0;bottom:0;z-index:8;transform:translateX(100%);transition:transform .18s;box-shadow:-10px 0 30px rgba(0,0,0,.5)}
  #logicEditor.show-details .lg-details{transform:none}
  .lg-detbtn{display:flex!important}
  .lg-details .lg-x{display:block}
}
/* phones: panels are sheets, big touch targets, a + button */
@media (max-width:760px){
  .lg-tb span,.lg-sep,.lg-help{display:none}  /* (C++ stays: an icon - the Blueprint's second notation on a phone too) */
  .lg-mybtn,.lg-boxbtn,.lg-fab{display:flex!important}
  .lg-fab{display:grid!important}
  .lg-owner{max-width:120px}
  .lg-my{position:absolute;left:0;top:0;bottom:0;z-index:8;width:min(86vw,320px);transform:translateX(-100%);transition:transform .18s;box-shadow:10px 0 30px rgba(0,0,0,.5)}
  #logicEditor.show-my .lg-my{transform:none}
  .lg-details{left:0;right:0;top:auto;width:auto;height:min(62%,460px);border-left:0;border-top:1px solid #333;border-radius:12px 12px 0 0;transform:translateY(100%)}
  #logicEditor.show-details .lg-details{transform:none}
  .lg-my .lg-x{display:block}
  #logicEditor.show-my .lg-scrim,#logicEditor.show-details .lg-scrim{display:block;position:absolute;inset:40px 0 0;z-index:7;background:rgba(0,0,0,.35)}
  .lg-item{min-height:38px}.lg-acts{display:flex}.lg-vt{display:none}
  .lg-item:hover .lg-acts{position:static;transform:none;padding-left:0}
  .lg-acts button{height:28px;padding:0 10px}
  .lg-row{min-height:28px}.lg-pin{width:18px;height:18px}.lg-pin.exec{width:19px;height:19px}
  .lg-lit,.lg-par{height:26px;font-size:13px}
  .lg-results:not(.open) .lg-rtabs [data-r="find"]{display:none}
  .lg-water{font-size:22px}.lg-zoom{top:auto;bottom:12px;left:12px;right:auto;font-size:12px}
  .lg-palette.sheet{left:0!important;right:0;bottom:0;top:auto!important;width:auto;max-height:72%;border-radius:12px 12px 0 0}
  .lg-palette.sheet .lg-pal-it{padding:9px 10px 9px 24px;font-size:14px}
  .lg-palette.sheet .lg-pal-cat{padding:9px 6px 5px;font-size:13px}
  .lg-crumb{font-size:12px}
  .lg-cpphead{gap:4px;padding:0 4px 0 8px;overflow-x:auto;scrollbar-width:none}
  .lg-cppname,.lg-cppnative{display:none}.lg-cppstate{margin-left:4px;white-space:nowrap}
  .lg-cpphead .lg-tb{flex:none;padding:0 7px}
}
`;
