// Kern Studio's Roboter panel: the real Micro Duck (docs/roboter.md). The duck's own daemon
// (kern/tools/kern_robotd.cpp, on its Radxa) owns the servo bus; this panel speaks to it over a
// WebSocket - ws:// when the Studio comes from the duck itself, wss:// (port 8443, the duck's own
// certificate, trusted once) when it comes from https://kernengine.de.
//
// Everything of the replica Studio's servo and IMU pages (servo_ops.py, imu.py / imu_calib.py): finding
// servos and giving them ids, holding and releasing, goals, the official and the saved poses, the
// Lebendigkeit, the zero calibration and its undo, directions, registers, the timing test, the IMU
// mounting; and Kern's own: the duck on Kern's controller (walking, its moves, head, beak, autonomy, a
// gamepad), the Lehrer's networks sent to the duck, its pose mirrored onto the Lehrer's puppet, the
// robot log for the digital twin, the calibration file.
import {tr, escHtml} from "./game.mjs";
import {CALIB_PICTURES} from "./calib_pictures.mjs";

/** The address of the duck last connected to (this device). */
const ROBOT_ADDRESS = "kern-studio.robot-address.v1";
const ROBOT_TOOLS = "kern-studio.robot-tools.v1";  // "1": setting up and tools are shown
const ROBOT_KEYS = "kern-studio.robot-keys.v1";   // {address: the duck's key} - what a link with #key= brought, kept on this device
/** The servos in Pollen's order (JOINT_IDS) and what they are. */
const ROBOT_IDS = [20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 10, 11, 12, 13, 14];
const ROBOT_NAMES = ["left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle", "neck_pitch", "head_pitch", "head_yaw",
  "head_roll", "mouth", "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle"];
const ROBOT_MOUTH = 9;   // the model (and the Lehrer's puppet) has 14 joints: all but the mouth
const ROBOT_OFFICIAL = [["zero", "Zero"], ["stand", "Stand"], ["sit", "Sit"], ["fold", "Fold"]];
const ROBOT_SKILLS = [["sit", "Sit / stand"], ["pick", "Pick up"], ["kick_left", "Kick left"], ["kick_right", "Kick right"], ["roulade", "Roulade"], ["jump", "Jump"]];
const ROBOT_IMU_STEPS = [["still", "Stand still (3 s, hands off)"], ["fwd", "Tilt forward (head down), hold 1 s"], ["back", "Tilt back, hold 1 s"],
  ["left", "Tilt to its left, hold 1 s"], ["right", "Tilt to its right, hold 1 s"]];
/** The first start, step by step (docs/roboter.md "Der erste Start"): the daemon's checklist in the order to do it, each
 *  with the section of this panel that does it and what to do there. */
const ROBOT_INSTALL = "curl -fsSL https://kernengine.de/robot/install.sh | sudo bash -s -- --replace";
const ROBOT_START = {
  // (a step of several things to do is a list, and it may open more than one section: [section, label] each)
  zero: ["calib", "Calibrate leads you through joint by joint, with a picture for each."],
  imu: ["calib", "Calibrate does this too, at its end."],
  motion: ["file", "Zeros and IMU are done: one press allows the duck to move on its controller (motion_enabled in its calibration file)."],
  pad: ["pad", "Optional: pair a Bluetooth gamepad with the duck. It also walks from this panel."],
  estop: ["servos", "Hold all servos, then press Release all once: everything must go limp at once. This is your emergency stop."],
  stood: ["walk", "Hold the duck up or put it on a stand, press Walk without a command: it rises and stands for 3 seconds."],
  walked: ["walk", "On the floor with room around it: push Forward all the way and let it walk 5 seconds. Stop is next to it."],
  weight: ["start", "Put the whole duck with its battery on a kitchen scale and enter what it shows, in grams."],
};
/** Where its weight sits, measured with the same scale (kern_robotd op "weight" {toes_kg}; docs/eigene-ente.md, step 6). */
const BALANCE_STEPS = [
  "Press Hold the standing pose. The duck stays stiff from now on.",
  "Put a book as high as the scale next to it. Lay a pencil across the scale and one across the book, and set the scale to 0.",
  "Stand the duck on both pencils: the very front of its feet over the pencil on the scale, the very back over the one on the book.",
  "Keep your hands close without touching it. Enter what the scale shows and press Save while it stands there.",
];
/** What the head weighs: the same scale, right after - the duck leans its neck forward itself (op "weight" {head, head_toes_kg}). */
/** How far the head may be from the model's for the built-in network (kg, simulated 27.12.2026: 45 g more pass, 85 g fall). */
const ROBOT_HEAD_MOST = 0.045;
const HEAD_STEPS = [
  "Leave the duck standing on the pencils, do not touch it.",
  "Press Lean the head forward. Only the neck moves, slowly. Keep a hand near its beak.",
  "Enter what the scale shows now and press Save.",
];
/** The same as a picture: the feet from the side, on the two pencils. */
const BALANCE_PICTURE = `<svg class="rb-balance" viewBox="0 0 300 150" role="img" aria-hidden="true">
<g fill="none" stroke="currentColor" stroke-width="2" stroke-linejoin="round" stroke-linecap="round">
<path d="M8 142H292" opacity=".4"/><rect x="28" y="112" width="112" height="30" rx="3"/><path d="M28 122H140" opacity=".4"/>
<rect x="160" y="112" width="112" height="30" rx="5"/><rect x="196" y="122" width="40" height="13" rx="2" opacity=".7"/>
<path d="M100 88H206Q212 88 210 82L198 72H112Q100 74 100 88Z"/><path d="M126 72V52L146 30H178" opacity=".55"/></g>
<circle cx="104" cy="100" r="11" fill="var(--accent)"/><circle cx="204" cy="100" r="11" fill="var(--accent)"/>
<path d="M232 60H268M258 52L268 60L258 68" fill="none" stroke="var(--accent)" stroke-width="2.5" stroke-linecap="round"/></svg>`;
/** The guided calibration (kern_robotd op "guide", docs/kalibrieren.md): what to do in each step. Its pictures: calib_pictures.mjs. */
const CALIB_JOINTS = (() => {
  const leg = {
    hip_yaw: "Look from below. Turn the leg until the orange servo points straight ahead, parallel to the middle of the body.",
    hip_roll: "Look from the front. The orange arm is level: parallel to the lower edge of the body.",
    hip_pitch: "Look from the side. The upper edge of the thigh is parallel to the lower edge of the body.",
    knee: "Look from the side. The lower leg points straight down, at a right angle to the lower edge of the body.",
    ankle: "Look from the side. The sole is parallel to the lower edge of the body.",
  };
  const all = {
    neck_pitch: "Hold the duck by its body now. Look from the side. The neck stands straight up, at a right angle to the lower edge of the body.",
    head_pitch: "Look from the side. The lower edge of the head is parallel to the lower edge of the body.",
    head_yaw: "Look from above. The beak points straight ahead. Turn the head the short way, so that its cable is not twisted.",
    head_roll: "Look from the front. The head is level: its lower edge is parallel to the body.",
    mouth: "Close the beak until it lies against the head.",
  };
  for (const side of ["left", "right"]) for (const [k, v] of Object.entries(leg)) all[`${side}_${k}`] = v;
  return all;
})();
const CALIB_NAMES = {hip_yaw: "hip, turn", hip_roll: "hip, sideways", hip_pitch: "thigh", knee: "knee", ankle: "foot",
  neck_pitch: "Neck", head_pitch: "Head, nod", head_yaw: "Head, turn", head_roll: "Head, tilt", mouth: "Beak"};
const CALIB_TILTS = {fwd: "Tilt the duck forward as in the picture, hold it still for a moment and press OK.", back: "Tilt it back, hold it still and press OK.",
  left: "Tilt it to its left, hold it still and press OK.", right: "Tilt it to its right, hold it still and press OK."};
const CALIB_VOICE = "kern-studio.robot-voice.v1";   // "0": the steps are not spoken
const ROBOT_REOPEN = "kern-robot-reopen";
const ROBOT_GUIDES = "kern-robot-guides";   // the duck this tab calibrates: its page loaded anew takes the controls again
const ROBOT_STATUS_BITS = {0: "voltage", 1: "encoder", 2: "temperature", 3: "current", 5: "load"};
const ROBOT_DEG = 180 / Math.PI;
const robotStore = {
  get(k) { try { return localStorage.getItem(k); } catch { return null; } },
  set(k, v) { try { localStorage.setItem(k, v); } catch { /* private window */ } },
};

/** Text onto the clipboard - also from a page the browser does not count as secure (a duck's page in its own
 *  network, http): there it has no navigator.clipboard, and the copy command on a marked field does it. Says whether
 *  the text is there. */
async function copyText(text) {
  if (navigator.clipboard?.writeText) {
    try { await navigator.clipboard.writeText(text); return true; } catch { /* refused: the other way */ }
  }
  const field = document.createElement("textarea");
  field.value = text;
  field.readOnly = true;
  field.style.cssText = "position:fixed;left:0;top:0;width:1px;height:1px;opacity:0";
  document.body.appendChild(field);
  field.select();
  field.setSelectionRange(0, text.length);
  let copied = false;
  try { copied = document.execCommand("copy"); } catch { copied = false; }
  field.remove();
  return copied;
}

export class RobotPanel {
  /** engine: the Studio's engine (its commands drive the Lehrer's puppet); toast(text); runCommand(c); getState(). */
  constructor({engine, icon, toast, runCommand, getState, unfold, train}) {
    this.train = train;     // (the Lehrer set to train for a robot {servo, mass, toes}: trainer.mjs useRobot)
    this.engine = engine;
    this.unfold = unfold;   // (the page's: its sheet unfolded, where the panel is one)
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
    this.imuResult = null;
    this.logLines = [];
    this.host = document.getElementById("robot");
    document.getElementById("robotBtn").onclick = () => this.toggle();
    document.getElementById("robotClose").onclick = () => this.toggle(false);
    // the duck's trust page (https://<duck>:8443/robot/trust) says when the browser trusts it
    // the first start's ticks follow what the duck has done since (stood, walked, the emergency stop)
    // the duck's software: an update under way followed; asked again when the page comes back to the front after a while
    setInterval(() => this.followUpdate(), 5000);
    // (... and while it is open: every minute, when the page comes back to the front, and when the network returns -
    // nobody reloads the page to hear of a new version)
    const look = () => { if (!document.hidden && this.open && !this.updating) this.checkUpdate(); };
    setInterval(look, 60000);
    document.addEventListener("visibilitychange", look);
    addEventListener("online", look);
    setInterval(() => this.watchConnection(), 3000);
    // (the duck lets go when the device that calibrates it says nothing for 20 s - kern_robotd kGuideAloneMs)
    setInterval(() => { if (this.info && this.last?.guide?.active && !this.watching) this.call("guide"); }, 2000);
    // (the page loads itself anew for its own new version - index.html: the panel is open again afterwards)
    addEventListener("pagehide", () => { try { if (window.__kernReloadForUpdate && this.open) sessionStorage.setItem(ROBOT_REOPEN, "1"); } catch { /* no storage */ } });
    setInterval(() => { if (this.open && this.info && !this.host.querySelector('[data-rsec="start"]')?.classList.contains("closed")) this.system(); }, 4000);
    addEventListener("message", e => { if (e.data === "kern-robot-trusted" && this.address && !this.info) this.connect(this.address); });
    this.arrive();
  }

