// Kern Studio's Roboter panel: the real Micro Duck (docs/roboter.md). The duck's own daemon
// (kern/tools/kern_robotd.cpp, on its Radxa) owns the servo bus and serves this Studio; the panel speaks
// to it over a WebSocket on the same origin: the replica Studio's servo page - finding the servos, new
// ids, holding and releasing, goals, the official poses, the zero calibration and its undo, registers -
// and Kern's own: the duck's pose mirrored onto the Lehrer's puppet, the puppet's pose sent to the duck.
//
// Opened from https://kernengine.de the browser does not let a page talk to ws:// on the local network:
// the panel then says where the duck's own Studio is (http://<duck>:8080/studio/).
import {tr, escHtml} from "./game.mjs";

/** The address of the duck last connected to (this device). */
const ROBOT_ADDRESS = "kern-studio.robot-address.v1";
/** The servos in Pollen's order (JOINT_IDS) and what they are. */
const ROBOT_IDS = [20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 10, 11, 12, 13, 14];
const ROBOT_NAMES = ["left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle", "neck_pitch", "head_pitch", "head_yaw",
  "head_roll", "mouth", "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle"];
const ROBOT_MOUTH = 9;   // the model (and the Lehrer's puppet) has 14 joints: all but the mouth
const ROBOT_OFFICIAL = [["zero", "Zero"], ["stand", "Stand"], ["sit", "Sit"], ["fold", "Fold"]];
const ROBOT_DEG = 180 / Math.PI;
const robotStore = {
  get(k) { try { return localStorage.getItem(k); } catch { return null; } },
  set(k, v) { try { localStorage.setItem(k, v); } catch { /* private window */ } },
};

export class RobotPanel {
  /** engine: the Studio's engine (its commands drive the Lehrer's puppet); toast(text). */
  constructor({engine, icon, toast, runCommand, getState}) {
    this.engine = engine;
    this.icon = icon;
    this.toast = toast;
    this.runCommand = runCommand;
    this.getState = getState || (() => null);
    this.ws = null;
    this.seq = 0;
    this.waiting = new Map();
    this.info = null;
    this.rows = new Map();
    this.open = false;
    this.mirror = false;
    this.selected = new Set();
    this.found = null;
    this.host = document.getElementById("robot");
    document.getElementById("robotBtn").onclick = () => this.toggle();
    document.getElementById("robotClose").onclick = () => this.toggle(false);
  }

  toggle(open = !this.open) {
    this.open = open;
    document.getElementById("main").classList.toggle("robot-open", open);
    document.getElementById("robotPanel").hidden = !open;
    document.getElementById("robotBtn").classList.toggle("on", open);
    if (open && !this.built) this.build();
    if (open && !this.ws) this.connect(this.defaultAddress());
    if (this.ws?.readyState === 1) this.call("telemetry", {on: open});
  }

  /** The duck's own Studio (served by kern_robotd) speaks to it on its own origin. */
  defaultAddress() {
    if (location.protocol === "http:" && !/^(localhost|127\.)/.test(location.hostname) || location.port === "8080") return location.host;
    return robotStore.get(ROBOT_ADDRESS) || "";
  }

