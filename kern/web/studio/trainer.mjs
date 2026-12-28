// Kern Studio's Lehrer workspace: the panel beside the stage, and the training run (docs/lehrer.md).
//
// The stage - the Micro Duck in the viewport, posed by hand, and the keyframes of the motion being
// taught - is the engine's (kern/src/studio/trainer.cpp). This file draws the panel from the JSON
// the engine returns, like every Studio panel, and runs the training: collectors and one learner
// in Web Workers, each on its own instance of the headless Lehrer (generated/kern_lehrer.wasm,
// kern/src/lehrer), so the editor stays responsive while the duck learns. A trained network goes
// into the level: what the duck is taught is saved, played and exported with it (Level::motions).
// On mag (kern/tools/lehrer_remote.py, docs/lehrer-mag.md) a training is also for one's own robot -
// its servos, its weight - and of Pollen's recipes: walking and getting up.
import {tr, escHtml, toBase64} from "./game.mjs";

/** The Lehrer's module: beside the deployed editor and the single-file build; the module page reads the repository's build. */
/** The built duck's profile on mag (kern/servos): the robot of every level's duck and of kern_robotd (game::kBuiltDuck). */
const BUILT_DUCK = "hd1910-chris";
const TRAINER_WASM = /\/kern\/web\/studio\//.test(location.pathname) ? "../../../generated/kern_lehrer.wasm" : "./kern_lehrer.wasm";
/** What the Lehrer's old page kept on this device: its learned motions {file: {name, file, duration}} here, their networks in IndexedDB "kern-lehrer". */
const TRAINER_LEGACY = "kern-lehrer.motion-skills.v1";
/** Set once taking those into a level was offered. */
const TRAINER_OFFERED = "kern-studio.lehrer-import.v1";

// Each committed checkpoint contains all workers at one common barrier.
// Store the exact WASM binary once, in the same transaction as the first state.
function localCheckpoint(mode, action) {
  return new Promise((resolve,reject)=>{
    const req=indexedDB.open("kern-lehrer-checkpoint",1);
    req.onupgradeneeded=()=>req.result.createObjectStore("state");
    req.onerror=()=>reject(req.error);
    req.onblocked=()=>reject(Error("Local checkpoint database is blocked"));
    req.onsuccess=()=>{
      const db=req.result;
      let tx, result;
      try {
        tx=db.transaction("state",mode,mode==="readwrite"?{durability:"strict"}:{});
        result=action(tx.objectStore("state"));
      }catch(error){db.close();reject(error);return;}
      tx.oncomplete=()=>{db.close();resolve(result());};
      tx.onabort=()=>{db.close();reject(tx.error||Error("Local checkpoint transaction aborted"));};
      tx.onerror=()=>{}; // abort is authoritative
    };
  });
}
function readLocalCheckpoint() {
  return localCheckpoint("readonly",store=>{
    const current=store.get("current"),wasm=store.get("wasm");
    return ()=>current.result?{record:current.result,wasm:wasm.result}:null;
  });
}
function writeLocalCheckpoint(record,wasm) {
  return localCheckpoint("readwrite",store=>{
    if(wasm)store.put(wasm,"wasm");
    store.put(record,"current");
    return ()=>undefined;
  });
}
function clearLocalCheckpoint() {
  return localCheckpoint("readwrite",store=>{store.clear();return ()=>undefined;});
}
const CHECKPOINT_MAGIC = new TextEncoder().encode("KERNCP1\n");
const CHECKPOINT_MAX = 512*1024*1024;
const hashBytes=async bytes=>new Uint8Array(await crypto.subtle.digest("SHA-256",bytes));
const hex=bytes=>Array.from(bytes,b=>b.toString(16).padStart(2,"0")).join("");
function frameCheckpoint(buffers){
  const total=buffers.reduce((sum,b)=>sum+8+b.byteLength,0);
  if(total>CHECKPOINT_MAX)throw Error("Checkpoint too large");
  const out=new Uint8Array(total),view=new DataView(out.buffer);
  let at=0;
  for(const b of buffers){view.setBigUint64(at,BigInt(b.byteLength),true);at+=8;out.set(new Uint8Array(b),at);at+=b.byteLength;}
  return out;
}
function unframeCheckpoint(payload,count){
  const view=new DataView(payload.buffer,payload.byteOffset,payload.byteLength),out=[];
  let at=0;
  for(let i=0;i<count;i++){
    if(at+8>payload.length)throw Error("Truncated checkpoint");
    const n=view.getBigUint64(at,true);at+=8;
    if(n>BigInt(payload.length-at))throw Error("Invalid checkpoint section");
    out.push(payload.slice(at,at+Number(n)).buffer);at+=Number(n);
  }
  if(at!==payload.length)throw Error("Unexpected checkpoint data");
  return out;
}
async function encodeCheckpoint(meta,payload){
  const header=new TextEncoder().encode(JSON.stringify({...meta,sha256:hex(await hashBytes(payload))}));
  const size=12+header.length+payload.length+32;
  if(size>CHECKPOINT_MAX||header.length>8*1024*1024)throw Error("Checkpoint too large");
  const out=new Uint8Array(size);
  out.set(CHECKPOINT_MAGIC);new DataView(out.buffer).setUint32(8,header.length,true);
  out.set(header,12);out.set(payload,12+header.length);
  out.set(await hashBytes(out.subarray(0,size-32)),size-32);
  return out;
}
async function decodeCheckpoint(bytes){
  if(bytes.length<44||bytes.length>CHECKPOINT_MAX||CHECKPOINT_MAGIC.some((v,i)=>bytes[i]!==v))
    throw Error("Select a complete .kernckpt file, not a standalone ONNX network.");
  const end=bytes.length-32,hash=await hashBytes(bytes.subarray(0,end));
  if(hash.some((v,i)=>v!==bytes[end+i]))throw Error("Checkpoint checksum mismatch");
  const n=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength).getUint32(8,true);
  if(n<1||n>8*1024*1024||12+n>=end)throw Error("Invalid checkpoint header");
  const meta=JSON.parse(new TextDecoder("utf-8",{fatal:true}).decode(bytes.subarray(12,12+n)));
  const payload=bytes.subarray(12+n,end);
  if(!meta||meta.schema!==1||meta.sha256!==hex(await hashBytes(payload)))throw Error("Invalid checkpoint metadata");
  return {meta,payload};
}
function validLocalRecord(r){
  const integer=(n,min,max)=>Number.isInteger(n)&&n>=min&&n<=max;
  return r && r.schema===1 && typeof r.token==="string" && r.token.length<=128 &&
    ["motion","jump","stand","scenario"].includes(r.task) && typeof r.name==="string" && r.name.length<=16384 &&
    (r.name===r.task||r.name.startsWith(r.task+":")) && typeof r.label==="string" && r.label.length<=256 &&
    integer(r.count,1,64)&&integer(r.envs,1,256)&&integer(r.total,1,100000)&&
    integer(r.seed,1,4294967295)&&integer(r.iteration,0,r.total)&&
    r.config && typeof r.config==="object" && Object.keys(r.config).every(k=>
      ["initStd","learningRate"].includes(k)&&Number.isFinite(r.config[k])&&r.config[k]>0&&r.config[k]<=1) &&
    Array.isArray(r.history)&&r.history.length<=r.iteration&&r.history.every(p=>integer(p.it,1,r.iteration)&&Number.isFinite(p.ret)&&Number.isFinite(p.len));
}
function acquireLocalLease() {
  if(!navigator.locks)throw Error("Local resumable training requires browser Web Locks support.");
  return new Promise((resolve,reject)=>{
    navigator.locks.request("kern-lehrer-local-training",{ifAvailable:true},lock=>{
      if(!lock){reject(Error("Local training is open in another tab."));return;}
      return new Promise(release=>resolve(release));
    }).catch(reject);
  });
}


// A Lehrer worker: one Kern module (kern_lehrer.wasm) per worker. A worker is a collector (its own
// ducks, the policy it is handed, returns rollouts) or the learner (PPO).
const TRAINER_WORKER = `
let kern = null;
const enc = new TextEncoder();

/** Copies bytes into the module's memory; the caller frees the pointer. */
function put(bytes) {
  const ptr = kern.exports.kern_alloc(bytes.byteLength);
  kern.u8.set(new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength), ptr);
  return ptr;
}
function withBytes(bytes, fn) {
  const ptr = put(bytes);
  try { return fn(ptr, bytes.byteLength); } finally { kern.exports.kern_free(ptr); }
}
function withText(text, fn) { return withBytes(enc.encode(text), fn); }
function resultBytes(ptr) {
  if (!ptr) return null;
  return kern.u8.slice(ptr, ptr + kern.exports.kern_lehrer_result_length());
}
function policyBuffer() {
  const ptr = kern.exports.kern_lehrer_policy();
  return kern.u8.slice(ptr, ptr + kern.exports.kern_lehrer_result_length()).buffer;
}
/** Buffers one after the other, each with its byte size in front (u32). */
function framed(buffers) {
  let total = 0;
  for (const b of buffers) total += 4 + b.byteLength;
  const all = new Uint8Array(total), view = new DataView(all.buffer);
  let at = 0;
  for (const b of buffers) {
    view.setUint32(at, b.byteLength, true);
    all.set(new Uint8Array(b), at + 4);
    at += 4 + b.byteLength;
  }
  return all;
}

self.onmessage = async ({ data: m }) => {
  try {
    if (m.type === "load") {
      kern = await __loadKern({ module: m.module });
      self.postMessage({ type: "loaded" });
    } else if (m.type === "collector") {
      const ok = withText(m.task, (p, n) => kern.exports.kern_lehrer_create(p, n, m.envs, m.seed, m.first));
      self.postMessage({ type: "ready", ok: !!ok });
    } else if (m.type === "collect") {
      kern.exports.kern_lehrer_progress(m.iteration);
      const policy = new Float32Array(m.policy);
      const ok = withBytes(policy, (p, n) => kern.exports.kern_lehrer_set_policy(p, n >> 2));
      if (!ok) throw Error("the policy did not load");
      const rollout = resultBytes(kern.exports.kern_lehrer_collect(m.steps));
      if (!rollout) throw Error("collect failed");
      self.postMessage({ type: "rollout", rollout: rollout.buffer }, [rollout.buffer]);
    } else if (m.type === "learner") {
      const ok = withText(m.task, (tp, tn) => withText(JSON.stringify(m.config || {}), (cp, cn) => kern.exports.kern_lehrer_learner(tp, tn, cp, cn, m.seed)));
      if (!ok) throw Error("The Lehrer does not take this task");
      self.postMessage({ type: "policy", policy: policyBuffer(), steps: kern.exports.kern_lehrer_steps(), imitationLeft: kern.exports.kern_lehrer_imitation_left(), imitationEpisodes: kern.exports.kern_lehrer_imitation_episodes() });
    } else if (m.type === "dagger") {
      // A collector's share of an imitation round: its episodes, labelled by the demonstration.
      const policy = new Float32Array(m.policy);
      if (!withBytes(policy, (p, n) => kern.exports.kern_lehrer_set_policy(p, n >> 2))) throw Error("the policy did not load");
      const share = resultBytes(kern.exports.kern_lehrer_dagger(m.round, m.first, m.count));
      if (!share) throw Error("imitation episodes failed");
      self.postMessage({ type: "share", share: share.buffer }, [share.buffer]);
    } else if (m.type === "imitate") {
      // One round of imitation (the demonstration, docs/lehrer.md) from the collectors' shares, in
      // episode order; then the network as it is now.
      const p = withBytes(framed(m.shares), (q, n) => kern.exports.kern_lehrer_imitate(q, n, m.shares.length));
      if (!p) throw Error("imitation failed");
      const report = JSON.parse(kern.string(p, kern.exports.kern_lehrer_result_length()));
      const policy = policyBuffer();
      self.postMessage({ type: "imitated", report, policy, left: kern.exports.kern_lehrer_imitation_left() }, [policy]);
    } else if (m.type === "evaluate") {
      const p = kern.exports.kern_lehrer_evaluate(m.episodes || 5);
      self.postMessage({ type: "evaluated", report: p ? JSON.parse(kern.string(p, kern.exports.kern_lehrer_result_length())) : null });
    } else if (m.type === "learn") {
      const statsPtr = withBytes(framed(m.rollouts), (p, n) => kern.exports.kern_lehrer_learn(p, n, m.rollouts.length));
      if (!statsPtr) throw Error("learn failed");
      const stats = JSON.parse(kern.string(statsPtr, kern.exports.kern_lehrer_result_length()));
      const policy = policyBuffer();
      self.postMessage({ type: "learned", stats, policy }, [policy]);
    } else if (m.type === "save-state") {
      const ptr = m.learner ? kern.exports.kern_lehrer_save_learner() : kern.exports.kern_lehrer_save_collector();
      const state = resultBytes(ptr);
      if(!state)throw Error("Checkpoint capture failed");
      self.postMessage({type:"saved-state",state:state.buffer},[state.buffer]);
    } else if (m.type === "load-state") {
      const ok=withBytes(new Uint8Array(m.state),(p,n)=>m.learner?
        kern.exports.kern_lehrer_load_learner(p,n):kern.exports.kern_lehrer_load_collector(p,n));
      if(!ok)throw Error("Checkpoint could not be restored exactly");
      if(m.learner) {
        const policy=policyBuffer();
        self.postMessage({type:"restored-state",policy,left:kern.exports.kern_lehrer_imitation_left()},[policy]);
      }else self.postMessage({type:"restored-state"});
    } else if (m.type === "export") {
      const onnx = resultBytes(kern.exports.kern_lehrer_export_onnx());
      self.postMessage({ type: "onnx", onnx: onnx.buffer }, [onnx.buffer]);
    }
  } catch (error) {
    self.postMessage({ type: "error", message: String(error?.message || error) });
  }
};
`;

/** One request to a worker: resolves with its `expect` answer, rejects with its error. */
function trainerCall(worker, message, expect, transfer = []) {
  return new Promise((resolve, reject) => {
    worker.onmessage = ({data}) => {
      if (data.type === "error") reject(Error(data.message));
      else if (data.type === expect) resolve(data);
    };
    worker.onerror = e => reject(Error(e.message || "worker failed"));
    worker.postMessage(message, transfer);
  });
}

/** The networks the Lehrer's old page kept on this device (IndexedDB "kern-lehrer", store "policies", key = file name): [[file, Uint8Array], ...]. */
function trainerLegacyNets() {
  return new Promise(resolve => {
    let open;
    try { open = indexedDB.open("kern-lehrer", 1); } catch { resolve([]); return; }
    open.onupgradeneeded = () => open.transaction.abort();  // this device has none: none is made
    open.onerror = e => { e.preventDefault(); resolve([]); };
    open.onsuccess = () => {
      const db = open.result, out = [];
      const done = () => { db.close(); resolve(out); };
      try {
        const cursor = db.transaction("policies").objectStore("policies").openCursor();
        cursor.onsuccess = () => {
          const c = cursor.result;
          if (!c) { done(); return; }
          out.push([String(c.key), new Uint8Array(c.value)]);
          c.continue();
        };
        cursor.onerror = done;
      } catch { done(); }
    };
  });
}