  /** How one got here says which duck is meant (docs/roboter.md "Zugang"): the duck's own page (its installer's
   *  link: a duck says so in the page it serves, window.kernDuck), or kernengine.de with ?robot=<address>. A key in
   *  the link (#key=...) is kept for that duck on this device and taken out of the address bar. Then the panel opens
   *  on the duck. */
  arrive() {
    const asked = new URLSearchParams(location.search).get("robot");
    const key = (location.hash.match(/(?:^#|&)key=([^&]+)/) || [])[1];
    this.own = window.kernDuck ? location.host : null;
    const address = asked || this.own;
    if (key && address) {
      this.keep(address, decodeURIComponent(key));
      history.replaceState(null, "", location.pathname + location.search);   // (the key does not stay in the address bar or a bookmark)
    }
    let again = false;
    try { again = sessionStorage.getItem(ROBOT_REOPEN) === "1"; sessionStorage.removeItem(ROBOT_REOPEN); } catch { /* no storage */ }
    if (!address) {
      if (again) setTimeout(() => { if (!this.open) this.toggle(true); this.unfold?.(); }, 0);
      return;
    }
    robotStore.set(ROBOT_ADDRESS, address);
    // (after the page's own start: the panel belongs to a Studio that is up)
    // (... and unfolded: on a phone the panel is a sheet, and folded it is one line at the bottom - who opened the
    // duck's link came for the duck)
    setTimeout(() => { if (!this.open) this.toggle(true); else this.connect(address); this.unfold?.(); }, 0);
  }

  keys() { try { return JSON.parse(robotStore.get(ROBOT_KEYS) || "{}") || {}; } catch { return {}; } }
  keep(address, key) { const k = this.keys(); if (key) k[address] = key; else delete k[address]; robotStore.set(ROBOT_KEYS, JSON.stringify(k)); }

  toggle(open = !this.open) {
    this.open = open;
    document.getElementById("main").classList.toggle("robot-open", open);
    document.getElementById("robotPanel").hidden = !open;
    document.getElementById("robotBtn").classList.toggle("on", open);
    if (open && !this.built) this.build();
    if (open && !this.ws) this.connect(this.el.rbAddress.value || this.defaultAddress());
    if (this.ws?.readyState === 1) this.call("telemetry", {on: open});
    if (!open) { this.padOff(); this.stickDrop?.(); }
  }

  /** The duck's own Studio (served by kern_robotd, http 8080 or https 8443) speaks to it on its own origin;
   *  Kern Studio elsewhere (kernengine.de) to the address last used, else duck.local. */
  defaultAddress() {
    if (this.own || location.port === "8080" || location.port === "8443") return location.host;
    return robotStore.get(ROBOT_ADDRESS) || "duck.local";
  }

  /** The WebSocket's URL: a page on https may only open wss:// - the duck's https port (8443, its own certificate). */
  socketUrl(address) {
    const m = address.match(/^(\[[^\]]+\]|[^:/]+)(?::(\d+))?$/);
    if (!m) return null;
    const host = m[1], port = m[2];
    // the duck's own page: its origin, whatever stands in front of it (Tailscale Serve: https on 443)
    if (address === location.host && (this.own || port === "8080" || port === "8443")) return {url: `${location.protocol === "https:" ? "wss" : "ws"}://${location.host}/robot/ws`, trust: null};
    // a duck in a tailnet (Tailscale Serve): a certificate every browser knows, nothing to trust by hand
    if (/\.ts\.net$/i.test(host)) return {url: `wss://${host}${port ? ":" + port : ""}/robot/ws`, trust: null};
    if (location.protocol === "https:") {
      const p = port && port !== "8080" ? port : "8443";
      return {url: `wss://${host}:${p}/robot/ws`, trust: `https://${host}:${p}/robot/trust`};
    }
    return {url: `ws://${host}:${port || "8080"}/robot/ws`, trust: null};
  }

  // ---- the connection ----
  /** The duck needs this page as it is: it stands on its controller, calibrates, or an update is being installed (its
   *  web server ends with the daemon: a page loading then would find nothing). index.html waits with the page's own
   *  new version until this is over. */
  get busy() { return !!this.updating || !!this.info && (!!this.walking || !!this.last?.guide?.active); }

  /** A connection can die without a word (the duck restarts or loses its Wi-Fi, a phone sleeps): the browser then goes
   *  on for minutes with a socket nobody answers, or with an attempt nobody takes. An attempt gets 9 s; an open
   *  connection that has said nothing for 12 s - its states come several times a second - is made anew (30 s while an
   *  operation is waited for: some take the daemon that long). */
  watchConnection() {
    if (!this.open || document.hidden || !this.ws) { this.quiet = this.attempt = 0; return; }
    if (this.ws.readyState === 0) {
      this.quiet = 0;
      if ((this.attempt = (this.attempt || 0) + 1) > 3) { this.attempt = 0; this.ws.close(); }
      return;
    }
    this.attempt = 0;
    if (this.heard) { this.heard = false; this.quiet = 0; return; }
    if (++this.quiet >= (this.waiting.size ? 10 : 4)) { this.quiet = 0; const ws = this.ws; ws.close(); if (this.ws === ws) ws.onclose?.(); }
  }

  connect(address) {
    address = (address || "").trim().replace(/^wss?:\/\//, "").replace(/^https?:\/\//, "").replace(/\/.*$/, "");
    if (document.activeElement !== this.el.rbAddress) this.el.rbAddress.value = address;   // (a retry never writes over an address being typed)
    clearTimeout(this.retry);
    if (this.ws) { this.ws.onclose = null; this.ws.close(); this.ws = null; }
    this.info = null;
    this.el.rbTrust.hidden = true;
    const where = address && this.socketUrl(address);
    if (!where) { this.status("Enter the duck's address (its name or IP, port 8080)."); this.sync(); return; }
    this.address = address;
    this.status(`Connecting to ${address} ...`);
    let ws, opened = false, asksKey = false;
    try { ws = new WebSocket(where.url); } catch (e) { this.status(String(e.message || e), true); return; }
    this.ws = ws;
    ws.onopen = async () => {
      opened = true;
      robotStore.set(ROBOT_ADDRESS, address);
      const info = await this.call("hello", {key: this.keys()[address] || ""});
      this.me = info.you || 0;   // (which connection this is: the duck says who has its controls - renderCard)
      if (info.need_key) {
        // (a duck in the same network asks for its key once per device: its installer's link carries it)
        asksKey = true;
        this.el.rbKeyRow.hidden = false;
        this.status(tr(this.keys()[address] ? "That is not this duck's key. Open the link its installer printed (on the duck: sudo kern-duck), or paste the key here."
                                             : "This duck asks for its key. Open the link its installer printed (on the duck: sudo kern-duck), or paste the key here."), true);
        const other = /^[a-z0-9.-]+\.ts\.net$/i.test(info.address || "") ? `https://${info.address}/` : "";
        this.el.rbNoKey.hidden = !other;
        if (other) this.el.rbNoKeyLink.href = other;
        this.go("link");   // (where the key goes in, and the link that needs none)
        ws.close();
        return;
      }
      if (!info.ok) return;
      this.el.rbKeyRow.hidden = this.el.rbNoKey.hidden = true;
      this.info = info;
      // (this tab was calibrating it when its connection went or its page was loaded anew: it goes on, with the controls)
      if (info.guide?.active && this.guides() === address) await this.call("take").then(r => { if (r.you) this.me = r.you; });
      this.tsPoll = 0;
      this.renderShare();
      this.call("access").then(state => { if (state.busy || state.failed) this.renderTailscale(state); });   // (a set-up under way, or one that did not work)
      this.status(`${info.virtual ? "Virtual duck" : "Duck"} on ${address} · bus ${info.port} · gains P${info.gains.kp} D${info.gains.kd} limit ${info.gains.limit}`);
      this.calShown(info.calibration, info.calibration_unread);
      // the gait and the pause when lifted as the duck has them (kern_robotd's own: velstand, auto)
      if (info.gait) this.el.rbGait.value = info.gait;
      if (info.pickup) this.el.rbPickup.value = info.pickup;
      this.logLines = [];
      for (const l of info.log || []) this.log(l, false);
      this.renderLog();
      this.duckMotions = info.motions || [];
      if (this.open) this.call("telemetry", {on: true});
      this.directions = null;
      this.renderImuMount();
      this.call("poses").then(r => r.ok && this.renderPoses(r.poses));
      this.call("info").then(r => { if (r.ok) { this.registers = r; this.renderRegisterTable(); } });
      // an update under way goes on (this page may be new to it); it is over when another build speaks than before
      if (info.updating && !this.updating) this.updating = {since: Date.now(), from: info.build?.sha || "-"};
      if (this.updating && info.build?.sha && info.build.sha !== this.updating.from) this.updated();
      // (the page's own version: a duck brings it with its software)
      dispatchEvent(new Event("kern-check-version"));
      this.sync();
      this.system().then(() => this.checkUpdate());   // (the first start's checklist; the build of a daemon that does not say it in its hello)
    };
    ws.onmessage = e => {
      this.heard = true;
      let m;
      try { m = JSON.parse(e.data); } catch { return; }
      if (m.t === "state") { this.state(m); return; }
      if (m.t === "log") { this.log(m); return; }
      const w = this.waiting.get(m.seq);
      if (w) { this.waiting.delete(m.seq); w(m); }
    };
    ws.onclose = () => {
      if (this.ws !== ws) return;
      this.ws = null;
      this.info = null;
      this.overview = null;
      for (const w of this.waiting.values()) w({ok: false, error: "The connection closed"});
      this.waiting.clear();
      this.renderShare();
      if (asksKey) { this.sync(); return; }   // (it waits for the key: nothing to retry)
      if (!opened && where.trust) {
        // https: the browser has not trusted the duck's certificate yet (or the duck is not there)
        this.status(`No connection to ${address}. The first time from https: confirm the duck's certificate once, then it connects by itself.`, true);
        this.el.rbTrust.hidden = false;
        this.el.rbTrust.onclick = () => window.open(where.trust, "_blank");
      } else {
        this.status(`No connection to ${address}. Is the duck on and kern_robotd running?`, true);
      }
      this.padOff();
      this.sync();
      // the duck may still be starting: try again while the panel is open
      if (this.open) this.retry = setTimeout(() => { if (!this.ws && this.open && this.address === address) this.connect(address); }, 4000);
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
    // (another device has the controls: said once in plain words - where to take over is on the card)
    if (!r.ok && r.controls === "other") this.toast(tr("Another device has the duck's controls. Take over on the card above, or stop the duck there."), [], 6000);
    // (a page newer than the duck: what the button does, the duck's software does not know yet)
    else if (!r.ok && /^unknown operation/.test(r.error || "")) { this.toast(tr("The duck's software does not know this yet: install the update on the card above."), [], 6000); this.checkUpdate(); }
    else if (!r.ok) this.toast(tr(r.error || r.reason || "The duck refused"));
    else if (done) done(r);
    return r;
  }

  /** A key typed or pasted under Connection (also a whole link with #key=): kept for the address beside it. */
  takeKey() {
    const typed = this.el.rbKey.value.trim();
    if (!typed) return;
    const key = (typed.match(/[#&]key=([^&\s]+)/) || [null, typed])[1];
    const address = this.el.rbAddress.value.trim().replace(/^wss?:\/\//, "").replace(/^https?:\/\//, "").replace(/\/.*$/, "");
    if (address) this.keep(address, decodeURIComponent(key));
    this.el.rbKey.value = "";
  }

  /** Tailscale from the panel: one press sets it up on the board (the duck installs it when it has none, and starts
   *  Serve); Tailscale's own login is a link to open, shown as soon as Tailscale says it. `state`: the daemon's
   *  answer to op "access" - none: as the connection found it. */
  renderTailscale(state) {
    const el = this.el;
    if (!el?.rbTs) return;
    clearTimeout(this.tsPoll);
    const a = this.info?.access;
    el.rbTs.hidden = !a;
    if (!a) return;
    if (state?.ok === false) { this.toast(state.error || tr("That did not work."), [], 6000); state = null; }
    if (state?.address && state.address !== a.address) {
      a.address = state.address;
      this.renderShare();
      this.toast(tr("The duck is reached from anywhere now, by the devices of your tailnet."));
    }
    const busy = !!state?.busy, lines = (state?.said || "").split("\n").filter(Boolean);
    el.rbTsGo.hidden = busy || !!a.address;
    el.rbTsLogin.hidden = !(busy && state.login);
    if (state?.login) el.rbTsLogin.href = state.login;
    el.rbTsNote.classList.toggle("bad", !!state?.failed);
    el.rbTsNote.textContent =
      a.address ? tr("From anywhere, for the devices of your tailnet - the first link below.")
      : busy ? (state.login ? tr("Tailscale waits for you: open the link and log the board in to your tailnet.") : `${tr("Setting up Tailscale on the board ...")} ${lines.at(-1) || ""}`)
      : state?.failed ? `${tr("Tailscale is not set up yet:")} ${lines.slice(-3).join(" · ")}`
      : tr("With Tailscale the duck is reached from anywhere, by your devices only, and asks for no key. One press sets it up on the board.");
    if (busy) this.tsPoll = setTimeout(async () => { if (this.info) this.renderTailscale(await this.call("access")); }, 2000);
  }

  /** The link to this duck for another device: what to open there - nothing to install, nothing to type. */
  renderShare() {
    const box = this.el?.rbShare;
    if (!box) return;
    const a = this.info?.access;
    box.hidden = !a;
    this.el.rbAccess.hidden = !a;
    if (!a) return;
    // (an open duck: anyone in its network can drive it - one press secures it, from here)
    this.el.rbAccessNote.textContent = tr(a.key ? "Secured: in its network the duck asks for its key. The link below carries it."
                                               : "Open: anyone in the duck's network can drive it. Secure it - this device keeps the key and gives the link for others.");
    this.el.rbAccessNote.classList.toggle("bad", !a.key);
    this.el.rbSecure.hidden = !!a.key;
    this.el.rbNewKey.hidden = !a.key;
    if (!this.tsPoll) this.renderTailscale();
    const links = [];
    if (a.address) links.push([`https://${a.address}/`, tr("from anywhere, for the devices of your tailnet")]);
    if (this.own && location.protocol === "http:") links.push([`${location.origin}/${a.key ? "#key=" + encodeURIComponent(a.key) : ""}`, tr("in the same network")]);
    box.innerHTML = links.length ? `<p class="tr-note">${escHtml(tr("This duck on another device - open:"))}</p>` +
      links.map(([url, note], i) => `<div class="rb-link"><code>${escHtml(url)}</code><span class="dim">${escHtml(note)}</span><button class="btn small" data-link="${i}" type="button">${escHtml(tr("Copy"))}</button></div>`).join("") : "";
    for (const b of box.querySelectorAll("[data-link]")) b.onclick = async () => this.toast(tr(await copyText(links[+b.dataset.link][0]) ? "Link copied" : "Could not copy: mark the link and copy it by hand."));
  }

  status(text, bad = false) {
    if (!this.el) return;
    this.el.rbStatus.textContent = text;
    this.el.rbStatus.classList.toggle("bad", bad);
    this.renderCard();
  }

  /** The card at the top: the duck in one sentence - what it does now, or what it waits for. */
  renderCard() {
    const el = this.el;
    if (!el?.rbCard) return;
    const m = this.info ? this.last || {} : {};
    let state, level = "off";
    if (!this.info) {
      state = this.ws ? tr("Connecting ...") : el.rbStatus.textContent || tr("Not connected.");
    } else if (m.battery_v && m.battery_v < 6.6 && !m.walking) {
      state = tr("The battery is empty: charge it before the duck moves."), level = "bad";
    } else if (m.walking) {
      const doing = {rise: "Rises ...", lying: "Lies: its controller is about to take it.", stand: "Stands. Ready to walk.", walk: "Walks.", limp_fall: "Fell. It gets up by itself.", held: "Lifted: it waits until it is put down.",
                     learner: "Walks.", waiting: "Stands: its network is not loaded."}[m.driving];
      // (one network walks and stands - "walk" both times: it walks when it is told to go somewhere)
      state = m.driving === "walk" && !m.commanded ? tr("Stands. Ready to walk.") : doing ? tr(doing) : `${tr("Does:")} ${m.driving || ""}`;
      level = m.driving === "limp_fall" ? "bad" : "on";
      if (m.tick_hz && (m.tick_hz < 48 || m.tick_worst_ms > 20)) state += " " + tr("Its controller runs too slow on this board."), level = "bad";
    } else if (m.halted) {
      state = tr("Everything released: the servos are free. Start holds them again."), level = "idle";
      // (the guard did it, not a person: a servo gone, an empty battery - docs/roboter.md "Schutz")
      if (m.released_why) state = `${tr("Released for safety:")} ${tr(m.released_why)}.`, level = "bad";
      if (m.release_open?.length) state = `${tr("Not confirmed the release:")} ${m.release_open.map(id => this.calibName(id)).join(", ")}. ${tr("Take the battery out if it still holds.")} ${m.released_why ? state : ""}`.trim(), level = "bad";
    } else if (m.walk_ended && m.walk_ended !== "stopped") {
      state = `${tr("Stopped:")} ${tr(m.walk_ended)}`, level = "bad";
    } else {
      const held = (m.rows || []).some(r => r.torque);
      state = tr(held ? "Stands still (servos held). Start: it rises and stands on its controller." : "Servos free. Start: it rises and stands on its controller.");
      level = "idle";
    }
    // (what is still to set up before it may move: the daemon says it, by the condition its start is refused by)
    if (this.info && !m.walking && m.start_open) state = tr(m.start_open.startsWith("the calibration does not allow motion yet") ? "Set it up first: the open steps under First start." : m.start_open), level = "idle";
    // Stiff in a pose, without a controller: whether its zeros are right is seen here, before it walks.
    const pose = this.info && !m.walking && !m.halted ? m.held_pose : null;
    if (pose) {
      const off = pose.worst_deg, zero = pose.key === "zero", missing = pose.missing || [];
      const unread = off == null || missing.length > 0;   // (no reading is no 0°)
      state = pose.moving && !unread ? tr(zero ? "Goes slowly into the zero pose. Hold it lightly by its head." : "Goes slowly into the standing pose.")
        : unread ? `${tr("No reading from:")} ${missing.length ? missing.map(id => this.calibName(id)).join(", ") : tr("all servos")}. ${tr("Whether it stands right is not known: press Release all and check the cable.")}`
        : off > 3 ? `${tr("Does not get into the pose:")} ${this.calibName(pose.worst_id)}, ${off}°. ${tr("Is something in its way?")}`
        : tr(zero ? "Stiff in the zero pose, it does not walk. Hold it lightly by its head and compare it with the pictures under Calibrate." : "Stiff in the standing pose, it does not walk. Does it stand straight on both soles? Then press Start.");
      level = unread || !pose.moving && off > 3 ? "bad" : "on";
      // (weighed, and its weight sits where the network does not carry it: that comes before Start)
      const w = this.overview?.weight || {};
      if (!zero && !pose.moving && level === "on" && this.overview && w.toes_kg == null)
        state = tr("Stiff in the standing pose, it does not walk. Does it stand straight on both soles? Then weigh it before the first Start: First start, Weighed.");
      if (!zero && !pose.moving && level === "on" && w.toes_kg != null && (w.forward_mm < w.network_back_mm || w.forward_mm > w.network_forward_mm))
        state = `${tr("Stiff in the standing pose, it does not walk.")} ${tr(w.forward_mm < 0 ? "Its weight sits too far back:" : "Its weight sits too far forward:")} ${tr("what to do is under First start, Weighed.")}`, level = "idle";
      if (!zero && !pose.moving && level === "on" && w.head_kg != null && Math.abs(w.head_kg - w.head_model_kg) > ROBOT_HEAD_MOST)
        state = `${tr("Stiff in the standing pose, it does not walk.")} ${tr("Its head weighs more than the built-in network carries:")} ${tr("what to do is under First start, Weighed.")}`, level = "idle";
    }
    // One device has the duck's controls (the daemon's rule): this one watches while another has them - it sees what
    // the duck does, may stop it and let everything go, and takes over by one button.
    const watching = !!this.info && !!m.driver && !!this.me && m.driver !== this.me;
    if (this.updating) state = tr("An update is being installed. Leave the duck switched on: it takes a few minutes, then it connects again by itself."), level = "idle";
    if (watching) state = `${tr("Another device has the duck's controls.")} ${state}`;
    el.rbCardName.textContent = this.info ? `${this.info.virtual ? tr("Virtual duck") : tr("Duck")} · ${this.address}` : tr("Duck");
    el.rbCardBattery.textContent = this.info && m.battery_v ? `${m.battery_v.toFixed(1)} V · ${Math.round(m.battery_pct)} %` : "";
    el.rbCardState.textContent = state;
    el.rbCardState.classList.toggle("bad", level === "bad");
    el.rbDot.className = "rb-dot " + level;
    el.rbGo.disabled = !this.info || !!m.walking || !!m.start_open || watching || !!this.updating;
    this.renderUpdate(watching);
    this.calibShown(this.info ? m.guide || this.info.guide : null);
    el.rbTake.hidden = !watching;
    el.rbCard.classList.toggle("watching", watching);
    this.watching = watching;
    if (watching && this.guides()) this.guides("");   // (another device has taken over: this one does not take it back)
    el.rbHalt.disabled = !this.info || !m.walking && !m.held_pose?.moving;
    el.rbZeroPose.disabled = el.rbStandPose.disabled = !this.info || !!m.walking || !!m.guide?.active || watching || !!this.updating;
    // (a joint that does not fit shows in the zero pose: from there it alone is set again. "fix": the duck's software knows it.)
    el.rbCalFix.hidden = !(pose && pose.key === "zero" && !pose.moving && m.guide && "fix" in m.guide && !m.guide.active);
    el.rbCalFix.disabled = watching || !!this.updating;
    el.rbFree.disabled = !this.info;
    // (the stick: while the controller has the duck)
    const drives = !!this.info && !!m.walking && !watching;
    if (!drives) this.stickDrop?.();
    el.rbStick.hidden = el.rbStickNote.hidden = !drives;
    el.rbCard.classList.toggle("driving", drives);
    el.rbStiff.hidden = drives;
    el.rbCalGo.disabled = !this.info || !!m.walking || watching || !!this.updating;
  }

  // ---- the duck's software (docs/roboter.md "Updates") ----
  /** A build as people read it: "Version 512 (25.12.2026)"; one without a number by the start of its commit. */
  versionName(b) {
    if (!b?.sha) return tr("unknown version");
    const day = /^(\d{4})-(\d\d)-(\d\d)$/.exec(b.date || "");
    return `${tr("Version")} ${b.version || b.sha.slice(0, 7)}${day ? ` (${day[3]}.${day[2]}.${day[1]})` : ""}`;
  }

  /** The build that runs on the duck. (A daemon from before it could say so: the one its files are from.) */
  installed() { return this.info?.build || (this.info && !("build" in this.info) ? this.overview?.build : null) || null; }

  /** What is published, asked by this page: the duck itself fetches nothing for it - its controller goes on. Without the
   *  internet here there is no answer, and the card only says what the duck has. */
  async checkUpdate() {
    if (!this.info || this.info.can_update === false) return;
    this.checkedAt = Date.now();
    try {
      const r = await fetch(`${this.info.site || "https://kernengine.de"}/editor/build.json?t=${Date.now()}`, {cache: "no-store"});
      const b = r.ok ? await r.json() : null;
      this.available = b && typeof b.sha === "string" ? b : null;
    } catch { /* not reachable now: what was known stays */ }
    this.renderCard();
  }

  newer() {
    const here = this.installed(), there = this.info ? this.available : null;
    if (!there || this.info.can_update === false || !here && !this.info?.build && !("build" in (this.info || {}))) return false;   // (not known yet what runs)
    if (!here) return true;
    return here.version && there.version ? there.version > here.version : there.sha !== here.sha;
  }

  renderUpdate(watching) {
    const el = this.el, newer = this.newer();
    el.rbUpdate.hidden = !this.info || !!this.updating || !this.installed() && !newer;
    el.rbUpdate.classList.toggle("newer", newer);
    el.rbUpdApply.hidden = !newer;
    // (a newer one comes before everything else, also before Start; that it is up to date is a line below the card)
    if (newer && this.host.firstElementChild !== el.rbUpdate) this.host.prepend(el.rbUpdate);
    else if (!newer && el.rbUpdate.nextElementSibling !== el.rbStiff) el.rbStiff.before(el.rbUpdate);
    // (never under a duck on its controller, nor while it is being calibrated; the daemon refuses it too)
    el.rbUpdApply.disabled = watching || !!this.last?.walking || !!this.last?.guide?.active;
    const have = this.versionName(this.installed());
    el.rbUpd.textContent = (this.updateFailed ? `${tr("The update did not go through.")}${this.updateFailed === true ? "" : ` (${this.updateFailed})`}\n` : "") +
      (newer ? `${tr("Installed")}: ${have}\n${tr("New version")}: ${this.versionName(this.available)}` : `${have}${this.available ? ` · ${tr("up to date")}` : ""}`);
  }

  async installUpdate() {
    const from = this.installed()?.sha || null;
    const r = await this.act("update_apply");
    if (!r.ok) return;
    this.updateFailed = null;
    this.updating = {since: Date.now(), from: this.info?.build ? from : "-"};
    this.renderCard();
  }

  updated() {
    this.updating = null;
    this.updateFailed = null;
    this.checkUpdate();
    dispatchEvent(new Event("kern-check-version"));   // (the page waited with its own - busy)
    const now = this.installed()?.sha;
    if (now && now === this.told) { this.renderCard(); return; }   // (said already: the new daemon spoke before the installer ended)
    this.told = now;
    this.toast(`${tr("The update is installed:")} ${this.versionName(this.installed())}`);
    this.renderCard();
  }

  /** While an update is installed the duck is asked how it stands: over, and still the daemon from before, is an update
   *  that did not go through - said with the installer's last words. */
  async followUpdate() {
    const u = this.updating;
    if (!u) return;
    if (!this.info) { if (Date.now() - u.since > 15 * 60000) { this.updating = null; this.renderCard(); } return; }   // (gone for good: the card says so again)
    const r = await this.call("update_state");
    if (this.updating !== u) return;
    const over = r.ok ? !r.running : /^unknown operation/.test(r.error || "") && Date.now() - u.since > 15 * 60000;   // (a daemon that cannot say: 15 minutes)
    if (!over) return;
    // (over it is with another build than before - also when a still newer one was published meanwhile - or, for a page
    // opened while the new daemon was already up, with nothing newer)
    if (r.brought || r.build?.sha && r.build.sha !== u.from && u.from !== "-" || !this.newer()) { this.updated(); return; }
    this.updating = null;
    this.updateFailed = (r.said || "").split("\n").pop() || true;
    this.renderCard();
  }

  /** The card's stick: up and down is forward and back, left and right turns - the deflections of a gamepad's stick,
   *  sent as one (op "pad", ten times a second while it is held; the daemon lets go 0.5 s after the last one, so a
   *  page that is gone does not leave the duck walking). Letting go sends the stick's rest: the duck stands. */
  initStick() {
    const pad = this.el.rbStick, knob = this.el.rbKnob;
    let finger = null, x = 0, y = 0, timer = null;
    const send = () => { if (this.ws?.readyState === 1) this.call("pad", {x, y}); };
    const place = e => {
      const r = pad.getBoundingClientRect(), reach = r.width / 2 - 22;   // (the knob's way: the pad less the knob)
      let dx = (e.clientX - r.left - r.width / 2) / reach, dy = (r.top + r.height / 2 - e.clientY) / reach;
      const far = Math.hypot(dx, dy);
      if (far > 1) dx /= far, dy /= far;
      knob.style.transform = `translate(${(dx * reach).toFixed(1)}px, ${(-dy * reach).toFixed(1)}px)`;
      const rest = v => Math.abs(v) < 0.15 ? 0 : v;   // (a touch on its middle is not a command)
      x = rest(dx); y = rest(dy);
    };
    const drop = () => {
      if (finger == null) return;
      finger = null; x = y = 0;
      clearInterval(timer); timer = null;
      knob.style.transform = "";
      pad.classList.remove("held");
      send();
    };
    pad.addEventListener("pointerdown", e => {
      if (finger != null || !this.walking) return;
      finger = e.pointerId;
      try { pad.setPointerCapture(finger); } catch { /* the pointer is gone already */ }
      pad.classList.add("held");
      place(e); send();
      timer = setInterval(send, 100);
      e.preventDefault();
    });
    pad.addEventListener("pointermove", e => { if (e.pointerId === finger) place(e); });
    for (const end of ["pointerup", "pointercancel", "lostpointercapture"]) pad.addEventListener(end, e => { if (e.pointerId === finger) drop(); });
    this.stickDrop = drop;
  }

  log(m, render = true) {
    this.logLines.push(m);
    if (this.logLines.length > 300) this.logLines.shift();
    if (render) this.renderLog();
  }

  renderLog() {
    if (!this.el) return;
    this.el.rbLog.innerHTML = this.logLines.slice(-80).reverse().map(l =>
      `<div class="rb-log ${l.level === "warn" || l.level === "error" ? "bad" : ""}"><span class="dim">${escHtml(l.cat)}</span> ${escHtml(l.text)}</div>`).join("");
  }

  // ---- what the duck says ----
  state(m) {
    for (const r of m.rows) this.rows.set(r.id, r);
    this.halted = m.halted;
    if (m.updating && !this.updating) { this.updating = {since: Date.now(), from: this.info?.build?.sha || "-"}; this.renderCard(); }   // (another device started it)
    this.imu = m.imu || null;
    this.imuRefused = m.imu_refused || "";   // (an answer the daemon does not take, and why)
    this.calibShown(m.guide);
    this.walking = !!m.walking;
    const el = this.el;
    if (el) {
      // (its pace on the duck's computer: trained at 50 Hz, 20 ms a tick - kern_robotd keep_pace)
      const pace = m.tick_hz ? ` · ${m.tick_hz} Hz, ${m.tick_ms} ms a tick (slowest ${m.tick_worst_ms})${m.tick_hz < 48 || m.tick_worst_ms > 20 ? " - too slow: trained at 50 Hz" : ""}` : "";
      el.rbWalkState.textContent = m.walking ? `On Kern's controller · ${m.driving || ""} · ${m.walk_ticks} ticks${pace}` : m.walk_ended ? `Not on the controller (${m.walk_ended})` : "";
      el.rbBattery.textContent = m.battery_v ? `Battery ${m.battery_v.toFixed(2)} V · ${m.battery_pct}%` : "";
      el.rbLogState.textContent = m.logging ? `Recording · ${m.log_ticks} ticks` : m.log_ticks ? `${m.log_ticks} ticks recorded` : "";
      el.rbIdle.classList.toggle("on", !!m.idle);
      el.rbImuCount.textContent = m.imu_recording ? `${m.imu_recording}: ${m.imu_samples} readings` : "";
      el.rbHalted.hidden = !m.halted;
    }
    this.last = m;
    this.renderCard();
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
    if (joints.some(v => v == null) || !this.lehrerPosing()) return;
    const r = this.engine.command({cmd: "trainerMirror", joints});
    if (!r?.ok && r?.error) { this.mirror = false; this.el.rbMirror.checked = false; this.toast(tr(r.error)); }
  }

  lehrerPosing() {
    const s = this.getState();
    return !!s?.trainer && s.trainer.stage !== "test";
  }

  // ---- the panel ----
  build() {
    this.built = true;
    const icon = this.icon;
    const sec = (id, label, body, closed = false) => `<div class="sec${closed ? " closed" : ""}" data-rsec="${id}"><div class="sec-head"><span class="tw">${icon("chevron")}</span><span>${label}</span></div><div class="sec-body">${body}</div></div>`;
    const field = (label, editor) => `<div class="f"><label>${label}</label><div class="v">${editor}</div><span></span></div>`;
    const range = (id, min, max, step) => `<input type="range" class="tr-range" id="${id}" min="${min}" max="${max}" step="${step}" value="0"><output class="tr-out" id="${id}Out">0</output>`;
    this.host.innerHTML =
      // The duck in one look and three buttons: what it does now, Start (it rises and stands, ready to walk), Stop
      // (it stands where it is), Release all (every servo free at once). Everything below is setting up and tools.
      // The card stays at the panel's top while the panel scrolls: Stop and Release all are always under the finger.
      // While the controller has the duck it carries a stick: drag it and the duck walks and turns, let go and it
      // stands - the page's gamepad (op "pad": a page that stops sending lets go after half a second).
      `<div class="rb-top"><div class="rb-card" id="rbCard"><div class="rb-card-line"><span class="rb-dot" id="rbDot"></span><b id="rbCardName" data-i18n-skip></b><span class="dim" id="rbCardBattery" data-i18n-skip></span></div>` +
      `<p class="rb-card-state" id="rbCardState" data-i18n-skip></p>` +
      `<div class="rb-drive"><div class="rb-stick" id="rbStick" title="Drag: the duck walks and turns. Let go: it stands." hidden><span id="rbKnob"></span></div>` +
      `<div class="tr-buttons"><button class="btn go" id="rbGo" type="button" title="The duck rises and stands on Kern's controller, ready to walk">Start</button>` +
      `<button class="btn" id="rbHalt" type="button" title="The controller lets go; the duck stands where it is">Stop</button>` +
      `<button class="btn" id="rbFree" type="button" title="Every servo free at once (it sinks down): the emergency stop">Release all</button></div></div>` +
      `<div class="tr-buttons"><button class="btn small go" id="rbTake" type="button" title="This device gets the duck's controls; the other one watches from then on" hidden>Take over</button></div>` +
      `<p class="tr-note" id="rbStickNote" hidden>Drag the stick: the duck walks and turns. Let go: it stands.</p></div></div>` +
      // (the duck's software: which version it is, and - with its button, before everything else - a newer one. What is not needed while it moves scrolls away: on a phone
      // the card left the rest of the panel a slit - Chris, 26.12.2026)
      `<div class="rb-update" id="rbUpdate" hidden><p id="rbUpd" data-i18n-skip></p><button class="btn go" id="rbUpdApply" type="button" hidden>Install the update</button></div>` +
      `<div class="tr-buttons rb-stiff" id="rbStiff"><button class="btn" id="rbCalGo" type="button" title="One joint after the other, each with its picture">Calibrate</button>` +
      `<button class="btn" id="rbZeroPose" type="button" title="Slowly into the zero pose and stiff there, without walking: look whether every joint is right">Hold the zero pose</button>` +
      `<button class="btn" id="rbStandPose" type="button" title="Slowly into the standing pose and stiff there, without walking">Hold the standing pose</button>` +
      `<button class="btn" id="rbCalFix" type="button" title="Only this joint is set again; the other 14 and the IMU stay" hidden>Set one joint again</button></div>` +
      sec("start", "First start",
        `<p class="tr-note">From the bare board to a walking duck, one step after the other. A step that is done gets its tick by itself.</p>` +
        `<div id="rbStart" data-i18n-skip></div>`) +
      // One joint after the other, each with its picture (kern_robotd op "guide", docs/kalibrieren.md).
      sec("calib", "Calibrate",
        `<div class="rb-cal" id="rbCalib"><div class="rb-cal-top"><p class="rb-cal-at" id="rbCalAt" data-i18n-skip></p><label class="rb-check"><input type="checkbox" id="rbCalVoice"> Read aloud</label></div><img class="rb-cal-pic" id="rbCalPic" alt="" hidden>` +
        `<p class="rb-cal-say" id="rbCalSay" data-i18n-skip aria-live="polite"></p><p class="rb-cal-note" id="rbCalNote" data-i18n-skip hidden></p>` +
        `<div class="rb-cal-fine" id="rbCalFine" hidden><button class="btn" id="rbCalLess" type="button" aria-label="A little back">−</button><span id="rbCalDeg" data-i18n-skip></span><button class="btn" id="rbCalMore" type="button" aria-label="A little on">+</button></div>` +
        `<button class="btn go rb-cal-ok" id="rbCalOk" type="button"></button>` +
        `<div class="tr-buttons"><button class="btn" id="rbCalAgain" type="button" hidden></button><button class="btn" id="rbCalStop" type="button" hidden>Stop</button><button class="btn" id="rbCalClose" type="button" hidden>Close</button>` +
        `<button class="btn small" id="rbCalUndo" type="button" hidden>Bring back the calibration before</button></div>` +
        `<div class="rb-cal-list" id="rbCalList" hidden></div></div>`) +
      sec("link", "Connection",
        field("Duck", `<input class="txt" id="rbAddress" placeholder="duck.local" spellcheck="false" autocomplete="off">`) +
        `<div class="tr-buttons"><button class="btn small" id="rbConnect" type="button">Connect</button><button class="btn small go" id="rbTrust" type="button" hidden>Trust the duck (once)</button></div>` +
        `<div id="rbNoKey" hidden><p class="tr-note">Without a key, from anywhere, on your devices with Tailscale:</p><div class="tr-buttons"><a class="btn go" id="rbNoKeyLink">Open without a key</a></div></div>` +
        `<div id="rbKeyRow" hidden>` + field("Key", `<input class="txt" id="rbKey" placeholder="xxxx-xxxx-xxxx" spellcheck="false" autocomplete="off">`) + `</div>` +
        `<div id="rbAccess" hidden><p class="tr-note" id="rbAccessNote" data-i18n-skip></p><div class="tr-buttons"><button class="btn small go" id="rbSecure" type="button">Secure it</button>` +
        `<button class="btn small" id="rbNewKey" type="button" title="Every device in the network needs the new link afterwards">New key</button></div></div>` +
        `<div id="rbTs" hidden><p class="tr-note" id="rbTsNote" data-i18n-skip></p><div class="tr-buttons"><button class="btn small go" id="rbTsGo" type="button">Reach it from anywhere (Tailscale)</button>` +
        `<a class="btn small go" id="rbTsLogin" target="_blank" rel="noopener" hidden>Log the board in to your tailnet</a></div></div>` +
        `<div id="rbShare" data-i18n-skip hidden></div>` +
        `<p class="tr-note" id="rbStatus"></p><p class="tr-note dim" id="rbCal" data-i18n-skip></p><p class="tr-note" id="rbBattery" data-i18n-skip></p>`) +
      sec("servos", "Servos",
        `<p class="tr-note bad" id="rbHalted" hidden>Everything released: hold again to move.</p>` +
        `<div class="tr-buttons"><button class="btn small go" id="rbHoldAll" type="button" title="Torque on: each goal first onto where the joint is (no jump), with the main program's P / D / limit">Hold all</button>` +
        `<button class="btn small" id="rbRelease" type="button" title="Every torque off at once, latched until someone holds again">Release all</button>` +
        `<button class="btn small" id="rbStop" type="button" title="Moves stop where the joints are">Stop</button>` +
        `<button class="btn small" id="rbIdle" type="button" title="The head's small random moves (Lebendigkeit)">Lebendigkeit</button>` +
        `<button class="btn small" id="rbScan" type="button" title="Which of the 15 answer">Scan</button>` +
        `<button class="btn small" id="rbTiming" type="button" title="200 sync reads of all servos: time and misses">Timing test</button></div>` +
        `<div class="rb-imu" id="rbImu" data-i18n-skip></div>` +
        `<div class="rb-table" id="rbRows"></div>`) +
      sec("ids", "New servos (ids)",
        `<p class="tr-note">One new servo on the bus at a time: a servo comes with id 1. Find it, give it the id of its place, stick the number on it.</p>` +
        `<div class="tr-buttons"><button class="btn small" id="rbFind" type="button">Find servos (0-253)</button></div>` +
        `<div id="rbFound" data-i18n-skip></div>`, true) +
      sec("poses", "Poses",
        field("Time", `<input class="num" id="rbSeconds" value="2" inputmode="decimal"> <span class="dim">s</span>`) +
        field("Way", `<select class="txt" id="rbMode"><option value="profile">smooth (the servos' own ramp)</option><option value="stream">streamed (20 Hz)</option></select>`) +
        `<div class="tr-buttons">${ROBOT_OFFICIAL.map(([k, l]) => `<button class="btn small" data-official="${k}" type="button">${l}</button>`).join("")}</div>` +
        `<div class="tr-buttons"><input class="txt" id="rbPoseName" placeholder="name" maxlength="40" spellcheck="false"><button class="btn small" id="rbSavePose" type="button">Save the present pose</button></div>` +
        `<div id="rbPoses" data-i18n-skip></div>`) +
      sec("zero", "Zero calibration",
        `<p class="tr-note">Hold the duck in its zero pose (the official keyframe "Zero"), select the servos in the table, then calibrate: each one's present reading becomes 2048, the calibration file and the saved poses follow. Undo writes the old offsets back.</p>` +
        `<div class="tr-buttons"><button class="btn small" id="rbSelectAll" type="button">Select all</button><button class="btn small" id="rbSelectNone" type="button">Select none</button>` +
        `<button class="btn small" id="rbCalibrate" type="button">Calibrate selected</button><button class="btn small" id="rbUndo" type="button">Undo last</button></div>` +
        `<p class="tr-note">Direction: hold a joint and press + in the table: the puppet (Lehrer, "Puppet follows the duck") must turn the same way. If not, flip its direction with ±.</p>`, true) +
      sec("imu", "IMU mounting",
        `<p class="tr-note">The duck stands on the table. Each step: press Start, do it, then Done. Then Solve; confirm what it asks and write it.</p>` +
        field("Kind", `<select class="txt" id="rbImuMode"><option value="full">standing, five steps</option><option value="coarse">coarse: held, still and forward</option></select>`) +
        `<div id="rbImuSteps">${ROBOT_IMU_STEPS.map(([k, l]) => `<div class="rb-found" data-imustep="${k}"><span>${l}</span><button class="btn small" data-imu="${k}" type="button">Start</button><span class="dim" data-imucount="${k}"></span></div>`).join("")}</div>` +
        `<p class="tr-note" id="rbImuCount" data-i18n-skip></p>` +
        `<div class="tr-buttons"><button class="btn small" id="rbImuSolve" type="button">Solve</button><button class="btn small go" id="rbImuApply" type="button" disabled>Write the mount</button></div>` +
        `<div id="rbImuResult" data-i18n-skip></div><p class="tr-note dim" id="rbImuMount" data-i18n-skip></p>`, true) +
      sec("walk", "Walk (Kern's controller)",
        `<p class="tr-note">The duck rises into its home pose in one second, then Kern's controller drives it at 50 Hz - the simulation's, fed the real sensors: the networks, the pick-up pause, the fall and the stand-up. The calibration must allow motion.</p>` +
        field("Gait", `<select class="txt" id="rbGait"><option value="velstand">One network: walks, stands, gets up (velstand)</option><option value="alpha">Two networks: one walks, one gets up (alpha)</option></select>`) +
        field("Pause when lifted", `<select class="txt" id="rbPickup"><option value="auto">auto (on; with alpha only while it stands)</option><option value="on">on</option><option value="off">off</option></select>`) +
        field("Forward", range("rbVx", -0.3, 0.3, 0.01)) + field("Sideways", range("rbVy", -0.2, 0.2, 0.01)) + field("Turn", range("rbWz", -1, 1, 0.05)) +
        `<div class="tr-buttons"><button class="btn small go" id="rbWalk" type="button">Walk</button><button class="btn small" id="rbWalkStop" type="button">Stop walking</button>` +
        `<label class="rb-check"><input type="checkbox" id="rbPad"> Gamepad</label></div>` +
        `<div class="tr-buttons">${ROBOT_SKILLS.map(([k, l]) => `<button class="btn small" data-skill="${k}" type="button">${l}</button>`).join("")}</div>` +
        field("Head yaw", range("rbYaw", -1, 1, 0.05)) + field("Head pitch", range("rbPitch", -0.6, 0.6, 0.05)) +
        `<div class="tr-buttons"><button class="btn small" id="rbBeak" type="button">Beak open / shut</button><button class="btn small" id="rbQuack" type="button">Quack</button></div>` +
        `<p class="tr-note" id="rbWalkState" data-i18n-skip></p><p class="tr-note dim" id="rbPadState" data-i18n-skip></p>`, true) +
      sec("pad", "Gamepad on the duck",
        `<p class="tr-note">A Bluetooth pad paired with the duck drives it without a phone (A sit/stand, B pick up, LB / RB kicks, Y roulade, X beak, LT chirp, RT wheee, Back jump).</p>` +
        `<div class="tr-buttons"><button class="btn small" id="rbBtScan" type="button">Search pads (8 s)</button><button class="btn small" id="rbPadCheck" type="button">Pad state</button></div>` +
        `<div id="rbBtList" data-i18n-skip></div><p class="tr-note" id="rbPadInfo" data-i18n-skip></p>`, true) +
      sec("lehrer", "Lehrer",
        `<p class="tr-note">With the Lehrer open (posing): the puppet follows the real duck - release the duck, pose it by hand, press + Keyframe. Or the real duck takes the puppet's pose. The level's taught networks go to the duck and run there as its moves.</p>` +
        `<label class="rb-check"><input type="checkbox" id="rbMirror"> Puppet follows the duck</label>` +
        `<div class="tr-buttons"><button class="btn small" id="rbToDuck" type="button">Duck takes the puppet's pose</button></div>` +
        `<div id="rbMotions" data-i18n-skip></div>`, true) +
      sec("twin", "Robot log (digital twin)",
        `<p class="tr-note">While the duck is on Kern's controller: every tick's 61 observations and 14 actions. The file goes to the Lehrer's comparison with the simulation (kern_lehrer --abgleich, docs/kalibrierung.md).</p>` +
        `<div class="tr-buttons"><button class="btn small" id="rbLogOn" type="button">Record</button><button class="btn small" id="rbLogOff" type="button">Stop</button>` +
        `<button class="btn small" id="rbLogSave" type="button">Download CSV</button><button class="btn small" id="rbLogClear" type="button">Clear</button></div>` +
        `<p class="tr-note" id="rbLogState" data-i18n-skip></p>`, true) +
      sec("regs", "Registers",
        field("Servo", `<select class="txt" id="rbRegId">${ROBOT_IDS.map(id => `<option value="${id}">${id}</option>`).join("")}</select>`) +
        `<div class="tr-buttons"><button class="btn small" id="rbDump" type="button">Read 0-86</button><button class="btn small" id="rbReboot" type="button">Reboot (0x08)</button></div>` +
        `<div class="tr-buttons"><input class="num" id="rbRegAddr" placeholder="addr" inputmode="numeric"><select class="txt" id="rbRegSize"><option value="1">1 byte</option><option value="2">2 bytes</option></select>` +
        `<input class="num" id="rbRegValue" placeholder="value" inputmode="numeric"><label class="rb-check"><input type="checkbox" id="rbRegUnlock"> EEPROM (unlock)</label><button class="btn small" id="rbRegWrite" type="button">Write</button></div>` +
        `<p class="tr-note bad" id="rbRegDanger" data-i18n-skip></p><div class="rb-regs" id="rbRegs" data-i18n-skip></div>`, true) +
      sec("system", "System",
        `<div class="tr-buttons"><button class="btn small" id="rbSysRefresh" type="button">Refresh</button></div>` +
        `<div id="rbSys" class="rb-sys" data-i18n-skip></div><div id="rbCheck"></div>`, true) +
      sec("wifi", "Wi-Fi",
        `<div class="tr-buttons"><button class="btn small" id="rbWifiScan" type="button">Search networks</button>` +
        `<button class="btn small" id="rbHotspotOn" type="button">Hotspot on</button><button class="btn small" id="rbHotspotOff" type="button">Hotspot off</button></div>` +
        `<p class="tr-note" id="rbWifiState" data-i18n-skip></p><div id="rbWifiList" data-i18n-skip></div>` +
        `<div class="tr-buttons"><input class="txt" id="rbWifiSsid" placeholder="network" spellcheck="false" autocomplete="off"><input class="txt" id="rbWifiPsk" type="password" placeholder="password" autocomplete="off">` +
        `<button class="btn small" id="rbWifiConnect" type="button">Connect</button></div>`, true) +
      sec("ssh", "SSH keys",
        `<p class="tr-note">Paste a public key (one line: type, key, comment); then this computer logs in without a password.</p>` +
        `<textarea id="rbSshKey" class="rb-file rb-short" spellcheck="false" data-i18n-skip></textarea>` +
        `<div class="tr-buttons"><button class="btn small" id="rbSshAdd" type="button">Add key</button></div><div id="rbSshList" data-i18n-skip></div>`, true) +
      sec("camera", "Camera",
        `<div class="tr-buttons"><label class="rb-check"><input type="checkbox" id="rbCamOn"> Live (2 pictures a second)</label><button class="btn small" id="rbCamShot" type="button">Picture</button></div>` +
        `<img id="rbCam" class="rb-cam" alt="" hidden>`, true) +
      sec("audio", "Speaker and microphone",
        `<div class="tr-buttons">${["greet", "inquire", "chirp", "peck", "alarm"].map(t => `<button class="btn small" data-voice="${t}" type="button">${t}</button>`).join("")}</div>` +
        `<div class="tr-buttons"><input class="txt" id="rbSay" placeholder="text" spellcheck="false"><button class="btn small" id="rbSayGo" type="button">Say</button></div>` +
        `<div class="tr-buttons"><button class="btn small" id="rbMic" type="button">Microphone level</button><button class="btn small" id="rbAudioDev" type="button">Devices</button></div>` +
        `<p class="tr-note" id="rbAudio" data-i18n-skip></p>`, true) +
      sec("ai", "AI",
        field("Endpoint", `<input class="txt" id="rbAiUrl" placeholder="http://mag.local:8000/v1" spellcheck="false" autocomplete="off">`) +
        field("Model", `<input class="txt" id="rbAiModel" spellcheck="false" autocomplete="off">`) +
        field("Key", `<input class="txt" id="rbAiKey" type="password" autocomplete="off">`) +
        `<div class="tr-buttons"><label class="rb-check"><input type="checkbox" id="rbAiSpeak"> Speak the answers</label><label class="rb-check"><input type="checkbox" id="rbAiCam"> Show the camera's picture</label><button class="btn small" id="rbAiSave" type="button">Save</button></div>` +
        `<div id="rbAiLog" class="rb-logs" data-i18n-skip></div>` +
        `<div class="tr-buttons"><input class="txt" id="rbAiText" placeholder="say something to the duck" spellcheck="false"><button class="btn small go" id="rbAiSend" type="button">Send</button></div>`, true) +
      sec("power", "Power",
        `<p class="tr-note">On its controller the duck sits down first; then the servos let go and the board shuts down or reboots.</p>` +
        `<div class="tr-buttons"><button class="btn small" id="rbShutdown" type="button">Shut down</button><button class="btn small" id="rbReboot2" type="button">Reboot the board</button></div>`, true) +
      sec("file", "Calibration file",
        `<p class="tr-note">/etc/robot/feetech-ft5/hd1910-calibration.toml - the file the duck's runtime reads.</p>` +
        `<p class="tr-note bad" id="rbFileNote" data-i18n-skip hidden></p>` +
        `<textarea id="rbFile" class="rb-file" spellcheck="false" data-i18n-skip></textarea>` +
        `<div class="tr-buttons"><button class="btn small" id="rbLoad" type="button">Read</button><button class="btn small" id="rbSave" type="button">Save</button></div>`, true) +
      sec("log", "Log", `<div id="rbLog" class="rb-logs" data-i18n-skip></div>`, true);
    // What one uses with a duck that is set up comes first: the card, the first start, the connection, walking, the
    // gamepad, camera, sound, updates, power. Everything for setting up and looking inside - servos, zeros, IMU,
    // registers, Wi-Fi, logs ... - stays behind one button ("Setting up and tools"); a step of the first start that
    // needs one of them opens it (go()).
    const everyday = ["start", "calib", "link", "walk", "pad", "camera", "audio", "power"];
    const tools = [...this.host.querySelectorAll(".sec")].filter(s => !everyday.includes(s.dataset.rsec));
    for (const id of everyday) this.host.append(this.host.querySelector(`[data-rsec="${id}"]`));
    const more = document.createElement("button");
    more.type = "button";
    more.id = "rbMore";
    more.className = "btn rb-more";
    this.host.append(more);
    for (const t of tools) { t.classList.add("tool"); this.host.append(t); }
    this.showTools = on => {
      this.host.classList.toggle("all", on);
      robotStore.set(ROBOT_TOOLS, on ? "1" : "");
      more.textContent = on ? tr("Hide setting up and tools") : `${tr("Setting up and tools")} (${tools.length})`;
    };
    more.onclick = () => this.showTools(!this.host.classList.contains("all"));
    this.showTools(robotStore.get(ROBOT_TOOLS) === "1");
    this.el = {};
    for (const n of this.host.querySelectorAll("[id]")) this.el[n.id] = n;
    for (const h of this.host.querySelectorAll(".sec-head")) h.onclick = () => h.parentElement.classList.toggle("closed");
    const el = this.el;
    el.rbAddress.value = this.defaultAddress();
    el.rbConnect.onclick = () => { this.takeKey(); this.connect(el.rbAddress.value); };
    // Securing the duck: it makes its key, this device gets it and hands it on (the link below).
    const secure = async renew => {
      const r = await this.act("secure", {on: 1, renew: renew ? 1 : 0});
      if (!r.ok) return;
      this.keep(this.address, r.key);
      if (this.info?.access) this.info.access.key = r.key;
      this.renderShare();
      this.toast(tr(renew ? "The duck has a new key. Other devices need the new link." : "Secured: devices in its network need the duck's key now. This device has it."));
    };
    el.rbTsGo.onclick = async () => { this.renderTailscale(await this.call("access", {tailscale: 1})); };
    el.rbSecure.onclick = () => secure(false);
    el.rbNewKey.onclick = () => secure(true);
    el.rbKey.onkeydown = e => { if (e.key === "Enter") { this.takeKey(); this.connect(el.rbAddress.value); } };
    el.rbAddress.onkeydown = e => { if (e.key === "Enter") this.connect(el.rbAddress.value); };
    // (one step, the daemon's: it checks everything before a servo gets its torque - also after everything was released)
    el.rbGo.onclick = () => this.act("walk", {on: 1, twist: [0, 0, 0]});
    // (on its way into a stiff pose Stop holds it where it is; walking, it takes it off the controller)
    el.rbHalt.onclick = () => { if (!this.walking) return this.act("stop"); this.stickDrop?.(); el.rbWalkStop.onclick(); };
    el.rbZeroPose.onclick = () => this.act("hold_pose", {key: "zero"});
    el.rbStandPose.onclick = () => this.act("hold_pose", {key: "stand"});
    this.initStick();
    el.rbTake.onclick = async () => { const r = await this.act("take"); if (r.ok) { this.me = r.you; this.toast(tr("This device has the duck's controls now.")); } };
    el.rbFree.onclick = () => this.act("estop");
    el.rbHoldAll.onclick = () => this.act("torque", {on: 1}, r => this.reportTorque(r));
    el.rbRelease.onclick = () => this.act("estop");
    el.rbStop.onclick = () => this.act("stop");
    el.rbIdle.onclick = () => this.act("idle", {on: !el.rbIdle.classList.contains("on")});
    el.rbScan.onclick = () => this.act("scan", {}, r => this.toast(`Answer: ${r.found.join(", ") || "none"}` + (r.lost.length ? ` · missing: ${r.lost.join(", ")}` : "")));
    el.rbTiming.onclick = () => this.act("timing", {n: 200}, r => this.toast(`200 reads: min ${r.min_ms.toFixed(2)} ms, mean ${r.avg_ms.toFixed(2)}, p99 ${r.p99_ms.toFixed(2)}, max ${r.max_ms.toFixed(2)}, ${r.fails} misses`));
    el.rbFind.onclick = () => this.find();
    el.rbSelectAll.onclick = () => { for (const id of ROBOT_IDS) this.selected.add(id); this.renderRows(true); };
    el.rbSelectNone.onclick = () => { this.selected.clear(); this.renderRows(true); };
    el.rbCalibrate.onclick = () => this.calibrate();
    el.rbUndo.onclick = () => this.act("undo", {}, r => { this.toast(`Undone: ${r.undone.join(", ") || "none"}`); this.call("poses").then(p => p.ok && this.renderPoses(p.poses)); });
    el.rbSavePose.onclick = () => this.act("save_pose", {name: el.rbPoseName.value}, r => { this.renderPoses(r.poses); this.toast(`Saved: ${r.file}`); });
    // the IMU mounting
    for (const b of this.host.querySelectorAll("[data-imu]")) b.onclick = () => this.imuStep(b);
    el.rbImuSolve.onclick = () => this.imuSolve();
    el.rbImuApply.onclick = () => this.imuApply();
    // walking
    const twist = () => [+el.rbVx.value, +el.rbVy.value, +el.rbWz.value];
    for (const r of [el.rbVx, el.rbVy, el.rbWz]) r.oninput = () => { el[r.id + "Out"].textContent = r.value; if (this.walking) this.call("walk", {on: 1, twist: twist()}); };
    // The duck goes on for half a second after it was last told to: said again as long as a slider says so. In the
    // background a page is not looked at - its sliders go back to 0, and the duck stands.
    const stand = () => { for (const r of [el.rbVx, el.rbVy, el.rbWz]) { r.value = 0; el[r.id + "Out"].textContent = "0"; } };
    let said = true;
    clearInterval(this.twistTimer);
    this.twistTimer = setInterval(async () => {
      if (!this.walking || this.watching || !said || !twist().some(v => v)) return;
      said = false;
      try { await this.call("walk", {on: 1, twist: twist()}); } finally { said = true; }
    }, 150);
    document.addEventListener("visibilitychange", () => { if (document.hidden) stand(); });
    for (const r of [el.rbYaw, el.rbPitch]) r.oninput = () => { el[r.id + "Out"].textContent = r.value; if (this.walking) this.call("look", {yaw: +el.rbYaw.value, pitch: +el.rbPitch.value, hold: -1}); };
    el.rbWalk.onclick = () => this.act("walk", {on: 1, twist: twist()});
    el.rbWalkStop.onclick = () => { stand(); this.act("walk", {on: 0}); };
    el.rbGait.onchange = () => this.act("gait", {gait: el.rbGait.value});
    el.rbPickup.onchange = () => this.act("pickup", {pickup: el.rbPickup.value});
    el.rbBtScan.onclick = async () => {
      el.rbBtList.innerHTML = `<p class="tr-note">${tr("Searching ...")}</p>`;
      const r = await this.call("bt_scan");
      el.rbBtList.innerHTML = r.ok ? r.devices.map(d => `<div class="rb-found"><b>${escHtml(d.name)}</b><span class="dim">${escHtml(d.mac)}</span><button class="btn small" data-btpair="${escHtml(d.mac)}" type="button">${tr("Pair")}</button></div>`).join("") : `<p class="tr-note bad">${escHtml(r.error)}</p>`;
    };
    el.rbPadCheck.onclick = () => this.act("pad_state", {}, r => { el.rbPadInfo.textContent = r.connected ? `${r.name} · ${r.axes.join(" ")} · ${r.buttons}` : tr("No pad on the duck"); });
    el.rbPad.onchange = () => (el.rbPad.checked ? this.padOn() : this.padOff());
    el.rbBeak.onclick = () => { this.beak = !this.beak; this.act("mouth", {open: this.beak ? 1 : 0}); };
    el.rbQuack.onclick = () => this.act("quack");
    // the Lehrer
    el.rbMirror.onchange = () => {
      this.mirror = el.rbMirror.checked;
      if (this.mirror && !this.getState()?.trainer) this.runCommand?.({cmd: "trainer", open: true});
    };
    el.rbToDuck.onclick = () => {
      const r = this.engine.command({cmd: "trainerPose"});
      if (!r?.ok) { this.toast(tr(r?.error || "Open the Lehrer first")); return; }
      const rad = [];
      let k = 0;
      ROBOT_IDS.forEach((id, i) => rad.push(i === ROBOT_MOUTH ? null : r.joints[k++]));
      this.act("joints", {rad, seconds: this.seconds(), mode: this.el.rbMode.value});
    };
    // the robot log
    el.rbLogOn.onclick = () => this.act("log", {on: true});
    el.rbLogOff.onclick = () => this.act("log", {on: false});
    el.rbLogClear.onclick = () => this.act("log", {clear: true});
    el.rbLogSave.onclick = () => this.act("log", {csv: true}, r => {
      const a = document.createElement("a");
      a.href = URL.createObjectURL(new Blob([r.csv], {type: "text/csv"}));
      a.download = "micro-duck-log.csv";
      a.click();
      setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    });
    // registers
    el.rbDump.onclick = () => this.dump();
    el.rbReboot.onclick = () => this.act("reboot", {id: +el.rbRegId.value}, () => this.toast(`${el.rbRegId.value} reboots (about 0.8 s, torque off)`));
    el.rbRegAddr.oninput = () => { el.rbRegDanger.textContent = this.registers?.danger?.[String(+el.rbRegAddr.value)] || ""; };
    el.rbRegWrite.onclick = () => {
      const addr = +el.rbRegAddr.value, value = +el.rbRegValue.value;
      if (!Number.isInteger(addr) || !Number.isInteger(value) || el.rbRegAddr.value === "" || el.rbRegValue.value === "") { this.toast("Address and value: whole numbers"); return; }
      const danger = this.registers?.danger?.[String(addr)];
      if (danger && !confirm(`${danger}. Write ${value} to register ${addr} of servo ${el.rbRegId.value}?`)) return;
      this.act("write_reg", {id: +el.rbRegId.value, addr, size: +el.rbRegSize.value, value, unlock: el.rbRegUnlock.checked},
        r => { this.toast(`Register ${addr}: ${r.old} -> ${r.new}${r.same ? "" : " (reads back differently: read only? out of range?)"}`); this.dump(); });
    };
    // the system pages
    el.rbSysRefresh.onclick = () => this.system();
    el.rbWifiScan.onclick = () => this.wifi(true);
    el.rbWifiConnect.onclick = () => this.act("wifi_connect", {ssid: el.rbWifiSsid.value, psk: el.rbWifiPsk.value}, () => { el.rbWifiPsk.value = ""; this.toast(tr("Connected")); this.wifi(false); });
    el.rbHotspotOn.onclick = () => this.act("hotspot", {on: true}, r => { el.rbWifiState.textContent = `Hotspot ${r.ssid} · ${r.psk} · ${r.address}`; });
    el.rbHotspotOff.onclick = () => this.act("hotspot", {on: false}, () => this.wifi(false));
    el.rbSshAdd.onclick = () => this.act("ssh_add", {key: el.rbSshKey.value}, r => { el.rbSshKey.value = ""; this.renderKeys(r); });
    el.rbUpdApply.onclick = () => this.installUpdate();
    el.rbCamShot.onclick = () => this.cameraShot();
    el.rbCamOn.onchange = () => { clearInterval(this.camTimer); if (el.rbCamOn.checked) { this.cameraShot(); this.camTimer = setInterval(() => this.cameraShot(), 500); } };
    el.rbSayGo.onclick = () => this.act("speak", {text: el.rbSay.value});
    el.rbMic.onclick = () => this.act("mic_level", {}, r => { el.rbAudio.textContent = `${tr("Microphone")}: ${r.dbfs} dBFS`; });
    el.rbAudioDev.onclick = () => this.act("audio", {}, r => { el.rbAudio.textContent = `${r.speakers}\n${r.microphones}`; });
    el.rbAiSave.onclick = () => this.act("ai_config", {set: {url: el.rbAiUrl.value, model: el.rbAiModel.value, speak: el.rbAiSpeak.checked, ...(el.rbAiKey.value ? {key: el.rbAiKey.value} : {})}}, () => { el.rbAiKey.value = ""; this.toast(tr("Saved")); });
    el.rbAiSend.onclick = () => this.aiSend();
    el.rbAiText.onkeydown = e => { if (e.key === "Enter") this.aiSend(); };
    el.rbShutdown.onclick = () => { if (confirm(tr("Shut the duck down?"))) this.act("power", {action: "shutdown"}); };
    el.rbReboot2.onclick = () => { if (confirm(tr("Reboot the duck's board?"))) this.act("power", {action: "reboot"}); };
    for (const h of this.host.querySelectorAll('[data-rsec="system"] .sec-head, [data-rsec="wifi"] .sec-head, [data-rsec="ssh"] .sec-head, [data-rsec="ai"] .sec-head'))
      h.addEventListener("click", () => {
        const id = h.parentElement.dataset.rsec;
        if (h.parentElement.classList.contains("closed") || !this.info) return;
        if (id === "system") this.system();
        if (id === "wifi") this.wifi(false);
        if (id === "ssh") this.act("ssh_keys", {}, r => this.renderKeys(r));
        if (id === "ai") this.act("ai_config", {}, r => { const c = r.config; el.rbAiUrl.value = c.url || ""; el.rbAiModel.value = c.model || ""; el.rbAiSpeak.checked = !!c.speak; el.rbAiKey.placeholder = c.key ? tr("set") : ""; });
      });
    const step = (what, more = {}) => { this.guides(what === "stop" ? "" : this.address); return this.act("guide", {do: what, step: this.last?.guide?.step, ...more}, r => { if (this.last) this.last.guide = r.guide; this.calibShown(r.guide); }); };
    el.rbCalVoice.checked = robotStore.get(CALIB_VOICE) !== "0";
    el.rbCalVoice.onchange = () => { robotStore.set(CALIB_VOICE, el.rbCalVoice.checked ? "1" : "0"); if (!el.rbCalVoice.checked) globalThis.speechSynthesis?.cancel(); };
    el.rbCalOk.onclick = () => {
      const g = this.last?.guide, on = !!g?.active;
      // (written: what comes next is one press - the pose in which one sees whether it is right)
      if (this.calibOpen && !this.calibAnew && g?.phase === "done") { this.calibClose(); this.act("hold_pose", {key: g.fix ? "zero" : "stand"}); return; }
      if (!on) this.speak(" ");   // (a phone speaks only after a tap began it)
      step(on ? "ok" : "start");
    };
    el.rbCalGo.onclick = () => { this.calibOpen = this.calibAnew = true; this.calibShown(this.last?.guide || this.info?.guide || null); };
    el.rbCalClose.onclick = () => this.calibClose();
    el.rbCalFix.onclick = () => { this.speak(" "); step("fix"); };
    el.rbCalAgain.onclick = () => step("again");
    el.rbCalStop.onclick = () => step("stop");
    el.rbCalLess.onclick = () => step("nudge", {by: -1});
    el.rbCalMore.onclick = () => step("nudge", {by: 1});
    el.rbCalUndo.onclick = () => this.act("guide", {do: "undo"}, r => { this.calibShown(r.guide); this.call("calibration").then(c => { if (c.ok) this.fileShown(c); }); this.toast(tr("The calibration before is back")); });
    el.rbCalList.onclick = e => { const id = e.target.closest("[data-calib]")?.dataset.calib; if (id) step("joint", {id: Number(id)}); };
    el.rbLoad.onclick = () => this.act("calibration", {}, r => { this.fileShown(r); this.renderRows(true); });
    el.rbSave.onclick = () => this.act("save_calibration", {text: el.rbFile.value}, r => { this.fileShown(r); this.calShown(r.source, ""); this.renderRows(true); this.toast("Calibration saved"); });
    this.host.addEventListener("click", e => {
      const b = e.target.closest("button");
      if (!b || b.disabled) return;
      const opts = {seconds: this.seconds(), mode: this.el.rbMode.value};
      if (b.dataset.official) this.act("official", {key: b.dataset.official, ...opts});
      if (b.dataset.skill) this.act("skill", {name: b.dataset.skill});
      if (b.dataset.voice) this.act("voice", {tag: b.dataset.voice});
      if (b.dataset.btpair) this.act("bt_pair", {mac: b.dataset.btpair}, () => this.toast(tr("Paired: the pad drives the duck when it is on its controller")));
      if (b.dataset.asgait) this.sendPolicy(b.dataset.asgait);
      if (b.dataset.sshdel && confirm(`${tr("Remove the key")} ${b.dataset.sshdel}?`)) this.act("ssh_remove", {fingerprint: b.dataset.sshdel}, r => this.renderKeys(r));
      if (b.dataset.wifi) { this.el.rbWifiSsid.value = b.dataset.wifi; this.el.rbWifiPsk.focus(); }
      if (b.dataset.gopose) this.act("go_pose", {file: b.dataset.gopose, ...opts});
      if (b.dataset.delpose && confirm(`Delete the pose ${b.dataset.delpose}? (It goes to the bin.)`)) this.act("delete_pose", {file: b.dataset.delpose}, r => this.renderPoses(r.poses));
      if (b.dataset.sendmotion) this.sendMotion(b.dataset.sendmotion);
      if (b.dataset.playmotion) this.act("skill", {name: b.dataset.playmotion});
      const row = b.closest("[data-id]");
      const id = row ? +row.dataset.id : NaN;
      if (b.dataset.hold != null) this.act("torque", {ids: [id], on: +b.dataset.hold}, r => this.reportTorque(r));
      if (b.dataset.jog) {
        const r = this.rows.get(id);
        if (r?.at) this.act("goal", {id, pos: r.goal + +b.dataset.jog});
      }
      if (b.dataset.dir) this.act("set_dir", {id, dir: -this.direction(id)}, r => { this.parseDirections(r.text); this.el.rbFile.value = r.text; this.renderRows(true); });
      if (b.dataset.setid) {
        const to = +this.host.querySelector(`[data-target="${b.dataset.setid}"]`).value;
        this.act("set_id", {old: +b.dataset.setid, new: to}, () => { this.toast(`Servo ${b.dataset.setid} is now ${to}: stick the number on it`); this.find(); });
      }
    });
    this.host.addEventListener("change", e => {
      const c = e.target.closest("[data-pick]");
      if (c) { if (c.checked) this.selected.add(+c.dataset.pick); else this.selected.delete(+c.dataset.pick); }
      if (e.target.closest("[data-confirm]")) this.syncImuApply();
    });
    this.buildRows();
    this.sync();
  }

  seconds() { const s = parseFloat(this.el.rbSeconds.value); return Number.isFinite(s) && s >= 0 ? Math.min(s, 20) : 2; }

  reportTorque(r) {
    const bad = Object.entries(r.bad || {});
    if (bad.length) this.toast(bad.map(([id, why]) => `${id}: ${why}`).join(" · "));
  }

  // ---- directions (the calibration file's) ----
  /// Where the duck's calibration is from. A file that is there and was not read is no small print: nothing moves
  /// until it is repaired.
  calShown(source, unread) {
    this.el.rbCal.textContent = unread ? `${tr("Calibration file not read")}: ${source}` : source || "";
    this.el.rbCal.classList.toggle("bad", !!unread);
    this.el.rbCal.classList.toggle("dim", !unread);
  }
  /// The calibration as the duck has it - or, of a file it could not read, the file as it is and why: repaired
  /// here and saved, it is read again (until then the duck moves nothing by it and writes nothing over it).
  fileShown(r) {
    this.el.rbFile.value = r.text;
    this.el.rbFileNote.hidden = !r.unread;
    this.el.rbFileNote.textContent = r.unread ? `${tr("The duck could not read this file")}: ${r.unread}. ${tr("Until it is repaired here and saved, the duck moves nothing by it and writes nothing over it.")}` : "";
    this.parseDirections(r.text);
  }
  parseDirections(text) {
    const d = {};
    let id = null;
    for (const line of (text || "").split("\n")) {
      const mi = line.match(/^id = (\d+)/);
      if (mi) id = +mi[1];
      const md = line.match(/^direction = (-?1)/);
      if (md && id != null) d[id] = +md[1];
    }
    this.directions = d;
  }
  direction(id) { return this.directions?.[id] ?? -1; }

  // ---- finding servos ----
  async find() {
    this.el.rbFound.innerHTML = `<p class="tr-note">${tr("Searching ...")}</p>`;
    const r = await this.call("find");
    if (!r.ok) { this.el.rbFound.innerHTML = `<p class="tr-note bad">${escHtml(r.error)}</p>`; return; }
    const free = ROBOT_IDS.filter(id => !r.found.some(f => f.id === id));
    const opts = free.map(id => `<option value="${id}">${id} · ${ROBOT_NAMES[ROBOT_IDS.indexOf(id)]}</option>`).join("");
    this.el.rbFound.innerHTML = r.found.map(f => {
      const what = f.kind === "imu" ? tr("IMU board") : f.known ? `${f.joint}` : tr("new servo");
      const set = f.kind === "servo" && !f.known && free.length
        ? `<select class="txt" data-target="${f.id}">${opts}</select><button class="btn small" data-setid="${f.id}" type="button">${tr("Set id")}</button>` : "";
      return `<div class="rb-found"><b>${f.id}</b><span>${escHtml(what)}${f.firmware ? ` · fw ${f.firmware}` : ""}</span>${set}</div>`;
    }).join("") + (r.missing.length ? `<p class="tr-note">${tr("Not on the bus")}: ${r.missing.join(", ")}</p>` : `<p class="tr-note">${tr("All 15 servos answer.")}</p>`);
  }

  // ---- the zero calibration ----
  async calibrate() {
    const ids = ROBOT_IDS.filter(id => this.selected.has(id));
    if (!ids.length) { this.toast(tr("Select the servos to calibrate in the table")); return; }
    const plan = await this.call("calib_plan", {ids});
    if (!plan.ok) { this.toast(tr(plan.error)); return; }
    const far = plan.rows.filter(r => r.diff_deg != null && Math.abs(r.diff_deg) > plan.big_deg);
    if (far.length && !confirm(`${far.map(r => `${r.id}: ${r.diff_deg}°`).join(", ")} - more than ${plan.big_deg}° from zero. Calibrate anyway?`)) return;
    this.act("calibrate", {ids}, r => {
      const bad = Object.entries(r.bad);
      const big = Object.entries(r.big || {});
      this.toast(`Calibrated: ${r.calibrated.join(", ") || "none"}` + (bad.length ? ` · not: ${bad.map(([id, w]) => `${id} (${w})`).join(", ")}` : "") +
        (big.length ? ` · far from zero: ${big.map(([id, d]) => `${id} ${d}°`).join(", ")} - check the direction` : ""));
      this.call("poses").then(p => p.ok && this.renderPoses(p.poses));
      this.call("calibration").then(c => { if (c.ok) this.fileShown(c); });
    });
  }

  // ---- poses ----
  renderPoses(poses) {
    if (!this.el) return;
    this.el.rbPoses.innerHTML = (poses || []).map(p => `<div class="rb-found"><b>${escHtml(p.name)}</b><span class="dim">${escHtml(p.time)}</span>` +
      `<button class="btn small" data-gopose="${escHtml(p.file)}" type="button">${tr("Go")}</button><button class="btn small" data-delpose="${escHtml(p.file)}" type="button">${tr("Delete")}</button></div>`).join("");
  }

  // ---- the IMU mounting ----
  async imuStep(b) {
    const step = b.dataset.imu;
    if (this.imuRecording === step) {
      const r = await this.call("imu_record", {step, on: false});
      this.imuRecording = null;
      b.textContent = tr("Start");
      this.host.querySelector(`[data-imucount="${step}"]`).textContent = `${r.n}`;
      return;
    }
    if (this.imuRecording) { this.toast(tr("Finish the step under way first")); return; }
    const r = await this.call("imu_record", {step, on: true});
    if (!r.ok) { this.toast(tr(r.error)); return; }
    this.imuRecording = step;
    b.textContent = tr("Done");
  }

  async imuSolve() {
    const r = await this.call("imu_solve", {mode: this.el.rbImuMode.value});
    this.imuResult = r;
    const el = this.el;
    const steps = Object.values(r.steps || {}).map(s => `<div class="${s.ok ? "" : "bad"}">${escHtml(s.name)}: ${escHtml(s.msg || "")}${s.skew_deg != null ? ` · askew ${s.skew_deg}°` : ""}</div>`).join("");
    if (!r.ok) {
      el.rbImuResult.innerHTML = `<p class="tr-note bad">${escHtml(r.reason || r.error || "")}</p>${steps}<p class="tr-note">${tr("Do again")}: ${(r.redo || []).join(", ")}</p>`;
      el.rbImuApply.disabled = true;
      return;
    }
    const q = r.quality || {}, p = r.parts || {};
    el.rbImuResult.innerHTML = steps +
      `<p class="tr-note">Quality ${escHtml(q.grade || "")} · forward-back ${q.fb_pair_deg ?? "-"}° · left-right ${q.lr_pair_deg ?? "-"}° · cross ${q.cross_deg ?? "-"}° · askew ${q.max_skew_deg ?? "-"}°</p>` +
      `<p class="tr-note">Correction ${p.total_deg}° (pitch ${p.pitch_deg}°, roll ${p.roll_deg}°, yaw ${p.yaw_deg}°) · ${escHtml(r.standard?.text || "")} (${r.standard?.off_deg ?? "-"}° off)</p>` +
      (r.notes || []).map(n => `<p class="tr-note dim">${escHtml(n)}</p>`).join("") +
      (r.confirm || []).map((c, i) => `<label class="rb-check bad"><input type="checkbox" data-confirm="${i}"> ${escHtml(c)}</label>`).join("") +
      `<p class="tr-note">New mount [w x y z]: ${(r.mount || []).map(v => v.toFixed(6)).join(" ")}</p>`;
    this.syncImuApply();
  }

  syncImuApply() {
    const r = this.imuResult;
    const all = [...this.host.querySelectorAll("[data-confirm]")].every(c => c.checked);
    this.el.rbImuApply.disabled = !(r?.ok && r.mount && all);
  }

  imuApply() {
    const r = this.imuResult;
    if (!r?.ok || !r.mount) return;
    // a coarse result is checked again standing: written as not yet verified
    this.act("imu_apply", {mount: r.mount, verified: this.el.rbImuMode.value !== "coarse"}, x => {
      this.toast(tr("IMU mount written"));
      this.el.rbFile.value = x.text;
      if (this.info) { this.info.imu_mount = r.mount; this.info.imu_mount_verified = this.el.rbImuMode.value !== "coarse"; }
      this.renderImuMount();
    });
  }

  renderImuMount() {
    if (!this.el || !this.info) return;
    this.el.rbImuMount.textContent = `Present mount [w x y z]: ${(this.info.imu_mount || []).map(v => (+v).toFixed(6)).join(" ")} · ${this.info.imu_mount_verified ? "verified" : "not verified"}`;
  }

  // ---- the Lehrer's networks on the duck ----
  renderMotions() {
    if (!this.el) return;
    const level = (this.getState()?.motions || []).filter(m => m.bytes > 0);
    const duck = this.duckMotions || [];
    this.el.rbMotions.innerHTML =
      (level.length ? `<p class="tr-note">${tr("The level's taught motions")}:</p>` + level.map(m => `<div class="rb-found"><b>${escHtml(m.name)}</b><span class="dim">${m.duration} s</span><button class="btn small" data-sendmotion="${escHtml(m.name)}" type="button"${this.info ? "" : " disabled"}>${tr("To the duck")}</button><button class="btn small" data-asgait="${escHtml(m.name)}" type="button"${this.info ? "" : " disabled"} title="${tr("As the walking network of the duck's gait (alpha_walking.onnx or velstand.onnx)")}">${tr("As walking network")}</button></div>`).join("") : "") +
      (duck.length ? `<p class="tr-note">${tr("On the duck")}:</p>` + duck.map(m => `<div class="rb-found"><b>${escHtml(m.name)}</b><span class="dim">${m.duration} s</span><button class="btn small" data-playmotion="${escHtml(m.name)}" type="button"${this.info ? "" : " disabled"}>${tr("Play")}</button></div>`).join("") : "");
  }

  async sendMotion(name) {
    const net = this.engine.command({cmd: "trainerNet", name});
    if (!net?.ok) { this.toast(tr(net?.error || "The level has no such network")); return; }
    const m = (this.getState()?.motions || []).find(x => x.name === name);
    this.act("motion", {name, duration: m?.duration ?? 1.2, onnx: net.onnx}, r => { this.duckMotions = r.motions; this.renderMotions(); this.toast(`${name}: ${tr("on the duck")}`); });
  }

  async sendPolicy(name) {
    this.policyToDuck(name, () => {
      const net = this.engine.command({cmd: "trainerNet", name});
      if (!net?.ok) this.toast(tr(net?.error || "The level has no such network"));
      return net?.ok ? net.onnx : null;
    });
  }

  /** A walking network the Lehrer trained (a training of the task "velocity"; trainer.mjs hands it
   *  over, Base64) becomes the duck's: asked for in the Lehrer's panel, sent from here. */
  sendWalking(name, onnx, task) {
    if (!this.open) this.toggle(true);
    if (!this.info) { this.toast(tr("Connect to the duck first (Roboter panel), then send the network again.")); return; }
    this.policyToDuck(name, () => onnx, task);
  }

  /** `name`'s network (onnx(): its bytes as Base64, or null) replaces the walking network it was trained as
   *  (`task`: velstand.onnx, or the alpha gait's alpha_walking.onnx); without a task that of the gait the duck is on. */
  policyToDuck(name, onnx, task = "") {
    const file = (task ? task === "velocity" : this.el.rbGait.value === "alpha") ? "alpha_walking.onnx" : "velstand.onnx";
    if (!confirm(`${name}: ${tr("replace the duck's walking network with it?")} (${file})`)) return;
    const bytes = onnx();
    if (bytes) this.act("policy", {file, onnx: bytes}, () => this.toast(`${name}: ${tr("the duck walks on it")}`));
  }

  // ---- a gamepad (the Gamepad API), as the robot's pad drives it ----
  padOn() {
    clearInterval(this.padTimer);
    this.padTimer = setInterval(() => {
      const pad = [...(navigator.getGamepads?.() || [])].find(p => p && p.connected);
      this.el.rbPadState.textContent = pad ? `${pad.id}` : tr("No gamepad: press a button on it");
      if (!pad || !this.walking) return;
      const b = i => !!pad.buttons[i]?.pressed;
      const dead = v => Math.abs(v) < 0.12 ? 0 : v;
      // the robot's buttons (PlayInput::robot): A sit/stand, B pick, LB / RB kicks, Y roulade, X beak, LT chirp, RT wheee, back jump
      const buttons = (b(0) ? 1 : 0) | (b(1) ? 2 : 0) | (b(4) ? 4 : 0) | (b(5) ? 8 : 0) | (b(3) ? 16 : 0) | (b(2) ? 32 : 0) | (b(6) ? 64 : 0) | (b(7) ? 128 : 0) | (b(8) ? 256 : 0);
      this.call("pad", {x: dead(pad.axes[0] || 0), y: -dead(pad.axes[1] || 0), buttons, chirp: b(6)});
    }, 50);
  }
  padOff() {
    clearInterval(this.padTimer);
    this.padTimer = null;
    if (this.el) { this.el.rbPad.checked = false; this.el.rbPadState.textContent = ""; }
  }

  // ---- the system pages ----
  async system() {
    const r = await this.call("system");
    if (!r.ok) return;
    this.overview = r;
    this.renderStart();
    const up = r.uptime_s != null ? `${Math.floor(r.uptime_s / 3600)} h ${Math.floor(r.uptime_s % 3600 / 60)} min` : "-";
    const b = r.battery || {};
    this.el.rbSys.innerHTML = [
      [tr("Board"), `${escHtml(r.hostname)} · ${(r.addresses || []).join(", ")}`],
      [tr("Running"), `${up} · ${tr("load")} ${r.load ?? "-"} · ${r.cpu_temp_c ?? "-"} °C · ${r.cpu_mhz ?? "-"} MHz`],
      [tr("Memory"), `${r.mem_free_mb ?? "-"} / ${r.mem_total_mb ?? "-"} MB · ${tr("disk free")} ${r.disk_free_mb ?? "-"} MB`],
      [tr("Battery"), `${b.percent != null ? b.percent + " % · " : ""}${b.pack_volts ?? b.volts ?? "-"} V · ${escHtml(tr(b.state || ""))}`],
      [tr("Build"), escHtml(r.build?.sha ? `${this.versionName(r.build)} · ${r.build.sha}` : "-")],
    ].map(([k, v]) => `<div class="rb-reg"><span></span><span>${k}</span><b>${v}</b></div>`).join("");
    this.el.rbCheck.innerHTML = (r.checklist || []).map(c => `<div class="rb-found"><b>${c.done ? "✓" : "○"}</b><span>${escHtml(tr(c.what))}</span><span class="dim">${escHtml(tr(c.note))}</span></div>`).join("");
  }

  async wifi(scan) {
    const st = await this.call("wifi_status");
    if (!st.ok) { this.el.rbWifiState.textContent = tr(st.error); return; }
    const w = (st.devices || []).find(d => d.type === "wifi");
    this.el.rbWifiState.textContent = `${tr(st.mode === "hotspot" ? "Hotspot" : st.mode === "wifi" ? "Wi-Fi" : "No network")}${w ? ` · ${w.device} · ${w.connection || ""}` : ""}`;
    if (!scan) return;
    this.el.rbWifiList.innerHTML = `<p class="tr-note">${tr("Searching ...")}</p>`;
    const r = await this.call("wifi_scan");
    this.el.rbWifiList.innerHTML = r.ok ? r.networks.map(n => `<div class="rb-found"><b>${n.in_use ? "●" : ""}</b><span>${escHtml(n.ssid)}</span><span class="dim">${n.signal} % ${escHtml(n.security || "")}</span><button class="btn small" data-wifi="${escHtml(n.ssid)}" type="button">${tr("Choose")}</button></div>`).join("") : `<p class="tr-note bad">${escHtml(r.error)}</p>`;
  }

  renderKeys(r) {
    this.el.rbSshList.innerHTML = `<p class="tr-note">${tr("User")}: ${escHtml(r.user)}</p>` + (r.keys || []).map(k => `<div class="rb-found"><span>${escHtml(k.type)}</span><span>${escHtml(k.comment)}</span><span class="dim">${escHtml(k.fingerprint)}</span><button class="btn small" data-sshdel="${escHtml(k.fingerprint)}" type="button">${tr("Remove")}</button></div>`).join("");
  }

  /** The camera's still from the duck's own origin (http 8080 or https 8443, like the WebSocket). */
  cameraShot() {
    const where = this.address && this.socketUrl(this.address);
    if (!where || !this.info) return;
    const img = this.el.rbCam;
    img.hidden = false;
    const key = this.keys()[this.address];
    img.src = where.url.replace(/^ws/, "http").replace("/robot/ws", "/robot/camera.jpg") + "?t=" + Date.now() + (key ? "&key=" + encodeURIComponent(key) : "");
  }

  async aiSend() {
    const text = this.el.rbAiText.value.trim();
    if (!text) return;
    this.el.rbAiText.value = "";
    this.chat = this.chat || [];
    this.chat.push({role: "user", content: text});
    this.renderChat();
    const r = await this.call("ai_chat", {messages: this.chat.filter(m => m.role !== "error").map(m => ({role: m.role, content: m.content.replace(/  \[.*\]$/, "")})).slice(-20), camera: this.el.rbAiCam.checked});
    if (!r.ok) { this.chat.push({role: "error", content: r.error}); this.renderChat(); return; }
    this.chat.push({role: "assistant", content: r.reply + (r.tools?.length ? `  [${r.tools.map(t => `${t.tool}: ${t.result}`).join(", ")}]` : "")});
    this.renderChat();
  }

  renderChat() {
    this.el.rbAiLog.innerHTML = (this.chat || []).map(m => `<div class="rb-log ${m.role === "error" ? "bad" : ""}"><span class="dim">${m.role === "user" ? tr("You") : m.role === "assistant" ? tr("Duck") : "!"}</span> ${escHtml(m.content)}</div>`).join("");
    this.el.rbAiLog.scrollTop = 1e9;
  }

  // ---- registers ----
  async dump() {
    const r = await this.call("dump", {id: +this.el.rbRegId.value});
    if (!r.ok) { this.toast(tr(r.error)); return; }
    this.raw = r.raw;
    this.renderRegisterTable();
  }

  renderRegisterTable() {
    if (!this.el || !this.registers) return;
    const raw = this.raw;
    this.el.rbRegs.innerHTML = this.registers.registers.map(g => {
      const v = raw ? (g.size === 1 ? raw[g.addr] : raw[g.addr] | raw[g.addr + 1] << 8) : "";
      const danger = this.registers.danger[String(g.addr)];
      return `<div class="rb-reg${danger ? " danger" : ""}" title="${escHtml(danger || "")}"><span>${g.addr}</span><span>${escHtml(g.name)}</span><span class="dim">${escHtml(g.area)}</span><b>${v}</b></div>`;
    }).join("");
  }

  sync() {
    if (!this.el) return;
    const on = !!this.info;
    for (const b of this.host.querySelectorAll("button")) {
      if (b.id === "rbConnect" || b.id === "rbTrust" || b.id === "rbMore" || b.dataset.go || b.dataset.copy != null || b.dataset.jog || b.dataset.hold != null || b.dataset.dir || b.dataset.imu) continue;
      b.disabled = !on;
    }
    for (const b of this.host.querySelectorAll("[data-imu]")) b.disabled = !on;
    if (on) this.el.rbImuApply.disabled = true;
    if (on && !this.directions) this.call("calibration").then(r => { if (r.ok) { this.fileShown(r); this.renderRows(true); } });
    this.renderMotions();
    this.renderRows(true);
    this.renderStart();
    this.renderCard();
  }

  // ---- the first start ----
  /** Opens a section of this panel and brings it into view. */
  calibName(id) {
    const name = ROBOT_NAMES[ROBOT_IDS.indexOf(id)] || "", side = /^(left|right)_(.*)$/.exec(name);
    return side ? `${tr(side[1] === "left" ? "Left" : "Right")}: ${tr(CALIB_NAMES[side[2]])}` : tr(CALIB_NAMES[name] || name);
  }

  /** The guided calibration as the duck has it (state `guide`): one step, its picture, one sentence, one button. The
   *  duck keeps the step - a page loaded anew, or another device, goes on where it was. */
  calibShown(c) {
    const el = this.el, on = !!c?.active;
    if (!el) return;
    // It has the whole screen from its button on the card until it is closed: picture, sentence and button together,
    // nothing to scroll to with a duck in the hand. (A device that only watches keeps its page.)
    if (on) { this.calibOpen = true; this.calibAnew = false; }
    if (!this.info || this.watching) this.calibOpen = false;
    const full = !!this.calibOpen;
    // (opened by its button it begins at its beginning, whatever the last one came to)
    const phase = full && this.calibAnew ? "idle" : c?.phase || "idle";
    this.stayAwake(on);
    const left = c?.left_ms != null ? Math.ceil(c.left_ms / 1000) : null;
    const key = JSON.stringify([c && {...c, left_ms: 0}, left, !!this.info, this.watching, full, phase]);
    if (key === this.calibKey) return;
    this.calibKey = key;
    const old = !!this.info && !("guide" in this.info);   // (a duck whose software does not know it yet)
    const name = c?.id != null ? ROBOT_NAMES[ROBOT_IDS.indexOf(c.id)] : "";
    const total = (c?.order?.length || 15) + 6, done = c?.confirmed?.length || 0;
    const at = {lift: 1, joint: done + 2, closing: done + 2, held: done + 2, table: total - 4, still: total - 4, tilt: total - 3 + ["fwd", "back", "left", "right"].indexOf(c?.tilt), ask: total, writing: total}[phase];
    let say = {
      idle: "Press the button, then hold the duck by its head in the air. After ten seconds every joint freezes where it hangs. Then you set one joint after the other.",
      lift: "Hold the duck by its head in the air and let its legs hang.",
      joint: CALIB_JOINTS[name], closing: "Hold it like this ...",
      held: "It is stiff now. Does it stand as in the picture? Correct it with − and +, or set it again.",
      table: "Put the duck on the table and hold it lightly by its head. Do both soles lie flat? If not, tap the joint below and set it again.",
      still: "Hold it still ...", tilt: CALIB_TILTS[c?.tilt], ask: "One thing is unusual:", writing: "It is being written: leave the duck as it is.",
      done: "Calibrated. Now press Hold the standing pose: does it stand straight there by itself?", failed: "Not calibrated, nothing was changed.",
    }[phase] || "";
    // Single joints of a calibrated duck once more: chosen in the list, and nothing but them is written.
    const fix = !!c?.fix, again = c?.again || [];
    if (fix && phase === "table") say = again.length ? "It is set. Does another joint not fit? Then tap it too. If all of them fit, save." : "Hold the duck by its head and tap the joint that does not fit.";
    if (fix && phase === "done") say = "Saved. Press Hold the zero pose to look at it once more.";
    say = old ? tr("Install the update above first: this duck's software does not know the guided calibration yet.") : tr(say);
    el.rbCalAt.textContent = on ? `${tr(fix ? "Set one joint again" : `Step ${at} of ${total}`)}${c.id != null ? ` · ${this.calibName(c.id)}` : ""}` : "";
    const pic = CALIB_PICTURES[{lift: "lift", joint: name, closing: name, held: name, table: "table", still: "table", tilt: c?.tilt}[phase]];
    el.rbCalPic.hidden = !pic || old;
    if (pic && el.rbCalPic.getAttribute("src") !== pic) el.rbCalPic.src = pic;
    el.rbCalSay.textContent = say + (left != null ? ` ${left}` : "");
    el.rbCalSay.classList.toggle("count", left != null);
    el.rbCalSay.classList.toggle("bad", phase === "failed");
    const note = [phase === "failed" || phase === "ask" ? tr(c.text || "") : "", c?.note ? tr(c.note) : "",
                  phase === "joint" && !c.note ? tr("All other joints are stiff: you can also lay the duck down to have both hands free.") : ""].filter(Boolean).join("\n");
    el.rbCalNote.textContent = note;
    el.rbCalNote.hidden = !note;
    el.rbCalNote.classList.toggle("bad", !!c?.note || phase === "failed" || phase === "ask");
    el.rbCalFine.hidden = phase !== "held";
    el.rbCalDeg.textContent = phase === "held" ? `${c.fine_deg > 0 ? "+" : ""}${(c.fine_deg || 0).toLocaleString(document.documentElement.lang || "en", {minimumFractionDigits: 2, maximumFractionDigits: 2})}°` : "";
    el.rbCalOk.textContent = tr({joint: "Make it fast", held: fix ? "Fits" : "Fits, next", table: fix ? "Save" : "Fits, next", tilt: "OK", ask: "Right so, save", failed: "Start again", done: !full ? "Calibrate again" : fix ? "Hold the zero pose" : "Hold the standing pose"}[phase] || "Start the calibration");
    el.rbCalOk.hidden = ["lift", "closing", "still", "writing"].includes(phase) || old || fix && phase === "table" && !again.length;
    el.rbCalOk.disabled = !this.info || !!this.watching;
    el.rbCalAgain.hidden = !["held", "ask", "tilt"].includes(phase);
    el.rbCalAgain.textContent = tr(phase === "held" ? "Set it again" : "Back to the table");
    el.rbCalStop.hidden = !on;
    el.rbCalClose.hidden = on || !full;
    el.rbCalUndo.hidden = on || !c?.undo;
    el.rbCalList.hidden = phase !== "table";   // (which one to set again is asked where it shows: at the table)
    el.rbCalList.innerHTML = !on ? "" : c.order.map(id => {
      const ok = c.confirmed.includes(id), ticked = fix ? again.includes(id) : ok;
      return `<button class="btn small${ticked ? " ok" : ""}${id === c.id ? " now" : ""}" data-calib="${id}" type="button"${ok ? "" : " disabled"}>${ticked ? "✓ " : ""}${escHtml(this.calibName(id))}</button>`;
    }).join("");
    el.rbCalib.classList.toggle("full", full);
    if (full) el.rbCalib.closest(".sec").classList.remove("closed");   // (a section folded away would hide it)
    // spoken once per step, so that the eyes can stay on the duck
    const spoken = c?.note || c?.step;
    if (on && spoken !== this.calibSpoken && !this.watching) this.speak([c.id != null && phase === "joint" ? this.calibName(c.id) + "." : "", c.note ? tr(c.note) : say].join(" "));
    else if (!on && this.calibPhase && this.calibPhase !== phase && ["done", "failed"].includes(phase)) this.speak(say);
    this.calibSpoken = on ? spoken : null;
    // (written by the duck itself: the page's copy of the file and the steps' ticks follow)
    if (phase === "done" && this.calibPhase && this.calibPhase !== "done") this.call("calibration").then(r => { if (r.ok) { this.fileShown(r); this.renderRows(true); } this.system(); });
    this.calibPhase = phase;
  }

  /** Out of the calibration's screen: back at the card, where what comes next is. */
  calibClose() {
    this.calibOpen = this.calibAnew = false;
    this.calibShown(this.last?.guide || this.info?.guide || null);
    document.getElementById("robotPanel").scrollTop = this.host.scrollTop = 0;
  }

  guides(address) {
    try {
      if (address === undefined) return sessionStorage.getItem(ROBOT_GUIDES);
      if (address) sessionStorage.setItem(ROBOT_GUIDES, address); else sessionStorage.removeItem(ROBOT_GUIDES);
    } catch { /* no storage: the button on the card takes the controls */ }
    return null;
  }

  speak(text) {
    const voice = globalThis.speechSynthesis;
    if (!voice || !this.el.rbCalVoice.checked) return;
    voice.cancel();
    const u = new SpeechSynthesisUtterance(text);
    u.lang = document.documentElement.lang === "de" ? "de-DE" : "en-US";
    voice.speak(u);
  }

  /** While the duck is being calibrated the phone's screen stays on: a hand on the duck cannot wake it. (The browser drops the lock when the page is hidden: asked for again with
   *  the next state. Over plain http there is none - then the phone's own time counts.) */
  async stayAwake(on) {
    if (!on) { const lock = this.awake; this.awake = null; lock?.release?.().catch(() => {}); return; }
    if (this.awake || this.awakeAsked || document.visibilityState !== "visible" || !navigator.wakeLock) return;
    this.awakeAsked = true;
    try {
      const lock = await navigator.wakeLock.request("screen");
      this.awake = lock;
      lock.addEventListener("release", () => { if (this.awake === lock) this.awake = null; });
    } catch { /* refused (battery saver): the calibration runs all the same */ }
    this.awakeAsked = false;
  }

  go(section) {
    const sec = this.host.querySelector(`[data-rsec="${section}"]`);
    if (!sec) return;
    if (sec.classList.contains("tool")) this.showTools(true);
    sec.classList.remove("closed");
    sec.style.scrollMarginTop = this.host.querySelector(".rb-top").offsetHeight + "px";   // (the card lies over the panel's top)
    sec.scrollIntoView({block: "start", behavior: "smooth"});
  }

  /** The first start's "Motion allowed": the duck's calibration file says that it may move on its controller
   *  (motion_enabled) - written here, by one press, in place of editing the file by hand. */
  async allowMotion() {
    const file = await this.call("calibration");
    if (!file.ok) return this.toast(file.error || tr("That did not work."), [], 6000);
    if (!/motion_enabled\s*=\s*false/.test(file.text)) return this.system();
    const saved = await this.act("save_calibration", {text: file.text.replace(/motion_enabled\s*=\s*false/, "motion_enabled = true")});
    if (!saved.ok) return;
    this.el.rbFile.value = saved.text;
    this.toast(tr("The duck may move now: Start is on the card above."));
    this.system();
  }

  renderStart() {
    if (!this.el || this.el.rbStart.contains(document.activeElement) && ["rbWeight", "rbToes", "rbHead"].includes(document.activeElement.id)) return;   // (not under a number being typed)
    const on = !!this.info, list = on && this.overview?.checklist || [];
    const known = !!robotStore.get(ROBOT_ADDRESS);   // this device has reached a duck before: it is installed
    const row = (done, what, note, body = "", next = false) =>
      `<div class="rb-step${done ? " done" : ""}${next ? " next" : ""}"><div class="rb-found"><b>${done ? "✓" : "○"}</b><span>${escHtml(what)}</span><span class="dim">${escHtml(note)}</span></div>${body}</div>`;
    const open = (section, label = "Open") => `<button class="btn small" data-go="${section}" type="button">${escHtml(tr(label))}</button>`;
    let html = row(on, tr("Install Kern on the duck"), on ? tr("running") : "", on ? "" :
      `<p class="tr-note">${escHtml(tr("Once, on the duck's board (Radxa), as root. It installs the duck's program, starts it, and prints the link to open on this device."))}</p>` +
      `<pre class="rb-cmd">${escHtml(ROBOT_INSTALL)}</pre><div class="tr-buttons"><button class="btn small" data-copy type="button">${escHtml(tr("Copy"))}</button></div>`, !on && !known);
    html += row(on, tr("Connect to the duck"), on ? this.address || "" : "", on ? "" :
      `<p class="tr-note">${escHtml(tr("Open the link the installer printed at its end, on this device (on the duck: sudo kern-duck shows it again). It is the duck's own Kern Studio and connects by itself."))}</p><div class="tr-buttons">${open("link")}</div>`, !on && known);
    let next = on;   // the first step not done yet is the next one
    for (const c of list) {
      const [section, hint, doors = [[section, "Open"]]] = ROBOT_START[c.key] || [];
      const how = Array.isArray(hint) ? `<ol class="rb-how">${hint.map(h => `<li>${escHtml(tr(h))}</li>`).join("")}</ol>` : `<p class="tr-note">${escHtml(tr(hint || ""))}</p>`;
      if (!section) continue;
      const mine = next && !c.done && c.key !== "pad";   // (the gamepad is optional: it never holds the others up)
      if (mine) next = false;
      let body = "";
      if (c.key === "weight") body = this.weightHtml(mine || !c.done);
      else if (mine && c.key === "motion") body = `${how}<div class="tr-buttons"><button class="btn small go" data-allow type="button">${escHtml(tr("Allow motion"))}</button>${open(section, "Open the file")}</div>`;
      else if (mine) body = `${how}<div class="tr-buttons">${doors.map(([to, label]) => open(to, label)).join("")}</div>`;
      html += row(c.done, tr(c.what).replace(/^\d+ /, ""), tr(c.note), body, mine);
    }
    if (on) html += row(false, tr("Measure one servo (bench)"), tr("optional"),
      `<p class="tr-note">${escHtml(tr("Shows whether Kern's HD-1910 model is your servo: one spare servo with a pendulum arm, driven by kern_robotd --messfahrt (docs/roboter.md)."))}</p>`);
    if (html === this.startHtml) return;   // (nothing changed: the buttons stay the ones under the finger)
    this.el.rbStart.innerHTML = this.startHtml = html;
    for (const b of this.el.rbStart.querySelectorAll("[data-go]")) b.onclick = () => this.go(b.dataset.go);
    const allow = this.el.rbStart.querySelector("[data-allow]");
    if (allow) allow.onclick = () => this.allowMotion();
    const copy = this.el.rbStart.querySelector("[data-copy]");
    if (copy) copy.onclick = async () => this.toast(tr(await copyText(ROBOT_INSTALL) ? "Copied" : "Could not copy: mark the text and copy it by hand."));
    const save = this.el.rbStart.querySelector("#rbWeightSave"), input = this.el.rbStart.querySelector("#rbWeight");
    // (grams, as a kitchen scale says it; a number up to 10 is kilograms)
    const kilos = field => { const n = Number(String(field.value).trim().replace(",", ".") || NaN); return n > 10 ? Math.round(n * 10) / 10000 : n; };
    if (save) save.onclick = () => this.act("weight", {kg: kilos(input)}, () => this.system());
    const toes = this.el.rbStart.querySelector("#rbToes");
    if (toes) {
      this.el.rbStart.querySelector("#rbToesSave").onclick = () => this.act("weight", {toes_kg: kilos(toes)}, () => { this.balanceOpen = false; this.system(); });
      this.el.rbStart.querySelector("#rbToesHold").onclick = () => this.act("hold_pose", {key: "stand"});
    }
    const crown = this.el.rbStart.querySelector("#rbHead");
    if (crown) {
      this.el.rbStart.querySelector("#rbHeadOut").onclick = () => this.act("weight", {head: "out"}, () => this.system());
      this.el.rbStart.querySelector("#rbHeadSave").onclick = () => this.act("weight", {head_toes_kg: kilos(crown)}, () => this.system());
    }
    const again = this.el.rbStart.querySelector("#rbToesAgain");
    if (again) again.onclick = () => { this.balanceOpen = true; this.renderStart(); };
    const train = this.el.rbStart.querySelector("#rbTrain");
    if (train) train.onclick = () => this.trainForIt();
  }

  /** The Lehrer, set to train the duck's network for this duck: its servos, its weight and where that sits. */
  trainForIt() {
    const w = this.overview?.weight || {};
    if (w.kg == null) return;
    this.runCommand?.({cmd: "trainer", open: true});
    this.train?.({servo: "hd1910", mass: w.kg, toes: w.toes_kg ?? null, head: w.head_kg ?? null});
  }

  /** Where its weight sits: how to measure it, then what came of it - does the built-in network carry that, how far
   *  100 g (its battery, about) would have to move, and the training for this duck. */
  balanceHtml(w) {
    if (w.kg == null) return "";
    const b = (id, label, go = false) => `<button class="btn small${go ? " go" : ""}" id="${id}" type="button">${escHtml(tr(label))}</button>`;
    let html = `<div class="grp">${escHtml(tr("Where the weight sits"))}</div>`;
    if (w.toes_kg == null || this.balanceOpen)
      return html + BALANCE_PICTURE + `<ol class="rb-how">${BALANCE_STEPS.map(h => `<li>${escHtml(tr(h))}</li>`).join("")}</ol>` +
        `<div class="tr-buttons">${b("rbToesHold", "Hold the standing pose")}<input class="num" id="rbToes" inputmode="decimal" placeholder="g">${b("rbToesSave", "Save", true)}</div>`;
    const at = w.forward_mm, low = w.network_back_mm, high = w.network_forward_mm, mm = Math.abs(at).toFixed(0);
    // (the head: 45 g more than the model's the built-in network still carries, 85 g no longer - nor do the two it learnt from - simulated, 27.12.2026)
    const crown = w.head_kg != null && w.head_model_kg != null ? Math.round((w.head_kg - w.head_model_kg) * 1000) : null;
    const heavy = crown != null && Math.abs(crown) > ROBOT_HEAD_MOST * 1000, fits = at >= low && at <= high;
    const where = Math.abs(at) < 0.5 ? tr("Its weight sits where the model has it.")
      : `${tr("Its weight sits")} ${mm} mm ${tr(at < 0 ? "further back than in the model." : "further forward than in the model.")}`;
    let what = tr("The built-in network walks with that (simulated). The measurement is good to about 3 mm.");
    if (!fits) {
      const cm = (Math.abs(at < low ? at : at - high + 2) * w.kg).toFixed(1);
      what = `${tr("The built-in network does not walk well with that (simulated).")} ` +
        `${tr("Quickest: move weight inside the duck. 100 g of it, about its battery, by")} ${cm} cm ${tr(at < low ? "to the front," : "to the back,")} ${tr("then measure again.")} ` +
        tr("If that is not possible, train for this duck.");
    }
    html += `<p class="tr-note ${fits ? "" : "warn"}" id="rbBalance">${escHtml(where)} ${escHtml(what)}</p>`;
    if (w.head_model_kg != null) {   // (a duck whose software can weigh its head)
      html += `<div class="grp">${escHtml(tr("What the head weighs"))}</div>`;
      if (crown == null)
        html += w.head_ready
          ? `<ol class="rb-how">${HEAD_STEPS.map(h => `<li>${escHtml(tr(h))}</li>`).join("")}</ol><div class="tr-buttons">${b("rbHeadOut", "Lean the head forward")}<input class="num" id="rbHead" inputmode="decimal" placeholder="g">${b("rbHeadSave", "Save", true)}</div>`
          : `<p class="tr-note">${escHtml(tr("It is weighed right after the toes, on the same spot: press Measure again."))}</p>`;
      else html += `<p class="tr-note ${heavy ? "warn" : ""}" id="rbHeadSays">${escHtml(`${tr("With neck and beak:")} ${Math.round(w.head_kg * 1000)} g, ${tr("the model's:")} ${Math.round(w.head_model_kg * 1000)} g.`)} ` +
        `${escHtml(tr(heavy ? "The built-in network does not carry that (simulated). Quickest: take weight out of the head. Else this duck needs three trainings, one after the other: walking, getting up, then the one network that learns from both." : "The built-in network carries that (simulated)."))}</p>`;
    }
    return html + `<div class="tr-buttons">${b("rbToesAgain", "Measure again")}${heavy ? "" : b("rbTrain", "Train for this duck", !fits)}</div>`;   // (its teachers fall with such a head: docs/eigene-ente.md)
  }

  /** The weight step: the scale's reading, beside what the walking network was trained for. */
  weightHtml(hint) {
    const w = this.overview?.weight || {};
    const kg = x => `${Number(x).toFixed(3).replace(/0$/, "")} kg`;
    let text = "";
    if (w.trained) text += `${tr("The walking network was trained for")} ${String(w.trained).includes("..") ? w.trained.split("..").map(kg).join(" – ") : kg(w.trained)}. `;
    if (w.min != null && w.max != null) text += `${tr("A duck with HD-1910 servos weighs")} ${kg(w.min)} – ${kg(w.max)}. `;
    if (w.kg != null && w.trained && !String(w.trained).includes("..")) {
      const d = w.kg - Number(w.trained);
      text += `${tr("Yours")}: ${d >= 0 ? "+" : "−"}${Math.abs(Math.round(d * 1000))} g (${(Math.abs(d) / Number(w.trained) * 100).toFixed(1)} %). ` +
        tr("The built-in network passes from 750 to 900 g (simulated).");
    }
    return (hint ? `<p class="tr-note">${escHtml(tr(ROBOT_START.weight[1]))}</p>` : "") +
      `<div class="tr-buttons"><input class="num" id="rbWeight" inputmode="decimal" placeholder="g" value="${w.kg != null ? Math.round(w.kg * 10000) / 10 : ""}"><button class="btn small" id="rbWeightSave" type="button">${escHtml(tr("Save"))}</button></div>` +
      (text ? `<p class="tr-note dim">${escHtml(text)}</p>` : "") + this.balanceHtml(w);
  }

  // ---- the servo table: built once, its cells updated in place (a click never meets a new button) ----
  buildRows() {
    const head = `<div class="rb-row rb-head"><span></span><span>Id</span><span>Joint</span><span>Angle</span><span>Raw</span><span>°C</span><span>V</span><span>mA</span><span></span></div>`;
    this.el.rbRows.innerHTML = head + ROBOT_IDS.map((id, i) =>
      `<div class="rb-row off" data-id="${id}"><input type="checkbox" data-pick="${id}" aria-label="Select ${id}">` +
      `<b>${id}</b><span class="rb-name" data-i18n-skip>${ROBOT_NAMES[i].replace(/_/g, " ")}</span>` +
      `<span data-c="angle" data-i18n-skip>-</span><span data-c="raw" data-i18n-skip>-</span><span data-c="temp" data-i18n-skip></span><span data-c="volt" data-i18n-skip></span><span data-c="ma" data-i18n-skip></span>` +
      `<span class="rb-acts"><button class="btn small" data-jog="-20" type="button" title="Goal 20 steps down">-</button>` +
      `<button class="btn small" data-jog="20" type="button" title="Goal 20 steps up">+</button>` +
      `<button class="btn small" data-dir="1" type="button" title="Flip the joint's direction (calibration file)" data-i18n-skip>−</button>` +
      `<button class="btn small go" data-hold="1" type="button">Hold</button></span></div>`).join("");
    this.rowEls = new Map();
    for (const row of this.el.rbRows.querySelectorAll("[data-id]")) {
      const c = {row};
      for (const n of row.querySelectorAll("[data-c]")) c[n.dataset.c] = n;
      c.pick = row.querySelector("[data-pick]");
      c.hold = row.querySelector("[data-hold]");
      c.jogs = row.querySelectorAll("[data-jog]");
      c.dir = row.querySelector("[data-dir]");
      this.rowEls.set(+row.dataset.id, c);
    }
  }

  renderRows(full = false) {
    if (!this.el || !this.rowEls) return;
    const imu = this.imu;
    // (two lines of one width whatever the numbers are - a sign, the same digits: what stands below does not move)
    const fixed = (v, digits, width) => ((v < 0 ? "-" : "+") + Math.abs(v).toFixed(digits)).padStart(width);
    const imuText = imu ? `IMU gravity ${imu.gravity.map(v => fixed(v, 2, 5)).join(" ")}${imu.ready ? "" : " (settling)"}\n    gyro    ${imu.gyro.map(v => fixed(v * ROBOT_DEG, 1, 6)).join(" ")} °/s`
                        : !this.info ? ""
                        // (an answer the daemon does not take - its status, its quaternion, a sample that is old - with the reason)
                        : this.imuRefused ? `${tr("IMU board: its data is not used")} - ${this.imuRefused}` : tr("IMU board: no answer");
    if (this.el.rbImu.textContent !== imuText) this.el.rbImu.textContent = imuText;
    const set = (n, v) => { if (n.textContent !== v) n.textContent = v; };
    for (const [id, c] of this.rowEls) {
      const r = this.rows.get(id);
      const at = !!r?.at, hold = r?.torque === 1;
      c.row.classList.toggle("off", !at);
      c.row.classList.toggle("hold", hold);
      const alarm = at && r.status ? Object.entries(ROBOT_STATUS_BITS).filter(([b]) => r.status & (1 << b)).map(([, n]) => n).join(", ") : "";
      c.row.classList.toggle("alarm", !!alarm);
      c.row.title = alarm ? `${tr("Alarm")}: ${alarm}` : "";
      set(c.angle, at && Number.isFinite(r.rad) ? (r.rad * ROBOT_DEG).toFixed(1) + "°" : "-");
      set(c.raw, at ? String(r.pos) : "-");
      set(c.temp, at ? String(r.temp) : "");
      set(c.volt, at ? r.volt.toFixed(1) : "");
      set(c.ma, at ? String(Math.round(r.current_ma)) : "");
      const want = hold ? "0" : "1";
      if (c.hold.dataset.hold !== want || full) {
        c.hold.dataset.hold = want;
        c.hold.textContent = tr(hold ? "Release" : "Hold");
        c.hold.classList.toggle("go", !hold);
      }
      c.hold.disabled = !(at && this.info);
      for (const j of c.jogs) j.disabled = !(at && hold && this.info);
      c.dir.disabled = !this.info;
      set(c.dir, this.direction(id) > 0 ? "+" : "−");
      if (c.pick.checked !== this.selected.has(id)) c.pick.checked = this.selected.has(id);
    }
  }
}