  // ---- the connection ----
  connect(address) {
    address = (address || "").trim().replace(/^wss?:\/\//, "").replace(/^https?:\/\//, "").replace(/\/.*$/, "");
    this.el.rbAddress.value = address;
    if (this.ws) { this.ws.onclose = null; this.ws.close(); this.ws = null; }
    this.info = null;
    if (!address) { this.status("Enter the duck's address (its name or IP, port 8080)."); this.sync(); return; }
    if (location.protocol === "https:") {
      this.status(`This page is https: the browser does not reach the duck from here. Open the duck's own Studio: http://${address}/studio/`, true);
      this.sync();
      return;
    }
    this.status(`Connecting to ${address} ...`);
    let ws;
    try { ws = new WebSocket(`ws://${address}/robot/ws`); } catch (e) { this.status(String(e.message || e), true); return; }
    this.ws = ws;
    ws.onopen = async () => {
      robotStore.set(ROBOT_ADDRESS, address);
      this.info = await this.call("hello");
      this.status(`${this.info.virtual ? "Virtual duck" : "Duck"} on ${address} · bus ${this.info.port} · gains P${this.info.gains.kp} D${this.info.gains.kd} limit ${this.info.gains.limit}`);
      this.el.rbCal.textContent = this.info.calibration;
      if (this.open) this.call("telemetry", {on: true});
      this.sync();
    };
    ws.onmessage = e => {
      let m;
      try { m = JSON.parse(e.data); } catch { return; }
      if (m.t === "state") { this.state(m); return; }
      const w = this.waiting.get(m.seq);
      if (w) { this.waiting.delete(m.seq); w(m); }
    };
    ws.onclose = () => {
      if (this.ws !== ws) return;
      this.ws = null;
      this.info = null;
      for (const w of this.waiting.values()) w({ok: false, error: "The connection closed"});
      this.waiting.clear();
      this.status(`No connection to ${address}. Is the duck on and kern_robotd running?`, true);
      this.sync();
    };
  }

  /** One operation of the daemon; resolves with its answer ({ok, ...} or {ok: false, error}). */
  call(op, args = {}) {
    if (!this.ws || this.ws.readyState !== 1) return Promise.resolve({ok: false, error: "Not connected to the duck"});
    const seq = ++this.seq;
    this.ws.send(JSON.stringify({seq, op, ...args}));
    return new Promise(resolve => this.waiting.set(seq, resolve));
  }

  async act(op, args = {}, done = null) {
    const r = await this.call(op, args);
    if (!r.ok) this.toast(tr(r.error || "The duck refused"));
    else if (done) done(r);
    return r;
  }

  status(text, bad = false) {
    if (!this.el) return;
    this.el.rbStatus.textContent = text;
    this.el.rbStatus.classList.toggle("bad", bad);
  }

  // ---- what the duck says ----
  state(m) {
    for (const r of m.rows) this.rows.set(r.id, r);
    this.halted = m.halted;
    this.imu = m.imu || null;
    this.walking = !!m.walking;
    if (this.el) this.el.rbWalkState.textContent = m.walking ? `Walking · ${m.walk_ticks} ticks` : m.walk_ended ? `Not walking (${m.walk_ended})` : "";
    this.renderRows();
    if (this.mirror) this.mirrorPose();
  }

  /** The real duck's 14 model joints (the puppet's order), null where a servo did not answer. */
  pose() {
    const out = [];
    ROBOT_IDS.forEach((id, i) => {
      if (i === ROBOT_MOUTH) return;
      const r = this.rows.get(id);
      out.push(r?.at && Number.isFinite(r.rad) ? r.rad : null);
    });
    return out;
  }

  mirrorPose() {
    const joints = this.pose();
    if (joints.some(v => v == null)) return;
    if (!this.lehrerPosing()) return;
    const r = this.engine.command({cmd: "trainerMirror", joints});
    if (!r?.ok && r?.error) { this.mirror = false; this.el.rbMirror.checked = false; this.toast(tr(r.error)); }
  }

  lehrerPosing() {
    const s = this.getState();
    return !s || !s.trainer || s.trainer.stage !== "test";
  }

  // ---- the panel ----
  build() {
    this.built = true;
    const icon = this.icon;
    const sec = (id, label, body, closed = false) => `<div class="sec${closed ? " closed" : ""}" data-rsec="${id}"><div class="sec-head"><span class="tw">${icon("chevron")}</span><span>${label}</span></div><div class="sec-body">${body}</div></div>`;
    const field = (label, editor) => `<div class="f"><label>${label}</label><div class="v">${editor}</div><span></span></div>`;
    this.host.innerHTML =
      sec("link", "Connection",
        field("Duck", `<input class="txt" id="rbAddress" placeholder="duck.local:8080" spellcheck="false" autocomplete="off">`) +
        `<div class="tr-buttons"><button class="btn small" id="rbConnect" type="button">Connect</button></div>` +
        `<p class="tr-note" id="rbStatus"></p><p class="tr-note dim" id="rbCal" data-i18n-skip></p>`) +
      sec("servos", "Servos",
        `<div class="tr-buttons"><button class="btn small go" id="rbHoldAll" type="button" title="Torque on: each goal first onto where the joint is (no jump), with the main program's P / D / limit">Hold all</button>` +
        `<button class="btn small" id="rbRelease" type="button" title="Every torque off at once, latched until someone holds again">Release all</button>` +
        `<button class="btn small" id="rbStop" type="button" title="Moves stop where the joints are">Stop</button></div>` +
        `<div class="rb-imu" id="rbImu" data-i18n-skip></div>` +
        `<div class="rb-table" id="rbRows" data-i18n-skip></div>`) +
      sec("ids", "New servos (ids)",
        `<p class="tr-note">One new servo on the bus at a time: a servo comes with id 1. Find it, give it the id of its place, stick the number on it.</p>` +
        `<div class="tr-buttons"><button class="btn small" id="rbFind" type="button">Find servos (0-253)</button></div>` +
        `<div id="rbFound" data-i18n-skip></div>`, true) +
      sec("poses", "Poses",
        field("Time", `<input class="num" id="rbSeconds" value="2" inputmode="decimal"> <span class="dim">s</span>`) +
        `<div class="tr-buttons">${ROBOT_OFFICIAL.map(([k, l]) => `<button class="btn small" data-official="${k}" type="button">${l}</button>`).join("")}</div>`) +
      sec("zero", "Zero calibration",
        `<p class="tr-note">Hold the duck in its zero pose (the official keyframe "Zero"), select the servos in the table, then calibrate: each one's present reading becomes 2048. Undo writes the old offsets back.</p>` +
        `<div class="tr-buttons"><button class="btn small" id="rbCalibrate" type="button">Calibrate selected</button><button class="btn small" id="rbUndo" type="button">Undo last</button></div>`, true) +
      sec("lehrer", "Lehrer",
        `<p class="tr-note">With the Lehrer open (posing): the puppet follows the real duck - release the duck, pose it by hand, press + Keyframe. Or the real duck takes the puppet's pose.</p>` +
        `<label class="rb-check"><input type="checkbox" id="rbMirror"> Puppet follows the duck</label>` +
        `<div class="tr-buttons"><button class="btn small" id="rbToDuck" type="button">Duck takes the puppet's pose</button></div>`) +
      sec("walk", "Walk (Kern's network)",
        `<p class="tr-note">The duck stands up into the network's pose in one second, then walks on velstand at 50 Hz. It needs a calibration that allows motion. Tilted more than 26° it lets go.</p>` +
        field("Forward", `<input type="range" class="tr-range" id="rbVx" min="-0.3" max="0.3" step="0.01" value="0"><output class="tr-out" id="rbVxOut">0</output>`) +
        field("Sideways", `<input type="range" class="tr-range" id="rbVy" min="-0.3" max="0.3" step="0.01" value="0"><output class="tr-out" id="rbVyOut">0</output>`) +
        field("Turn", `<input type="range" class="tr-range" id="rbWz" min="-1" max="1" step="0.05" value="0"><output class="tr-out" id="rbWzOut">0</output>`) +
        `<div class="tr-buttons"><button class="btn small go" id="rbWalk" type="button">Walk</button><button class="btn small" id="rbWalkStop" type="button">Stop walking</button></div>` +
        `<p class="tr-note" id="rbWalkState" data-i18n-skip></p>`, true) +
      sec("file", "Calibration file",
        `<p class="tr-note">/etc/robot/feetech-ft5/hd1910-calibration.toml - the file the duck's runtime reads.</p>` +
        `<textarea id="rbFile" class="rb-file" spellcheck="false" data-i18n-skip></textarea>` +
        `<div class="tr-buttons"><button class="btn small" id="rbLoad" type="button">Read</button><button class="btn small" id="rbSave" type="button">Save</button></div>`, true);
    this.el = {};
    for (const n of this.host.querySelectorAll("[id]")) this.el[n.id] = n;
    for (const h of this.host.querySelectorAll(".sec-head")) h.onclick = () => h.parentElement.classList.toggle("closed");
    const el = this.el;
    el.rbConnect.onclick = () => this.connect(el.rbAddress.value);
    el.rbAddress.onkeydown = e => { if (e.key === "Enter") this.connect(el.rbAddress.value); };
    el.rbHoldAll.onclick = () => this.act("torque", {on: 1}, r => this.reportTorque(r));
    el.rbRelease.onclick = () => this.act("estop");
    el.rbStop.onclick = () => this.act("stop");
    el.rbFind.onclick = () => this.find();
    el.rbCalibrate.onclick = () => this.calibrate();
    el.rbUndo.onclick = () => this.act("undo", {}, r => this.toast(`Undone: ${r.undone.join(", ") || "none"}`));
    el.rbMirror.onchange = () => {
      this.mirror = el.rbMirror.checked;
      if (this.mirror && !this.lehrerPosing()) this.toast("Open the Lehrer and its posing stage first");
      if (this.mirror) this.runCommand?.({cmd: "trainer", open: true});
    };
    el.rbToDuck.onclick = () => {
      const r = this.engine.command({cmd: "trainerPose"});
      if (!r?.ok) { this.toast(tr(r?.error || "Open the Lehrer first")); return; }
      const rad = [];
      let k = 0;
      ROBOT_IDS.forEach((id, i) => rad.push(i === ROBOT_MOUTH ? null : r.joints[k++]));
      this.act("joints", {rad, seconds: this.seconds()});
    };
    const twist = () => [+el.rbVx.value, +el.rbVy.value, +el.rbWz.value];
    for (const [r, o] of [[el.rbVx, el.rbVxOut], [el.rbVy, el.rbVyOut], [el.rbWz, el.rbWzOut]])
      r.oninput = () => { o.textContent = r.value; if (this.walking) this.call("walk", {on: 1, twist: twist()}); };
    el.rbWalk.onclick = () => this.act("walk", {on: 1, twist: twist()});
    el.rbWalkStop.onclick = () => { for (const r of [el.rbVx, el.rbVy, el.rbWz]) { r.value = 0; r.oninput(); } this.act("walk", {on: 0}); };
    el.rbLoad.onclick = () => this.act("calibration", {}, r => { el.rbFile.value = r.text; });
    el.rbSave.onclick = () => this.act("save_calibration", {text: el.rbFile.value}, r => { el.rbFile.value = r.text; this.toast("Calibration saved"); });
    this.host.addEventListener("click", e => {
      const b = e.target.closest("button");
      if (!b) return;
      if (b.dataset.official) this.act("official", {key: b.dataset.official, seconds: this.seconds()});
      const id = +b.closest("[data-id]")?.dataset.id;
      if (b.dataset.hold != null) this.act("torque", {ids: [id], on: +b.dataset.hold}, r => this.reportTorque(r));
      if (b.dataset.jog) {
        const r = this.rows.get(id);
        if (r?.at) this.act("goal", {id, pos: r.goal + +b.dataset.jog});
      }
      if (b.dataset.setid) {
        const to = +this.host.querySelector(`[data-target="${b.dataset.setid}"]`).value;
        this.act("set_id", {old: +b.dataset.setid, new: to}, () => { this.toast(`Servo ${b.dataset.setid} is now ${to}: stick the number on it`); this.find(); });
      }
    });
    this.host.addEventListener("change", e => {
      const c = e.target.closest("[data-pick]");
      if (!c) return;
      if (c.checked) this.selected.add(+c.dataset.pick); else this.selected.delete(+c.dataset.pick);
    });
    this.sync();
  }

  seconds() { const s = parseFloat(this.el.rbSeconds.value); return Number.isFinite(s) && s >= 0 ? Math.min(s, 20) : 2; }

  reportTorque(r) {
    const bad = Object.entries(r.bad || {});
    if (bad.length) this.toast(bad.map(([id, why]) => `${id}: ${why}`).join(" · "));
  }

  async find() {
    this.el.rbFound.innerHTML = `<p class="tr-note">Searching ...</p>`;
    const r = await this.call("find");
    if (!r.ok) { this.el.rbFound.innerHTML = `<p class="tr-note bad">${escHtml(r.error)}</p>`; return; }
    const free = ROBOT_IDS.filter(id => !r.found.some(f => f.id === id));
    const opts = free.map(id => `<option value="${id}">${id} · ${ROBOT_NAMES[ROBOT_IDS.indexOf(id)]}</option>`).join("");
    this.el.rbFound.innerHTML = r.found.map(f => {
      const what = f.kind === "imu" ? "IMU board" : f.known ? `${f.joint}` : "new servo";
      const set = f.kind === "servo" && !f.known && free.length
        ? `<select class="txt" data-target="${f.id}">${opts}</select><button class="btn small" data-setid="${f.id}" type="button">Set id</button>` : "";
      return `<div class="rb-found"><b>${f.id}</b><span>${escHtml(what)}${f.firmware ? ` · fw ${f.firmware}` : ""}</span>${set}</div>`;
    }).join("") + (r.missing.length ? `<p class="tr-note">Not on the bus: ${r.missing.join(", ")}</p>` : `<p class="tr-note">All 15 servos answer.</p>`);
  }

  async calibrate() {
    const ids = ROBOT_IDS.filter(id => this.selected.has(id));
    if (!ids.length) { this.toast("Select the servos to calibrate in the table"); return; }
    const plan = await this.call("calib_plan", {ids});
    if (!plan.ok) { this.toast(tr(plan.error)); return; }
    const far = plan.rows.filter(r => r.diff_deg != null && Math.abs(r.diff_deg) > plan.big_deg);
    if (far.length && !confirm(`${far.map(r => `${r.id}: ${r.diff_deg}°`).join(", ")} - more than ${plan.big_deg}° from zero. Calibrate anyway?`)) return;
    this.act("calibrate", {ids}, r => {
      const bad = Object.entries(r.bad);
      this.toast(`Calibrated: ${r.calibrated.join(", ") || "none"}` + (bad.length ? ` · not: ${bad.map(([id, w]) => `${id} (${w})`).join(", ")}` : ""));
    });
  }

  sync() {
    if (!this.el) return;
    const on = !!this.info;
    for (const id of ["rbHoldAll", "rbRelease", "rbStop", "rbFind", "rbCalibrate", "rbUndo", "rbToDuck", "rbLoad", "rbSave", "rbWalk", "rbWalkStop"]) this.el[id].disabled = !on;
    for (const b of this.host.querySelectorAll("[data-official]")) b.disabled = !on;
    this.renderRows();
  }

  renderRows() {
    if (!this.el) return;
    const imu = this.imu;
    this.el.rbImu.textContent = imu ? `IMU ${imu.ready ? "" : "(settling) "}gravity ${imu.gravity.map(v => v.toFixed(2)).join(" ")} · gyro ${imu.gyro.map(v => (v * ROBOT_DEG).toFixed(1)).join(" ")} °/s` : this.info ? "IMU board: no answer" : "";
    const head = `<div class="rb-row rb-head"><span></span><span>Id</span><span>Joint</span><span>Angle</span><span>Raw</span><span>°C</span><span>V</span><span>mA</span><span></span></div>`;
    const rows = ROBOT_IDS.map((id, i) => {
      const r = this.rows.get(id);
      const at = r?.at;
      const hold = r?.torque === 1;
      return `<div class="rb-row${at ? "" : " off"}${hold ? " hold" : ""}" data-id="${id}">` +
        `<input type="checkbox" data-pick="${id}"${this.selected.has(id) ? " checked" : ""} aria-label="Select ${id}">` +
        `<b>${id}</b><span class="rb-name">${ROBOT_NAMES[i].replace(/_/g, " ")}</span>` +
        `<span>${at && Number.isFinite(r.rad) ? (r.rad * ROBOT_DEG).toFixed(1) + "°" : "-"}</span><span>${at ? r.pos : "-"}</span>` +
        `<span>${at ? r.temp : ""}</span><span>${at ? r.volt.toFixed(1) : ""}</span><span>${at ? Math.round(r.current_ma) : ""}</span>` +
        `<span class="rb-acts"><button class="btn small" data-jog="-20" type="button" title="Goal 20 steps down"${at && hold ? "" : " disabled"}>-</button>` +
        `<button class="btn small" data-jog="20" type="button" title="Goal 20 steps up"${at && hold ? "" : " disabled"}>+</button>` +
        `<button class="btn small${hold ? "" : " go"}" data-hold="${hold ? 0 : 1}" type="button"${at && this.info ? "" : " disabled"}>${hold ? "Release" : "Hold"}</button></span></div>`;
    }).join("");
    const html = head + rows;
    if (html !== this.lastRows) { this.lastRows = html; this.el.rbRows.innerHTML = html; }
  }
}