/** The motions the Lehrer's old page taught on this device: [{name, duration, bytes}]. Its jump was the robot's move "jump". */
async function trainerLegacy() {
  let learned = {};
  try { learned = JSON.parse(localStorage.getItem(TRAINER_LEGACY) || "{}") || {}; } catch { /* storage blocked */ }
  const out = [];
  for (const [file, bytes] of await trainerLegacyNets()) {
    const m = learned[file];
    if (m && typeof m.name === "string" && Number.isFinite(m.duration)) out.push({name: m.name, duration: m.duration, bytes});
    else if (file === "jump.onnx") out.push({name: "jump", duration: 2, bytes});
  }
  return out;
}

function trainerDownload(name, data, type) {
  const url = URL.createObjectURL(new Blob([data], {type}));
  const a = document.createElement("a");
  a.href = url;
  a.download = name;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 30000);
}

const trainerNumber = text => Number(String(text).trim().replace(",", "."));
/** A time as the panel shows it: milliseconds at most, no zeros at its end. */
const trainerTime = t => +(+t).toFixed(3);
/** The first step of a motion nobody has set a pace for yet: a quarter of its length, on a grid of 0.05 s. */
const trainerFirstStep = duration => Math.max(0.05, Math.round(duration / 4 * 20) / 20);
/** Where the next keyframe most likely goes when one was taken at `time`: on by the same step as
 *  from the keyframe before it - after 0.3 and 0.6 comes 0.9 - and never past the motion's end.
 *  `keys` are the motion's keyframes [{time}]. */
function trainerNextTime(keys, duration, time) {
  let before = null;
  for (const k of keys) if (k.time < time - 1e-3 && (before === null || k.time > before)) before = k.time;
  const next = time + (before === null ? trainerFirstStep(duration) : time - before);
  return next > duration - 1e-3 ? duration : trainerTime(next);
}
/** The same for a motion as it stands: one step after its last keyframe before the end. */
function trainerProposedTime(motion) {
  let last = 0;
  for (const k of motion.keys) if (k.time < motion.duration - 1e-3 && k.time > last) last = k.time;
  return trainerNextTime(motion.keys, motion.duration, last);
}

// On this device the Lehrer teaches one thing: a motion from keyframes (a jump is a motion whose
// keyframes lift the body). On mag it also trains Pollen's recipes by their task's name (kern_lehrer
// --task; TRAINER_RECIPES). The engine's other tasks are not in this panel; a run of one of them
// that is found on MAG or in a checkpoint can still be watched, stopped and downloaded.
const TRAINER_STATS = [["it", "Iteration"], ["steps", "Duck steps"], ["sps", "Steps / s"], ["ret", "Mean episode return"], ["len", "Episode length (s)"],
                       ["std", "Action noise (std)"], ["goal", ""], ["fwd", "Forward (asked 0.3 m/s)"], ["turn", "Turning (asked 0.8 rad/s)"],
                       ["stepping", "Steps / s walking"], ["falls", "Falls in the check"], ["up", "Up at the end (of 5 starts)"]];
const TRAINER_GOAL = {motion: "Pose error (degrees)"};
// A walking network's check (kern_lehrer evaluate_walking, every saved snapshot): the clean duck holds
// standing, forward and turning in place, 10 s each. One that only stands has no speed and no steps.
const TRAINER_WALK = new Set(["fwd", "turn", "stepping", "falls"]);
// A stand-up network's check (kern_lehrer evaluate_standup, every saved snapshot): from how many of
// its five starts (front, back, sitting, standing, side) the clean duck is up at the end.
const TRAINER_UP = "up";
// Pollen's recipes as mag trains them, by their task's name. `iterations` is the most a recipe may
// take (Pollen's max_iterations; docs/lehrer-mag.md, "Stufen") - not where it ends: Pollen ships
// round 3750 of its walking recipe, and a training on mag ends by its checks (endAfterPasses).
const TRAINER_RECIPES = {
  velocity: {label: "Walking (Pollen's recipe)", iterations: 50000},
  standup: {label: "Getting up (Pollen's recipe)", iterations: 15000},
  // (the one network the duck runs on: learnt from the passed walker and stand-up network of its servos on mag; its
  // curricula are through at round 1400 - docs/lehrer.md section 12, kern/tools/mag-auftrag.json)
  velstand: {label: "The one network: walks, stands, gets up", iterations: 10000, initStd: 0.2, endNotBefore: 1400},
};
/** The tasks whose network walks: on the stage while it learns, and to the real duck. */
const TRAINER_WALKS = new Set(["velocity", "velstand"]);
/** The tasks whose network the real duck runs on: those, and the one that gets it up. */
const TRAINER_FOR_DUCK = new Set([...TRAINER_WALKS, "standup"]);
/** A motion's training as the panel proposes it: its iterations and the ducks of a worker. */
const TRAINER_MOTION = {iterations: 1500, envs: 8};
/** How many checked networks in a row must pass before mag ends a training that ends by its checks. */
const TRAINER_PASSES = 3;
/** The robot last trained for on mag, kept on this device: {servo, mass, toes} (the Roboter panel sets its duck's: useRobot). */
const TRAINER_ROBOT = "kern-lehrer.robot.v1";

/**
 * Did mag fail to answer, or answer with an error? Every error remoteRequest throws is marked `remote`
 * (no connection, no answer in time, an answer that cannot be read), and an HTTP status carries `http`.
 * Anything else that is thrown while a run on mag is followed is a fault of the Studio itself.
 */
const trainerRemoteFailure = error => !!(error && (error.remote || error.http));

/** A translated sentence with its values in place of {0}, {1}, ... */
const trainerFill = (text, ...values) => tr(text).replace(/\{(\d)\}/g, (_, i) => values[+i]);

/**
 * What a mag offers, from its GET /v1/info: the named tasks it trains, which of them it checks and
 * every how many iterations, the robots (the trainer's servos by name, one's own by their profiles
 * there) and the ducks a worker may have. A mag of before these fields names none of them.
 */
function trainerOffer(url, data) {
  const names = (list, pattern) => Array.isArray(list) ? list.filter(n => typeof n === "string" && pattern.test(n)) : [];
  const whole = (n, fallback) => Number.isInteger(n) && n > 0 ? n : fallback;
  const tasks = names(data?.tasks, /^[a-z_]{1,40}$/);
  return {url, tasks, checkedTasks: names(data?.checkedTasks, /^[a-z_]{1,40}$/).filter(t => tasks.includes(t)), checkEvery: whole(data?.checkEvery, 0),
    servos: names(data?.servos, /^[a-z0-9-]{1,32}$/), ownServos: names(data?.ownServos, /^[a-z0-9-]{1,32}$/),
    workers: whole(data?.workers, 0), envsMax: whole(data?.envsMax, 0), balance: data?.balance === true, head: data?.head === true, headPlace: data?.headPlace === true};
}

export class Trainer {
  /**
   * `engine`: the Studio's engine; `icon(name)`: the Studio's icons; `toast(text, actions, ms)`;
   * `kernSource()`: the text of kern.mjs on single-file pages (the workers run it), else null;
   * `toDuck({name, task, iteration, onnx})`: a walking network (Base64) on its way to the real duck (robot.mjs).
   */
  constructor({engine, icon, toast, kernSource, toDuck}) {
    this.engine = engine;
    this.icon = icon;
    this.toast = toast;
    this.kernSource = kernSource;
    this.toDuck = toDuck;
    this.host = document.getElementById("trainer");
    this.bar = document.getElementById("trainerBar");
    this.s = null;            // the engine's side while the workspace is open (state().trainer)
    this.motions = [];        // the level's motions (state().motions)
    this.editable = true;     // the level takes changes (it is not being played)
    this.run = null;          // the training run
    this.onnx = null;         // the newest network of the last run: {bytes, name, task, move}
    this.handover = null;     // a network on its way into the level: {name, onnx (Base64), run, iteration}
    this.legacy = [];         // what the Lehrer's old page taught on this device
    this.module = null;       // the compiled Lehrer
    this.note = "";
    this.statusText = "";
    this.statusError = false;
    this.keysKey = this.learnedKey = "";
    this.timeFor = 0;         // the motion length the bar's time was last set to
    this.history = [];        // the curve of the last run
    this.texts = new WeakMap();
    this.el = null;
    this.remoteProbeTimer = null;
    this.localSaved = null;
    this.localBusy = false;
    this.remoteDone = null;   // the MAG training that ended last: {id, state, iteration, total, name}
    this.runs = [];           // the trainings mag keeps (GET /v1/jobs), newest first
    this.viewing = null;      // an earlier run shown in the chart and the tiles: {id, history, report}
    this.remoteInfo = null;   // what the mag of the address offers (trainerOffer), once it has answered
    this.remoteAsked = "";    // the address that was asked for it
  }

  /** Sets an element's text when it changed (the page's translation rewrites text nodes: no needless writes). */
  text(node, value) {
    value = String(value);
    if (this.texts.get(node) === value) return;
    this.texts.set(node, value);
    node.textContent = value;
  }

  get running() { return !!this.run; }

  // ---- the panel -------------------------------------------------------------------------
  build() {
    const icon = this.icon;
    const sec = (id, label, body, closed = false) => `<div class="sec${closed ? " closed" : ""}" data-tsec="${id}"><div class="sec-head"><span class="tw">${icon("chevron")}</span><span>${label}</span></div><div class="sec-body">${body}</div></div>`;
    const field = (label, editor, unit = "") => `<div class="f"><label>${label}${unit ? ` <span class="dim">(${unit})</span>` : ""}</label><div class="v">${editor}</div><span></span></div>`;
    const num = (id, value = "", extra = "") => `<input class="num" id="${id}" value="${value}" spellcheck="false" inputmode="decimal" ${extra}>`;
    const cores = Math.max(1, (navigator.hardwareConcurrency || 2) - 1);
    const stats = TRAINER_STATS.map(([id, label]) => `<div class="tr-stat" data-stat="${id}"><b>-</b><span>${label}</span></div>`).join("");
    this.host.innerHTML =
      sec("motion", "1 · Pose",
        field("Name", `<input class="txt" id="trName" maxlength="38" spellcheck="false" autocomplete="off">`) +
        field("Length", num("trDuration"), "s") +
        `<p class="tr-note" id="trMotion"></p>` +
        `<p class="tr-note">The duck floats weightless. Drag a limb and let go: it stays. Drag it by its body to lift (up, down) or tilt (forward, back) all of it - or use the sliders. Then press + Keyframe.</p>` +
        field("Height", `<input type="range" class="tr-range" id="trLift" min="-8" max="20" step="0.5" value="0" aria-label="Height above standing in centimetres"><output class="tr-out" id="trLiftOut">0 cm</output>`) +
        field("Tilt", `<input type="range" class="tr-range" id="trPitch" min="-68" max="68" step="1" value="0" aria-label="Tilt nose down in degrees"><output class="tr-out" id="trPitchOut">0°</output>`) +
        `<div class="tr-buttons"><button class="btn small" id="trBodyReset" type="button">Stand again</button></div>` +
        `<div class="grp">Keyframes</div><div id="trKeys"></div>` +
        `<div class="tr-buttons"><button class="btn small" id="trSpread" type="button" title="All keyframes in equal steps over the motion's length">Spread evenly</button>` +
        `<button class="btn small" id="trClear" type="button">Remove all keyframes</button><button class="btn small" id="trNew" type="button">New motion</button></div>` +
        `<p class="tr-note">The first keyframe is at 0 s, the last at the motion's end. A keyframe taken with the duck lifted shows where its body should be then: low and crouched, then up in the air, is a jump.</p>`) +
      sec("run", "2 · Train",
        '<p class="tr-note" id="trRecoveredTask" hidden></p>' +
        field("Where", `<select class="sel" id="trCompute"><option value="local" selected>${tr("On this device")}</option><option value="mag">${tr("On mag (server)")}</option></select>`) +
        `<div id="trRemoteSettings" hidden>` +
        `<details id="trRemoteAddress"><summary>${tr("MAG connection settings")}</summary>` +
        field("MAG URL", '<input class="txt" id="trRemoteUrl" type="url" placeholder="https://mag.…ts.net:8444" spellcheck="false" autocomplete="off">') + `</details>` +
        `<div class="tr-buttons"><button class="btn small" id="trReconnect" type="button">Reconnect to MAG</button></div></div>` +
        field("What", `<select class="sel" id="trWhat"><option value="motion" selected>${tr("The level's motion (keyframes)")}</option>` +
          Object.entries(TRAINER_RECIPES).map(([task, recipe]) => `<option value="${task}">${tr(recipe.label)}</option>`).join("") + `</select>`) +
        `<p class="tr-note" id="trWhatNote"></p>` +
        `<div id="trRobot" hidden><div class="grp">Robot of the training</div>` +
        field("Servos", `<select class="sel" id="trServo"></select>`) +
        field("Weight", num("trMass", "", `placeholder="From the servo's profile"`), "kg") +
        field("Of it at the toes", num("trToes", "", `placeholder="Not measured"`), "kg") +
        field("Of it the head", num("trHead", "", `placeholder="Not measured"`), "kg") +
        field("Head's centre of mass: forward", num("trHeadFwd", "", `placeholder="The profile's"`), "mm") +
        field("Head's centre of mass: up", num("trHeadUp", "", `placeholder="The profile's"`), "mm") +
        `<p class="tr-note" id="trRobotNote"></p></div>` +
        `<div id="trChecks" hidden><label class="tr-check"><input type="checkbox" id="trEndByChecks" checked><span>Ends when its networks pass mag's check</span></label>` +
        field("Passed in a row", num("trPasses", TRAINER_PASSES)) +
        `<p class="tr-note" id="trChecksNote" data-i18n-skip></p></div>` +
        `<div id="trGoOnRow" hidden><label class="tr-check"><input type="checkbox" id="trGoOn" checked><span>Goes on from mag's furthest training of this task and these servos</span></label></div>` +
        `<p class="tr-note" id="trPlan" data-i18n-skip></p>` +
        `<div class="tr-buttons"><button class="btn go" id="trStart" type="button">Start</button><button class="btn" id="trPause" type="button">Pause</button><button class="btn" id="trStop" type="button">Stop</button></div>` +
        `<div class="tr-buttons" id="trLocalRecovery" hidden><button class="btn small" id="trLocalResume" type="button">Continue saved training</button><button class="btn small" id="trLocalDiscard" type="button">Discard checkpoint</button></div>` +
        `<p class="tr-note" id="trLocalSaved"></p>` +
        `<div class="tr-buttons" id="trRemoteDone" hidden><button class="btn small" id="trRemoteContinue" type="button">Continue this training on mag</button></div>` +
        `<div class="tr-buttons" id="trAdoptRow" hidden><button class="btn small" id="trAdopt" type="button" title="Its keyframes, and its newest network, become this level's motion of that name">Take this training's motion into the level</button></div>` +
        `<div class="tr-status" id="trStatus"></div><div class="tr-bar"><i id="trProgress"></i></div>` +
        `<div class="tr-buttons"><button class="btn small" id="trTest" type="button">Try the network on the duck</button><button class="btn small" id="trDownload" type="button">Download .onnx</button>` +
        `<button class="btn small" id="trToDuck" type="button" title="The real duck runs on it from then on, in the gait it belongs to (Roboter panel)" hidden>To the real duck</button></div>` +
        `<details class="tr-more"><summary>${tr("More")}</summary>` +
        `<div class="tr-buttons"><button class="btn small" id="trCheckpointDownload" type="button">Download checkpoint</button><button class="btn small" id="trCheckpointUpload" type="button">Upload checkpoint</button><input id="trCheckpointFile" type="file" accept=".kernckpt" hidden></div>` +
        `<p class="tr-note">ONNX is for playback; a checkpoint contains the complete training state.</p>` +
        `<div class="tr-status tr-saved" id="trNote"></div>` +
        `<div class="grp">Expert settings</div>` +
        field("Workers", num("trWorkers", Math.min(cores, 8))) + field("Ducks per worker", num("trEnvs", TRAINER_MOTION.envs)) + field("Iterations", num("trIterations", TRAINER_MOTION.iterations)) + field("Seed", num("trSeed", 1)) +
        field("Initial action noise", num("trInitStd", "", `placeholder="Recipe"`)) + field("Learning rate", num("trLr", "", `placeholder="Recipe"`)) + `</details>`) +
      sec("stats", "Progress", `<div class="tr-stats">${stats}</div><canvas class="tr-chart" id="trChart"></canvas>` +
        `<div class="tr-legend"><span><i style="background:var(--play)"></i>Episode return</span><span><i style="background:var(--accent)"></i>Episode length</span></div>`) +
      sec("runs", "Earlier runs", `<p class="tr-note">The trainings mag keeps, newest first. Pick one to see its curve and its checks; try its last network on the duck or download it.</p>` +
        `<div class="tr-buttons"><button class="btn small" id="trRunsLoad" type="button">Load from mag</button></div>` +
        `<div class="tr-status" id="trRunsStatus"></div><div id="trRuns"></div>`, true) +
      sec("learned", "3 · Motions of this level", `<div id="trLearned"></div>` +
        `<div id="trLegacy" hidden><p class="tr-note" id="trLegacyNote"></p><div class="tr-buttons"><button class="btn small" id="trImport" type="button">Import into this level</button></div></div>`) +
      sec("help", "How it works",
        `<p class="tr-note">A motion from keyframes is learned in two steps: first the network imitates the poses you set, played through the servos under gravity; then it practices with PPO and all the variations (masses, centers of mass, servos, sensors) until it holds the motion on its own. At run time there is only the network.</p>` +
        `<p class="tr-note">Each worker runs its own ducks in Kern's engine (the same servos, sensors and the same 50 Hz controller as in the viewport) and acts with the current policy. The learner collects their steps and improves the policy with PPO, the recipe Pollen Robotics uses to train the robot's networks. The result is an ONNX file in the format of Pollen's networks; Kern Studio and the robot itself can load it.</p>` +
        `<p class="tr-note">Local training needs the tab open. MAG runs on the server and uses its available CPU threads and HIP GPUs. Local is the default for new training. If a MAG address was saved, the Lehrer checks for an existing job when opened; reloading the page never stops or starts a remote job. CPU determinism is tested; HIP is a separate native build.</p>` +
        `<p class="tr-note">On mag a training is for the robot you name - its servos, and its weight once it is weighed - and besides the level's motion mag trains Pollen's recipes: walking and getting up. Their iterations are the most they may take; such a training ends when its networks pass mag's check, and a walking network goes to the real duck from here.</p>` +
        `<p class="tr-note">Every 25 iterations the newest network goes into the level: a motion is a move the Blueprint node Robot Move plays by its name. It is saved with the level, and a packaged or exported game has it.</p>`, true);
    this.bar.innerHTML = `<div class="tr-pose"><span class="dim">Keyframe at</span>${num("trTime")}<span class="dim">s</span>` +
      `<button class="btn primary" id="trCapture" type="button">+ Keyframe</button><button class="btn" id="trHome" type="button">Home pose</button></div>` +
      `<div class="tr-test"><span id="trTesting" data-i18n-skip></span><button class="btn primary" id="trAgain" type="button">Again</button><button class="btn" id="trPosing" type="button">Back to posing</button></div>`;
    const el = this.el = {};
    for (const node of [...this.host.querySelectorAll("[id]"), ...this.bar.querySelectorAll("[id]")]) el[node.id] = node;
    try { el.trRemoteUrl.value = localStorage.getItem("kern-lehrer.remote-url") || ""; } catch { /* storage blocked */ }
    el.trRemoteAddress.open = !el.trRemoteUrl.value;
    // The robot last trained for (its servos once mag has said which it trains for: renderOffer).
    try {
      const robot = JSON.parse(localStorage.getItem(TRAINER_ROBOT) || "null");
      if (typeof robot?.servo === "string") this.wantedServo = robot.servo;
      if (Number.isFinite(robot?.mass)) el.trMass.value = robot.mass;
      if (Number.isFinite(robot?.toes)) el.trToes.value = robot.toes;
      if (Number.isFinite(robot?.head)) el.trHead.value = robot.head;
      if (Number.isFinite(robot?.headForward)) el.trHeadFwd.value = robot.headForward * 1000;
      if (Number.isFinite(robot?.headUp)) el.trHeadUp.value = robot.headUp * 1000;
    } catch { /* storage blocked */ }
    this.renderOffer();
    el.trCompute.onchange = () => {
      clearTimeout(this.remoteProbeTimer);
      this.remoteProbeTimer = null;
      this.sync();
      void this.askRemote(true);
      if (el.trCompute.value === "mag" && el.trRemoteUrl.value.trim()) void this.reconnectRemote({automatic:true});
    };
    el.trReconnect.onclick = () => { void this.reconnectRemote(); void this.askRemote(true); };
    el.trRemoteUrl.addEventListener("change", () => void this.askRemote(true));
    el.trWhat.onchange = () => { this.forDuck = false; this.applyDefaults(); this.sync(); };
    // (what the plan says follows what is set)
    for (const id of ["trServo", "trMass", "trToes", "trHead", "trHeadFwd", "trHeadUp", "trEndByChecks", "trPasses", "trEnvs", "trIterations"]) el[id].addEventListener("change", () => this.sync());
    el.trToDuck.onclick = () => {
      const net = this.onnx;
      if (TRAINER_FOR_DUCK.has(net?.task)) this.toDuck?.({name: net.name, task: net.task, iteration: net.iteration, onnx: toBase64(net.bytes)});
    };
    el.trLocalResume.onclick = () => void this.resumeLocal();
    el.trRemoteContinue.onclick = () => void this.continueRemote();
    el.trAdopt.onclick = () => this.adoptMotion();
    el.trLocalDiscard.onclick = () => void this.discardLocal();
    el.trRunsLoad.onclick = () => void this.loadRuns();
    el.trRuns.addEventListener("click", e => {
      const row = e.target.closest("[data-run]");
      if (!row) return;
      const job = this.runs.find(j => j.id === row.dataset.run);
      if (!job) return;
      if (e.target.closest("[data-run-try]")) void this.tryRun(job);
      else if (e.target.closest("[data-run-net]")) void this.downloadRun(job, "network");
      else if (e.target.closest("[data-run-ckpt]")) void this.downloadRun(job, "checkpoint");
      else void this.showRun(job);
    });
    this.wire();
  }

  wire() {
    const el = this.el;
    const say = r => { if (r && !r.ok && r.error) this.toast(r.error); return r; };
    const command = c => say(this.engine.command(c));
    // Keys typed into the panel are the panel's (the engine's shortcuts stay out).
    for (const root of [this.host, this.bar]) root.addEventListener("keydown", e => {
      if (!e.target.matches("input, textarea, select")) return;
      e.stopPropagation();
      if (e.key === "Enter" && e.target.matches("input")) e.target.blur();
    });
    this.host.addEventListener("click", e => {
      const head = e.target.closest(".sec-head");
      if (head) { head.parentElement.classList.toggle("closed"); if (!head.parentElement.classList.contains("closed")) this.draw(); return; }
      const key = e.target.closest("[data-key]");
      if (key && e.target.closest("[data-show]")) command({cmd: "trainerShow", index: +key.dataset.key});
      if (key && e.target.closest("[data-drop]")) command({cmd: "trainerKey", index: +key.dataset.key, remove: true});
      const row = e.target.closest("[data-move]");
      if (row && e.target.closest("[data-edit]") && command({cmd: "trainerSelect", name: row.dataset.move})?.ok && !this.run) this.sync();
      if (row && e.target.closest("[data-try]")) command({cmd: "trainerTest", move: row.dataset.move});
      if (row && e.target.closest("[data-level]")) command({cmd: "trainerPlay", move: row.dataset.move});
      if (row && e.target.closest("[data-net]")) this.download(row.dataset.move);
      if (row && e.target.closest("[data-forget]")) command({cmd: "trainerRemove", name: row.dataset.move});
    });
    this.host.addEventListener("change", e => {
      const key = e.target.closest("[data-key]");
      if (!key || !e.target.matches("input")) return;
      const i = +key.dataset.key;
      if (!command({cmd: "trainerKey", index: i, time: trainerNumber(e.target.value)})?.ok) e.target.value = this.s.motion.keys[i].time;
    });
    // The list is not redrawn under the cursor; it catches up when the cursor leaves it.
    el.trKeys.addEventListener("focusout", () => setTimeout(() => this.sync(), 0));
    el.trName.onchange = () => {
      // A move's name: a-z, 0-9, _ and - (what Blueprints and file names take).
      const name = el.trName.value.normalize("NFKD").replace(/[\u0300-\u036f]/g, "").toLowerCase().replace(/[^a-z0-9_-]+/g, "_").replace(/^_+|_+$/g, "").slice(0, 38);
      el.trName.value = name;
      if (!name || !command({cmd: "trainerMotion", name})?.ok) el.trName.value = this.s.motion.name;
    };
    el.trDuration.onchange = () => {
      if (!command({cmd: "trainerMotion", duration: trainerNumber(el.trDuration.value)})?.ok) el.trDuration.value = this.s.motion.duration;
    };
    el.trSpread.onclick = () => command({cmd: "trainerSpread"});
    el.trClear.onclick = () => command({cmd: "trainerClear"});
    el.trNew.onclick = () => command({cmd: "trainerNew"});
    el.trImport.onclick = () => this.importLegacy();
    el.trCapture.onclick = () => {
      const motion = this.s?.motion, time = trainerNumber(el.trTime.value);
      if (!motion) return;
      const keys = motion.keys.slice(), duration = motion.duration;
      // The next pose most likely follows at the same step: the time moves on to it.
      if (command({cmd: "trainerCapture", time})?.ok) el.trTime.value = trainerNextTime(keys, duration, time);
    };
    el.trHome.onclick = () => command({cmd: "trainerStage"});
    // A hand under the weightless duck: the whole of it lifted (cm above standing) and tilted (degrees nose down).
    const body = () => command({cmd: "trainerBody", lift: Number(el.trLift.value) / 100, pitch: Number(el.trPitch.value) * Math.PI / 180});
    el.trLift.oninput = el.trPitch.oninput = body;
    el.trBodyReset.onclick = () => { el.trLift.value = 0; el.trPitch.value = 0; body(); };
    el.trPosing.onclick = () => command({cmd: "trainerStage"});
    el.trAgain.onclick = () => { if (this.s?.testing === "lehrer_preview" || this.s?.testing === "lehrer_walk") this.previewNetwork(); else if (this.s?.testing) command({cmd: "trainerTest", move: this.s.testing}); };
    el.trStart.onclick = () => this.start();
    el.trPause.onclick = () => this.pause();
    el.trStop.onclick = () => this.stop();
    el.trTest.onclick = () => this.previewNetwork();
    el.trDownload.onclick = () => { if (this.onnx) trainerDownload(`${this.onnx.name}_kern.onnx`, this.onnx.bytes, "application/octet-stream"); };
    el.trCheckpointDownload.onclick=()=>void this.downloadCheckpoint();
    el.trCheckpointUpload.onclick=()=>el.trCheckpointFile.click();
    el.trCheckpointFile.onchange=()=>{
      const file=el.trCheckpointFile.files?.[0];el.trCheckpointFile.value="";
      if(file)void this.uploadCheckpoint(file);
    };
    addEventListener("resize", () => this.draw());
    // Android may suspend polling in the background. On return, discover
    // the server's current job again if no run is attached.
    addEventListener("online", () => { this.discoverRemote(); if (!this.remoteInfo) void this.askRemote(true); });
    document.addEventListener("visibilitychange", () => {
      if (document.hidden) return;
      this.discoverRemote();
      if (!this.remoteInfo) void this.askRemote(true);
    });
  }

  // ---- what is trained, and for which robot ---------------------------------------------------
  /** The task the panel is set to: the level's motion, or one of Pollen's recipes (on mag). */
  chosenTask() {
    const what = this.el?.trWhat?.value;
    return TRAINER_RECIPES[what] ? what : "motion";
  }

  /** The iterations and the ducks of a worker as the chosen training proposes them: a recipe's upper
   *  bound with mag's ducks (4096 in all, over its workers), a motion's as ever. */
  applyDefaults() {
    const el = this.el, recipe = TRAINER_RECIPES[this.chosenTask()], info = this.remoteInfo;
    el.trIterations.value = recipe ? recipe.iterations : TRAINER_MOTION.iterations;
    el.trEnvs.value = recipe && info?.envsMax ? info.envsMax : TRAINER_MOTION.envs;
  }

  /** The Lehrer set to train the network a duck runs on, for that duck as it was weighed or set ({servo, mass, toes, head,
   *  headForward, headUp}: kg, m; null: not measured) - the Roboter panel's "Train for this duck", and the editor's for a
   *  duck in the level (Details › Weight and centre of mass: {..., task, fresh}). Start is the user's. */
  useRobot(robot) {
    const el = this.el;
    if (this.run) { this.toast(tr("A training is running: its robot stays what it is.")); return false; }
    if (!el) { this.robotWaiting = robot; return true; }   // (the panel is built when it opens: build() sets it then)
    try { localStorage.setItem(TRAINER_ROBOT, JSON.stringify(robot)); } catch { /* storage blocked */ }
    this.wantedServo = robot.servo;
    el.trMass.value = robot.mass ?? "";
    el.trToes.value = robot.toes ?? "";
    el.trHead.value = robot.head ?? "";
    el.trHeadFwd.value = Number.isFinite(robot.headForward) ? String(Math.round(robot.headForward * 10000) / 10) : "";
    el.trHeadUp.value = Number.isFinite(robot.headUp) ? String(Math.round(robot.headUp * 10000) / 10) : "";
    el.trCompute.value = "mag";
    el.trWhat.value = TRAINER_RECIPES[robot.task] ? robot.task : "velstand";
    // (a fresh training for a duck as the editor has it set: from nothing, not from an earlier one)
    if (robot.fresh) el.trGoOn.checked = false;
    this.forDuck = true;
    this.renderOffer();
    this.applyDefaults();
    this.sync();
    void this.askRemote(true).then(() => { if (!this.run && this.forDuck) { this.applyDefaults(); this.sync(); } });
    this.host.querySelector('[data-tsec="run"]')?.classList.remove("closed");
    this.host.querySelector('[data-tsec="run"]')?.scrollIntoView({block: "start"});
    return true;
  }

  /**
   * The robot a training on mag is for, and how it ends, as the panel is set: {servo, mass, toes, head, passes}
   * (`mass` in kg or null: not weighed; `toes` what of it stands on the front ends of its soles, or null: not
   * measured; `passes` 0: it runs to its last iteration). Throws what is
   * wrong with it.
   */
  chosenRobot(task) {
    const el = this.el, info = this.remoteInfo;
    const servo = el.trServo?.value || "xl330";
    if (servo !== "xl330" && !(info?.servos.includes(servo) || info?.ownServos.includes(servo))) throw Error("mag does not train for these servos.");
    const text = String(el.trMass?.value ?? "").trim(), mass = text ? trainerNumber(text) : null;
    if (mass !== null && !(mass >= 0.3 && mass <= 2)) throw Error("The robot's weight is between 0.3 and 2 kg; leave it empty until the robot is weighed.");
    const front = String(el.trToes?.value ?? "").trim(), toes = front ? trainerNumber(front) : null;
    if (toes !== null && mass === null) throw Error("What stands on the toes is a part of the weight: enter the weight too.");
    if (toes !== null && !(toes > 0 && toes < mass)) throw Error("What stands on the toes is less than the whole weight.");
    const crown = String(el.trHead?.value ?? "").trim(), head = crown ? trainerNumber(crown) : null;
    if (head !== null && mass === null) throw Error("The head is a part of the weight: enter the weight too.");
    if (head !== null && !(head > 0 && head < mass)) throw Error("The head weighs less than the whole robot.");
    const placed = id => { const t = String(el[id]?.value ?? "").trim(); return t ? trainerNumber(t) / 1000 : null; };
    const headForward = placed("trHeadFwd"), headUp = placed("trHeadUp");
    for (const v of [headForward, headUp]) if (v !== null && !(Math.abs(v) <= 0.06)) throw Error("The head's centre of mass lies within 60 mm of the model's.");
    if ((headForward !== null || headUp !== null) && info && !info.headPlace) throw Error("This mag cannot train for where the head's weight sits yet: it follows a release within minutes, try again shortly.");
    if (head !== null && info && !info.head) throw Error("This mag cannot train for the head's weight yet: it follows a release within minutes, try again shortly.");
    if (toes !== null && info && !info.balance) throw Error("This mag cannot train for the measured balance yet: it follows a release within minutes, try again shortly.");
    const ends = !!el.trEndByChecks?.checked && !!info?.checkedTasks.includes(task);
    return {servo, mass, toes, head, headForward, headUp, passes: ends ? Math.max(1, Math.min(100, Math.round(trainerNumber(el.trPasses.value)) || TRAINER_PASSES)) : 0};
  }

  /**
   * What the mag of the address offers (GET /v1/info), asked once per address; `again` asks anew
   * (the address changed, mag was chosen, a reconnect). Until it has answered the panel offers what
   * every mag takes: the level's motion, for Pollen's servos.
   */
  async askRemote(again = false) {
    const el = this.el;
    if (!el?.trRemoteUrl || el.trCompute.value !== "mag") return;
    let url;
    try { url = new URL(el.trRemoteUrl.value.trim()); } catch { return; }
    if (url.protocol !== "https:") return;  // (remoteConnection says what an address must be)
    url = url.origin;
    if (!again && this.remoteAsked === url) return;
    this.remoteAsked = url;
    if (this.remoteInfo?.url !== url) this.remoteInfo = null;
    try {
      const data = await this.remoteRequest({remote: {url}}, "/v1/info");
      if (this.remoteAsked !== url) return;
      this.remoteInfo = trainerOffer(url, data);
      // (set for a duck before mag had answered - its address typed after: the recipe's bound and mag's ducks)
      if (this.forDuck && !this.run) this.applyDefaults();
    } catch {
      if (this.remoteAsked !== url) return;  // (not reachable now: what was known of this mag stays)
    }
    this.renderOffer();
    this.sync();
  }

  /** The servos mag trains for, in the panel: the trainer's by name, one's own by their profiles on mag. */
  renderOffer() {
    const el = this.el, info = this.remoteInfo;
    const servos = info?.servos.length ? [...info.servos, ...info.ownServos.filter(n => !info.servos.includes(n))] : ["xl330"];
    // (the built duck first: what every level has and kern_robotd drives - until another is chosen)
    const built = servos.indexOf(BUILT_DUCK);
    if (built > 0) servos.unshift(...servos.splice(built, 1));
    const keep = this.wantedServo || (this.servoOffered ? el.trServo.value : BUILT_DUCK);
    if (this.run?.robot && !servos.includes(keep)) servos.push(keep);  // (a found run's robot stays what it is)
    el.trServo.innerHTML = servos.map(name => `<option value="${escHtml(name)}">${escHtml(name)}` +
      `${name === BUILT_DUCK ? " · " + tr("the built Micro Duck") : name === "xl330" ? " · " + tr("Pollen's") : info?.ownServos.includes(name) ? " · " + tr("own, measured") : ""}</option>`).join("");
    el.trServo.value = servos.includes(keep) ? keep : servos.includes("xl330") ? "xl330" : servos[0];
    if (info?.servos.length) { this.wantedServo = null; this.servoOffered = true; }
  }

  /** The earlier trainings of `task` on mag a new one may go on from (their ids, newest first; the
   *  service takes the furthest of the same servos: goOnFrom, docs/lehrer-mag.md "Weiter statt von null"). */
  async earlierRuns(connection, task) {
    const data = await this.remoteRequest({remote: connection}, "/v1/jobs");
    return (Array.isArray(data.jobs) ? data.jobs : []).filter(j => /^[a-f0-9-]{36}$/.test(j?.id) && j.taskKind === task && j.iteration > 0).slice(0, 32).map(j => j.id);
  }

  /** The engine's state changed (every Studio panel is drawn from it). */
  render(s) {
    const open = !!s.trainer, wasOpen = !!this.s;
    this.s = s.trainer || null;
    this.motions = s.motions || [];
    this.editable = open || s.play.state === "editing";
    // A network that waited for the level to stop playing goes in now.
    if (this.handover && this.editable) {
      const why = this.deliver();
      if (why) {
        if (this.run?.remote) this.note = "Network saved on MAG; level import failed: " + why;
        else { if (this.run) this.end(this.run); this.status(why, true); }
      }
    }
    this.covered = !!s.logic?.open;  // the Blueprint editor lies over the viewports, the stage with them
    document.getElementById("main").classList.toggle("trainer-open", open);
    document.getElementById("trainerPanel").hidden = !open;
    const button = document.getElementById("trainerBtn");
    button.classList.toggle("on", open);
    if (open && !this.el) {
      this.build();
      this.statusText = `Ready. ${navigator.hardwareConcurrency || "?"} cores on this device.`;
      const robot = this.robotWaiting;
      this.robotWaiting = null;
      if (robot) this.useRobot(robot);
    }
    if (this.el) this.sync();
    if (open && !wasOpen) {
      void this.refreshLocal();
      this.discoverRemote();
    }
  }

  /** Brings the panel and the bar in step with the engine's state and the run. */
  sync() {
    const el = this.el, s = this.s, run = this.run;
    if (!el) return;
    // What mag offers once it has answered; a recipe it does not offer (or this device) is not chosen.
    const remoteSelected = el.trCompute.value === "mag", info = remoteSelected ? this.remoteInfo : null;
    if (remoteSelected) void this.askRemote();
    // (chosen by the Roboter panel for its duck - useRobot -: it stays until mag has answered)
    if (!run && this.chosenTask() !== "motion" && !info?.tasks.includes(el.trWhat.value) && !(this.forDuck && remoteSelected && !info)) { el.trWhat.value = "motion"; this.applyDefaults(); }
    const open = !!s, task = run?.task ?? this.chosenTask(), motion = s?.motion;
    this.host.querySelector('[data-tsec="motion"]').hidden = task !== "motion" || !!run?.recovered;
    if (s?.body) {
      const cm = Math.round(s.body.lift * 1000) / 10, deg = Math.round(s.body.pitch * 180 / Math.PI);
      if (document.activeElement !== el.trLift) el.trLift.value = cm;
      if (document.activeElement !== el.trPitch) el.trPitch.value = deg;
      el.trLiftOut.textContent = (cm > 0 ? "+" : "") + cm + " cm";
      el.trPitchOut.textContent = deg + "°";
      el.trBodyReset.disabled = !cm && !deg;
    }
    el.trRecoveredTask.hidden = !run?.recovered;
    this.text(el.trRecoveredTask, run?.recovered ? "Recovered training: " + (run.label || run.task) : "");
    if (motion) {
      if (document.activeElement !== el.trName) el.trName.value = motion.name;
      if (document.activeElement !== el.trDuration) el.trDuration.value = motion.duration;
      el.trName.disabled = run?.move === motion.name;  // the run's network is this motion's, by its name
      this.text(el.trMotion, !motion.saved ? "New: it is the level's with its first keyframe." : motion.trained ? "In the level, taught." : "In the level, not taught yet.");
      // Another motion, or another length: the time for its next keyframe, one step after its last.
      const timeFor = motion.name + "\n" + motion.duration;
      if (timeFor !== this.timeFor && document.activeElement !== el.trTime) { this.timeFor = timeFor; el.trTime.value = trainerProposedTime(motion); }
      const key = JSON.stringify(motion.keys.map(k => k.time));
      if (key !== this.keysKey && !el.trKeys.contains(document.activeElement)) {
        this.keysKey = key;
        el.trKeys.innerHTML = motion.keys.map((k, i) => `<div class="tr-key" data-key="${i}"><input class="num" value="${k.time}" inputmode="decimal" spellcheck="false" aria-label="Time of the keyframe (s)">` +
          `<span class="dim">s</span><button class="btn small" data-show type="button" title="The servos take the duck to this pose">Show</button>` +
          `<button class="ph" data-drop type="button" title="Remove this keyframe">${this.icon("trash")}</button></div>`).join("");
      }
    }
    // The run.
    el.trRemoteSettings.hidden = !remoteSelected;
    // What is trained, for which robot, and how it ends (the robot and the checks are mag's).
    const recipe = TRAINER_RECIPES[task], checked = !!info?.checkedTasks.includes(task);
    for (const option of el.trWhat.options) if (option.value !== "motion") option.disabled = !info?.tasks.includes(option.value);
    el.trWhat.disabled = !!run || !!this.checkpointBusy;
    el.trRobot.hidden = !remoteSelected;
    el.trChecks.hidden = !remoteSelected || !(checked || run?.robot?.passes);
    el.trGoOnRow.hidden = !remoteSelected || !recipe || !!run;
    for (const id of ["trServo", "trMass", "trToes", "trHead", "trHeadFwd", "trHeadUp", "trEndByChecks", "trGoOn"]) el[id].disabled = !!run;
    el.trPasses.disabled = !!run || !el.trEndByChecks.checked;
    this.text(el.trWhatNote, run ? "" : !remoteSelected ? "Walking and getting up are trained on mag (choose it under Where); this device trains the level's motion."
      : !info ? "Walking and getting up can be chosen once mag has answered."
      : !info.tasks.length ? "This mag does not say yet what it trains (it does once it has updated): from here it gets the level's motion."
      : task === "velstand" ? "The network the duck runs on: it walks, stands and gets up. When it has passed, send it to the real duck below."
      : task === "velocity" ? "Its network walks on the stage while it learns, and it can go to the real duck as its walking network."
      : task === "standup" ? "Its network gets the duck up (gait alpha). When it has passed, send it to the real duck below." : "");
    this.text(el.trRobotNote, !info ? "mag says which robots it trains for once it has answered."
      : !info.servos.length ? "This mag does not say yet which robots it trains for (it does once it has updated): a training from here is for Pollen's servos."
      : "For trainings on mag; on this device the Lehrer trains the built Micro Duck. Without a weight the training draws it from the range the servo's profile names.");
    this.text(el.trChecksNote, trainerFill("mag checks the training's newest network every {0} iterations, on the robot it is trained for. When that many in a row have passed, mag ends the training; Iterations (under More) is then only the most it may take. Each checked network also goes to a branch of the repository (netz/...).", info?.checkEvery || "?"));
    this.text(el.trPlan, this.plan(task, info, run));
    el.trCompute.disabled = !!run || !!this.checkpointBusy;
    el.trRemoteUrl.disabled = !!run || !remoteSelected;
    el.trReconnect.disabled = !!run || !remoteSelected;
    el.trWorkers.disabled = !!run || remoteSelected;
    for(const id of ["trEnvs","trIterations","trSeed","trInitStd","trLr"])if(el[id])el[id].disabled=!!run;
    el.trStart.disabled = !!run || !!this.localBusy || !!this.checkpointBusy || (!remoteSelected && !!this.localSaved);
    if(el.trLocalRecovery){
      el.trLocalRecovery.hidden=remoteSelected || !this.localSaved || !!run;
      el.trLocalResume.disabled=!!run || !!this.localBusy || !!this.checkpointBusy;
      el.trLocalDiscard.disabled=!!run || !!this.localBusy || !!this.checkpointBusy;
      this.text(el.trLocalResume,this.localSaved?.iteration===this.localSaved?.total?"Open saved result":"Continue saved training");
      this.text(el.trLocalSaved,!remoteSelected && this.localSaved ? "Saved checkpoint: iteration "+this.localSaved.iteration+" / "+this.localSaved.total : "");
    }
    // A training on MAG that was stopped or interrupted goes on from its checkpoint; one that ran to its end has none to go on from.
    const done = this.remoteDone;
    el.trRemoteDone.hidden = !remoteSelected || !!run || !done || !["stopped", "error"].includes(done.state) || !(done.iteration > 0 && done.iteration < done.total);
    el.trRemoteContinue.disabled = !!this.localBusy || !!this.checkpointBusy;
    // The motion a found training was given (its keyframes), when this level's is not that one.
    const theirs = this.foundTask();
    el.trAdoptRow.hidden = !theirs || !open || this.sameMotion(theirs);
    el.trAdopt.disabled = !this.editable;
    el.trPause.disabled = !run || !!run.localStopping || !!(run.remote && (!run.remote.id || run.remote.busy || run.remote.stopping || !["running", "paused"].includes(run.remote.state)));
    el.trStop.disabled = !run || !!run?.localStopping || !!run?.remote?.stopping || !!(run?.remote?.busy && !run.remote.id);
    this.text(el.trPause, run?.paused ? "Resume" : "Pause");
    el.trDownload.disabled = !this.onnx;
    el.trToDuck.hidden = !TRAINER_FOR_DUCK.has(this.onnx?.task);
    if(el.trCheckpointDownload){
      el.trCheckpointDownload.disabled=!!this.checkpointBusy || (remoteSelected?!(run?.remote?.id||this.lastRemoteResult):!this.localSaved);
      el.trCheckpointUpload.disabled=!!run||!!this.localBusy||!!this.checkpointBusy;
    }
    el.trTest.disabled = !(this.onnx?.preview || this.onnx?.move) || !open;
    this.text(el.trStatus, this.statusText);
    el.trStatus.classList.toggle("err", this.statusError);
    this.text(el.trNote, this.note);
    el.trProgress.style.width = run ? `${Math.min(100, 100 * run.iteration / run.total).toFixed(1)}%` : this.lastProgress != null ? this.lastProgress + "%" : "0";
    const shown = run?.task ?? this.onnx?.task ?? task;
    for (const tile of this.host.querySelectorAll("[data-stat]")) {
      const id = tile.dataset.stat;
      if (id === "goal") { tile.hidden = !TRAINER_GOAL[shown]; this.text(tile.lastElementChild, TRAINER_GOAL[shown] || ""); }
      if (TRAINER_WALK.has(id)) tile.hidden = (this.viewing?.taskKind ?? shown) !== "velocity";
      if (id === TRAINER_UP) tile.hidden = (this.viewing?.taskKind ?? shown) !== "standup";
    }
    // What the level's ducks were taught, and what the Lehrer's old page left on this device.
    const motions = this.motions, current = motion?.saved ? motion.name : "";
    const lkey = JSON.stringify([motions, current, run?.move ?? ""]);
    if (lkey !== this.learnedKey) {
      this.learnedKey = lkey;
      const off = on => on ? "" : " disabled";
      el.trLearned.innerHTML = motions.length ? motions.map(m => `<div class="tr-learned${m.name === current ? " on" : ""}" data-move="${escHtml(m.name)}">` +
        `<span class="nm" data-i18n-skip title="${escHtml(m.name)}">${escHtml(m.name)}</span><span class="dim">${m.duration} s</span><span class="dim">${m.bytes ? "" : "Not taught yet"}</span>` +
        `<span class="tr-acts"><button class="btn small" data-edit type="button" title="Its keyframes on the stage"${off(m.keys > 0)}>Edit</button>` +
        `<button class="btn small" data-try type="button" title="The duck tries the move on the stage"${off(m.bytes > 0)}>Try</button>` +
        `<button class="btn small" data-level type="button" title="The level's Micro Duck plays the move"${off(m.bytes > 0)}>In the level</button>` +
        `<button class="ph" data-net type="button" title="Download the network (.onnx)"${off(m.bytes > 0)}>${this.icon("save")}</button>` +
        `<button class="ph" data-forget type="button" title="Remove from the level"${off(run?.move !== m.name)}>${this.icon("trash")}</button></span></div>`).join("")
        : `<p class="tr-note">This level's ducks were not taught anything yet. A motion you teach appears here; it is saved with the level, and the Blueprint node Robot Move plays it by its name.</p>`;
    }
    const left = this.legacy.filter(m => !motions.some(x => x.name === m.name));
    el.trLegacy.hidden = !left.length;
    if (left.length) this.text(el.trLegacyNote, `From the Lehrer's old page, on this device: ${left.map(m => m.name).join(", ")}`);
    // The bar on the stage.
    const posing = open && s.stage === "pose" && task === "motion", testing = open && s.stage === "test";
    this.bar.hidden = this.covered || (!posing && !testing);
    this.bar.classList.toggle("test", testing);
    if (testing) this.text(el.trTesting, s.testing === "lehrer_walk" ? tr("Walking network: it shows itself; W A S D, the pad or the stick take over") + (this.onnx?.iteration ? " · " + tr("iteration") + " " + this.onnx.iteration : "") : s.testing || "");
    const badge = document.getElementById("trainerRun");
    badge.hidden = !run;
    if (run) this.text(badge, `${Math.floor(100 * run.iteration / run.total)}%`);
  }

  /** In a sentence, what Start would begin on mag when a recipe is chosen: for which robot, how much at most, how it ends. */
  plan(task, info, run) {
    const el = this.el, recipe = TRAINER_RECIPES[task];
    if (run || !recipe || !info) return "";
    let robot;
    try { robot = this.chosenRobot(task); } catch (error) { return tr(error.message); }
    const whole = (id, fallback) => Math.max(1, Math.round(trainerNumber(el[id].value)) || fallback);
    const envs = Math.min(whole("trEnvs", TRAINER_MOTION.envs), info.envsMax || 256), workers = info.workers || 1;
    return trainerFill("{0} for {1}: at most {2} iterations with {3} ducks ({4} workers × {5}).", tr(recipe.label),
        robot.servo + (robot.mass === null ? "" : `, ${robot.mass} kg`) + (robot.toes === null ? "" : ` (${tr("at the toes")} ${robot.toes} kg)`) + (robot.head == null ? "" : ` (${tr("the head")} ${robot.head} kg)`), whole("trIterations", recipe.iterations).toLocaleString(), (workers * envs).toLocaleString(), workers, envs) + " " +
      (robot.passes ? trainerFill("It ends when {0} checked networks in a row have passed.", robot.passes) : tr("It runs to its last iteration unless it is stopped."));
  }

  status(text, error = false) {
    this.statusText = text;
    this.statusError = error;
    if (this.el) this.sync();
  }

  /** A motion's network as a file. */
  download(name) {
    const r = this.engine.command({cmd: "trainerNet", name});
    if (!r.ok) { this.toast(r.error); return; }
    trainerDownload(`${name}_kern.onnx`, Uint8Array.from(atob(r.onnx), c => c.charCodeAt(0)), "application/octet-stream");
  }

  // ---- what the Lehrer's old page left on this device ---------------------------------------
  /** Looks for motions the old page taught here and offers, once, to take them into the open level. */
  async offerLegacy() {
    this.legacy = await trainerLegacy();
    if (!this.legacy.length) return;
    this.sync();
    try {
      if (localStorage.getItem(TRAINER_OFFERED)) return;
    } catch { return; }  // storage blocked: the offer would come back every time
    const offer = () => {
      if (!document.getElementById("toast").hidden) { setTimeout(offer, 2000); return; }  // another message first
      try { localStorage.setItem(TRAINER_OFFERED, "1"); } catch { /* storage blocked */ }
      this.toast(`The duck learned on the Lehrer's old page on this device: ${this.legacy.map(m => m.name).join(", ")}. Import into this level?`, [
        {label: "Import", primary: true, run: () => this.importLegacy()},
        {label: "Not now", run: () => {}},
      ], 30000);
    };
    offer();
  }

  /** Takes them into the open level: saved with it from then on. */
  importLegacy() {
    const r = this.engine.command({cmd: "trainerImport", motions: this.legacy.map(m => ({name: m.name, duration: m.duration, onnx: toBase64(m.bytes)}))});
    this.toast(r.ok ? `Imported into the level: ${r.names.join(", ")}` : r.error);
  }

  // ---- the training run ----------------------------------------------------------------------
  /** A worker with the Lehrer loaded: its code as a Blob, kern.mjs from its text or by URL (as kern/web/jobs.mjs). */
  async spawn(run) {
    if (!run.workerUrl) {
      const source = this.kernSource();
      const head = source ? source.replace(/^export\s+/gm, "") + "\nconst __loadKern = loadKern;\n"
        : `import {loadKern as __loadKern} from ${JSON.stringify(new URL("../kern.mjs", import.meta.url).href)};\n`;
      run.workerUrl = URL.createObjectURL(new Blob([head + TRAINER_WORKER], {type: "text/javascript"}));
    }
    const w = new Worker(run.workerUrl, {type: "module"});
    run.workers.push(w);
    await trainerCall(w, {type: "load", module: run.module || this.module}, "loaded");
    return w;
  }

  async start() {
    if (this.run || this.localBusy || this.checkpointBusy) return;
    const el = this.el, task = this.chosenTask(), remote = el.trCompute.value === "mag", info = remote ? this.remoteInfo : null;
    let name = task, move = null, label = task;
    if (task === "motion") {
      // The motion as the engine has it: `name` is the task the workers run (the keyframes in it),
      // `move` the level's motion the run's network belongs to.
      const r = this.engine.command({cmd: "trainerTask"});
      if (!r.ok) { this.status(r.error, true); return; }
      name = r.task; move = label = r.name;
    } else if (!info?.tasks.includes(task)) { this.status("This training is mag's: choose mag under Where and wait for its answer.", true); return; }
    const whole = (id, lo, hi, fallback) => Math.max(lo, Math.min(hi, Math.round(trainerNumber(el[id].value)) || fallback));
    // On mag: the robot it is for, how it ends, and the earlier training it goes on from - settled
    // before the run exists (asking mag for its earlier trainings takes a moment).
    let robot = null, earlier = [];
    if (remote) {
      try {
        robot = this.chosenRobot(task);
        if (TRAINER_RECIPES[task] && el.trGoOn?.checked) {
          const connection = this.remoteConnection();
          this.localBusy = true;
          this.status("Asking mag for its earlier trainings ...");
          try { earlier = await this.earlierRuns(connection, task); } finally { this.localBusy = false; }
          if (this.run) { this.sync(); return; }
        }
      } catch (error) { this.status(error.message, true); return; }
    }
    this.remoteDone = null;
    const run = this.run = {task, name, move, label, token: `run-${Date.now().toString(36)}`, workers: [], collectors: [], learner: null, workerUrl: null, wake: null, policy: null, steps: 24,
      count: whole("trWorkers", 1, 64, 1), envs: whole("trEnvs", 1, info?.envsMax || 256, TRAINER_MOTION.envs), total: whole("trIterations", 1, 100000, 1), seed: whole("trSeed", 1, 4294967295, 1),
      iteration: 0, paused: false, history: []};
    if (remote) {
      try {
        const connection = this.remoteConnection();
        const build = window.KERN_TRAINER_BUILD;
        if (!/^[a-f0-9]{40}$/.test(build || "")) throw Error("Remote training needs a versioned Studio build.");
        const body = {id: crypto.randomUUID(), build, task: name, iterations: run.total, envs: run.envs, seed: run.seed};
        for (const [field,id] of [["initStd","trInitStd"],["learningRate","trLr"]]) {
          const value = trainerNumber(el[id].value);
          if (value > 0) body[field] = value;
        }
        // The robot (none named: a recipe's is Pollen's, a motion's the built duck), the end by
        // mag's checks, and the trainings it may go on from.
        if (robot.servo !== "xl330" || task === "motion") body.servo = robot.servo;
        if (robot.mass !== null) body.robotMass = robot.mass;
        if (robot.toes !== null) body.robotToes = robot.toes;
        if (robot.head !== null) body.robotHead = robot.head;
        if (robot.headForward !== null) body.robotHeadForward = robot.headForward;
        if (robot.headUp !== null) body.robotHeadUp = robot.headUp;
        const recipe = TRAINER_RECIPES[task];
        if (recipe?.initStd && body.initStd === undefined) body.initStd = recipe.initStd;
        if (robot.passes) body.endAfterPasses = robot.passes;
        if (robot.passes && recipe?.endNotBefore && recipe.endNotBefore < run.total) body.endNotBefore = recipe.endNotBefore;
        if (earlier.length) body.goOnFrom = earlier;
        run.robot = {...robot, asked: earlier.length > 0};
        try { localStorage.setItem(TRAINER_ROBOT, JSON.stringify({servo: robot.servo, mass: robot.mass, toes: robot.toes, head: robot.head, headForward: robot.headForward, headUp: robot.headUp})); } catch { /* storage blocked */ }
        run.remote = {...connection, body, id: null, state: "waiting", stopping: false, busy: false, network: null};
        // Save before sending POST: a reload may lose the response, not the job.
        this.rememberRemote(run.remote, body.id);
      } catch (error) {
        this.end(run); this.status(error.message, true); return;
      }
    }
    this.onnx = null;
    this.handover = null;
    this.note = "";
    this.lastProgress=null;
    this.history = run.history;
    for (const tile of this.host.querySelectorAll("[data-stat] b")) this.text(tile, "-");
    this.draw();
    const live = () => this.run === run;
    try {
      if (run.remote) { await this.remotePractice(run); return; }
      const config = {};
      if (trainerNumber(el.trInitStd.value) > 0) config.initStd = trainerNumber(el.trInitStd.value);
      if (trainerNumber(el.trLr.value) > 0) config.learningRate = trainerNumber(el.trLr.value);
      run.config=config;
      await this.runLocal(run);
    } catch (error) {
      if (!live()) return;
      this.end(run);
      this.status(error.message, true);
    }
  }


  async downloadCheckpoint(){
    if(this.checkpointBusy)return;
    this.checkpointBusy=true;this.sync();
    try{
      let bytes,name="training";
      if(this.el.trCompute.value==="mag"){
        const remote=this.run?.remote;
        const id=remote?.id||this.lastRemoteResult;
        if(!id)throw Error("No MAG checkpoint available");
        const connection=remote||this.remoteConnection();
        bytes=await this.remoteRequest({remote:connection},"/v1/jobs/"+id+"/checkpoint",undefined,true,120000);
        await decodeCheckpoint(bytes);
        name="mag-"+id.slice(0,8);
      }else{
        const saved=await readLocalCheckpoint();
        if(!saved)throw Error("No local checkpoint available");
        const {learner,collectors,onnx,...record}=saved.record;
        if(!validLocalRecord(record)||!(onnx instanceof ArrayBuffer))throw Error("Checkpoint predates portable export");
        const payload=frameCheckpoint([learner,...collectors,onnx]);
        bytes=await encodeCheckpoint({schema:1,backend:"local",record,
          wasmSha256:hex(await hashBytes(saved.wasm))},payload);
        name=record.label;
      }
      trainerDownload(name.replace(/[^a-zA-Z0-9_-]/g,"_")+".kernckpt",bytes,"application/octet-stream");
      this.note="Complete checkpoint downloaded.";
    }catch(error){this.status(error.message,true);}
    finally{this.checkpointBusy=false;this.sync();}
  }

  async uploadCheckpoint(file){
    if(this.run||this.localBusy||this.checkpointBusy)return;
    this.checkpointBusy=true;this.sync();
    let release,localReady=false,remoteReconnect=false;
    try{
      if(file.size>CHECKPOINT_MAX)throw Error("Checkpoint too large");
      const bytes=new Uint8Array(await file.arrayBuffer());
      const {meta,payload}=await decodeCheckpoint(bytes);
      if(meta.backend==="local"){
        const record=meta.record;
        if(!validLocalRecord(record))throw Error("Invalid local checkpoint metadata");
        const buffers=unframeCheckpoint(payload,record.count+2);
        if(buffers.some(b=>!b.byteLength))throw Error("Empty checkpoint section");
        release=await acquireLocalLease();
        const previous=await readLocalCheckpoint();
        if(previous)throw Error("A local checkpoint exists. Download or discard it before importing another.");
        // Never execute WASM supplied by an uploaded file. Only resume with
        // the trusted current binary if it matches the original hash.
        const response=await fetch(TRAINER_WASM);
        if(!response.ok)throw Error("Lehrer WASM could not be loaded");
        const wasm=await response.arrayBuffer();
        if(hex(await hashBytes(wasm))!==meta.wasmSha256)throw Error("Checkpoint requires the original Lehrer WASM build.");
        await writeLocalCheckpoint({...record,learner:buffers[0],collectors:buffers.slice(1,-1),onnx:buffers.at(-1)},wasm);
        this.localSaved={token:record.token,iteration:record.iteration,total:record.total};
        this.el.trCompute.value="local";
        localReady=true;
      }else if(meta.backend==="mag"){
        try{await this.resumeRemote(bytes,meta);remoteReconnect=true;}
        catch(error){remoteReconnect=!!error.reconnect;throw error;}
      }else throw Error("Unsupported checkpoint backend");
    }catch(error){
      this.status(error.message,true);
    }finally{
      if(!localReady)release?.();
      this.checkpointBusy=false;this.sync();
    }
    // Transfer the held Web Lock directly. Resolving its callback and
    // immediately requesting ifAvailable can race the asynchronous release.
    if(localReady)await this.resumeLocal(release);
    else if(remoteReconnect)await this.reconnectRemote();
  }

  async refreshLocal() {
    try {
      const saved=await readLocalCheckpoint();
      if(!this.run?.localLease) {
        const r=saved?.record;
        this.localSaved=r?{token:r.token,iteration:r.iteration,total:r.total}:null;
      }
    } catch(error) {
      if(!this.run && this.el?.trCompute.value==="local")
        this.status("Local checkpoint storage unavailable: "+error.message,true);
    }
    this.sync();
  }

  async discardLocal() {
    if(this.run||this.localBusy||this.checkpointBusy||!this.localSaved)return;
    if(!confirm(tr("Discard the saved local training? This cannot be undone.")))return;
    this.localBusy=true;this.sync();
    let release;
    try{
      release=await acquireLocalLease();
      const saved=await readLocalCheckpoint();
      if(saved?.record.token!==this.localSaved.token)throw Error("Saved training changed in another tab.");
      await clearLocalCheckpoint();
      this.localSaved=null;
      this.status("Local checkpoint discarded.");
    }catch(error){this.status(error.message,true);}
    finally{release?.();this.localBusy=false;this.sync();}
  }

  async resumeLocal(heldLease=null) {
    if(this.run||this.localBusy||this.checkpointBusy){heldLease?.();return;}
    this.localBusy=true;this.sync();
    let run,release=heldLease;
    try{
      if(!release)release=await acquireLocalLease();
      const saved=await readLocalCheckpoint(),r=saved?.record;
      if(!r||r.schema!==1||!(saved.wasm instanceof ArrayBuffer)||
         !Number.isInteger(r.count)||r.count<1||r.count>64||
         !Number.isInteger(r.envs)||r.envs<1||r.envs>256||
         !Number.isInteger(r.iteration)||r.iteration<0||r.iteration>r.total||
         !Array.isArray(r.collectors)||r.collectors.length!==r.count||
         !(r.learner instanceof ArrayBuffer)||
         r.collectors.some(b=>!(b instanceof ArrayBuffer))||
         !["motion","jump","stand","scenario"].includes(r.task))
        throw Error("Local checkpoint is missing or incompatible; it has not been deleted.");
      this.el.trCompute.value="local";
      const {learner:ignoredLearner,collectors:ignoredCollectors,...metadata}=r;
      run=this.run={...metadata,move:null,workers:[],collectors:[],learner:null,workerUrl:null,
        wake:null,policy:null,paused:false,recovered:true,localLease:release};
      release=null;
      this.history=run.history;
      this.restoreRunFields(run);
      this.onnx=null;this.handover=null;
      // A completed checkpoint needs no workers. The saved ONNX belongs to
      // the same committed iteration and is sufficient for playback.
      if(run.iteration===run.total && r.onnx instanceof ArrayBuffer && r.onnx.byteLength){
        run.steps=r.steps||24;
        if(r.stats)this.stats(run,r.stats,r.stats.collectSeconds+r.stats.learnSeconds,false);
        if(r.report)this.goal(run,r.report);
        this.acceptNetwork(run,new Uint8Array(r.onnx),run.iteration);
        this.end(run);
        this.status("Local training complete. Result and checkpoint saved.");
      }else await this.runLocal(run,saved);
    }catch(error){
      if(run&&this.run===run)this.end(run);
      this.status(error.message,true);
    }finally{release?.();this.localBusy=false;this.sync();}
  }

  async saveLocal(run,initialWasm=null) {
    if(this.run!==run)throw Error("Local run no longer active");
    const states=await Promise.all([
      trainerCall(run.learner,{type:"save-state",learner:true},"saved-state"),
      ...run.collectors.map(w=>trainerCall(w,{type:"save-state",learner:false},"saved-state"))
    ]);
    const snapshot=await trainerCall(run.learner,{type:"export"},"onnx");
    if(this.run!==run)throw Error("Local run no longer active");
    const record={schema:1,token:run.token,task:run.task,name:run.name,label:run.label,
      count:run.count,envs:run.envs,total:run.total,seed:run.seed,config:run.config,
      iteration:run.iteration,steps:run.steps,history:run.history,stats:run.lastStats||null,report:run.lastReport||null,
      learner:states[0].state,collectors:states.slice(1).map(s=>s.state),onnx:snapshot.onnx};
    await writeLocalCheckpoint(record,initialWasm);
    this.localSaved={token:record.token,iteration:record.iteration,total:record.total};
    this.sync();
  }

  async runLocal(run,saved=null) {
    const live=()=>this.run===run;
    if(!run.localLease)run.localLease=await acquireLocalLease();
    if(!live()){run.localLease?.();return;}
    if(!saved) {
      const existing=await readLocalCheckpoint();
      if(existing){
        const r=existing.record;
        this.localSaved={token:r.token,iteration:r.iteration,total:r.total};
        throw Error("A local checkpoint exists. Continue it or explicitly discard it.");
      }
    }
    this.status(saved?"Restoring saved local training ...":"Loading the Lehrer ...");
    let wasm=saved?.wasm;
    if(!wasm){
      const response=await fetch(TRAINER_WASM);
      if(!response.ok)throw Error("Lehrer WASM could not be loaded");
      wasm=await response.arrayBuffer();
    }
    run.module=await WebAssembly.compile(wasm);
    if(!live())return;
    run.wake=await navigator.wakeLock?.request("screen").catch(()=>null);
    run.learner=await this.spawn(run);
    run.collectors=await Promise.all(Array.from({length:run.count},()=>this.spawn(run)));
    await Promise.all(run.collectors.map((w,i)=>trainerCall(w,{type:"collector",task:run.name,
      envs:run.envs,seed:run.seed,first:i*run.envs},"ready").then(d=>{
      if(!d.ok)throw Error("The Lehrer does not take this task");
    })));
    const made=await trainerCall(run.learner,{type:"learner",task:run.name,seed:run.seed,config:run.config},"policy");
    run.steps=made.steps||24;run.policy=made.policy;
    let left=made.imitationLeft||0;
    if(saved){
      const r=saved.record;
      const [learner]=await Promise.all([
        trainerCall(run.learner,{type:"load-state",learner:true,state:r.learner},"restored-state"),
        ...run.collectors.map((w,i)=>trainerCall(w,{type:"load-state",learner:false,state:r.collectors[i]},"restored-state"))
      ]);
      run.policy=learner.policy;left=learner.left;
      run.lastStats=r.stats;run.lastReport=r.report;
      if(r.stats)this.stats(run,r.stats,r.stats.collectSeconds+r.stats.learnSeconds,false);
      if(r.report)this.goal(run,r.report);
      // The exact recovered policy is previewable immediately, including
      // when the next imitation round has not yet finished.
      await this.export(run);
    }else{
      // Do not start any training step until the initial checkpoint is durable.
      await this.saveLocal(run,wasm);
    }
    this.localBusy=false;this.sync();
    while(live() && left>0 && !run.localStopping){
      if(run.paused){await new Promise(r=>setTimeout(r,200));continue;}
      const round=made.imitationLeft-left;
      this.status("Imitating: round "+(round+1)+" of "+made.imitationLeft+" ...");
      const episodes=made.imitationEpisodes,k=run.collectors.length;
      const shares=await Promise.all(run.collectors.map((w,i)=>{
        const first=Math.floor(i*episodes/k),count=Math.floor((i+1)*episodes/k)-first;
        return trainerCall(w,{type:"dagger",policy:run.policy.slice(0),round,first,count},"share").then(d=>d.share);
      }));
      const d=await trainerCall(run.learner,{type:"imitate",shares},"imitated",shares);
      if(!live())return;
      run.policy=d.policy;left=d.left;run.lastReport=d.report;
      await this.saveLocal(run);
      this.goal(run,d.report);
    }
    if(!live())return;
    if(run.localStopping){await this.finishLocal(run,true);return;}
    if(made.imitationLeft||saved)await this.export(run);
    await this.practice(run);
  }

  async finishLocal(run,stopped) {
    // At this point all worker states already share a committed boundary.
    // Keep the checkpoint even when stopped or completed; discard is explicit.
    try{await this.export(run);}
    catch(error){this.note="Checkpoint saved; network export failed: "+error.message;}
    this.end(run);
    this.status(stopped?"Local training saved. Continue whenever ready.":"Local training complete. Result and checkpoint saved.");
  }

  /** The task of the training that was found (a recovered run) or that ended last on MAG, when it is a motion from keyframes. */
  foundTask() {
    const name = this.run?.recovered ? this.run.name : !this.run ? this.remoteDone?.name : null;
    return typeof name === "string" && name.startsWith("motion:") ? name : null;
  }

  /** Is the motion the Lehrer shows, in this level, the one of this task: the same name, length and keyframes? */
  sameMotion(task) {
    const m = this.s?.motion;
    if (!m?.saved) return false;
    try {
      const spec = JSON.parse(task.slice(7));
      return spec.name === m.name && spec.duration === m.duration && JSON.stringify(spec.frames) === JSON.stringify(m.keys);
    } catch { return false; }
  }

  /** The found training's motion into the level (trainerAdopt), and its newest network with it. */
  adoptMotion() {
    const task = this.foundTask();
    if (!task) return;
    const r = this.engine.command({cmd: "trainerAdopt", task});
    if (!r.ok) { this.status(r.error, true); return; }
    this.status(`Taken into the level: "${r.name}" with its keyframes.`);
    if (this.run?.recovered) this.run.move = r.name;  // (what it learns from here on is this motion's)
    if (this.onnx && !this.onnx.move && this.onnx.task === "motion" && this.onnx.name === r.name) {
      this.handover = {name: r.name, onnx: toBase64(this.onnx.bytes), run: this.onnx.token, iteration: this.onnx.iteration};
      const why = this.deliver();
      if (why) this.status(why, true);
    }
    this.sync();
  }

  /**
   * A new MAG job from a complete MAG checkpoint. MAG continues it when its trainer is the
   * checkpoint's, and says so when it is not. An error whose outcome is unknown (the connection
   * broke) carries `reconnect`: the job may exist.
   */
  async resumeRemote(bytes, meta) {
    const connection=this.remoteConnection(),digest=hex(await hashBytes(bytes));
    const pendingKey="kern-lehrer.pending-upload";
    let pending=null;
    try{pending=JSON.parse(localStorage.getItem(pendingKey)||"null");}catch{}
    const id=pending?.url===connection.url&&pending.digest===digest&&/^[a-f0-9-]{36}$/.test(pending.id)?pending.id:crypto.randomUUID();
    const previous=this.remoteRecord(connection.url);
    this.el.trCompute.value="mag";
    const remote={...connection,id,config:meta.config,stopping:false};
    // A lost response must not create another training job on retry.
    try{localStorage.setItem(pendingKey,JSON.stringify({url:connection.url,digest,id}));}catch{}
    this.rememberRemote(remote);
    try{
      await this.remoteRequest({remote},"/v1/checkpoints/"+id,bytes,false,120000);
      try{localStorage.removeItem(pendingKey);}catch{}
    }catch(error){
      if(error.http && error.http<500){
        try{
          localStorage.removeItem(pendingKey);
          if(previous)localStorage.setItem("kern-lehrer.remote-job",JSON.stringify(previous));
          else this.forgetRemote(connection.url,id);
        }catch{}
      }else error.reconnect=true;
      throw error;
    }
  }

  /** The training that was stopped or interrupted on MAG goes on there, from its last checkpoint. */
  async continueRemote() {
    const last=this.remoteDone;
    if(this.run||this.localBusy||this.checkpointBusy||!last)return;
    this.checkpointBusy=true;this.sync();
    let reconnect=false;
    try{
      this.status("Fetching the checkpoint from MAG ...");
      const bytes=await this.remoteRequest({remote:this.remoteConnection()},"/v1/jobs/"+last.id+"/checkpoint",undefined,true,120000);
      const {meta}=await decodeCheckpoint(bytes);
      this.status("Continuing on MAG ...");
      await this.resumeRemote(bytes,meta);
      reconnect=true;
    }catch(error){
      reconnect=!!error.reconnect;
      this.status(error.message,true);
    }finally{this.checkpointBusy=false;this.sync();}
    if(reconnect)await this.reconnectRemote();
  }

  remoteConnection() {
    if (!this.el.trRemoteUrl.value.trim()) throw Error("Enter the MAG HTTPS address once in the connection settings.");
    const url = new URL(this.el.trRemoteUrl.value);
    if (url.protocol !== "https:" || url.username || url.password || url.search || url.hash || url.pathname !== "/")
      throw Error("MAG needs an HTTPS origin (without a path).");
    try { localStorage.setItem("kern-lehrer.remote-url", url.origin); } catch { /* storage blocked */ }
    if (this.el.trRemoteAddress) this.el.trRemoteAddress.open = false;
    return {url: url.origin};
  }

  restoreRunFields(run) {
    const cfg=run.config||{};
    for(const [id,value] of [["trWorkers",run.count],["trEnvs",run.envs],
      ["trIterations",run.total],["trSeed",run.seed],["trInitStd",cfg.initStd??""],["trLr",cfg.learningRate??""]])
      if(this.el[id] && value!==undefined && value!==null)this.el[id].value=String(value);
    // What it trains, and on mag the robot it is for and how it ends (the run's facts, as mag has them).
    const el=this.el, robot=run.robot;
    if(el.trWhat)el.trWhat.value=TRAINER_RECIPES[run.task]?run.task:"motion";
    if(robot && el.trServo){
      if(![...el.trServo.options].some(o=>o.value===robot.servo))el.trServo.add(new Option(robot.servo,robot.servo));
      el.trServo.value=robot.servo;
      el.trMass.value=robot.mass===null?"":String(robot.mass);
      el.trToes.value=robot.toes==null?"":String(robot.toes);
      el.trHead.value=robot.head==null?"":String(robot.head);
      el.trHeadFwd.value=robot.headForward==null?"":String(Math.round(robot.headForward*10000)/10);
      el.trHeadUp.value=robot.headUp==null?"":String(Math.round(robot.headUp*10000)/10);
      el.trEndByChecks.checked=robot.passes>0;
      if(robot.passes)el.trPasses.value=String(robot.passes);
    }
  }

  recoveredConfig(run,data,record) {
    const cfg=data.config || record?.config || {};
    run.name=typeof cfg.task==="string"?cfg.task:data.taskKind;
    run.config={initStd:cfg.initStd,learningRate:cfg.learningRate};
    run.robot={servo:typeof cfg.servo==="string"?cfg.servo:/^(motion|scenario):/.test(cfg.task||"")?BUILT_DUCK:"xl330",mass:Number.isFinite(cfg.robotMass)?cfg.robotMass:null,toes:Number.isFinite(cfg.robotToes)?cfg.robotToes:null,head:Number.isFinite(cfg.robotHead)?cfg.robotHead:null,
      headForward:Number.isFinite(cfg.robotHeadForward)?cfg.robotHeadForward:null,headUp:Number.isFinite(cfg.robotHeadUp)?cfg.robotHeadUp:null,
      passes:Number.isInteger(cfg.endAfterPasses)?cfg.endAfterPasses:0};
    run.seed=cfg.seed??"";
    run.label=data.taskKind;
    if(run.name.startsWith("motion:") || run.name.startsWith("scenario:")){
      try{run.label=JSON.parse(run.name.slice(run.name.indexOf(":")+1)).name||run.label;}catch{}
    }
    run.recovered=true;
    // The motion this level has, to the keyframe: the run's networks are its networks again.
    if(run.name.startsWith("motion:") && this.sameMotion(run.name))run.move=run.label;
    this.restoreRunFields(run);
  }

  async restoreRemoteHistory(run) {
    try{
      const data=await this.remoteRequest(run,"/v1/jobs/"+run.remote.id+"/history");
      if(this.run!==run || !Array.isArray(data.history))return;
      const points=new Map(run.history.map(p=>[p.it,p]));
      for(const p of data.history)if(Number.isInteger(p.it)&&Number.isFinite(p.ret)&&Number.isFinite(p.len))points.set(p.it,p);
      run.history=[...points.values()].sort((a,b)=>a.it-b.it);
      this.history=run.history;
      const checked=[...data.history].reverse().find(p=>p.report&&typeof p.report==="object");
      if(checked&&!run.lastReport){run.lastReport=checked.report;this.goal(run,checked.report);}
      this.draw();
    }catch(error){
      if(!trainerRemoteFailure(error))throw error;  // (the Studio's own fault: said as one, studioFault)
      // Older MAG builds have no history endpoint. Live control still works.
      if(error.http!==404 && this.run===run)this.note="Progress history temporarily unavailable.";
    }
  }

  /** The trainings mag keeps (GET /v1/jobs): "Earlier runs". */
  async loadRuns() {
    const el = this.el, say = (text, bad = false) => { this.text(el.trRunsStatus, text); el.trRunsStatus.classList.toggle("err", bad); };
    try {
      say(tr("Asking mag ..."));
      const data = await this.remoteRequest({remote: this.remoteConnection()}, "/v1/jobs");
      this.runs = Array.isArray(data.jobs) ? data.jobs.filter(j => /^[a-f0-9-]{36}$/.test(j?.id)) : [];
      say(this.runs.length ? "" : tr("mag keeps no training yet."));
    } catch (error) {
      this.runs = [];
      say(error.http === 404 ? tr("This mag does not list earlier runs yet; it does once it has updated (after its running training).") : error.message, true);
    }
    this.renderRuns();
  }

  renderRuns() {
    const el = this.el, when = t => Number.isFinite(t) ? new Date(t * 1000).toLocaleString([], {dateStyle: "short", timeStyle: "short"}) : "";
    const state = {done: "done", stopped: "stopped", error: "error", running: "running", paused: "paused", waiting: "waiting", checking: "checking", stopping: "stopping"};
    el.trRuns.innerHTML = this.runs.map(j => {
      const ret = Number.isFinite(j.meanReturn) ? " · " + tr("return") + " " + j.meanReturn.toFixed(1) : "";
      const walk = j.taskKind === "velocity" && j.report?.forward && Number.isFinite(j.report.forward.speed)
        ? " · " + tr("forward") + " " + j.report.forward.speed.toFixed(2) + " m/s"
        : j.taskKind === "standup" && Number.isInteger(j.report?.up) ? " · " + tr("up") + " " + j.report.up + " / 5" : "";
      return `<div class="tr-learned${this.viewing?.id === j.id ? " on" : ""}" data-run="${escHtml(j.id)}" title="${escHtml(j.id)}">` +
        `<span class="nm" data-i18n-skip>${escHtml(j.name || j.taskKind || "?")}</span><span class="dim">${escHtml(when(j.started))}</span>` +
        `<span class="dim">${tr(state[j.state] || "unknown")}${j.current ? " · " + tr("current") : ""}</span>` +
        `<span class="tr-acts"><span class="dim" data-i18n-skip>${j.iteration} / ${j.total}${ret}${walk}</span>` +
        `<button class="btn small" data-run-try type="button" title="Its last network on the duck on the stage"${j.network && !this.run ? "" : " disabled"}>Try</button>` +
        `<button class="ph" data-run-ckpt type="button" title="Download its checkpoint (.kernckpt)">${this.icon("package")}</button>` +
        `<button class="ph" data-run-net type="button" title="Download its last network (.onnx)"${j.network ? "" : " disabled"}>${this.icon("save")}</button></span></div>`;
    }).join("");
  }

  /** An earlier run's curve and checks in "Progress"; picked again, back to the current one. */
  async showRun(job) {
    if (this.viewing?.id === job.id) {
      this.viewing = null;
      for (const tile of this.host.querySelectorAll("[data-stat] b")) this.text(tile, "-");
      if (this.run?.lastStats) this.stats(this.run, this.run.lastStats, 1, false);
      if (this.run?.lastReport) this.goal(this.run, this.run.lastReport);
    } else {
      let history = [];
      try {
        const data = await this.remoteRequest({remote: this.remoteConnection()}, "/v1/jobs/" + job.id + "/history");
        history = (data.history || []).filter(p => Number.isInteger(p.it) && Number.isFinite(p.ret) && Number.isFinite(p.len));
      } catch (error) { this.text(this.el.trRunsStatus, error.message); }
      this.viewing = {id: job.id, taskKind: job.taskKind, history};
      const set = (id, text) => this.text(this.host.querySelector(`[data-stat="${id}"] b`), text);
      for (const tile of this.host.querySelectorAll("[data-stat] b")) this.text(tile, "-");
      set("it", job.iteration);
      if (Number.isFinite(job.steps)) set("steps", Math.round(job.steps).toLocaleString());
      if (Number.isFinite(job.meanReturn)) set("ret", job.meanReturn.toFixed(2));
      if (Number.isFinite(job.meanLength)) set("len", (job.meanLength * 0.02).toFixed(2));
      if (Number.isFinite(job.meanStd)) set("std", job.meanStd.toFixed(3));
      const checked = [...history].reverse().find(p => p.report && typeof p.report === "object")?.report || job.report;
      if (job.taskKind === "velocity") this.walkTiles(checked);
      if (job.taskKind === "standup" && Number.isInteger(checked?.up)) set(TRAINER_UP, `${checked.up} / 5`);
      if (job.taskKind === "motion" && Number.isFinite(checked?.meanErrorDeg)) set("goal", checked.meanErrorDeg.toFixed(1) + "°");
      this.host.querySelector('[data-tsec="stats"]')?.classList.remove("closed");
    }
    this.renderRuns();
    this.sync();
    this.draw();
  }

  /** An earlier run's last network (the running one's by its revision). */
  async runNetwork(job) {
    const remote = {remote: this.remoteConnection()};
    if (!job.current) return await this.remoteRequest(remote, "/v1/jobs/" + job.id + "/network", undefined, true);
    const now = await this.remoteRequest(remote, "/v1/jobs/" + job.id);
    if (!now.network) throw Error("No network saved yet.");
    return await this.remoteRequest(remote, "/v1/jobs/" + job.id + "/network/" + now.network, undefined, true);
  }

  async tryRun(job) {
    if (this.run) return;
    try {
      const bytes = await this.runNetwork(job);
      const preview = TRAINER_WALKS.has(job.taskKind) ? {kind: "velocity"}
        : Number.isFinite(job.duration) && job.duration > 0 ? {kind: job.taskKind, duration: job.duration} : null;
      this.onnx = {bytes, name: job.name || job.taskKind, task: job.taskKind, move: null, preview, iteration: job.iteration, token: "mag-" + job.id};
      this.handover = null;
      this.note = `${job.name || job.taskKind}: ${tr("iteration")} ${job.iteration}.`;
      if (preview) this.previewNetwork();
    } catch (error) { this.text(this.el.trRunsStatus, error.message); }
    this.sync();
  }

  async downloadRun(job, kind) {
    try {
      this.text(this.el.trRunsStatus, tr("Downloading ..."));
      const stem = `${job.name || job.taskKind}_${job.iteration}`;
      if (kind === "network") trainerDownload(`${stem}_kern.onnx`, await this.runNetwork(job), "application/octet-stream");
      else trainerDownload(`${stem}.kernckpt`, await this.remoteRequest({remote: this.remoteConnection()}, "/v1/jobs/" + job.id + "/checkpoint", undefined, true, 300000), "application/octet-stream");
      this.text(this.el.trRunsStatus, "");
    } catch (error) { this.text(this.el.trRunsStatus, error.message); }
  }

  remoteRecord(url) {
    try {
      const record = JSON.parse(localStorage.getItem("kern-lehrer.remote-job") || "null");
      return record?.url === url && /^[a-f0-9-]{36}$/.test(record.id) ? record : null;
    } catch { return null; }
  }

  rememberRemote(remote, id = remote.id) {
    if (!id) return;
    try {
      localStorage.setItem("kern-lehrer.remote-job", JSON.stringify({url:remote.url, id, stopping:!!remote.stopping, config:remote.body || remote.config || (this.remoteRecord(remote.url)?.id===id?this.remoteRecord(remote.url)?.config:undefined)}));
    } catch { /* recovery can still discover the active job on the server */ }
  }

  forgetRemote(url, id) {
    try {
      const record = this.remoteRecord(url);
      if (record && (!id || record.id === id)) localStorage.removeItem("kern-lehrer.remote-job");
    } catch { /* storage blocked */ }
  }

  discoverRemote() {
    if (!this.s || !this.el || this.run || this.localBusy || this.checkpointBusy || !this.el.trRemoteUrl.value.trim()) return;
    if(this.lastRemoteResult && this.onnx && this.el.trCompute.value==="mag")return;
    clearTimeout(this.remoteProbeTimer);
    this.remoteProbeTimer = null;
    void this.reconnectRemote({automatic:true});
  }

  // Read-only discovery: a reload never POSTs a new job or imports into a
  // potentially different level. The existing job remains authoritative.
  async reconnectRemote({automatic=false} = {}) {
    if (this.run || this.localBusy || this.checkpointBusy) return;
    let run, connection, record;
    try {
      connection = this.remoteConnection();
      record = this.remoteRecord(connection.url);
      run = this.run = {task: "motion", label: "mag", move: null, workers: [], collectors: [],
        total: 1, iteration: 0, paused: false, history: [], remote: {...connection,
          state: "waiting", id: null, busy: true, stopping: false, network: null}};
      this.status("Reconnecting to MAG ...");
      let data;
      try {
        data = await this.remoteRequest(run, "/v1/current");
      } catch (error) {
        if (this.run !== run) return;
        // The known idle response is not a connection failure. Other 404s
        // (e.g. a wrong server/path) remain errors.
        if (error.http !== 404 || error.message !== "no MAG training job") throw error;
        this.forgetRemote(connection.url);
        this.end(run);
        this.status("Connected to MAG. Ready to start training.");
        return;
      }
      if (this.run !== run) return;
      if (!/^[a-f0-9-]{36}$/.test(data.id) || !["jump","stand","motion","scenario","velocity","standup","velstand"].includes(data.taskKind)) throw Object.assign(Error("Invalid MAG job"), {remote: true});
      const terminal = ["done","stopped","error"].includes(data.state);
      if (automatic && terminal && (record?.id !== data.id || this.lastRemoteResult===data.id)) {
        // A terminal result already displayed in this tab must not be
        // reopened (or forgotten) on every visibility/online event.
        this.end(run);
        if(this.lastRemoteResult!==data.id)this.status("Connected to MAG. Ready to start training.");
        return;
      }
      this.el.trCompute.value = "mag";
      this.remoteDone = null;
      run.remote.id = data.id; run.remote.busy = false;
      run.remote.state = data.state;
      run.remote.stopping = !terminal && record?.id === data.id && !!record.stopping;
      run.remote.config=data.config || (record?.id===data.id?record.config:undefined);
      this.rememberRemote(run.remote);
      run.task = data.taskKind; run.label = "mag-" + data.id; run.token = run.label;
      run.total = data.total; run.envs = data.envs;
      run.count = data.workers; run.paused = data.state === "paused";
      this.recoveredConfig(run,data,record?.id===data.id?record:null);
      this.history=run.history;
      this.lastProgress=null;
      for(const tile of this.host.querySelectorAll("[data-stat] b"))this.text(tile,"-");
      this.onnx = null; this.handover = null;
      this.note = "Reconnected: the latest saved network can be previewed without changing this level.";
      if(data.config)await this.restoreRemoteHistory(run);
      if(this.run===run)await this.remotePractice(run);
    } catch (error) {
      if (run && this.run !== run) return;
      // Not mag's failure but the Studio's: said as what it is, and not tried again as if mag were away.
      if (run && !trainerRemoteFailure(error)) { this.studioFault(run, error); return; }
      if (run) this.end(run);
      if (automatic && !record) {
        // A stored address does not make MAG the default for new training.
        // Leave local mode usable if the optional host is offline.
        if (this.el.trCompute.value !== "mag") { this.status("Local training ready. MAG unavailable."); return; }
      }
      if (record) {
        this.el.trCompute.value = "mag";
        this.status("MAG connection interrupted — job may still be running. Reconnecting ...", true);
        if (this.s) {
          clearTimeout(this.remoteProbeTimer);
          this.remoteProbeTimer = setTimeout(() => {
            this.remoteProbeTimer = null;
            if (this.el.trCompute.value === "mag") this.discoverRemote();
          }, 5000);
        }
      } else this.status(error.message, true);
    }
  }

  /**
   * An error that is not mag's (trainerRemoteFailure) while a run on mag is followed - a fault in the
   * Studio's own code: the run is let go here (on mag it goes on), the error is the panel's status and
   * goes to the console. It is not a lost connection: nothing reconnects by itself.
   */
  studioFault(run, error) {
    console.error(error);
    clearTimeout(this.remoteProbeTimer);
    this.remoteProbeTimer = null;
    if (this.run === run) this.end(run);
    this.status("Studio error: " + (error?.message || error), true);
  }

  // A second transport, not a second trainer. The existing run, stats, goal
  // and ONNX delivery are shared with the local worker path.
  async remoteRequest(run, path, body, binary = false, timeoutMs = 12000) {
    const remote = run.remote;
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), timeoutMs);
    try {
      const headers = {"X-Kern-Lehrer": "1"};
      const raw=body instanceof Uint8Array;
      if (body !== undefined) headers["Content-Type"] = raw?"application/octet-stream":"application/json";
      const response = await fetch(remote.url + path, {method: body === undefined ? "GET" : "POST",
        headers, body: body === undefined ? undefined : raw?body:JSON.stringify(body), signal: controller.signal,
        cache: "no-store", credentials: "omit", redirect: "error", referrerPolicy: "no-referrer"});
      if (!response.ok) {
        const data = await response.json().catch(() => ({}));
        const error = Error(data.error || "MAG HTTP " + response.status);
        error.http = response.status;
        throw error;
      }
      return binary ? new Uint8Array(await response.arrayBuffer()) : await response.json();
    } catch (error) {
      // Whatever fails here is mag's or the way to it (trainerRemoteFailure): no connection, no answer in
      // time, an HTTP error, an answer that cannot be read.
      if (controller.signal.aborted) throw Object.assign(Error(timeoutMs===12000?"MAG did not respond within 12 seconds. Check Tailscale and browser local network access.":"Checkpoint transfer interrupted. Check MAG before retrying."), {remote: true});
      error.remote = true;
      throw error;
    } finally { clearTimeout(timeout); }
  }

  async remotePractice(run) {
    const remote = run.remote, live = () => this.run === run;
    const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
    this.status("Connecting to MAG ...");
    while (live()) {
      try {
        let data;
        if (!remote.id) {
          data = await this.remoteRequest(run, "/v1/jobs", remote.body);
          if (data.id !== remote.body.id) throw Object.assign(Error("MAG returned a different job id"), {http: 400});
          remote.id = data.id;
          this.rememberRemote(remote);
          run.token = "mag-" + data.id;
          // (which earlier training it goes on from is mag's to say: the furthest of its task and servos)
          const origin = data.config?.goOnFrom;
          if (run.robot?.asked) this.note = typeof origin === "string" ? `Goes on from mag's training ${origin.slice(0, 8)}.` : "mag has no earlier training of this task and these servos to go on from: it begins from nothing.";
        } else {
          data = await this.remoteRequest(run, "/v1/jobs/" + remote.id);
        }
        if (!live()) return;
        remote.state = data.state;
        run.count = data.workers;
        run.paused = data.state === "paused";
        if (data.stats && data.stats.iteration > run.iteration) {
          run.iteration = data.stats.iteration;
          this.stats(run, data.stats, data.stats.collectSeconds + data.stats.learnSeconds,
            !run.history?.some(p=>p.it===data.stats.iteration));
        }
        if (data.report) this.goal(run, data.report);
        // Stop is independent of model download (even an invalid ONNX cannot block it).
        if (remote.stopping && !["stopping", "done", "stopped", "error"].includes(data.state)) {
          await this.remoteRequest(run, "/v1/jobs/" + remote.id + "/stop", {});
          await wait(200); continue;
        }
        if (data.network && data.network !== remote.network) {
          try {
            const bytes = await this.remoteRequest(run, "/v1/jobs/" + remote.id + "/network/" + encodeURIComponent(data.network), undefined, true);
            if (!live()) return;
            try { this.acceptNetwork(run, bytes, data.networkIteration ?? run.iteration); }
            catch (error) { this.note = "Network saved on MAG; level import failed: " + error.message; }
            remote.network = data.network;
          } catch (error) {
            // A snapshot transfer can fail independently of the job. Keep
            // control attached and retry, rather than treating a download
            // 404 as a missing training job.
            if (!live()) return;
            this.note = "Network download interrupted; retrying.";
            this.sync();
            await wait(error.http === 409 ? 200 : 1500);
            continue;
          }
        }
        if (["done", "stopped", "error"].includes(data.state)) {
          if(data.config)await this.restoreRemoteHistory(run);
          // A training that ends by its checks is stopped by mag (kern/tools/mag-bericht.sh), not from here.
          const byChecks=data.state==="stopped" && !remote.stopping && !data.interrupted && data.config?.endAfterPasses>0;
          remote.stopping=false;
          this.remoteDone={id:remote.id,state:data.state,iteration:data.stats?.iteration??run.iteration,total:data.total??run.total,name:run.name};
          this.lastRemoteResult=remote.id;
          this.rememberRemote(remote);
          this.end(run);
          this.status(byChecks ? `Stopped on mag, not from this Studio: by its checks (its last ${data.config.endAfterPasses} checked networks passed) or by someone else. Latest network and checkpoint kept.` : data.message, data.state === "error"); return;
        }
        this.status(remote.stopping ? "Stop requested; waiting for MAG to finish." :
          data.message + (data.gpus ? ` · ${data.workers} CPU threads · ${data.gpus} HIP GPU(s)` : ""));
        await wait(1000);
      } catch (error) {
        if (!live()) return;
        if (!trainerRemoteFailure(error)) { this.studioFault(run, error); return; }
        if (error.http && error.http < 500 && (!remote.id || error.http === 404 || error.http === 403)) {
          this.end(run); this.status(error.message + (remote.id ? " — check MAG if the job is still running." : ""), true); return;
        }
        this.status("MAG connection interrupted: " + error.message + " — job may still be running. Reconnecting ...", true);
        await wait(2000);
      }
    }
  }

  async remoteControl(run, action) {
    const remote = run.remote;
    if (!remote.id || remote.busy) return;
    remote.busy = true; this.sync();
    try {
      const data = await this.remoteRequest(run, "/v1/jobs/" + remote.id + "/" + action, {});
      if (this.run !== run) return;
      remote.state = data.state; run.paused = data.state === "paused";
      this.status(data.message);
    } catch (error) {
      if (this.run === run) this.status("MAG control not confirmed: " + error.message, true);
    } finally { remote.busy = false; if (this.run === run) this.sync(); }
  }

  async practice(run) {
    const live = () => this.run === run;
    while (live() && run.iteration < run.total && !run.localStopping) {
      if (run.paused) { await new Promise(r => setTimeout(r, 200)); continue; }
      const t0 = performance.now();
      const rollouts = await Promise.all(run.collectors.map(w =>
        trainerCall(w, {type: "collect", policy: run.policy.slice(0), iteration: run.iteration + 1, steps: run.steps}, "rollout").then(d => d.rollout)));
      const learned = await trainerCall(run.learner, {type: "learn", rollouts}, "learned", rollouts);
      if (!live()) return;
      run.policy = learned.policy;
      run.iteration = learned.stats.iteration;
      run.lastStats=learned.stats;
      const seconds=(performance.now()-t0)/1000;
      if(learned.stats.episodes)run.history.push({it:run.iteration,ret:learned.stats.meanReturn,len:learned.stats.meanLength*0.02});
      if (run.iteration % 25 === 0 || run.iteration === run.total) {
        if (TRAINER_GOAL[run.task] || run.task === "velocity") run.lastReport=(await trainerCall(run.learner, {type:"evaluate",episodes:5},"evaluated")).report;
      }
      if(!live())return;
      await this.saveLocal(run);
      this.stats(run,learned.stats,seconds,false);
      if(run.lastReport)this.goal(run,run.lastReport);
      if(run.iteration%25===0||run.iteration===run.total)await this.export(run);
    }
    if (!live()) return;
    await this.finishLocal(run,!!run.localStopping);
  }

  /** The learner's network as ONNX: a motion's goes into the level (Level::motions), the others are for download. */
  async export(run) {
    const d = await trainerCall(run.learner, {type: "export"}, "onnx");
    if (this.run !== run) return;
    this.acceptNetwork(run, new Uint8Array(d.onnx), run.iteration);
  }

  acceptNetwork(run, bytes, iteration) {
    if (this.run !== run) return;
    let duration=null;
    if(run.task==="motion" && typeof run.name==="string" && run.name.startsWith("motion:")){
      try{duration=JSON.parse(run.name.slice(7)).duration;}catch{}
    }
    // A motion's network plays its motion once; a walking network (velocity) walks on the stage, driven by the keys, the pad or the touch stick.
    const preview=TRAINER_WALKS.has(run.task)?{kind:"velocity"}:Number.isFinite(duration)&&duration>0?{kind:run.task,duration}:null;
    this.onnx = {bytes, name: run.label, task: run.task, move: null, preview, iteration, token: run.token};
    // A walking network goes onto the duck at once, every checkpoint of the run: the stage shows what
    // the training has learned so far, live (the duck keeps walking; the newer network takes over).
    if (preview?.kind === "velocity" && this.s) this.previewNetwork();
    if (run.move) {
      this.handover = {name: run.move, onnx: toBase64(bytes), run: run.token, iteration};
      const why = this.deliver();
      if (why) throw Error(why);
    } else {
      this.note = `The network is ready to download (iteration ${iteration}).`;
    }
    this.sync();
  }

  previewNetwork() {
    const net=this.onnx;
    if(!net)return;
    const r=net.move ? this.engine.command({cmd:"trainerTest",move:net.move})
      : net.preview ? this.engine.command({cmd:"trainerPreview",...net.preview,onnx:toBase64(net.bytes)}) : null;
    if(r&&!r.ok)this.toast(r.error);
  }

  /**
   * Hands the newest network to the level; one training run is one step of its history. While the
   * level is played it takes no changes: the network waits and goes in when it stops (render()).
   * Returns why the level did not take it, or "".
   */
  deliver() {
    const h = this.handover;
    const r = this.engine.command({cmd: "trainerLearned", name: h.name, onnx: h.onnx, run: h.run});
    if (r.ok) {
      this.handover = null;
      if (this.onnx) this.onnx.move = h.name;
      this.note = `The level's ducks know "${h.name}" now (iteration ${h.iteration}).`;
    } else if (r.later) {
      this.note = "The network goes into the level when it stops playing.";
    } else {
      this.handover = null;
      return r.error;
    }
    this.sync();
    return "";
  }

  stats(run, s, seconds, append=true) {
    const set = (id, text) => this.text(this.host.querySelector(`[data-stat="${id}"] b`), text);
    set("it", s.iteration);
    set("steps", Math.round(s.steps).toLocaleString());
    set("sps", Math.round(run.remote ? s.sps : run.count * run.envs * run.steps / seconds).toLocaleString());
    if (s.episodes) {
      set("ret", s.meanReturn.toFixed(2));
      set("len", (s.meanLength * 0.02).toFixed(2));
      if(append)run.history.push({it: s.iteration, ret: s.meanReturn, len: s.meanLength * 0.02});
    }
    set("std", s.meanStd.toFixed(3));
    this.status(`Learning: iteration ${s.iteration} of ${run.total}, collecting ${s.collectSeconds.toFixed(2)} s, learning ${s.learnSeconds.toFixed(2)} s`);
    this.draw();
  }

  /** How the network does now (evaluation episodes on the clean robot): the task's own measure. */
  goal(run, r) {
    if (!r) return;
    const set = (id, text) => this.text(this.host.querySelector(`[data-stat="${id}"] b`), text);
    if (run.task === "motion") set("goal", Number.isFinite(r.meanErrorDeg) ? r.meanErrorDeg.toFixed(1) + "°" : "-");
    if (run.task === "velocity") this.walkTiles(r);
    if (run.task === "standup") set(TRAINER_UP, Number.isInteger(r.up) ? `${r.up} / 5` : "-");
  }

  /** A walking network's check on the tiles (TRAINER_WALK). */
  walkTiles(r) {
    const set = (id, text) => this.text(this.host.querySelector(`[data-stat="${id}"] b`), text);
    const ok = t => t && Number.isFinite(t.speed) && Number.isFinite(t.rate);
    set("fwd", ok(r?.forward) ? r.forward.speed.toFixed(2) + " m/s" : "-");
    set("turn", ok(r?.turn) ? r.turn.rate.toFixed(2) + " rad/s" : "-");
    set("stepping", ok(r?.forward) ? r.forward.touchdowns.toFixed(1) : "-");
    set("falls", Number.isInteger(r?.falls) ? `${r.falls} / 3` : "-");
  }

  pause() {
    const run = this.run;
    if (!run) return;
    if (run.remote) { void this.remoteControl(run, run.paused ? "resume" : "pause"); return; }
    run.paused = !run.paused;
    this.status(run.paused ? "Paused." : "Learning ...");
  }

  stop() {
    const run = this.run;
    if (!run) return;
    if (run.remote) {
      run.remote.stopping = true;
      this.rememberRemote(run.remote, run.remote.id || run.remote.body?.id);
      this.status("Stop requested; waiting for MAG to save and release its resources.");
      return;
    }
    run.localStopping=true;
    run.paused=false;
    this.status("Stop requested; saving local training at the next complete checkpoint.");
  }

  /** Ends the run: its workers go; the newest exported network stays (one that waits for the level still goes in). */
  end(run) {
    if (this.run === run) {
      if(!run.remote || run.remote.id)this.lastProgress=Math.min(100,100*run.iteration/run.total);
      this.run = null;
    }
    for (const w of run.workers) w.terminate();
    if (run.workerUrl) URL.revokeObjectURL(run.workerUrl);
    run.wake?.release?.().catch(() => {});
    run.localLease?.();run.localLease=null;
    this.sync();
  }

  /** The curve of the run: mean episode return and episode length over the iterations. */
  draw() {
    const c = this.el?.trChart;
    if (!c || !c.clientWidth) return;
    const history = this.viewing?.history || this.history || [], dpr = devicePixelRatio || 1, w = c.clientWidth, h = c.clientHeight;
    c.width = w * dpr;
    c.height = h * dpr;
    const g = c.getContext("2d");
    g.scale(dpr, dpr);
    g.clearRect(0, 0, w, h);
    const css = getComputedStyle(document.documentElement), pad = 26;
    g.strokeStyle = css.getPropertyValue("--line2");
    g.lineWidth = 1;
    g.strokeRect(pad, 8, w - 2 * pad, h - 8 - pad);
    if (history.length < 2) return;
    const line = (key, color) => {
      const v = history.map(p => p[key]), lo = v.reduce((a,b)=>Math.min(a,b),Infinity), hi = v.reduce((a,b)=>Math.max(a,b),-Infinity), span = hi - lo || 1;
      g.strokeStyle = color;
      g.lineWidth = 2;
      g.beginPath();
      history.forEach((p, i) => {
        const x = pad + (w - 2 * pad) * (i / (history.length - 1)), y = h - pad - (h - 8 - pad) * ((p[key] - lo) / span);
        if (i) g.lineTo(x, y); else g.moveTo(x, y);
      });
      g.stroke();
      return [lo, hi];
    };
    const [lo, hi] = line("ret", css.getPropertyValue("--play").trim());
    line("len", css.getPropertyValue("--accent").trim());
    g.fillStyle = css.getPropertyValue("--dim").trim();
    g.font = "10px system-ui";
    g.fillText(hi.toFixed(1), 2, 16);
    g.fillText(lo.toFixed(1), 2, h - pad);
    g.textAlign = "right";
    g.fillText(String(history[history.length - 1].it), w - pad, h - 8);
  }
}
