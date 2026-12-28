// Kern Studio page: the DOM side of the C++ editor (kern/src/studio).
//
// No editing logic lives here. This file instantiates the engine module,
// draws the panels from the JSON the engine returns (kern_studio_state /
// kern_studio_status), forwards pointer and keyboard input to the viewports,
// and does what only a browser can do: menus and dialogs as DOM, file pickers,
// downloads, the clipboard, pointer lock, decoding images, local storage and
// packaging standalone games.
import {loadKern, BrowserInput} from "../kern.mjs";
import {LogicEditor, LOGIC_STYLE} from "./logic.mjs";
import {Trainer} from "./trainer.mjs";
import {RobotPanel} from "./robot.mjs";
import {mountUi} from "../app.mjs";
import {StudioEngine, POINTER, modifiers, toBase64, escHtml, hudHtml, hudClick, applyAudioPrefs, mountAudioSwitches, HUD_STYLE, GamepadInput, backgroundTicker, TouchOverlay, TOUCH_STYLE, localizePage, setLanguage, I18N_LANG, tr, watchInputDevice, routeTouch, buildGameHtml, startAudio, KernNet, openNetwork} from "./game.mjs";

const $ = s => document.querySelector(s), $$ = s => [...document.querySelectorAll(s)];
const esc = escHtml;
const AUTOSAVE_KEY = "kern-studio.autosave.v1", LAYOUT_KEY = "kern-studio.layout.v1", LAST_KEY = "kern-studio.last.v1";
// User settings (docs/studio.md, "Einstellungen"): only the user's own choices, as the engine reports
// them (settings.cpp). A setting never changed is not stored and follows the defaults of the build.
const SETTINGS_KEY = "kern-studio.settings.v1", SETTINGS_VERSION = 1;
const MAX_TEXTURE_SIDE = 2048;
const MAX_SOUND_BYTES = 24 * 1024 * 1024;

// ---------------------------------------------------------------------------
// Icons (24 x 24 strokes)

const ICONS = {
  save: '<path d="M5 4h11l3 3v13H5z"/><path d="M8 4v5h7V4M8 20v-6h8v6"/>',
  undo: '<path d="M9 14L4 9l5-5"/><path d="M4 9h10a6 6 0 010 12h-3"/>',
  redo: '<path d="M15 14l5-5-5-5"/><path d="M20 9H10a6 6 0 000 12h3"/>',
  plus: '<path d="M12 5v14M5 12h14"/>',
  caret: '<path d="M7 10l5 5 5-5"/>',
  chevron: '<path d="M9 6l6 6-6 6"/>',
  check: '<path d="M5 12.5l4.5 4.5L19 7.5"/>',
  cursor: '<path d="M6 3l12 9-5.5 1L15 19l-2.5 1-2.5-6L6 17z"/>',
  move: '<path d="M12 3v18M3 12h18M12 3l-3 3M12 3l3 3M12 21l-3-3M12 21l3-3M3 12l3-3M3 12l3 3M21 12l-3-3M21 12l-3 3"/>',
  rotate: '<path d="M20 12a8 8 0 11-2.4-5.7"/><path d="M20 4v5h-5"/>',
  scale: '<path d="M4 20V10h10v10z"/><path d="M14 10l6-6M15 4h5v5"/>',
  globe: '<circle cx="12" cy="12" r="8.5"/><path d="M3.5 12h17M12 3.5c2.5 2.6 3.5 5.5 3.5 8.5s-1 5.9-3.5 8.5c-2.5-2.6-3.5-5.5-3.5-8.5s1-5.9 3.5-8.5z"/>',
  local: '<path d="M12 3l8 4.5v9L12 21l-8-4.5v-9z"/><path d="M12 12l8-4.5M12 12v9M12 12L4 7.5"/>',
  grid: '<path d="M4 4h16v16H4zM4 9.3h16M4 14.6h16M9.3 4v16M14.6 4v16"/>',
  angle: '<path d="M4 20h16M4 20L16 5"/><path d="M10 20a6 6 0 00-1.8-4.3"/>',
  scaleSnap: '<path d="M4 4h6v6H4zM14 14h6v6h-6z"/><path d="M10 10l4 4"/>',
  camera: '<path d="M3 8h4l2-3h6l2 3h4v11H3z"/><circle cx="12" cy="13" r="3.5"/>',
  play: '<path d="M7 4.5v15l13-7.5z"/>',
  simulate: '<path d="M12 3v3M12 18v3M3 12h3M18 12h3"/><circle cx="12" cy="12" r="5"/><path d="M12 9.5v2.5l2 1.5"/>',
  pause: '<path d="M8 5v14M16 5v14"/>',
  step: '<path d="M6 5l9 7-9 7zM18 5v14"/>',
  stop: '<path d="M6 6h12v12H6z"/>',
  eject: '<path d="M5 15h14L12 6z"/><path d="M5 19h14"/>',
  panels: '<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M14 4v16M16.5 8h2M16.5 11h2M16.5 14h2"/>',
  layout: '<path d="M4 4h16v16H4zM12 4v16M4 12h16"/>',
  layout1: '<path d="M4 4h16v16H4z"/>',
  layout2: '<path d="M4 4h16v16H4zM12 4v16"/>',
  package: '<path d="M12 3l8 4v10l-8 4-8-4V7z"/><path d="M4 7l8 4 8-4M12 11v10"/>',
  folder: '<path d="M3 6h6l2 2h10v11H3z"/>',
  folderPlus: '<path d="M3 6h6l2 2h10v11H3z"/><path d="M12 11v5M9.5 13.5h5"/>',
  search: '<circle cx="11" cy="11" r="6"/><path d="M20 20l-4.5-4.5"/>',
  eye: '<path d="M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z"/><circle cx="12" cy="12" r="3"/>',
  eyeOff: '<path d="M3 3l18 18M10.5 6c.5-.1 1-.1 1.5-.1 6 0 9.5 6.5 9.5 6.5a17 17 0 01-2.6 3.4M6.6 6.6A16 16 0 002.5 12S6 18.5 12 18.5c1.6 0 3-.4 4.3-1"/><path d="M9.9 9.9a3 3 0 004.2 4.2"/>',
  close: '<path d="M6 6l12 12M18 6L6 18"/>',
  drawer: '<path d="M3 5h18v14H3zM3 14h18"/><path d="M9 17h6"/>',
  blueprint: '<path d="M4 4h16v16H4z"/><path d="M7 8.5h4v3H7zM13 12.5h4v3h-4zM11 10h2.5v4H13"/>',
  code: '<path d="M8.5 7L3.5 12l5 5M15.5 7l5 5-5 5M13.5 5l-3 14"/>',
  library: '<path d="M4 4h16v16H4z"/><path d="M14.5 7.5c-1.8-.5-2.8.3-3.1 2l-1.4 7M9 11h4.5"/>',
  log: '<path d="M4 5h16M4 10h16M4 15h10M4 20h7"/>',
  lock: '<path d="M6 11h12v9H6z"/><path d="M8.5 11V8a3.5 3.5 0 017 0v3"/>',
  unlock: '<path d="M6 11h12v9H6z"/><path d="M8.5 11V8a3.5 3.5 0 016.8-1"/>',
  trash: '<path d="M4 7h16M9 7V4h6v3M6 7l1 13h10l1-13"/>',
  reset: '<path d="M4 12a8 8 0 102.3-5.7"/><path d="M4 4v5h5"/>',
  menu: '<path d="M4 7h16M4 12h16M4 17h16"/>',
  maximize: '<path d="M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5"/>',
  minimize: '<path d="M9 4v5H4M15 4v5h5M9 20v-5H4M15 20v-5h5"/>',
  texture: '<path d="M4 4h16v16H4z"/><path d="M4 16l5-5 4 4 3-3 4 4"/><circle cx="15.5" cy="8.5" r="1.5"/>',
  box: '<path d="M12 3l8 4.5v9L12 21l-8-4.5v-9z"/><path d="M12 12l8-4.5M12 12v9M12 12L4 7.5"/>',
  cube: '<path d="M12 3l8 4.5v9L12 21l-8-4.5v-9z"/><path d="M12 12l8-4.5M12 12v9M12 12L4 7.5"/>',
  sphere: '<circle cx="12" cy="12" r="8.5"/><path d="M3.5 12c0 2.5 3.8 4 8.5 4s8.5-1.5 8.5-4"/>',
  cylinder: '<ellipse cx="12" cy="6" rx="7" ry="2.5"/><path d="M5 6v12c0 1.4 3.1 2.5 7 2.5s7-1.1 7-2.5V6"/>',
  cone: '<path d="M12 3L5 18M12 3l7 15"/><ellipse cx="12" cy="18" rx="7" ry="2.5"/>',
  capsule: '<path d="M8 8a4 4 0 018 0v8a4 4 0 01-8 0z"/>',
  plane: '<path d="M2.5 15l6-6h13l-6 6z"/>',
  torus: '<ellipse cx="12" cy="12" rx="9" ry="5"/><ellipse cx="12" cy="11.5" rx="3.5" ry="1.6"/>',
  ramp: '<path d="M3 18h18V8z"/>',
  empty: '<path d="M12 4v16M4 12h16"/><circle cx="12" cy="12" r="2.5"/>',
  light: '<path d="M9 18h6M10 21h4"/><path d="M12 3a6 6 0 00-3.5 10.9V16h7v-2.1A6 6 0 0012 3z"/>',
  player: '<circle cx="12" cy="7" r="3.5"/><path d="M5 21v-2a7 7 0 0114 0v2"/>',
  person: '<circle cx="12" cy="6" r="3"/><path d="M8 21l1-8-2-3h10l-2 3 1 8"/>',
  trigger: '<path d="M4 4h16v16H4z" stroke-dasharray="3 2.5"/><path d="M9 12l2 2 4-4"/>',
  pickup: '<circle cx="12" cy="12" r="5"/><path d="M12 2.5v3M12 18.5v3M2.5 12h3M18.5 12h3M5.3 5.3l2.1 2.1M16.6 16.6l2.1 2.1M5.3 18.7l2.1-2.1M16.6 7.4l2.1-2.1"/>',
  joint: '<circle cx="6" cy="18" r="2.5"/><circle cx="18" cy="6" r="2.5"/><path d="M8 16l8-8"/>',
  physics: '<path d="M12 3l8 4.5v9L12 21l-8-4.5v-9z"/><path d="M8 13l3 3 5-6"/>',
  city: '<path d="M3 21V9h5v12M8 21V4h7v17M15 21v-9h6v9M2 21h20"/><path d="M10.5 7h2M10.5 10h2M10.5 13h2"/>',
  car: '<path d="M3 15l2-5h14l2 5v3H3z"/><path d="M7 10l1.5-3h7L17 10"/><circle cx="7.5" cy="18" r="1.5"/><circle cx="16.5" cy="18" r="1.5"/>',
  ball: '<circle cx="12" cy="12" r="8.5"/><path d="M5 7c4 1 8 6 9 13.5M9.5 3.8c1.5 4 6.5 7 11 7"/>',
  drone: '<circle cx="5.5" cy="5.5" r="2.5"/><circle cx="18.5" cy="5.5" r="2.5"/><circle cx="5.5" cy="18.5" r="2.5"/><circle cx="18.5" cy="18.5" r="2.5"/><path d="M7.5 7.5l3 3M16.5 7.5l-3 3M7.5 16.5l3-3M16.5 16.5l-3-3"/><path d="M10 10h4v4h-4z"/>',
  orb: '<circle cx="12" cy="12" r="5.5"/><circle cx="12" cy="12" r="9" stroke-dasharray="2 3"/>',
  star: '<path d="M12 3l2.7 5.6 6.1.9-4.4 4.3 1 6.1L12 17l-5.4 2.9 1-6.1-4.4-4.3 6.1-.9z"/>',
  goal: '<path d="M5 21V4M5 4h11l-2 3.5 2 3.5H5"/>',
  hazard: '<path d="M12 3l9.5 17h-19z"/><path d="M12 10v4.5M12 17.5v.5"/>',
  flag: '<path d="M5 21V4M5 4c3-1.5 5 1.5 8 0s4-1 6 0v8c-2-1-3-1.5-6 0s-5-1.5-8 0"/>',
  message: '<path d="M4 5h16v11H9l-5 4z"/>',
  platform: '<path d="M3 15h18v3H3z"/><path d="M12 4v8M9 9l3 3 3-3"/>',
  spinner: '<path d="M3 12h18"/><circle cx="12" cy="12" r="2"/><path d="M17 6.5a8 8 0 012 3M7 17.5a8 8 0 01-2-3"/>',
  stack: '<path d="M7 14h5v6H7zM12 14h5v6h-5zM9.5 8h5v6h-5z"/>',
  pendulum: '<path d="M5 3h14M12 3l4 12"/><circle cx="16.5" cy="17" r="3"/>',
  door: '<path d="M5 3h3v18H5z"/><path d="M8 4l10 2v13l-10 2"/><circle cx="15" cy="12.5" r=".7"/>',
  chain: '<rect x="4" y="9" width="8" height="6" rx="3"/><rect x="12" y="9" width="8" height="6" rx="3"/>',
  seesaw: '<path d="M3 9l18 4M12 11l-3 8h6z"/>',
  soldier: '<circle cx="9" cy="5.5" r="2.5"/><path d="M9 8v6l-2 6M9 14l2 6M6 10.5h9l4-1.5"/>',
  target: '<circle cx="12" cy="12" r="8.5"/><circle cx="12" cy="12" r="5"/><circle cx="12" cy="12" r="1.5"/>',
  health: '<path d="M4 6h16v13H4z"/><path d="M12 9v7M8.5 12.5h7"/>',
  ammo: '<path d="M6 20V9l2-4 2 4v11zM14 20V9l2-4 2 4v11z"/>',
  duck: '<path d="M7 10a4 4 0 1 1 7 2.6c2.5.4 5 1.4 6 3.4-1 3-4.5 4-8 4s-6.5-1.5-6.5-4.5c0-1.6.9-2.8 2.2-3.6"/><path d="M11 9h4.5"/><circle cx="9.5" cy="8" r=".6"/><path d="M9 20v1.5M13 20v1.5"/>',
  jumppad: '<ellipse cx="12" cy="18" rx="8" ry="2.5"/><path d="M12 15V4M8 8l4-4 4 4"/>',
  teleport: '<ellipse cx="7" cy="18" rx="4" ry="1.5"/><ellipse cx="17" cy="18" rx="4" ry="1.5"/><path d="M7 15c0-6 10-6 10 0M15 13l2 2 2-2"/>',
  barrel: '<ellipse cx="12" cy="5.5" rx="6" ry="2"/><path d="M6 5.5v13c0 1.1 2.7 2 6 2s6-.9 6-2v-13M6 10h12M6 15h12"/>',
  logic: '<rect x="3" y="4" width="7" height="6" rx="1.5"/><rect x="14" y="14" width="7" height="6" rx="1.5"/><path d="M10 7h3a2 2 0 012 2v5"/>',
  speaker: '<path d="M4 9h4l5-4v14l-5-4H4z"/><path d="M16.5 8.5a5 5 0 010 7M19 6a8.5 8.5 0 010 12"/>',
  speakerOff: '<path d="M4 9h4l5-4v14l-5-4H4z"/><path d="M16.5 9.5l5 5M21.5 9.5l-5 5"/>',
  note: '<path d="M9 18V5l11-2v13"/><circle cx="6.5" cy="18" r="2.5"/><circle cx="17.5" cy="16" r="2.5"/>',
  wave: '<path d="M3 12h2l2-6 3 12 3-9 2 6 2-3h4"/>',
};
const icon = name => `<svg class="i" viewBox="0 0 24 24" aria-hidden="true">${ICONS[name] || ICONS.box}</svg>`;
const fillIcons = (root = document) => {
  for (const el of root.querySelectorAll("[data-icon]")) if (!el.firstElementChild) el.innerHTML = icon(el.dataset.icon);
};

// ---------------------------------------------------------------------------

/** Module sources for packaged games: embedded by the single-file build, fetched otherwise. */
async function moduleSources() {
  if (window.KERN_SOURCES) return window.KERN_SOURCES;
  const get = async rel => (await fetch(new URL(rel, import.meta.url))).text();
  return (window.KERN_SOURCES = {kern: await get("../kern.mjs"), audio: await get("../audio.mjs"), game: await get("./game.mjs")});
}

export async function startStudio({url = null, base64 = null, bytes = null, compiler = null} = {}) {
  if (base64 == null && bytes == null && url) {
    const response = await fetch(url);
    if (!response.ok) throw Error(`${url} - ${response.status} (build it with tools/build_studio.sh)`);
    bytes = new Uint8Array(await response.arrayBuffer());
  }
  localizePage();  // German interface on German systems (visual only)
  const kern = await loadKern({bytes, base64});
  const engine = new StudioEngine(kern);
  const page = new StudioPage(kern, engine, () => base64 ?? toBase64(bytes));
  page.compiler = compiler;   // (the folder of the compiler of the project's classes: compile_worker.mjs, tools/build_compiler.sh)
  page.start();
  // (the Blueprints of the built-in levels - File > New - as their C++ classes, built with the editor
  // (kern/tools/template_levels.cpp, tools/build_studio.sh): in before the editor may ask for a class, so a template
  // plays at once and the page compiles only what one changed)
  if (compiler) await page.loadTemplateClasses(new URL("../templates.classes.wasm", compiler));
  if (compiler) engine.command({cmd: "classesCompiler", on: true});   // (the editor is there once the page started it)
  applyAudioPrefs(engine);  // music / effects switches remembered on this device
  window.KernStudio = page.api();
  engine.loadPolicies().catch(() => {});
  return page;
}

class StudioPage {
  constructor(kern, engine, wasmBase64) {
    this.kern = kern;
    this.engine = engine;
    this.wasmBase64 = wasmBase64;
    this.canvas = $("#gl");
    this.state = null;
    this.revision = -1;
    this.status = null;
    this.views = [];          // DOM records of the 4 viewports
    this.panelKeys = {};      // last rendered JSON per panel (skip unchanged DOM)
    this.pendingDetails = false;
    this.menu = null;         // open popup stack
    this.menubarOpen = null;
    this.dialog = null;
    this.fileHandle = null;
    this.catalog = null;
    this.locked = false;      // pointer lock for play mode
    this.textureThumbs = new Map();
    this.lastTexturePoll = 0;
    this.lastSavePoll = 0;
    this.scrub = null;
    this.consoleHistory = [];
    this.consoleIndex = -1;
    this.dpr = 1;
  }

  // ---- startup ---------------------------------------------------------------
  start() {
    const gl = this.canvas.getContext("webgl2", {antialias: true, alpha: false, preserveDrawingBuffer: false, powerPreference: "high-performance"});
    if (!gl) throw Error("WebGL2 is not available in this browser");
    this.gl = gl;
    this.kern.attachContext(this.canvas, gl);
    this.restoreLayout();
    this.resizeCanvas();
    if (!this.engine.init(this.canvas.width, this.canvas.height, false)) throw Error(this.kern.lastError());
    this.loadSettings();
    this.audio = startAudio(this.engine);
    this.net = new KernNet(this.engine);
    this.net.onstatus = text => this.toast(text);
    this.canvas.addEventListener("webglcontextlost", e => { e.preventDefault(); this.engine.contextLost(); this.kern.resetTables(); });
    this.canvas.addEventListener("webglcontextrestored", () => {
      this.kern.attachContext(this.canvas, gl);
      if (!this.engine.contextRestored()) this.toast("The WebGL context could not be restored: " + this.kern.lastError());
    });
    const style = document.createElement("style");
    style.textContent = HUD_STYLE + "\n" + TOUCH_STYLE;
    document.head.append(style);
    this.device = watchInputDevice(this.engine);
    // Language: Deutsch / English (the other one is offered; the page reloads, the level is autosaved).
    {
      const b = $("#langBtn"), de = I18N_LANG === "de";
      // Both languages, the active one highlighted: "DE | EN".
      b.innerHTML = `<span class="${de ? "on" : ""}">DE</span><span class="${de ? "" : "on"}">EN</span>`;
      b.title = de ? "Sprache: Deutsch (tippen für English)" : "Language: English (tap for Deutsch)";
      b.setAttribute("aria-label", b.title);
      b.addEventListener("click", () => setLanguage(de ? "en" : "de"));
    }
    $("#touchExit").addEventListener("click", () => { this.engine.command({cmd: "stop"}); this.flushUi(); });
    $("#touchPause").addEventListener("click", () => { this.engine.command({cmd: "pause"}); this.flushUi(); });
    // Playing on a touch device: FULL puts the page in the browser's fullscreen and takes it out again (no F11 there)
    const fullText = () => { const t = document.fullscreenElement ? "⛶ WINDOW" : "⛶ FULL"; if ($("#touchFull").textContent !== t) $("#touchFull").textContent = t; };
    $("#app").classList.toggle("can-fullscreen", !!document.documentElement.requestFullscreen && document.fullscreenEnabled !== false);
    $("#touchFull").addEventListener("click", () => {
      if (document.fullscreenElement) document.exitFullscreen?.().catch(() => {});
      else document.documentElement.requestFullscreen?.({navigationUI: "hide"}).catch(() => {});
    });
    document.addEventListener("fullscreenchange", fullText);
    addEventListener("pagehide", () => this.saveSettings());
    document.addEventListener("visibilitychange", () => { if (document.hidden) this.saveSettings(); });
    fillIcons();
    this.buildViewports();
    // The logic editor covers the viewports while it is open (like a Blueprint editor tab).
    {
      const style = document.createElement("style");
      style.textContent = LOGIC_STYLE;
      document.head.append(style);
      const el = document.createElement("section");
      el.id = "logicEditor";
      el.hidden = true;
      $("#viewArea").append(el);
      this.logic = new LogicEditor(el, {
        engine: this.engine,
        state: () => this.state,
        flushUi: () => this.flushUi(),
        openMenu: (entries, x, y) => this.openMenu(entries, x, y),
        toast: (text, actions, ms) => this.toast(text, actions, ms),
        uiAction: a => this.uiAction(a),
      });
    }
    // The Lehrer's workspace: its panel takes the side while the duck stands on its stage in the viewport.
    this.trainer = new Trainer({engine: this.engine, icon, toast: (text, actions, ms) => this.toast(text, actions, ms), kernSource: () => window.KERN_SOURCES?.kern || null,
      toDuck: net => this.robot.sendNetwork(net.iteration ? `${net.name} · ${net.iteration}` : net.name, net.onnx, net.task)});
    $("#trainerClose").onclick = () => this.runCommand({cmd: "trainer", open: false});
    // The real duck (docs/roboter.md): its daemon's panel, beside the Lehrer's
    this.robot = new RobotPanel({engine: this.engine, train: robot => this.trainer.useRobot(robot), icon, toast: (text, actions, ms) => this.toast(text, actions, ms),
      runCommand: c => this.runCommand(c), getState: () => this.state, unfold: () => this.setPanels?.(true)});
    this.initToolbar();
    this.initPanels();
    this.initInput();
    this.initSplitters();
    this.catalog = this.engine.command({cmd: "catalog"}).groups;
    this.renderCatalog();
    this.materials = this.engine.command({cmd: "materials"}).groups;
    this.renderMaterials();
    this.reopenLast();
    // The duck's own Studio (window.kernDuck: the page a duck serves) opens on the duck: its simulation in the
    // viewport - the Micro Duck's level -, unless this device has a level of its own from last time.
    if (window.kernDuck && !this.reopened) this.engine.command({cmd: "new", template: "microDuck"});
    this.offerRestore();
    this.trainer.offerLegacy().catch(() => {});  // what the Lehrer's old page taught on this device
    requestAnimationFrame(t => this.frame(t));
    // Hosting or playing online in a background tab: keep the simulation and the network going.
    backgroundTicker(time => {
      if (!this.net.active) return;
      this.engine.frame(time);
      this.audio?.pump();
      this.net.flush();
      this.flushUi();
    });
    setTimeout(() => $("#app").classList.remove("booting"), 60);
  }

  api() {
    const self = this;
    return {
      engine: self.engine,
      command: c => { const r = self.engine.command(c); self.flushUi(); return r; },
      get state() { return self.engine.state(); },
      get status() { return self.engine.status(); },
      get logic() { return self.logic; },  // the Blueprint editor (tests)
      get trainer() { return self.trainer; },
      get robot() { return self.robot; },  // the Roboter panel (tests)  // the Lehrer's workspace (tests)
      get training() { return self.trainer.running || self.robot.busy; },  // a training run is under way, or a duck needs the page (it does not reload into a new build)
      get dialog() { return self.dialog?.name ?? null; },
      get logicOpenCached() { return !!self.state?.logic?.open; },
      key: (code, opts = {}) => self.engine.key(opts.key ?? code, code, opts.down !== false, (opts.shift ? 1 : 0) | (opts.ctrl ? 2 : 0) | (opts.alt ? 4 : 0), false),
      pointer: (viewport, type, x, y, opts = {}) => self.engine.pointer(viewport, POINTER[type], x, y, opts),
      viewportRect: i => self.views[i].el.getBoundingClientRect().toJSON(),
      get audio() { return self.audio ? {mode: self.audio.mode, rate: self.audio.rate, state: self.audio.context?.state, written: self.audio.written, consumed: self.audio.consumed, underruns: self.audio.underruns} : null; },
      importSoundFile: file => self.importSound(file),
      packageHtml: async title => { const p = self.engine.command({cmd: "packageText"}); return self.gameHtml(p.text, title, p.networks); },
      frames: () => self.frameCount,
      // the page's view of the pointer lock (tests: what it believes when the lock comes and goes)
      get pointerLock() { const el = document.pointerLockElement; return {element: el ? (el === self.canvas ? "canvas" : el.tagName + (el.id ? "#" + el.id : "")) : null, changes: self.lockChanges || 0, locked: !!self.locked, releasing: !!self.releasingLock, relockAfterFullscreen: !!self.relockAfterFullscreen, relocked: !!self.relocked, immersive: !!self.immersiveView, fullscreen: !!document.fullscreenElement, focused: document.hasFocus()}; },
      /** Blueprint classes compiled after this module (tools/blueprint_module.sh) loaded into it: the names it could not
       *  resolve (empty: loaded - its classes run every Blueprint added after this with their keys). */
      loadClasses: async url => self.kern.loadClasses(await (await fetch(url)).arrayBuffer()),
      openProjectAt: where => self.openProjectAt(where),
      get net() { const n = self.net; return {kind: n.kind, self: n.self, host: n.host, sent: n.sent, received: n.received}; },
    };
  }

  // Restore from the last session (docs/studio.md, "Wiederherstellen"). The stored copy exists only
  // while a document has unsaved changes: the engine writes it for dirty documents and asks for it to
  // be deleted once they are saved or undone back to the saved state. A normal reload of a clean
  // editor finds nothing; a crash, a closed tab or an update reload with unsaved work finds it.
  offerRestore() {
    let saved = null;
    try { saved = JSON.parse(localStorage.getItem(AUTOSAVE_KEY) || "null"); } catch { /* storage unavailable */ }
    if (!saved?.text) {
      if (this.reopened) this.toast(`Reopened "${this.reopened}", where you worked last time`, [
        {label: "Start fresh", run: () => { this.engine.command({cmd: "new", template: "orbRun"}); this.fileHandle = null; }},
      ], 6000);
      return;
    }
    this.toast(`Restore "${saved.name}" from your last session?`, [
      {label: "Restore", primary: true, run: () => { this.engine.command({cmd: "restore", text: saved.text, name: saved.name}); this.fileHandle = null; }},
      {label: "Dismiss", run: () => this.dropAutosave()},
    ], 15000);
  }

  // The Studio starts where you worked last time: the level of the last session opens again (as it
  // was saved or opened; unsaved changes on top are offered by offerRestore). The copy is kept for a
  // clean document whenever it changed - a new level, an opened file, a save.
  reopenLast() {
    let last = null;
    try { last = JSON.parse(localStorage.getItem(LAST_KEY) || "null"); } catch { /* storage unavailable */ }
    if (!last?.text) return;
    const r = this.engine.command({cmd: "open", text: last.text, name: last.name || "level"});
    if (!r?.ok) { try { localStorage.removeItem(LAST_KEY); } catch { /* storage unavailable */ } return; }
    this.lastStored = last.text;
    this.reopened = last.name || "level";
    // (the level was a project's - one of this page, opened from its address: the project opens again, read anew from
    // there, once the viewport has its size (frame). Without it the level stood alone: no Blueprint in the Content Drawer)
    if (typeof last.project === "string" && last.project) this.reopenProject = this.lastStoredProject = last.project;
  }

  rememberLast(time) {
    const st = this.state;
    if (!st?.level || st.level.dirty || st.play?.state !== "editing") return;
    if (this.revision === this.lastRememberedRevision || time - (this.lastRemembered || 0) < 3000) return;
    this.lastRemembered = time;
    this.lastRememberedRevision = this.revision;
    const r = this.engine.command({cmd: "save"});
    // (the project the level belongs to, where it was opened from an address of this page - openProjectAt: its address,
    // not its text - it is read anew from there, as a link to it does)
    const project = this.projectFrom && st.project?.name === this.projectFrom.name ? this.projectFrom.where : "";
    if (!r?.ok || (r.text === this.lastStored && project === (this.lastStoredProject || ""))) return;
    this.lastStored = r.text;
    this.lastStoredProject = project;
    try { localStorage.setItem(LAST_KEY, JSON.stringify({name: st.level.name || "level", text: r.text, time: Date.now(), ...(project ? {project} : {})})); } catch { /* full or unavailable */ }
  }

  dropAutosave() {
    try { localStorage.removeItem(AUTOSAVE_KEY); } catch { /* storage unavailable */ }
  }

  // ---- frame loop -------------------------------------------------------------
  frame(time) {
    try {
      this.frameCount = (this.frameCount || 0) + 1;
      this.resizeCanvas();
      this.placeViewports();
      // ?train=1 opens the Lehrer's workspace (its old addresses /lehrer/ and /train/ lead here),
      // once the viewport has its size: the stage frames its duck in it.
      if (this.frameCount === 1 && new URLSearchParams(location.search).has("train")) this.runCommand({cmd: "trainer", open: true});
      // ?project=spawncity opens a project of the page with its levels (openProjectAt) - one link, no files to choose
      if (this.frameCount === 1 && new URLSearchParams(location.search).get("project")) this.openProjectAt(new URLSearchParams(location.search).get("project"));
      // (no link to a project: the one of the last session, with the level that was reopened - reopenLast)
      else if (this.frameCount === 1 && this.reopenProject) this.openProjectAt(this.reopenProject);
      (this.gamepad ||= new GamepadInput(this.engine)).poll();
      this.engine.frame(time);
      this.audio?.pump();
      if (this.net.active) this.net.flush();
      this.flushUi();
      const rev = this.engine.revision();
      if (rev !== this.revision) {
        this.revision = rev;
        this.state = this.engine.state();
        this.render(this.state);
      }
      this.status = this.engine.status();
      // Left the game (Stop, the host went away): close the transport. Only once the engine had a
      // game on it - while a join waits for the host's hello there is no game yet.
      if (this.status.net) this.netSeen = true;
      else if (this.netSeen) { this.netSeen = false; if (this.net.active) this.net.close(); }
      this.renderStatus(this.status);
      // (the Blueprint editor is open: the compiler is fetched now, before the first change needs it)
      if (this.compiler && this.state?.logic?.open && !this.compileWorker) this.compilerWorker().postMessage({warm: true});
      this.compileClasses(this.status.classes);
      if (time - this.lastTexturePoll > 200) { this.lastTexturePoll = time; this.engine.pollTextures(MAX_TEXTURE_SIDE); this.engine.pollSounds(this.audio); this.engine.loadPolicies().catch(() => {}); }
      if (time - this.lastSavePoll > 500) { this.lastSavePoll = time; this.autosave(time); this.saveSettings(); this.rememberLast(time); }
    } catch (error) {
      console.error(error);
      $("#engineNotice").style.display = "block";
      $("#engineNotice").textContent = "Studio error: " + error.message;
    }
    requestAnimationFrame(t => this.frame(t));
  }

  resizeCanvas() {
    const dpr = Math.min(devicePixelRatio || 1, 2);
    const w = Math.max(1, Math.round(this.canvas.clientWidth * dpr)), h = Math.max(1, Math.round(this.canvas.clientHeight * dpr));
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w;
      this.canvas.height = h;
      this.engine.resize(w, h);
      this.rectKeys = [];
    }
    this.dpr = dpr;
  }

  placeViewports() {
    const c = this.canvas.getBoundingClientRect(), dpr = this.dpr;
    this.rectKeys ??= [];
    for (const v of this.views) {
      const r = v.el.getBoundingClientRect();
      const visible = !v.el.classList.contains("hidden") && r.width > 1 && r.height > 1;
      let x = Math.round((r.left - c.left) * dpr), w = Math.round(r.width * dpr), h = Math.round(r.height * dpr);
      let y = Math.round((c.bottom - r.bottom) * dpr);
      // Snap a full-size viewport exactly to the drawing buffer (no scissor: bloom runs).
      if (Math.abs(x) <= 1 && Math.abs(y) <= 1 && Math.abs(w - this.canvas.width) <= 2 && Math.abs(h - this.canvas.height) <= 2) { x = 0; y = 0; w = this.canvas.width; h = this.canvas.height; }
      const key = `${x},${y},${w},${h},${visible},${r.width},${r.height}`;
      if (this.rectKeys[v.index] === key) continue;
      this.rectKeys[v.index] = key;
      this.engine.setViewport(v.index, x, y, w, h, r.width, r.height, dpr, visible);
    }
  }

  autosave(time) {
    const text = this.engine.takeAutosave(time);
    if (this.engine.takeAutosaveDiscard()) this.dropAutosave();
    if (!text) return;
    try { localStorage.setItem(AUTOSAVE_KEY, JSON.stringify({name: this.state?.level?.name || "Untitled", text, time: Date.now()})); } catch { /* full or unavailable */ }
  }

  // ---- user settings -------------------------------------------------------------
  loadSettings() {
    let stored = null;
    try { stored = JSON.parse(localStorage.getItem(SETTINGS_KEY) || "null"); } catch { /* storage unavailable or broken */ }
    if (stored?.version === SETTINGS_VERSION && stored.values && typeof stored.values === "object")
      this.engine.command({cmd: "applySettings", values: stored.values});
  }

  /** Stores the user's choices when the engine reports a change (nothing at all while none was made). */
  saveSettings() {
    const values = this.engine.command({cmd: "takeSettings"})?.values;
    if (!values) return;
    try {
      if (Object.keys(values).length) localStorage.setItem(SETTINGS_KEY, JSON.stringify({version: SETTINGS_VERSION, values}));
      else localStorage.removeItem(SETTINGS_KEY);
    } catch { /* full or unavailable */ }
  }

  /** Edit > Reset Settings to Defaults: the engine reset its settings; the page resets its own (panels, drawer). */
  // F11, as Unreal's immersive mode: the active viewport alone fills the screen - no menus, panels or toolbars,
  // the page in fullscreen - in editing as while a game plays in it; F11 again (or the browser leaving
  // fullscreen) brings the editor back with the layout it had.
  toggleImmersive(on = !this.immersiveView) {
    if (on === !!this.immersiveView) return;
    this.immersiveView = on;
    // A browser may let go of a locked pointer when the page enters or leaves fullscreen (headless Chrome in the CI
    // keeps it); the game keeps the mouse (Unreal: F11 does not free it) - such a loss is no Escape, and the lock is
    // taken again once fullscreen changed.
    const changes = on ? !document.fullscreenElement && !!document.documentElement.requestFullscreen : !!document.fullscreenElement;
    if (changes && document.pointerLockElement === this.canvas) { this.relockAfterFullscreen = true; this.releasingLock = true; }
    const refused = () => { if (this.relockAfterFullscreen) { this.relockAfterFullscreen = false; this.releasingLock = false; } };
    $("#app").classList.toggle("immersive-view", on);
    if (on) {
      this.layoutBeforeImmersive = this.state?.prefs?.layout;
      if (this.layoutBeforeImmersive && this.layoutBeforeImmersive !== "single") this.engine.command({cmd: "layout", layout: "single"});
      if (changes) this.enteringFullscreen = document.documentElement.requestFullscreen().catch(refused).finally(() => { this.enteringFullscreen = null; });
    } else {
      if (this.layoutBeforeImmersive && this.layoutBeforeImmersive !== "single") this.engine.command({cmd: "layout", layout: this.layoutBeforeImmersive});
      this.layoutBeforeImmersive = null;
      if (changes) document.exitFullscreen?.().catch(refused);
      // (F11 again before the browser was in fullscreen: out of it once it is)
      else this.enteringFullscreen?.then(() => { if (!this.immersiveView && document.fullscreenElement) document.exitFullscreen?.().catch(() => {}); });
    }
    this.flushUi();
  }

  resetPageSettings() {
    try { localStorage.removeItem(LAYOUT_KEY); } catch { /* unavailable */ }
    const root = document.documentElement.style;
    root.removeProperty("--side");
    root.removeProperty("--outliner");
    root.removeProperty("--drawer");
    this.drawerTab("place");
    $("#drawer").hidden = true;
    $("#drawerBtn").classList.remove("on");
    $("#logBtn").classList.remove("on");
    this.saveSettings();
    this.rectKeys = [];
    this.toast("Settings reset to defaults");
  }

  // ---- UI actions from the engine ----------------------------------------------
  flushUi() {
    for (const a of this.engine.takeUi()) this.uiAction(a);
  }

  uiAction(a) {
    switch (a.action) {
      case "capturePointer":
        this.releaseWhenLocked = false;
        this.input.lock();
        break;
      case "releasePointer":
        if (document.pointerLockElement) { this.releasingLock = true; document.exitPointerLock(); }
        // (asked for and not yet given - Play stopped at once: given back when it comes, not kept while editing)
        else if (this.input.lockAsked) this.releaseWhenLocked = true;
        break;
      case "clipboard":
        navigator.clipboard?.writeText(a.text).catch(() => {});
        break;
      case "readClipboard":
        navigator.clipboard?.readText().then(text => { if (text) this.engine.command({cmd: "pasteText", text}); }).catch(() => {});
        break;
      case "popup": {
        const v = this.views[a.viewport], r = v.el.getBoundingClientRect();
        this.openMenu(a.entries, r.left + a.x, r.top + a.y);
        break;
      }
      case "dialog": this.openDialog(a.name, a.dialog); break;
      case "settingsReset": this.resetPageSettings(); break;
      case "logicBreak": this.logic.onBreak(a.node); break;
      case "save": this.save(false); break;
      case "saveAs": this.save(true); break;
      case "open": this.openFile(); break;
      case "newProject": this.projectCommand({cmd: "projectNew"}); break;
      case "openProject": $("#fileProject").click(); break;
      case "openExample": this.openProjectAt(a.project); break;
      case "saveProject": this.saveProject(); break;
      case "importTexture": $("#fileTexture").click(); break;
      case "packageGame":
        if (a.text) this.packageGame(a.text, a.title, a.networks);
        else this.engine.command({cmd: "dialog", name: "export"});
        break;
      case "toggleDrawer": this.toggleDrawer(); break;
      case "toggleLog": this.toggleDrawer("log"); break;
      case "fullscreen": this.toggleImmersive(); break;
      case "rename": this.startRename(a.id || this.state?.selection?.at(-1)); break;
      case "netOpen":
        openNetwork(this.engine, this.net, a).then(r => {
          if (r?.ok) this.toast(a.host ? `Hosting room "${a.room}" - players join with Play > Join Online Game` : `Joined room "${a.room}"`);
          this.flushUi();
        }, error => { this.net.close(); this.toast("Online play: " + error.message); });
        break;
      default: break;
    }
  }

  // ---- viewports ------------------------------------------------------------------
  buildViewports() {
    const host = $("#viewports");
    host.innerHTML = "";
    for (let i = 0; i < 4; i++) {
      const el = document.createElement("div");
      el.className = "vp";
      el.dataset.index = i;
      el.innerHTML = `<div class="vp-bar">
          <button class="vb icon" data-vp="options" title="Viewport options" data-icon="menu"></button>
          <button class="vb" data-vp="type"></button>
          <button class="vb" data-vp="mode"></button>
          <button class="vb" data-vp="show">Show</button>
          <span class="spacer"></span>
          <button class="vb icon" data-vp="maximize" title="Maximize / restore (quad layout)" data-icon="maximize"></button>
        </div>
        <svg class="vp-axes" viewBox="-22 -22 44 44"></svg>
        <div class="vp-info"></div><div class="vp-gizmo" hidden></div><div class="vp-hint" hidden></div>
        <div class="vp-marquee" hidden></div><div class="k-hud" hidden></div>`;
      fillIcons(el);
      host.append(el);
      const rec = {index: i, el, bar: el.querySelector(".vp-bar"), info: el.querySelector(".vp-info"), axes: el.querySelector(".vp-axes"),
                   gizmo: el.querySelector(".vp-gizmo"), hint: el.querySelector(".vp-hint"), marquee: el.querySelector(".vp-marquee"), hud: el.querySelector(".k-hud"),
                   type: el.querySelector('[data-vp="type"]'), mode: el.querySelector('[data-vp="mode"]'), hudKey: "", infoKey: ""};
      this.views.push(rec);
      this.initViewportInput(rec);
      rec.bar.addEventListener("pointerdown", e => e.stopPropagation());
      rec.bar.addEventListener("click", e => {
        const b = e.target.closest("[data-vp]");
        if (!b) return;
        const r = b.getBoundingClientRect();
        const kind = b.dataset.vp;
        if (kind === "maximize") { this.engine.command({cmd: "maximize", viewport: i}); return; }
        this.engine.command({cmd: "activeViewport", viewport: i});
        this.openMenu(this.viewportMenu(i, kind), r.left, r.bottom + 2);
      });
      rec.hud.addEventListener("click", e => hudClick(this.engine, e));
    }
  }

  viewportMenu(i, kind) {
    const v = this.state.viewports[i];
    const c = (cmd, extra = {}) => ({cmd, viewport: i, ...extra});
    const types = [["perspective", "Perspective", "Alt+G"], ["top", "Top", "Alt+J"], ["bottom", "Bottom", ""], ["left", "Left", ""], ["right", "Right", "Alt+K"], ["front", "Front", "Alt+H"], ["back", "Back", ""]]
      .map(([id, label, k]) => ({label, shortcut: k, checked: v.type === id, cmd: c("viewType", {type: id})}));
    const modes = [["lit", "Lit", "Alt+4"], ["unlit", "Unlit", "Alt+3"], ["wireframe", "Wireframe", "Alt+2"], ["collision", "Player Collision", "Alt+5"]]
      .map(([id, label, k]) => ({label, shortcut: k, checked: v.mode === id, cmd: c("viewMode", {mode: id})}));
    const flags = [["grid", "Grid"], ["icons", "Icons (lights, empties)"], ["selection", "Selection outline"], ["colliders", "Collision shapes"], ["joints", "Constraints"],
                   ["contacts", "Contact points"], ["bounds", "Bounds"], ["fog", "Fog"], ["sky", "Sky"], ["stats", "Stats"]]
      .map(([id, label]) => ({label, checked: v.flags[id], keepOpen: true, cmd: c("showFlag", {flag: id, value: !v.flags[id]})}));
    if (kind === "type") return [{header: "Perspective"}, types[0], {separator: true}, {header: "Orthographic"}, ...types.slice(1)];
    if (kind === "mode") return [{header: "View mode"}, ...modes];
    if (kind === "show") return [{header: "Show"}, ...flags];
    const fovs = [50, 70, 90, 110].map(f => ({label: `${f}°`, checked: Math.round(v.fov) === f, cmd: c("fov", {value: f})}));
    return [
      {label: "Game View", shortcut: "G", checked: v.gameView, cmd: c("gameView")},
      {label: "Field of View", submenu: fovs},
      {separator: true},
      {label: "Focus Selection", shortcut: "F", cmd: c("focus")},
      {label: "Bookmarks", submenu: Array.from({length: 9}, (_, k) => ({label: `Jump to bookmark ${k + 1}`, shortcut: `${k + 1}`, disabled: !this.state.bookmarks.includes(k + 1), cmd: {cmd: "bookmark", slot: k + 1}}))
        .concat([{separator: true}], Array.from({length: 9}, (_, k) => ({label: `Set bookmark ${k + 1}`, shortcut: `Ctrl+${k + 1}`, cmd: {cmd: "bookmark", slot: k + 1, set: true}})))},
      {separator: true},
      {label: "Layout", submenu: [["single", "1 viewport"], ["twoColumns", "2 viewports"], ["quad", "4 viewports"]].map(([id, label]) => ({label, checked: this.state.prefs.layout === id, cmd: {cmd: "layout", layout: id}}))},
    ];
  }

  initViewportInput(v) {
    const el = v.el, i = v.index;
    const pos = e => { const r = el.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; };
    const send = (type, e, extra = {}) => {
      const [x, y] = pos(e);
      return this.engine.pointer(i, type, x, y, {button: e.pointerType !== "mouse" && this.state?.play?.state === "playing" ? -1 : e.button, buttons: e.buttons, mods: modifiers(e), ...extra});
    };
    // (The events are read by kern.mjs' BrowserInput, as in every Kern host. While the mouse is
    // locked the browser sends them to the locked canvas instead: initInput.)
    const TOUCH_PHASE = [POINTER.down, POINTER.move, POINTER.up, POINTER.cancel];
    const mouse = (type, m, e, extra = {}) => this.engine.pointer(i, type, m.x, m.y, {button: e.button, buttons: m.buttons, mods: modifiers(e), ...extra});
    new BrowserInput({
      surface: el,
      lockTarget: this.canvas,
      position: pos,
      onDown: e => {
        if (e.target.closest(".vp-bar, .k-hud-banner")) return false;
        this.closeMenus();
        if (document.activeElement && document.activeElement !== document.body && document.activeElement.blur) document.activeElement.blur();
        return true;
      },
      onTouch: (phase, e) => {
        const type = TOUCH_PHASE[phase];
        if (type === POINTER.down) {
          // Fingers on the playing viewport drive the engine's touch controls (sticks, look, buttons).
          // Outside Play a finger first makes its viewport the active one: the engine's touch navigation
          // (orbit, pinch zoom and pan, tap, hold) works on the active viewport.
          let active = !!this.state?.viewports?.[i]?.active;
          if (!active && this.state?.play?.state !== "playing") { this.engine.command({cmd: "activeViewport", viewport: i}); active = true; }
          if (!(active && routeTouch(this.engine, POINTER.down, e, pos))) send(POINTER.down, e);
          this.flushUi();
          e.preventDefault();
          return;
        }
        if (type === POINTER.move && document.pointerLockElement === this.canvas) return;
        if (!routeTouch(this.engine, type, e, pos)) send(type, e);
        if (type === POINTER.up) this.flushUi();
      },
      onMouseButton: (button, down, m, e) => {
        mouse(down ? POINTER.down : POINTER.up, m, e);
        this.flushUi();
        if (e.type !== "pointerup") e.preventDefault();
      },
      // A camera drag that starts moving asks for the pointer lock (Studio::navigation_lock): asked
      // within this event, a user gesture, as the browser wants it.
      onMouseMove: (m, e) => { if (!m.locked && mouse(POINTER.move, m, e)?.lock) this.flushUi(); },
      onMouseCancel: (m, e) => mouse(POINTER.cancel, m, e),
      onWheel: (pixels, m, e) => mouse(POINTER.wheel, m, e, {button: this.state?.play?.state === "playing" ? -1 : e.button, wheel: pixels}),
    });
    el.addEventListener("pointerleave", e => { if (!e.buttons) send(POINTER.leave, e); });
    el.addEventListener("gesturestart", e => e.preventDefault());  // iOS: pinching the viewport never zooms the page
    el.addEventListener("dblclick", e => {
      if (e.target.closest(".vp-bar")) return;
      if (this.state?.selection?.length && this.state.play.state === "editing") this.engine.command({cmd: "focus", viewport: i});
    });
    // Drag and drop from the content drawer.
    el.addEventListener("dragover", e => {
      if (!["text/x-kern-actor", "text/x-kern-sound", "text/x-kern-material"].some(t => e.dataTransfer.types.includes(t))) return;
      e.preventDefault();
      e.dataTransfer.dropEffect = "copy";
      el.classList.add("drop");
    });
    el.addEventListener("dragleave", () => el.classList.remove("drop"));
    el.addEventListener("drop", e => {
      el.classList.remove("drop");
      const item = e.dataTransfer.getData("text/x-kern-actor"), sound = e.dataTransfer.getData("text/x-kern-sound");
      const material = e.dataTransfer.getData("text/x-kern-material");
      if (!item && !sound && !material) return;
      e.preventDefault();
      const [x, y] = pos(e);
      this.engine.command({cmd: "activeViewport", viewport: i});
      // A material dropped on an actor is put on it (the one under the pointer, selected or not).
      if (material) { this.putMaterial(material, {viewport: i, x, y}); return; }
      // A sound dropped into the world becomes an Audio Source playing it (one undo step).
      this.engine.command({cmd: "spawn", item: item || "audio_source", sound: sound || undefined, viewport: i, x, y});
    });
  }

  renderViewports(s) {
    const host = $("#viewports");
    const layout = s.prefs.layout;
    host.className = layout;
    const playing = s.play.state;
    for (const v of this.views) {
      const vs = s.viewports[v.index];
      const shown = layout === "quad" || (layout === "twoColumns" && v.index < 2) || (layout === "single" && vs.active);
      v.el.classList.toggle("hidden", !shown);
      v.el.classList.toggle("active", vs.active);
      v.el.classList.toggle("playing", vs.active && playing === "playing" && !s.play.ejected);
      v.el.classList.toggle("simulating", vs.active && playing === "simulating");
      v.type.textContent = vs.typeName;
      v.mode.textContent = vs.modeName;
      v.bar.style.visibility = vs.active && playing === "playing" && !s.play.ejected ? "hidden" : "";
      v.bar.querySelector('[data-vp="maximize"]').innerHTML = icon(layout === "single" ? "maximize" : "minimize");
      v.bar.querySelector('[data-vp="maximize"]').title = layout === "single" ? "Show four viewports" : "Maximize this viewport";
    }
  }

  /** The robot camera in the corner (drawn by the engine): its frame, what it does, its ToF grid. */
  renderRobot(r) {
    if (!r) { if (this.robotEl) this.robotEl.hidden = true; return; }
    const vp = this.views[r.viewport]?.el;
    if (!vp) return;
    if (!this.robotEl) {
      this.robotEl = document.createElement("div");
      this.robotEl.className = "robot-pip";
      this.robotEl.innerHTML = `<div class="rp-cam"><span class="rp-label">HEAD CAMERA</span><span class="rp-state" data-i18n-skip></span></div><div class="rp-tof"><canvas width="8" height="8"></canvas><span class="rp-label">TOF 8×8</span><span class="rp-near"></span></div>`;
    }
    if (this.robotEl.parentElement !== vp) vp.append(this.robotEl);
    this.robotEl.hidden = false;
    const cam = this.robotEl.querySelector(".rp-cam");
    cam.style.width = r.w + "px";
    cam.style.height = r.h + "px";
    const tof = this.robotEl.querySelector(".rp-tof");
    tof.style.width = tof.style.height = Math.round(Math.min(r.h / 2, 160)) + "px";
    this.robotEl.querySelector(".rp-state").textContent = r.fallen ? tr("Fallen") : r.state || "";
    this.robotEl.querySelector(".rp-near").textContent = r.nearest >= 0 ? `${r.nearest.toFixed(2)} m` : "clear";
    const g = this.robotEl.querySelector("canvas").getContext("2d");
    const img = g.createImageData(8, 8);
    for (let i = 0; i < 64; i++) {
      const z = r.zones[i], d = r.ranges[i];
      // obstacle: red, brighter when near; floor: green; too close: yellow; nothing: dark
      const near = d > 0 ? Math.max(0, Math.min(1, 1 - d / 2)) : 0;
      const c = z === 3 ? [90 + 165 * near, 40 * (1 - near), 40 * (1 - near)] : z === 2 ? [30, 90, 45] : z === 1 ? [230, 200, 40] : [24, 26, 30];
      img.data.set([c[0], c[1], c[2], 255], i * 4);
    }
    g.putImageData(img, 0, 0);
  }

  renderStatus(st) {
    // Play Project (docs/studio.md): the App's widgets over the viewport (when they changed), a click back to its Engine
    const widgets = st.projectPlay ? JSON.stringify(st.projectPlay.widgets || []) : null;
    if (widgets !== this.projectWidgets) {
      this.projectWidgets = widgets;
      if (widgets !== null) {
        this.projectUi ||= mountUi(this.canvas, (id, index) => this.runCommand({cmd: "projectUi", id, index}));
        this.projectUi.show(st.projectPlay.widgets || []);
      } else if (this.projectUi) {
        this.projectUi.dispose();
        this.projectUi = null;
      }
    }
    if (st?.logicTrace && this.state?.logic?.open) this.logic.setTrace(st.logicTrace);
    this.renderRobot(st?.robot);
    if (!st || !this.state) return;
    const s = this.state;
    // Frame rate measured here (the page's own frames).
    const now = performance.now();
    this.fpsTimes = (this.fpsTimes || []).filter(t => now - t < 1000);
    this.fpsTimes.push(now);
    const fps = this.fpsTimes.length;
    if (fps !== this.fpsShown) { this.fpsShown = fps; $("#fps").textContent = `${fps} fps`; }
    // Simulation stats.
    // Output meter (master peak with a falling hold per channel, dB scale).
    if (st.audio) {
      const bars = $("#meter").children;
      for (let c = 0; c < 2; c++) {
        const db = 20 * Math.log10(Math.max(1e-5, (st.audio.peakHold ?? st.audio.peak)[c]));
        bars[c].style.width = `${Math.max(0, Math.min(100, (db + 60) / 60 * 100)).toFixed(0)}%`;
        bars[c].className = db > -1 ? "hot" : "";
      }
    }
    const netText = st.net ? `${st.net.role === "server" ? "Server" : "Client"} · ${st.net.players} player${st.net.players === 1 ? "" : "s"} · ${st.net.rtt.toFixed(0)} ms · ${st.net.loss.toFixed(1)}% loss · ↑${st.net.up.toFixed(0)} ↓${st.net.down.toFixed(0)} kbit/s   ` : "";
    $("#simStats").textContent = (netText && tr(netText.trim()) + "   ") + tr(st.sim ? `${st.sim.bodies} bodies · ${st.sim.awake} awake · ${st.sim.joints} joints${st.sim.broken ? ` (${st.sim.broken} broken)` : ""} · ${st.sim.contacts} contacts` : "");
    for (const v of this.views) {
      const vs = s.viewports[v.index], vst = st.viewports?.[v.index];
      const active = vs.active;
      // HUD while playing.
      const clientHud = v.index >= 1 ? st.net?.clients?.[v.index - 1]?.hud : null;
      const showHud = clientHud ? true : (active || (st.net?.local && v.index === 0)) && st.hud && (st.play === "playing" || st.hud.status === "won" || st.hud.status === "lost");
      const html = clientHud ? hudHtml(clientHud) : showHud ? hudHtml(st.hud) : "";
      if (html !== v.hudKey) { v.hudKey = html; v.hud.innerHTML = html; v.hud.hidden = !html; }
      // Music and effects switches at the top right while the game plays.
      if (active || v.audio) { const a = (v.audio ||= mountAudioSwitches(v.el, this.engine)), hide = !(active && showHud); if (a.hidden !== hide) a.hidden = hide; }
      // Playing on a touch device: the game takes the whole screen (EXIT stops), like SpawnCity.
      if (v.index === 0) {
        // (a project's game - Play Project - as a level's: it has the screen, EXIT stops it)
        const immersive = (st.play === "playing" && !s.play.ejected || !!st.projectPlay) && st.input?.device === "touch";
        if (immersive !== this.immersive || !!st.projectPlay !== this.immersiveProject) {
          this.immersive = immersive;
          this.immersiveProject = !!st.projectPlay;
          $("#app").classList.toggle("touch-play", immersive);
          $("#app").classList.toggle("project-play", immersive && !!st.projectPlay);
          if (immersive) this.engine.command({cmd: "layout", layout: "single"});
        }
      }
      // Engine touch controls (only on the active viewport while playing on a touch device).
      // (the editor's own controls of a level's player, or those a project's game lays out: Engine::show_touch_controls)
      const fingers = st.touch || st.projectPlay?.touch;
      if (active && fingers) { (this.touchOverlay ||= new TouchOverlay(v.el)).attach(v.el); this.touchOverlay.update(fingers); }
      else if (active) this.touchOverlay?.update(null);
      // Info line.
      let info = "";
      if (vst) {
        if (vs.type !== "perspective") info = `${vs.typeName}  ${vst.orthoWidth >= 1000 ? (vst.orthoWidth / 1000).toFixed(2) + " km" : vst.orthoWidth.toFixed(1) + " m"} wide`;
        else if (active && st.camera) info = `Speed ${st.camera.speed}   ${st.camera.position.map(n => n.toFixed(1)).join("  ")}`;
        if (vs.flags.stats && active) {
          info += `\n${this.fpsShown || 0} fps${st.sim ? `  ${st.sim.bodies} bodies  ${st.sim.contacts} contacts  step ${st.sim.steps}` : ""}`;
          if (st.render) info += `\n${st.render.drawCalls} draw calls  ${st.render.meshes} meshes  ${Math.round(st.render.triangles / 1000)}k triangles`;
          // (the game's Blueprints: as their C++ classes, compiled by the JIT, or in the interpreter)
          const lg = (st.worldPreview || st.projectPlay)?.logic;
          if (lg?.graphs) info += `\nBlueprints: ${lg.native} native C++  ${lg.compiled - lg.native} compiled  ${lg.graphs - lg.compiled} interpreted`;
        }
      }
      if (st.play === "playing" && active && !s.play.ejected) info = "";
      if (info !== v.infoKey) { v.infoKey = info; v.info.textContent = info.split("\n").map(line => tr(line)).join("\n"); }
      // Axis tripod (perspective, active view).
      const axesKey = active && vs.type === "perspective" && st.camera && !(st.play === "playing" && !s.play.ejected) ? `${st.camera.yaw},${st.camera.pitch}` : "";
      if (axesKey !== v.axesKey) {
        v.axesKey = axesKey;
        v.axes.innerHTML = axesKey ? axesSvg(st.camera.yaw, st.camera.pitch) : "";
      }
      // Marquee.
      if (vst?.marquee) {
        const [x, y, w, h] = vst.marquee;
        Object.assign(v.marquee.style, {left: x + "px", top: y + "px", width: w + "px", height: h + "px"});
        v.marquee.hidden = false;
      } else v.marquee.hidden = true;
      // Cursor and hints.
      const drag = vst?.drag || "none";
      v.el.classList.toggle("cursor-fly", drag === "fly");
      v.el.classList.toggle("cursor-pan", drag === "pan");
      v.el.classList.toggle("cursor-gizmo", drag === "gizmo");
      let hint = "";
      if (drag === "fly") hint = `Flying · WASD move · Q/E down/up · wheel speed ${st.camera?.speed ?? ""} · Shift faster · Z/C zoom`;
      else if (drag === "grab") hint = "Grabbing - release to throw";
      else if (active && st.play === "playing" && !st.captured && !s.play.ejected && st.hud?.status === "playing" && st.input?.device !== "touch") hint = "Click the viewport to control the game · Esc stops · F8 ejects";
      else if (active && s.trainer) hint = s.trainer.stage === "pose" ? "Lehrer · drag a part of the duck to pose it · it holds where you let go · Esc leaves" : "Lehrer · the duck tries the move on its network · Esc leaves";
      else if (active && st.play === "simulating") hint = s.play.ejected ? "Ejected · free camera · F8 possess · Esc stop" : "Simulating · drag grabs bodies · K keeps poses · Esc stops";
      if (hint !== v.hintKey) { v.hintKey = hint; v.hint.textContent = hint; v.hint.hidden = !hint; }
      const gz = active && st.gizmo ? (st.gizmo.delta ? `Δ ${st.gizmo.delta.map(n => n.toFixed(2)).join("  ")} m` : st.gizmo.angle != null ? `${st.gizmo.angle.toFixed(1)}°` : `× ${st.gizmo.factor.map(n => n.toFixed(2)).join("  ")}`) : "";
      if (gz !== v.gizmoKey) { v.gizmoKey = gz; v.gizmo.textContent = gz; v.gizmo.hidden = !gz; }
    }
    // Live transform in the details panel while a gizmo moves things.
    if (st.transform && st.gizmo) this.liveTransform(st.transform);
  }

  // ---- toolbar -----------------------------------------------------------------------
  initToolbar() {
    const fillSelect = (sel, values, fmt) => { sel.innerHTML = values.map(v => `<option value="${v}">${fmt(v)}</option>`).join(""); };
    fillSelect($("#gridSize"), [0.01, 0.05, 0.1, 0.25, 0.5, 1, 2, 5, 10, 50, 100], v => (v < 1 ? `${v * 100} cm` : `${v} m`));
    fillSelect($("#rotStep"), [1, 5, 10, 15, 30, 45, 90], v => `${v}°`);
    fillSelect($("#scaleStep"), [0.0625, 0.125, 0.25, 0.5, 1], v => `${v}`);
    fillSelect($("#camSpeed"), [1, 2, 3, 4, 5, 6, 7, 8], v => `${v}`);
    $("#toolbar").addEventListener("click", e => {
      const b = e.target.closest("button");
      if (!b) return;
      if (b.dataset.cmd) this.engine.command(JSON.parse(b.dataset.cmd));
      if (b.dataset.tool) this.engine.command({cmd: "tool", tool: b.dataset.tool});
      if (b.dataset.ui) this.uiAction({action: b.dataset.ui});
    });
    $("#spaceBtn").onclick = () => this.engine.command({cmd: "space"});
    $("#snapGrid").onclick = () => this.engine.command({cmd: "snap", grid: !this.state.snap.grid});
    $("#snapRot").onclick = () => this.engine.command({cmd: "snap", rotation: !this.state.snap.rotation});
    $("#snapScale").onclick = () => this.engine.command({cmd: "snap", scale: !this.state.snap.scale});
    $("#gridSize").onchange = e => this.engine.command({cmd: "snap", gridSize: +e.target.value, grid: true});
    $("#rotStep").onchange = e => this.engine.command({cmd: "snap", rotationStep: +e.target.value, rotation: true});
    $("#scaleStep").onchange = e => this.engine.command({cmd: "snap", scaleStep: +e.target.value, scale: true});
    $("#camSpeed").onchange = e => this.engine.command({cmd: "cameraSpeed", speed: +e.target.value});
    $("#playBtn").onclick = () => this.engine.command({cmd: "play", mode: "play"});
    $("#simBtn").onclick = () => this.engine.command({cmd: "play", mode: "simulate"});
    $("#pauseBtn").onclick = () => this.engine.command({cmd: "pause"});
    $("#stepBtn").onclick = () => this.engine.command({cmd: "stepFrame"});
    $("#stopBtn").onclick = () => this.engine.command({cmd: "stop"});
    $("#ejectBtn").onclick = () => this.engine.command({cmd: "eject"});
    $("#addBtn").onclick = e => {
      const r = e.currentTarget.getBoundingClientRect();
      this.openMenu(this.catalog.map(g => ({label: g.label, submenu: g.items.map(it => ({label: it.label, icon: it.icon, cmd: {cmd: "spawn", item: it.id}}))})), r.left, r.bottom + 2);
    };
    $("#layoutBtn").onclick = e => {
      const r = e.currentTarget.getBoundingClientRect();
      const l = this.state.prefs.layout;
      this.openMenu([{header: "Viewport layout"}, {label: "1 viewport", icon: "layout1", checked: l === "single", cmd: {cmd: "layout", layout: "single"}},
                     {label: "2 viewports", icon: "layout2", checked: l === "twoColumns", cmd: {cmd: "layout", layout: "twoColumns"}},
                     {label: "4 viewports", icon: "layout", checked: l === "quad", cmd: {cmd: "layout", layout: "quad"}}], r.left, r.bottom + 2);
    };
    // Menu bar.
    $("#menubar").innerHTML = [["file", "File"], ["edit", "Edit"], ["window", "Window"], ["play", "Play"], ["help", "Help"]]
      .map(([id, label]) => `<button class="mb" data-menu="${id}">${label}</button>`).join("");
    const openBar = b => {
      this.closeMenus();
      b.classList.add("open");
      this.menubarOpen = b;
      const r = b.getBoundingClientRect();
      this.openMenu(this.state.menus[b.dataset.menu], r.left, r.bottom + 1, true);
    };
    $("#menubar").addEventListener("pointerdown", e => {
      const b = e.target.closest(".mb");
      if (!b) return;
      e.preventDefault();
      if (this.menubarOpen === b) this.closeMenus();
      else openBar(b);
    });
    $("#menubar").addEventListener("pointerover", e => {
      const b = e.target.closest(".mb");
      if (b && this.menubarOpen && this.menubarOpen !== b) openBar(b);
    });
  }

  renderToolbar(s) {
    const editing = s.play.state === "editing";
    for (const b of $$("[data-tool]")) b.classList.toggle("on", s.tool === b.dataset.tool);
    $("#spaceBtn").innerHTML = icon(s.space === "world" ? "globe" : "local");
    $("#spaceBtn").title = s.space === "world" ? "World coordinates (Ctrl+` for local)" : "Local coordinates (Ctrl+` for world)";
    $("#snapGrid").classList.toggle("on", s.snap.grid);
    $("#snapRot").classList.toggle("on", s.snap.rotation);
    $("#snapScale").classList.toggle("on", s.snap.scale);
    const setSel = (sel, v) => {
      const el = $(sel);
      if (![...el.options].some(o => +o.value === v)) el.insertAdjacentHTML("beforeend", `<option value="${v}">${v}</option>`);
      el.value = String([...el.options].find(o => Math.abs(+o.value - v) < 1e-6)?.value ?? v);
    };
    setSel("#gridSize", s.snap.gridSize);
    setSel("#rotStep", s.snap.rotationStep);
    setSel("#scaleStep", s.snap.scaleStep);
    setSel("#camSpeed", s.prefs.cameraSpeed);
    const editable = editing || !!s.trainer;  // the Lehrer's workspace edits the level's motions
    $("#undoBtn").disabled = !editable || !s.history.canUndo;
    $("#redoBtn").disabled = !editable || !s.history.canRedo;
    $("#undoBtn").title = s.history.canUndo ? `Undo ${s.history.undo} (Ctrl+Z)` : "Undo (Ctrl+Z)";
    $("#redoBtn").title = s.history.canRedo ? `Redo ${s.history.redo} (Ctrl+Y)` : "Redo (Ctrl+Y)";
    $("#addBtn").disabled = !editing;
    const playing = s.play.state === "playing" || !!this.status?.projectPlay;   // (the project's game plays: Play is on)
    $("#playBtn").classList.toggle("running", playing);
    $("#playBtn").disabled = playing;
    $("#playBtn").title = s.play.state === "simulating" ? "Possess the player (F8)"
                        : s.project?.playsGame ? `Play the game ${s.project.name} (Alt+P)` : "Play in the viewport (Alt+P)";
    $("#simBtn").classList.toggle("on", s.play.state === "simulating");
    $("#simBtn").disabled = !editing;
    $("#pauseBtn").disabled = editing;
    $("#pauseBtn").classList.toggle("on", s.play.paused);
    $("#pauseBtn").innerHTML = icon(s.play.paused ? "play" : "pause");
    $("#stepBtn").disabled = editing || !s.play.paused;
    const tp = $("#touchPause"), tpText = s.play.paused ? "▶ RESUME" : "❚❚ PAUSE";
    if (tp.textContent !== tpText) { tp.textContent = tpText; tp.setAttribute("aria-label", s.play.paused ? "Resume" : "Pause"); }
    $("#stopBtn").disabled = editing;
    $("#ejectBtn").disabled = editing;
    $("#ejectBtn").title = playing ? "Eject from the player (F8)" : "Possess the player (F8)";
    $("#levelName").textContent = s.level.name;
    $("#dirtyDot").classList.toggle("on", s.level.dirty);
    document.title = `${s.level.dirty ? "• " : ""}${s.level.name} - Kern Studio`;
    $("#statusText").textContent = s.statusText || "";
    $("#selInfo").textContent = s.selection.length ? `${s.selection.length} of ${s.level.actors} selected` : `${s.level.actors} actors`;
  }

  // ---- panels ---------------------------------------------------------------------------
  initPanels() {
    // Tabs.
    for (const t of $$("#detailsPanel .tab")) t.onclick = () => {
      for (const o of $$("#detailsPanel .tab")) o.classList.toggle("active", o === t);
      $("#details").hidden = t.dataset.tab !== "details";
      $("#worldSettings").hidden = t.dataset.tab !== "world";
    };
    this.initCompact();
    for (const t of $$("#drawer .tab")) t.onclick = () => this.drawerTab(t.dataset.dtab);
    $("#drawerClose").onclick = () => this.toggleDrawer(false);
    $("#drawerBtn").onclick = () => this.toggleDrawer();
    $("#logBtn").onclick = () => this.toggleDrawer("log");
    $("#drawerFilter").oninput = () => { this.renderCatalog(); this.renderMaterials(); this.panelKeys.sounds = ""; if (this.state) { this.renderSounds(this.state.sounds); this.renderBlueprints(this.state.project); } };
    // Outliner.
    const filter = $("#outlinerFilter");
    filter.oninput = () => this.engine.command({cmd: "filter", text: filter.value});
    $("#newFolderBtn").onclick = () => {
      if (!this.state.selection.length) { this.toast("Select actors to put them into a new folder"); return; }
      let n = 1, name = "New Folder";
      const taken = new Set(this.state.outliner.rows.filter(r => r.folder).map(r => r.folder));
      while (taken.has(name)) name = `New Folder ${++n}`;
      this.engine.command({cmd: "setFolder", folder: name});
    };
    this.initOutliner();
    this.initProject();
    // Details editors (delegated).
    this.initProps($("#details"));
    this.initProps($("#worldSettings"));
    // A press anywhere but the swatch means its picker is closed (cancelled, or closed without a change).
    // (a press anywhere but on the open colour picker or its swatch ends the pick)
    addEventListener("pointerdown", e => { if (this.colorPicker && e.target !== this.colorPicker && !e.target.closest?.(".colorpop")) this.endColorPick(); }, true);
    // A slider held (slidingIn): from the press on it until the pointer is up or taken away.
    addEventListener("pointerdown", e => { if (e.target.matches?.("input[type=range]")) this.sliding = e.target; }, true);
    for (const type of ["pointerup", "pointercancel"]) addEventListener(type, () => this.endSlide(), true);
    // Console.
    const con = $("#console");
    con.addEventListener("keydown", e => {
      if (e.key === "Enter" && con.value.trim()) {
        this.consoleHistory.unshift(con.value);
        this.consoleIndex = -1;
        this.engine.command({cmd: "console", text: con.value.trim()});
        con.value = "";
      } else if (e.key === "ArrowUp") {
        this.consoleIndex = Math.min(this.consoleIndex + 1, this.consoleHistory.length - 1);
        if (this.consoleIndex >= 0) con.value = this.consoleHistory[this.consoleIndex];
        e.preventDefault();
      } else if (e.key === "ArrowDown") {
        this.consoleIndex = Math.max(this.consoleIndex - 1, -1);
        con.value = this.consoleIndex >= 0 ? this.consoleHistory[this.consoleIndex] : "";
        e.preventDefault();
      } else if (e.key === "Escape") con.blur();
      e.stopPropagation();
    });
    // Files.
    $("#fileOpen").onchange = async e => {
      const f = e.target.files[0];
      e.target.value = "";
      if (!f) return;
      try {
        const r = this.engine.command({cmd: "open", text: await f.text(), name: f.name});
        if (r?.ok) this.fileHandle = null;
        else this.toast(`"${f.name}" is not a Kern level`);
      } catch (error) {
        this.toast("Opening failed: " + error.message);
      }
    };
    $("#fileTexture").onchange = async e => {
      const f = e.target.files[0];
      e.target.value = "";
      if (f) this.importTexture(f);
    };
    $("#fileSound").onchange = async e => {
      const files = [...e.target.files];
      e.target.value = "";
      for (const f of files) await this.importSound(f);
    };
    $("#muteBtn").onclick = () => this.engine.command({cmd: "mute"});
    // Dropping files anywhere: levels open, images become textures.
    addEventListener("dragover", e => { if (e.dataTransfer.types.includes("Files")) e.preventDefault(); });
    addEventListener("drop", async e => {
      const f = e.dataTransfer.files?.[0];
      if (!f) return;
      e.preventDefault();
      if (/\.kproject$/i.test(f.name)) this.openProject(e.dataTransfer.files);
      else if (/\.(klevel|json)$/i.test(f.name)) this.engine.command({cmd: "open", text: await f.text(), name: f.name});
      else if (f.type.startsWith("image/")) this.importTexture(f);
      else if (f.type.startsWith("audio/") || /\.(wav|mp3|ogg|oga|m4a|aac|flac|opus|webm)$/i.test(f.name)) for (const file of e.dataTransfer.files) await this.importSound(file);
    });
    // Leaving the page: write a pending autosave now (or drop a stale one). pagehide also fires
    // where beforeunload does not (mobile browsers, the tab is discarded, bfcache).
    addEventListener("pagehide", () => { this.autosave(Infinity); this.rememberLast(Infinity); });
    addEventListener("visibilitychange", () => { if (document.visibilityState === "hidden") this.autosave(Infinity); });
    addEventListener("beforeunload", e => {
      this.autosave(Infinity);
      if (!this.engine.dirty() && !this.trainer.running) return;  // unsaved changes, or the duck is still learning
      // Reloading into a new build: the autosave carries the level over (offered on the next start).
      if (window.__kernReloadForUpdate) return;
      e.preventDefault();
      e.returnValue = "";
    });
  }

  render(s) {
    const logicOpen = !!s.logic?.open;
    // (bpOpen put the drawer away for the Blueprint editor: once it is closed - whenever the page sees that, at any
    // frame rate - the drawer is back)
    if (!logicOpen && this.bpRestoreDrawer) this.toggleDrawer("blueprints");
    $("#logicEditor").hidden = !logicOpen;
    $("#main").classList.toggle("logic-open", logicOpen);  // the Blueprint editor has its own panels
    // Closing the editor must not leave the keyboard focus on a hidden control (keys would vanish).
    if (!logicOpen && document.activeElement?.closest?.("#logicEditor")) document.activeElement.blur();
    $("#logicBtn")?.classList.toggle("on", logicOpen);
    if (logicOpen) this.logic.render(s.logic);
    this.trainer.render(s);
    this.renderToolbar(s);
    this.renderViewports(s);
    this.renderProject(s.project);
    this.renderBlueprints(s.project);
    this.renderOutliner(s.outliner);
    this.renderDetails(s);
    this.renderWorld(s.world);
    this.renderTextures(s.textures);
    this.renderSounds(s.sounds);
    this.renderLog(s.log);
    const muted = !!s.sounds?.muted;
    const mb = $("#muteBtn");
    if (mb.dataset.muted !== String(muted)) {
      mb.dataset.muted = String(muted);
      mb.innerHTML = icon(muted ? "speakerOff" : "speaker");
      mb.classList.toggle("off", muted);
      mb.title = muted ? "Sound is off - click to turn it on" : "Sound on / off";
    }
  }

  // ---- project (kern/docs/project.md): name, levels and start level, settings, program Blueprints -----------------
  projectCommand(c) {
    // (another project: where it comes from is said by who opens it - openProjectAt)
    if (c.cmd === "projectOpen" || c.cmd === "projectNew") this.projectFrom = null;
    const r = this.engine.command(c);
    if (r && r.ok === false && r.error) this.toast(r.error);
    return r;
  }
  /** Opens a project with its levels (projectOpen {text, levels}): the .kproject among `files` and, for each level it
   *  names, the file of that name (a level's path "levels/a.klevel" is the file a.klevel). One not given: the engine
   *  says which. */
  async openProject(files) {
    files = [...files];
    const proj = files.find(f => /\.kproject$/i.test(f.name));
    if (!proj) return this.toast("Open Project: choose the .kproject and its .klevel files together");
    const text = await proj.text();
    let names = [];
    try { names = JSON.parse(text).levels || []; } catch { /* the engine says why */ }
    const levels = {};
    for (const path of names) {
      const f = files.find(x => x.name === String(path).split("/").pop());
      if (f) levels[path] = await f.text();
    }
    return this.projectCommand({cmd: "projectOpen", text, levels});
  }
  /** Opens a project that lies on this page, with its levels, from its address: a name (spawncity: the page's
   *  projects/spawncity/spawncity.kproject - what kernengine.de/editor/?project=spawncity opens) or a path on this page
   *  (/kern/games/murmel/murmel.kproject); each level it names is read beside it, as Open Project reads the files given.
   *  Another page's address is refused - a link opens only what this page holds. */
  async openProjectAt(where) {
    // (a name: an example project - where the published editor holds it, projects/<name>/, or where the repository
    // served as it is holds it, kern/games/<name>/level/ - the editor's own page in development and in the tests)
    let urls;
    try {
      urls = /^[\w-]+$/.test(where) ? [`projects/${where}/${where}.kproject`, `/kern/games/${where}/level/${where}.kproject`].map(u => new URL(u, location.href))
                                    : [new URL(where, location.href)];
    } catch { return this.toast(`Open Project: "${where}" is no address`); }
    if (urls[0].origin !== location.origin) return this.toast(`Open Project: ${urls[0].origin} is another page - a link opens only a project of this page`);
    const read = async u => { const r = await fetch(u); if (!r.ok) throw new Error(`${u.pathname}: ${r.status}`); return r.text(); };
    try {
      this.toast(`Opening ${urls[0].pathname.split("/").pop()} ...`);
      let url = urls[0], text = null, miss = null;
      for (const u of urls) {
        try { text = await read(u); url = u; break; } catch (e) { miss ??= e; }
      }
      if (text == null) throw miss;
      let names = [];
      try { names = JSON.parse(text).levels || []; } catch { /* the engine says why */ }
      const levels = {};
      for (const path of names) {
        try { levels[path] = await read(new URL(String(path), url)); } catch { /* not there: the engine names it */ }
      }
      // (an example project's Blueprints as their C++ classes - compiled when the editor was built
      // (tools/blueprint_module.sh), loaded into this module before the project opens: each one that is as it was
      // written runs as its class from its first frame, as in the game)
      // - by its name or by its address: ?project=spawncity as ?project=/kern/games/spawncity/level/spawncity.kproject)
      await this.loadExampleClasses(url.pathname.split("/").pop().replace(/\.kproject$/, ""), url);
      const r = this.projectCommand({cmd: "projectOpen", text, levels});
      // (where it lies: the next start of the editor opens it again from there - rememberLast, reopenLast)
      if (r?.ok) { this.projectFrom = {where: url.pathname, name: this.engine.state().project?.name}; this.lastRememberedRevision = null; }
      // (its logic is what one looks for first: the Content Drawer shows its Blueprints - as Unreal's Content Browser)
      if (r?.ok && this.engine.state().project?.blueprints?.length) {
        this.bpFolder = null;
        // (room for a few rows of them, unless the drawer has a height one gave it)
        if (!document.documentElement.style.getPropertyValue("--drawer")) document.documentElement.style.setProperty("--drawer", "300px");
        this.toggleDrawer("blueprints");
      }
      return r;
    } catch (e) { return this.toast(`Open Project: ${e.message}`); }
  }
  /** The classes of an example project (<name>.classes.wasm: beside the project file, where the published editor holds the
   *  project - projects/<name>/ - or where a build of the repository puts them - generated/), loaded into this module once.
   *  Without them its Blueprints are compiled here, as a changed one is (compileClasses). */
  async loadExampleClasses(name, project = null) {
    this.loadedClasses ??= new Set();
    if (!/^[\w-]+$/.test(name) || this.loadedClasses.has(name)) return;
    const urls = [`projects/${name}/${name}.classes.wasm`, `/generated/${name}.classes.wasm`].map(u => new URL(u, location.href));
    if (project) urls.unshift(new URL(`${name}.classes.wasm`, project));   // (first beside the project file)
    for (const u of urls) {
      let bytes;
      try {
        const r = await fetch(u);
        if (!r.ok) continue;
        bytes = await r.arrayBuffer();
      } catch { continue; }
      const missing = await this.kern.loadClasses(bytes);
      if (missing.length) {
        console.error(`[kern] ${u.pathname}: the classes need what this editor does not have: ${missing.slice(0, 8).join(", ")}`);
        return;
      }
      this.loadedClasses.add(name);
      return;
    }
    console.warn(`[kern] ${name}: no classes beside the project - its Blueprints run from their graphs`);
  }
  /** The classes of the built-in levels' Blueprints (templates.classes.wasm beside the editor's module), loaded once
   *  when the editor starts. Without them a template's Blueprints are compiled here when Play first needs them. */
  async loadTemplateClasses(url) {
    try {
      const r = await fetch(url);
      if (!r.ok) throw new Error(String(r.status));
      const missing = await this.kern.loadClasses(await r.arrayBuffer());
      if (missing.length) console.error(`[kern] ${url.pathname}: the classes need what this editor does not have: ${missing.slice(0, 8).join(", ")}`);
    } catch (e) {
      console.warn(`[kern] ${url.pathname}: the built-in levels' classes are not there (${e.message}) - their Blueprints are compiled when Play needs them`);
    }
  }
  /** The project's Blueprints that have no class in the editor yet (status.classes, Studio::classes_missing - changed or
   *  new): their C++, as the build writes it (written and compiled in a worker - compile_worker.mjs - from the
   *  editor's documents, projectClassesInput: nothing of it on this thread), compiled by LLVM there (in the
   *  folder `this.compiler`) and loaded into the editor (KernModule.loadClasses). The game's world in the viewport and
   *  Play Project wait for them; nothing of the project runs in the interpreter. Each state of the project ("of") is
   *  compiled once; one that is no longer wanted (an edit, an undo) stops its compilation - the worker ends - and the next
   *  starts. */
  compilerWorker() {
    if (!this.compileWorker) {
      this.compileWorker = new Worker(new URL("compile_worker.mjs", this.compiler), {type: "module"});
      this.compileWorker.onerror = e => e.preventDefault();   // (a compilation sets its own: it says why it failed)
    }
    return this.compileWorker;
  }
  compileClasses(wanted) {
    if (this.classesBusy && this.classesBusy !== wanted?.of) {
      this.compileWorker?.terminate();
      this.compileWorker = null;
      this.compileDone?.({aborted: true});
      this.classesBusy = null;
    }
    if (!wanted || this.classesBusy || this.classesTried === wanted.of) return;
    // (one is editing: the compiler starts once the Blueprints have stood a moment as they are, not at every step of an
    // edit - each start ends the compilation before it. Play waiting for them: now)
    const now = performance.now();
    if (this.classesSeen?.of !== wanted.of) this.classesSeen = {of: wanted.of, at: now};
    if (!wanted.play && now - this.classesSeen.at < 400) return;
    const of = wanted.of;
    this.classesTried = this.classesBusy = of;
    const say = (state, more = {}) => this.engine.command({cmd: "projectClassesState", state, of, missing: wanted.missing, ...more});
    (async () => {
      // (the documents and the keys the editor has classes of: the worker writes the classes' text from them - all of the
      // work off this thread, the editor stays as quick)
      const given = this.engine.command({cmd: "projectClassesInput"});
      if (!given.ok) throw new Error(given.error || "projectClassesInput failed");
      if (!this.compiler) throw new Error("this page has no compiler for the project's classes");
      say("compiling");
      const worker = this.compilerWorker();
      const result = await new Promise(resolve => {
        this.compileDone = resolve;
        worker.onmessage = ({data}) => resolve(data);
        worker.onerror = e => resolve({ok: false, error: `the compiler did not start: ${e.message || "error"}`});
        worker.postMessage({id: of, input: given.input});
      });
      if (result.aborted) return;
      if (!result.ok) throw new Error(result.error);
      const missing = await this.kern.loadClasses(result.bytes);
      if (missing.length) throw new Error(`the classes need what this editor does not have: ${missing.slice(0, 8).join(", ")}`);
      say("loaded", {seconds: result.seconds});
    })().catch(error => say("failed", {error: String(error.message || error)}))
      .finally(() => { if (this.classesBusy === of) this.classesBusy = null; });
  }
  initProject() {
    $("#fileProject").onchange = async e => {
      const files = [...e.target.files];
      e.target.value = "";
      if (files.length) this.openProject(files);
    };
    const body = $("#projectBody");
    body.addEventListener("click", e => {
      const b = e.target.closest("[data-act]");
      if (!b) return;
      const p = this.state.project, row = b.closest("[data-name]"), name = row?.dataset.name;
      switch (b.dataset.act) {
        case "openBp": this.projectCommand({cmd: "logicOpen", program: name}); break;
        case "removeBp": this.projectCommand({cmd: "projectBlueprint", op: "remove", name}); break;
        case "renameBp": {
          const to = row.querySelector("input.rename")?.value.trim();
          if (to && to !== name) this.projectCommand({cmd: "projectBlueprint", op: "rename", name, to});
          break;
        }
        case "addBp": {
          const input = $("#projectBpName"), lib = $("#projectBpLibrary").checked;
          if (this.projectCommand({cmd: "projectBlueprint", op: "add", name: input.value.trim(), library: lib})?.ok) input.value = "";
          break;
        }
        case "removeLevel": this.projectCommand({cmd: "projectSet", levels: p.levels.filter(l => l !== name),
                                                 ...(p.startLevel === name ? {startLevel: null} : {})}); break;
        case "addLevel": {
          const input = $("#projectLevelPath"), path = input.value.trim();
          if (path && this.projectCommand({cmd: "projectSet", levels: [...p.levels, path]})?.ok) input.value = "";
          break;
        }
        // the input actions and axes (kern/docs/app.md 4.): each a row - its bindings as JSON, read by the project's
        // reader (the same checks as the file: errors say where and which names there are)
        case "addInput": case "setInput": case "removeInput": {
          const act = b.dataset.act;
          const input = {actions: [...(p.settings.input?.actions ?? [])], axes: [...(p.settings.input?.axes ?? [])]};
          if (act === "addInput") {
            const n = $("#projectInputName").value.trim(), kind = $("#projectInputKind").value;
            if (!n) { this.toast("an action or axis needs a name"); break; }
            input[kind].push(kind === "axes" ? {name: n, negative: [], positive: []} : {name: n, keys: []});
          } else {
            const kind = row.dataset.kind, i = Number(row.dataset.index);
            if (act === "removeInput") input[kind].splice(i, 1);
            else {
              let bound;
              try { bound = JSON.parse(row.querySelector("input.binding").value || "{}"); } catch (error) { this.toast(input[kind][i].name + ": not JSON - " + error.message); break; }
              input[kind][i] = {name: input[kind][i].name, ...bound};
            }
          }
          if (this.projectCommand({cmd: "projectSet", settings: {...p.settings, input}})?.ok && act === "addInput") $("#projectInputName").value = "";
          break;
        }
        case "settings": {
          let settings;
          try { settings = JSON.parse($("#projectSettings").value || "{}"); } catch (error) { this.toast("settings: not JSON - " + error.message); break; }
          this.projectCommand({cmd: "projectSet", settings});
          break;
        }
        case "save": this.saveProject(); break;
        case "open": $("#fileProject").click(); break;
        case "new": this.projectCommand({cmd: "projectNew"}); break;
      }
    });
    body.addEventListener("change", e => {
      if (e.target.name === "projectStart") this.projectCommand({cmd: "projectSet", startLevel: e.target.value});
      else if (e.target.id === "projectNameInput") this.projectCommand({cmd: "projectSet", name: e.target.value.trim() || "Untitled"});
    });
  }
  renderProject(p) {
    if (!p) return;
    const key = JSON.stringify(p);
    $("#projectName").textContent = p.name + (p.dirty ? " *" : "");
    // (not while a field of it is being typed in - a button or a box that has the focus does not hold it back)
    const typing = document.activeElement?.matches?.('#projectBody textarea, #projectBody input:not([type="radio"]):not([type="checkbox"])');
    if (key === this.panelKeys.project || typing) return;
    this.panelKeys.project = key;
    const esc = t => String(t).replace(/[&<>"]/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;"})[c]);
    const levels = p.levels.map(l => `<div class="prow" data-name="${esc(l)}"><label><input type="radio" name="projectStart" value="${esc(l)}"${l === p.startLevel ? " checked" : ""}> ${esc(l)}</label>
        <button class="ph icon" data-act="removeLevel" title="Remove from the project" data-icon="close"></button></div>`).join("");
    const bps = p.blueprints.map(b => `<div class="prow${b.open ? " open" : ""}" data-name="${esc(b.name)}">
        <button class="ph link" data-act="openBp" title="Edit in the Blueprint editor">${esc(b.name)}</button>
        <span class="muted">${b.library ? "library" : b.implements ? "implements " + esc(b.implements) : ""}</span>
        <input class="rename" value="${esc(b.name)}" spellcheck="false" title="New name"><button class="ph" data-act="renameBp">Rename</button>
        <button class="ph icon" data-act="removeBp" title="Remove" data-icon="close"></button></div>`).join("");
    const binding = b => { const {name, ...rest} = b; return JSON.stringify(rest); };
    const inputs = ["actions", "axes"].flatMap(kind => (p.settings.input?.[kind] ?? []).map((b, i) => `<div class="prow" data-kind="${kind}" data-index="${i}" data-name="${esc(b.name)}">
        <span>${esc(b.name)}</span><span class="muted">${kind === "axes" ? "axis" : "action"}</span>
        <input class="binding" value="${esc(binding(b))}" spellcheck="false" title="${kind === "axes" ? "negative, positive: keys; pad: leftX, leftY, rightX, rightY, triggers; deadzone; touch: stickX, stickY" : "keys; pad: a, b, x, y, lb, rb, lt, rt, start ...; mouse: 0, 1, 2; touch: left, right, anywhere"}">
        <button class="ph" data-act="setInput">Apply</button><button class="ph icon" data-act="removeInput" title="Remove" data-icon="close"></button></div>`)).join("");
    $("#projectBody").innerHTML = `
      <div class="prow"><label>Name <input id="projectNameInput" value="${esc(p.name)}" spellcheck="false"></label>
        <button class="ph" data-act="new">New</button><button class="ph" data-act="open">Open</button><button class="ph" data-act="save">Save</button></div>
      <div class="phead">Levels (start level checked)</div>${levels || '<div class="muted">none</div>'}
      <div class="prow"><input id="projectLevelPath" placeholder="levels/name.klevel" spellcheck="false"><button class="ph" data-act="addLevel">Add</button></div>
      <div class="phead">Program Blueprints</div>${bps || '<div class="muted">none</div>'}
      <div class="prow"><input id="projectBpName" placeholder="Name" spellcheck="false"><label><input type="checkbox" id="projectBpLibrary"> library</label>
        <button class="ph" data-act="addBp">Add</button></div>
      <div class="phead">Input (actions and axes: what is bound to them)</div>${inputs || '<div class="muted">none</div>'}
      <div class="prow"><input id="projectInputName" placeholder="Name (jump, moveX)" spellcheck="false"><select id="projectInputKind"><option value="actions">action</option><option value="axes">axis</option></select>
        <button class="ph" data-act="addInput">Add</button></div>
      <div class="phead">Settings</div>
      <textarea id="projectSettings" rows="4" spellcheck="false">${esc(JSON.stringify(p.settings, null, 1))}</textarea>
      <div class="prow"><button class="ph" data-act="settings">Apply settings</button></div>`;
  }
  async saveProject() {
    const r = this.engine.command({cmd: "projectSave"});
    if (!r?.ok) return;
    try {
      if (window.showSaveFilePicker) {
        const h = await window.showSaveFilePicker({suggestedName: r.file, types: [{description: "Kern project", accept: {"application/json": [".kproject"]}}]});
        const w = await h.createWritable();
        await w.write(r.text);
        await w.close();
      } else {
        download(r.file, r.text, "application/json");
      }
      this.engine.command({cmd: "projectSaved"});
    } catch (error) {
      if (error?.name !== "AbortError") this.toast("Saving the project failed: " + error.message);
    }
  }

  // ---- outliner ----------------------------------------------------------------------------
  initOutliner() {
    const host = $("#outliner");
    host.addEventListener("pointerdown", e => {
      const row = e.target.closest(".row");
      if (e.target.closest(".eye, .tw, input")) return;
      if (!row) { if (e.button === 0) this.engine.command({cmd: "deselect"}); return; }
      if (e.button === 2) return;
      const id = +row.dataset.id;
      if (row.dataset.folder != null) {
        this.engine.command({cmd: "selectFolder", folder: row.dataset.folder, add: e.ctrlKey || e.metaKey});
        return;
      }
      if (e.shiftKey) this.engine.command({cmd: "selectRange", id});
      else if (e.ctrlKey || e.metaKey) this.engine.command({cmd: "select", ids: [id], toggle: true});
      else if (!row.classList.contains("sel") || this.state.selection.length <= 1) this.engine.command({cmd: "select", ids: [id]});
      else this.pendingSelect = id;  // keep the multi-selection for a drag; select on click
    });
    host.addEventListener("click", e => {
      const row = e.target.closest(".row");
      if (this.pendingSelect && row && +row.dataset.id === this.pendingSelect && !e.shiftKey && !e.ctrlKey) this.engine.command({cmd: "select", ids: [this.pendingSelect]});
      this.pendingSelect = 0;
      const eye = e.target.closest(".eye");
      if (eye) {
        const r = eye.closest(".row");
        if (r.dataset.folder != null) this.engine.command({cmd: r.classList.contains("hidden-actor") ? "show" : "hide", folder: r.dataset.folder, ids: []});
        else this.engine.command({cmd: r.classList.contains("hidden-actor") ? "show" : "hide", ids: [+r.dataset.id]});
        return;
      }
      const tw = e.target.closest(".tw");
      if (tw) { this.engine.command({cmd: "collapse", key: tw.closest(".row").dataset.key}); return; }
    });
    host.addEventListener("dblclick", e => {
      const row = e.target.closest(".row");
      if (!row || e.target.closest(".eye, .tw")) return;
      if (row.dataset.folder != null) this.startFolderRename(row);
      else this.engine.command({cmd: "focus", ids: [+row.dataset.id]});
    });
    host.addEventListener("contextmenu", e => {
      e.preventDefault();
      const row = e.target.closest(".row");
      if (row && row.dataset.id && !row.classList.contains("sel")) this.engine.command({cmd: "select", ids: [+row.dataset.id]});
      const entries = this.engine.command({cmd: "menu", name: "context"}).entries;
      if (row?.dataset.folder != null) entries.unshift(
        {label: "Rename Folder", run: () => this.startFolderRename(row)},
        {label: "Remove Folder (keep actors)", run: () => {
          this.engine.command({cmd: "selectFolder", folder: row.dataset.folder});
          this.engine.command({cmd: "setFolder", folder: ""});
        }},
        {separator: true});
      this.openMenu(entries, e.clientX, e.clientY);
    });
    // Drag rows to attach, move into folders or detach.
    host.addEventListener("dragstart", e => {
      const row = e.target.closest(".row");
      if (!row || row.dataset.folder != null) { e.preventDefault(); return; }
      const id = +row.dataset.id;
      const ids = this.state.selection.includes(id) ? this.state.selection : [id];
      this.dragIds = ids;
      e.dataTransfer.setData("text/x-kern-outliner", JSON.stringify(ids));
      e.dataTransfer.effectAllowed = "move";
    });
    host.addEventListener("dragover", e => {
      if (!e.dataTransfer.types.includes("text/x-kern-outliner")) return;
      e.preventDefault();
      for (const r of host.querySelectorAll(".drop-on")) r.classList.remove("drop-on");
      e.target.closest(".row")?.classList.add("drop-on");
    });
    host.addEventListener("dragleave", e => { if (e.target === host) for (const r of host.querySelectorAll(".drop-on")) r.classList.remove("drop-on"); });
    host.addEventListener("drop", e => {
      if (!e.dataTransfer.types.includes("text/x-kern-outliner")) return;
      e.preventDefault();
      for (const r of host.querySelectorAll(".drop-on")) r.classList.remove("drop-on");
      const ids = JSON.parse(e.dataTransfer.getData("text/x-kern-outliner"));
      const row = e.target.closest(".row");
      if (!row) this.engine.command({cmd: "moveTo", ids, folder: ""});
      else if (row.dataset.folder != null) this.engine.command({cmd: "moveTo", ids, folder: row.dataset.folder});
      else if (!ids.includes(+row.dataset.id)) this.engine.command({cmd: "moveTo", ids, parent: +row.dataset.id});
    });
  }

  renderOutliner(o) {
    const key = JSON.stringify(o);
    if (key === this.panelKeys.outliner || this.renaming) return;
    this.panelKeys.outliner = key;
    const host = $("#outliner");
    const html = o.rows.map(r => {
      const pad = 4 + r.depth * 14;
      const tw = r.children != null ? `<button class="tw${r.collapsed ? "" : " open"}" tabindex="-1">${icon("chevron")}</button>` : `<span class="tw"></span>`;
      if (r.folder != null) {
        return `<div class="row folder${r.hidden ? " hidden-actor" : ""}" data-folder="${esc(r.folder)}" data-key="f:${esc(r.folder)}">` +
          `<button class="eye" tabindex="-1" title="Show / hide">${icon(r.hidden ? "eyeOff" : "eye")}</button>` +
          `<span class="name" style="padding-left:${pad}px">${tw}<span class="ico">${icon("folder")}</span><span class="label">${esc(r.folder)}</span></span><span class="type">${r.children} actors</span></div>`;
      }
      const cls = ["row", r.selected && "sel", r.primary && "primary", r.hidden && "hidden-actor"].filter(Boolean).join(" ");
      return `<div class="${cls}" data-id="${r.id}" data-key="a:${r.id}" draggable="true">` +
        `<button class="eye" tabindex="-1" title="Show / hide (H)">${icon(r.hidden ? "eyeOff" : "eye")}</button>` +
        `<span class="name" style="padding-left:${pad}px">${tw}<span class="ico">${icon(r.icon)}</span><span class="label">${esc(r.name)}</span>${r.player ? `<span class="badge player" title="Play controls this actor">Player</span>` : ""}${r.template ? `<span class="badge template" title="Not in the world when it starts: Spawn Actor makes copies of it">Template</span>` : ""}${r.locked ? `<span class="lock" title="Locked">${icon("lock")}</span>` : ""}</span>` +
        `<span class="type">${esc(r.type)}</span></div>`;
    }).join("");
    host.innerHTML = html || `<div class="empty dim" style="padding:16px">${o.filter ? "No actor matches" : "The level is empty - add actors from the toolbar or the content drawer"}</div>`;
    $("#outlinerFoot").textContent = `${o.total} actors${o.selected ? ` (${o.selected} selected)` : ""}`;
    const primary = host.querySelector(".primary");
    if (primary && this.lastPrimary !== primary.dataset.id) {
      this.lastPrimary = primary.dataset.id;
      const hr = host.getBoundingClientRect(), rr = primary.getBoundingClientRect();
      if (rr.top < hr.top || rr.bottom > hr.bottom) primary.scrollIntoView({block: "nearest"});
    }
  }

  startRename(id) {
    if (!id) return;
    const row = $(`#outliner .row[data-id="${id}"]`);
    if (!row) { this.engine.command({cmd: "dialog", name: "rename", args: {id}}); return; }
    const label = row.querySelector(".label");
    const old = label.textContent;
    this.renaming = true;
    label.innerHTML = `<input class="rename" value="${esc(old)}" spellcheck="false">`;
    const input = label.firstElementChild;
    input.focus();
    input.select();
    const finish = ok => {
      if (!this.renaming) return;
      this.renaming = false;
      if (ok && input.value.trim() && input.value !== old) this.engine.command({cmd: "rename", id, name: input.value.trim()});
      this.panelKeys.outliner = "";
      this.renderOutliner(this.engine.state().outliner);
    };
    input.addEventListener("keydown", e => { e.stopPropagation(); if (e.key === "Enter") finish(true); if (e.key === "Escape") finish(false); });
    input.addEventListener("blur", () => finish(true));
  }

  startFolderRename(row) {
    const label = row.querySelector(".label"), old = row.dataset.folder;
    this.renaming = true;
    label.innerHTML = `<input class="rename" value="${esc(old)}" spellcheck="false">`;
    const input = label.firstElementChild;
    input.focus();
    input.select();
    const finish = ok => {
      if (!this.renaming) return;
      this.renaming = false;
      if (ok && input.value.trim() && input.value !== old) this.engine.command({cmd: "renameFolder", from: old, to: input.value.trim()});
      this.panelKeys.outliner = "";
      this.renderOutliner(this.engine.state().outliner);
    };
    input.addEventListener("keydown", e => { e.stopPropagation(); if (e.key === "Enter") finish(true); if (e.key === "Escape") finish(false); });
    input.addEventListener("blur", () => finish(true));
  }

  // ---- details and world settings ----------------------------------------------------------------
  renderDetails(s) {
    const d = s.details;
    const key = JSON.stringify([d, s.actors.length, s.textures, s.sounds?.imported, this.detailsFilter]);
    if (key === this.panelKeys.details) return;
    const host = $("#details");
    if ((host.contains(document.activeElement) && document.activeElement.matches("input:not([type=checkbox]):not([type=color]), textarea")) || this.pickingColor(host) || this.slidingIn(host)) {
      // Do not rebuild under the cursor (or under an open colour picker, or a slider a finger holds); refresh when it is done.
      this.pendingDetails = true;
      return;
    }
    this.panelKeys.details = key;
    this.pendingDetails = false;
    if (d.empty) { host.innerHTML = `<div class="empty">${esc(d.empty)}</div>`; return; }
    const ctx = {actors: s.actors, textures: s.textures, sounds: s.sounds};
    const primary = s.outliner.rows.find(r => r.primary);
    let html = `<div class="d-head"><span class="ico">${icon(primary?.icon || "box")}</span>` +
      (d.count === 1 ? `<input class="txt" data-path="name" data-type="text" value="${esc(d.title)}" spellcheck="false" aria-label="Actor name">` : `<span class="count">${esc(d.title)}</span><span class="spacer"></span>`) +
      `<button class="d-add" data-logic title="Open this actor's logic graph (Blueprint)">${icon("logic")}Logic</button><button class="d-add" data-add>${icon("plus")}Add</button></div>`;
    html += `<div class="search d-search"><span data-icon="search">${icon("search")}</span><input data-filter placeholder="Search details" value="${esc(this.detailsFilter || "")}" spellcheck="false"></div>`;
    const filter = (this.detailsFilter || "").toLowerCase();
    for (const sec of d.sections) {
      const fields = sec.fields.filter(f => !filter || (f.label || "").toLowerCase().includes(filter) || sec.label.toLowerCase().includes(filter));
      if (!fields.length) continue;
      html += this.sectionHtml(sec, fields, ctx, !!filter);
    }
    host.innerHTML = html;
    const lb = host.querySelector("[data-logic]");
    if (lb) lb.onclick = () => { this.runCommand({cmd: "logicOpen", owner: primary?.id || 0}); };
    host.querySelector("[data-add]").onclick = e => {
      const r = e.currentTarget.getBoundingClientRect();
      this.openMenu(d.add.map(([type, label]) => ({label, cmd: {cmd: "addComponent", type}})), r.left, r.bottom + 2);
    };
    const fi = host.querySelector("[data-filter]");
    fi.oninput = () => { this.detailsFilter = fi.value; this.renderDetails(this.state); host.querySelector("[data-filter]")?.focus(); const el = host.querySelector("[data-filter]"); if (el) el.setSelectionRange(el.value.length, el.value.length); };
  }

  renderWorld(w) {
    const key = JSON.stringify([w, this.state.textures, this.state.sounds?.imported]);
    if (key === this.panelKeys.world) return;
    const host = $("#worldSettings");
    if ((host.contains(document.activeElement) && document.activeElement.matches("input:not([type=checkbox]):not([type=color])")) || this.pickingColor(host) || this.slidingIn(host)) { this.pendingWorld = true; return; }
    this.panelKeys.world = key;
    this.pendingWorld = false;
    host.innerHTML = w.sections.map(sec => this.sectionHtml(sec, sec.fields, {actors: [], textures: [], sounds: this.state.sounds}, false)).join("");
  }

  sectionHtml(sec, fields, ctx, forceOpen) {
    let body = "";
    for (const f of fields) {
      if (f.group) body += `<div class="grp">${esc(f.group)}</div>`;
      body += this.fieldHtml(f, ctx);
    }
    const closed = sec.closed && !forceOpen;
    return `<div class="sec${closed ? " closed" : ""}" data-sec="${esc(sec.id)}"><div class="sec-head"><span class="tw">${icon("chevron")}</span><span>${esc(sec.label)}</span>` +
      (sec.remove ? `<button class="ph" data-remove='${esc(JSON.stringify(sec.remove))}' title="Remove component">${icon("trash")}</button>` : "") +
      `</div><div class="sec-body">${body}</div></div>`;
  }

  fieldHtml(f, ctx) {
    (this.fieldInfo ??= new Map()).set(f.path, {value: f.value, reset: f.reset, mixed: f.mixed, label: f.label});
    const p = esc(f.path), mixed = f.mixed;
    const attrs = `data-path="${p}" data-type="${f.type}"` + (f.step != null ? ` data-step="${f.step}"` : "") + (f.min != null ? ` data-min="${f.min}"` : "") + (f.max != null ? ` data-max="${f.max}"` : "");
    const num = (v, extra = "", part = -1, partMixed = false) => {
      const shown = partMixed || (mixed && part < 0) ? "" : fmtNum(v, f.type === "integer");
      return `<input class="num${partMixed || (mixed && part < 0) ? " mixed" : ""}" ${attrs} data-part="${part}" value="${shown}" placeholder="${partMixed || mixed ? "Multiple" : ""}" ${extra} spellcheck="false" inputmode="decimal">`;
    };
    let editor = "";
    let scrub = false;
    switch (f.type) {
      case "number":
      case "integer":
        if (f.min != null && f.max != null && (f.slider || (f.max - f.min <= 1 && f.min >= 0))) {
          editor = `<div class="slider-row"><input type="range" ${attrs} min="${f.min}" max="${f.max}" step="${f.step || 0.01}" value="${f.value ?? 0}">${num(f.value)}</div>`;
        } else editor = num(f.value);
        scrub = true;
        break;
      case "vec3": {
        const v = f.value || [0, 0, 0];
        editor = [0, 1, 2].map(i => `<span class="axis ax${i}">${num(v[i], "", i, f.mixedParts?.[i])}</span>`).join("");
        if (f.uniformLock) editor += `<button class="lockbtn${this.uniformScale ? " on" : ""}" data-lock title="Lock proportions">${icon(this.uniformScale ? "lock" : "unlock")}</button>`;
        break;
      }
      case "bool":
        editor = `<input type="checkbox" class="chk${mixed ? " mixed" : ""}" ${attrs} ${f.value && !mixed ? "checked" : ""}>`;
        break;
      case "channels": {
        // One box per collision channel of the level (World Settings: Collision channels), and
        // one for every further bit that is set.
        const bits = (f.value ?? 0) >>> 0, names = f.names || [];
        const shown = [];
        for (let i = 0; i < 32; ++i) if ((names[i] ?? "") !== "" || (i >= names.length && (bits >>> i & 1) && bits !== 0xffffffff)) shown.push(i);
        editor = `<div class="flags channels" data-bits="${bits}">${shown.map(i => `<label><input type="checkbox" class="chk" ${attrs} data-part="${i}" ${bits >>> i & 1 ? "checked" : ""}>${esc(names[i] || tr("Bit") + " " + (i + 1))}</label>`).join("")}</div>`;
        break;
      }
      case "flags3": {
        const v = f.value || [false, false, false];
        editor = `<div class="flags">${["X", "Y", "Z"].map((a, i) => `<label><input type="checkbox" class="chk" ${attrs} data-part="${i}" ${v[i] ? "checked" : ""}>${a}</label>`).join("")}</div>`;
        break;
      }
      case "enum":
        editor = `<select class="sel" ${attrs}>${mixed ? `<option value="" selected>${tr("Multiple values")}</option>` : ""}${(f.choices || []).map(([val, label]) => `<option value="${esc(val)}" ${!mixed && val === f.value ? "selected" : ""}>${esc(tr(label))}</option>`).join("")}</select>`;
        break;
      case "color": {
        const hex = typeof f.value === "string" ? f.value : "#ffffff";
        editor = `<div class="color"><button class="swatch" type="button" data-swatch style="background:${esc(hex)}" aria-label="${esc(tr("Pick a colour"))}"></button><input class="txt" ${attrs} data-hex value="${mixed ? "" : esc(hex)}" placeholder="${mixed ? "Multiple" : ""}" spellcheck="false"></div>`;
        break;
      }
      case "actor": {
        const opts = [`<option value="0">${tr("World (fixed point)")}</option>`].concat(ctx.actors.map(([id, name]) => `<option value="${id}" ${id === f.value ? "selected" : ""}>${esc(name)}</option>`));
        editor = `<select class="sel" ${attrs}>${opts.join("")}</select>`;
        break;
      }
      case "texture": {
        const opts = [`<option value="">${tr("None")}</option>`].concat(ctx.textures.map(t => `<option value="${esc(t.id)}" ${t.id === f.value ? "selected" : ""}>${esc(t.name)}</option>`));
        editor = `<select class="sel" ${attrs}>${opts.join("")}</select><button class="ph" data-import-texture title="Import an image">${icon("plus")}</button>`;
        break;
      }
      case "sound": {
        const snd = ctx.sounds || {builtin: [], imported: []};
        const opt = (id, label) => `<option value="${esc(id)}" ${id === f.value ? "selected" : ""}>${esc(label)}</option>`;
        let opts = (f.auto ? opt("auto", tr("Automatic")) : "") + opt("", tr("None"));
        if (snd.imported?.length) opts += `<optgroup label="${tr("Imported")}">${snd.imported.map(x => opt(x.id, x.name)).join("")}</optgroup>`;
        const groups = new Map();
        for (const b of snd.builtin || []) { if (!groups.has(b.category)) groups.set(b.category, []); groups.get(b.category).push(b); }
        for (const [cat, list] of groups) opts += `<optgroup label="${esc(tr(cat))}">${list.map(b => opt(b.id, tr(b.name) + (b.loop ? ` (${tr("loop")})` : ""))).join("")}</optgroup>`;
        const known = f.value == null || f.value === "" || f.value === "auto" || (snd.builtin || []).some(b => b.id === f.value) || (snd.imported || []).some(x => x.id === f.value);
        if (!known && !mixed) opts += opt(f.value, tr(`Missing: ${f.value}`));
        if (mixed) opts = `<option value="__mixed" selected>${tr("Multiple values")}</option>` + opts;
        editor = `<select class="sel" ${attrs}>${opts}</select><button class="ph" data-preview-sound="${p}" title="Preview">${icon("play")}</button>`;
        break;
      }
      case "info":
        editor = `<span class="info">${esc(f.value)}</span>`;
        break;
      case "action":
        return `<div class="f"><label></label><div class="v"><button class="btn small" type="button" data-details-action="${esc(f.action)}">${esc(tr(f.label))}</button></div><span></span></div>`;
      case "tags":
      case "text":
      default:
        editor = `<input class="txt${mixed ? " mixed" : ""}" ${attrs} value="${mixed ? "" : esc(f.value ?? "")}" placeholder="${mixed ? "Multiple values" : f.type === "tags" ? "comma, separated" : ""}" spellcheck="false">`;
        break;
    }
    const unit = f.unit ? ` <span class="dim">(${esc(f.unit)})</span>` : "";
    const canReset = f.reset != null && JSON.stringify(f.value) !== JSON.stringify(f.reset);
    const reset = f.reset != null ? `<button class="reset${canReset ? " show" : ""}" data-reset='${esc(JSON.stringify(f.reset))}' data-path="${p}" title="Reset to default">${icon("reset")}</button>` : "<span></span>";
    return `<div class="f"><label class="${scrub ? "scrub" : ""}" data-scrub="${scrub ? p : ""}" title="${esc(f.label)}${f.unit ? ` (${esc(f.unit)})` : ""}">${esc(f.label)}${unit}</label><div class="v">${editor}</div>${reset}</div>`;
  }

  // A button of the details panel (a field of type "action"). "trainDuck" (Details › Weight and centre of mass): the
  // Lehrer, set to train a fresh network on mag for the selected duck as it is set here - its robot's servos (the built
  // duck's are mag's hd1910-chris), its weight, its head and where that sits; for the gait it walks in (alpha: walking,
  // velstand: the one network). Start is the user's.
  detailsAction(action) {
    if (action !== "trainDuck") return;
    const fields = new Map();
    for (const sec of this.state?.details?.sections || []) for (const f of sec.fields || []) fields.set(f.path, f.value);
    const servos = fields.get("components.controller.servos") || "xl330", gait = fields.get("components.controller.gait");
    const g = path => Number.isFinite(fields.get(path)) ? fields.get(path) / 1000 : null;
    this.runCommand({cmd: "trainer", open: true});
    this.trainer.useRobot({servo: servos === "hd1910-heavy" ? "hd1910-chris" : servos, mass: g("duck.mass"), toes: null, head: g("duck.head"),
      headForward: g("duck.headForward"), headUp: g("duck.headUp"), task: gait === "velstand" ? "velstand" : "velocity", fresh: true});
  }

  // The colour picker is the editor's own (openColorPicker): the same on every device, and every colour on the way
  // applies at once - a phone's own picker reports only the colour one confirms. While it is open (from the press on
  // the swatch until Done, Esc or a press anywhere else) the panel holding the swatch is not rebuilt; the whole
  // session is one undo step.
  pickingColor(host) {
    const el = this.colorPicker;
    return !!el && el.isConnected && host.contains(el);
  }

  endColorPick() {
    if (!this.colorPicker) return;
    this.colorPicker = null;
    const close = this.colorPopClose;
    this.colorPopClose = null;
    close?.();
    this.endTxn?.();
    if (this.state && this.pendingDetails) { this.panelKeys.details = ""; this.renderDetails(this.state); }
    if (this.state && this.pendingWorld) { this.panelKeys.world = ""; this.renderWorld(this.state.world); }
  }

  // A slider a finger holds has no focus (a touch gives it none), so the rule "no rebuild under the focused input"
  // does not hold the panel: its first step rebuilt the panel, the slider was another element and the drag was over
  // after one value (measured on a phone-size page, 24.12.2026). While a slider is held its panel is not rebuilt;
  // it is brought up to date when the pointer is up.
  slidingIn(host) {
    const el = this.sliding;
    return !!el && el.isConnected && host.contains(el);
  }

  endSlide() {
    if (!this.sliding) return;
    // (after the slider's own change event, which ends the drag's undo step)
    setTimeout(() => {
      this.sliding = null;
      if (this.state && this.pendingDetails) { this.panelKeys.details = ""; this.renderDetails(this.state); }
      if (this.state && this.pendingWorld) { this.panelKeys.world = ""; this.renderWorld(this.state.world); }
    }, 0);
  }

  /** The picker beside a swatch: a field of saturation and value, a strip of hues, the hex text, the colours one took
   *  last and a few to start from. `onColor(hex)` with every colour on the way (a drag: many), `onClose()` once. */
  openColorPicker(swatch, start, onColor, onClose) {
    const clamp01 = x => Math.min(1, Math.max(0, x));
    const toHsv = hex => {
      const n = parseInt(hex.slice(1), 16), r = (n >> 16 & 255) / 255, g = (n >> 8 & 255) / 255, b = (n & 255) / 255;
      const max = Math.max(r, g, b), d = max - Math.min(r, g, b);
      const h = d === 0 ? 0 : max === r ? ((g - b) / d + 6) % 6 : max === g ? (b - r) / d + 2 : (r - g) / d + 4;
      return {h: h * 60, s: max === 0 ? 0 : d / max, v: max};
    };
    const toHex = ({h, s, v}) => {
      const f = n => { const k = (n + h / 60) % 6; return v - v * s * Math.max(0, Math.min(k, 4 - k, 1)); };
      return "#" + [f(5), f(3), f(1)].map(x => Math.round(x * 255).toString(16).padStart(2, "0")).join("");
    };
    const recentKey = "kern-studio.colors.v1";
    let recent = [];
    try { recent = JSON.parse(localStorage.getItem(recentKey) || "[]").filter(c => /^#[0-9a-f]{6}$/.test(c)).slice(0, 8); } catch { /* none kept */ }
    const presets = ["#ffffff", "#c8c8cc", "#808080", "#202022", "#000000", "#e5484d", "#f76b15", "#ffc53d", "#46a758", "#12a594", "#2f7de1", "#6e56cf", "#d6409f", "#8d6e4b", "#d9c7a3", "#a8c4d9"];
    const pop = document.createElement("div");
    pop.className = "colorpop";
    const chips = list => list.map(c => `<button type="button" class="cp-chip" data-chip="${c}" style="background:${c}" aria-label="${c}"></button>`).join("");
    pop.innerHTML = `<div class="cp-sv"><div class="cp-sv-thumb"></div></div>` +
      `<input class="cp-hue" type="range" min="0" max="360" step="1" aria-label="${esc(tr("Hue"))}">` +
      `<div class="cp-row"><span class="cp-now"></span><input class="txt cp-hex" spellcheck="false" maxlength="7" aria-label="Hex"><button type="button" class="btn small primary cp-done">${esc(tr("Done"))}</button></div>` +
      (recent.length ? `<div class="cp-chips cp-recent">${chips(recent)}</div>` : "") + `<div class="cp-chips">${chips(presets)}</div>`;
    document.body.append(pop);
    const sv = pop.querySelector(".cp-sv"), thumb = pop.querySelector(".cp-sv-thumb"), hue = pop.querySelector(".cp-hue"), hexEl = pop.querySelector(".cp-hex"), now = pop.querySelector(".cp-now");
    let hsv = toHsv(/^#[0-9a-f]{6}$/i.test(start) ? start.toLowerCase() : "#ffffff"), last = null;
    const show = (typed = false) => {
      const hex = toHex(hsv);
      sv.style.background = `linear-gradient(to top, #000, rgba(0,0,0,0)), linear-gradient(to right, #fff, hsl(${hsv.h} 100% 50%))`;
      thumb.style.left = `${hsv.s * 100}%`;
      thumb.style.top = `${(1 - hsv.v) * 100}%`;
      thumb.style.background = now.style.background = hex;
      hue.value = String(Math.round(hsv.h));
      if (!typed) hexEl.value = hex;
      return hex;
    };
    const take = (typed = false) => { const hex = show(typed); if (hex !== last) { last = hex; onColor(hex); } };
    show();
    last = toHex(hsv);
    const first = last;
    const at = e => { const r = sv.getBoundingClientRect(); hsv.s = clamp01((e.clientX - r.left) / r.width); hsv.v = 1 - clamp01((e.clientY - r.top) / r.height); take(); };
    sv.addEventListener("pointerdown", e => { e.preventDefault(); sv.setPointerCapture(e.pointerId); at(e); });
    sv.addEventListener("pointermove", e => { if (sv.hasPointerCapture(e.pointerId)) at(e); });
    hue.addEventListener("input", () => { hsv.h = +hue.value; take(); });
    hexEl.addEventListener("input", () => {
      let v = hexEl.value.trim();
      if (/^[0-9a-f]{6}$/i.test(v)) v = "#" + v;
      if (/^#[0-9a-f]{6}$/i.test(v)) { hsv = toHsv(v.toLowerCase()); take(true); }
    });
    hexEl.addEventListener("keydown", e => { e.stopPropagation(); if (e.key === "Enter" || e.key === "Escape") this.endColorPick(); });
    pop.addEventListener("click", e => {
      const chip = e.target.closest("[data-chip]");
      if (chip) { hsv = toHsv(chip.dataset.chip); take(); }
      else if (e.target.closest(".cp-done")) this.endColorPick();
    });
    // (beside the swatch where there is room, else over the panel's lower edge: a phone's sheet)
    const r = swatch.getBoundingClientRect(), w = pop.offsetWidth, h = pop.offsetHeight, m = 8;
    pop.style.left = `${Math.max(m, Math.min(innerWidth - w - m, r.left))}px`;
    pop.style.top = `${r.bottom + m + h <= innerHeight ? r.bottom + m : Math.max(m, r.top - h - m)}px`;
    const esc2 = e => { if (e.key === "Escape") { e.stopPropagation(); this.endColorPick(); } };
    document.addEventListener("keydown", esc2, true);
    this.colorPopClose = () => {
      document.removeEventListener("keydown", esc2, true);
      pop.remove();
      if (last !== first) {
        try { localStorage.setItem(recentKey, JSON.stringify([last, ...recent.filter(c => c !== last)].slice(0, 8))); } catch { /* not kept */ }
      }
      onClose();
    };
  }

  initProps(host) {
    // One continuous interaction (scrub, slider drag, colour picker) carries one transaction token:
    // the engine merges its edits into a single undo step. Typed values and clicks are steps of their own.
    this.txn = null;
    this.txnSerial = 0;
    const beginTxn = kind => (this.txn ??= `${kind}-${++this.txnSerial}`);
    const endTxn = () => { this.txn = null; };
    this.beginTxn = beginTxn;
    this.endTxn = endTxn;
    const set = (path, value) => {
      const cmd = path.startsWith("world.") || path === "level.name" ? {cmd: "setWorld", path, value} : {cmd: "set", path, value};
      if (this.txn) cmd.transaction = this.txn;
      this.engine.command(cmd);
    };
    this.setProp = set;
    const vecOf = el => [...el.closest(".v").querySelectorAll(".num")].map(i => (i.value === "" ? null : evalNumber(i.value)));
    const commit = el => {
      const path = el.dataset.path, type = el.dataset.type;
      if (!path) return;
      if (type === "vec3") {
        const part = +el.dataset.part, field = this.fieldByPath(path);
        let v = vecOf(el);
        const base = field?.value || [0, 0, 0];
        if (this.uniformScale && el.closest(".v").querySelector("[data-lock]") && v[part] != null && base[part]) {
          const k = v[part] / base[part];
          v = base.map((b, i) => (i === part ? v[part] : b * k));
        }
        v = v.map((n, i) => (n == null || !isFinite(n) ? base[i] : n));
        set(path, v);
      } else if (type === "number" || type === "integer") {
        const n = evalNumber(el.value);
        if (el.value.trim() === "" || !isFinite(n)) return;
        set(path, type === "integer" ? Math.round(n) : n);
      } else if (type === "bool") set(path, el.checked);
      else if (type === "channels") {
        // (the boxes shown change their bits; every other bit stays as it is)
        const box = el.closest(".flags");
        let bits = +box.dataset.bits >>> 0;
        for (const i of box.querySelectorAll("input")) bits = (i.checked ? bits | (1 << +i.dataset.part) : bits & ~(1 << +i.dataset.part)) >>> 0;
        set(path, bits);
      }
      else if (type === "flags3") set(path, [...el.closest(".flags").querySelectorAll("input")].map(i => i.checked));
      else if (type === "enum") { if (el.value !== "") set(path, el.value); }
      else if (type === "actor") set(path, +el.value);
      else if (type === "texture") set(path, el.value);
      else if (type === "sound") { if (el.value !== "__mixed") set(path, el.value); }
      else if (type === "color") {
        let v = el.value.trim();
        if (/^[0-9a-f]{6}$/i.test(v)) v = "#" + v;
        if (/^#[0-9a-f]{6}$/i.test(v)) set(path, v.toLowerCase());
      } else set(path, el.value);
    };
    host.addEventListener("change", e => {
      const el = e.target;
      if (el.matches("[data-filter]")) return;
      if (el.type === "range") { const n = el.closest(".slider-row").querySelector(".num"); n.value = fmtNum(+el.value); }
      commit(el);
      if (el.type === "range") endTxn();  // the drag is over
    });
    host.addEventListener("click", e => {
      const swatch = e.target.closest?.("[data-swatch]");
      if (!swatch) return;
      if (this.colorPicker === swatch) { this.endColorPick(); return; }   // (a second press on it closes its picker)
      this.endColorPick();
      this.colorPicker = swatch;
      const hex = swatch.closest(".color").querySelector("[data-hex]");
      this.openColorPicker(swatch, hex.value, c => { beginTxn("color"); hex.value = c; swatch.style.background = c; commit(hex); }, endTxn);
    });
    host.addEventListener("input", e => {
      const el = e.target;
      if (el.type === "range") { beginTxn("slider"); el.closest(".slider-row").querySelector(".num").value = fmtNum(+el.value); commit(el); }
    });
    host.addEventListener("keydown", e => {
      const el = e.target;
      if (!el.matches("input")) return;
      e.stopPropagation();
      if (e.key === "Enter") { el.blur(); }
      else if (e.key === "Escape") { this.panelKeys.details = this.panelKeys.world = ""; el.blur(); }
      else if ((e.key === "ArrowUp" || e.key === "ArrowDown") && el.classList.contains("num")) {
        const step = (+el.dataset.step || (el.dataset.type === "integer" ? 1 : 0.1)) * (e.shiftKey ? 10 : 1) * (e.ctrlKey ? 0.1 : 1);
        const n = (evalNumber(el.value) || 0) + (e.key === "ArrowUp" ? step : -step);
        el.value = fmtNum(n, el.dataset.type === "integer");
        commit(el);
        e.preventDefault();
      }
    });
    host.addEventListener("focusout", e => {
      const el = e.target;
      if (el.matches("input.num, input.txt") && !el.matches("[data-filter]") && el.dataset.dirty) { delete el.dataset.dirty; commit(el); }
      setTimeout(() => {
        if (host.contains(document.activeElement)) return;
        if (this.pendingDetails) { this.panelKeys.details = ""; this.renderDetails(this.state); }
        if (this.pendingWorld) { this.panelKeys.world = ""; this.renderWorld(this.state.world); }
      }, 0);
    });
    host.addEventListener("input", e => { if (e.target.matches("input.num, input.txt")) e.target.dataset.dirty = "1"; });
    host.addEventListener("click", e => {
      const head = e.target.closest(".sec-head");
      const rm = e.target.closest("[data-remove]");
      if (rm) { const r = JSON.parse(rm.dataset.remove); this.engine.command({cmd: "removeComponent", type: r.type, index: r.index}); return; }
      if (head) { const sec = head.parentElement; sec.classList.toggle("closed"); this.engine.command({cmd: "section", id: sec.dataset.sec, closed: sec.classList.contains("closed")}); return; }
      const reset = e.target.closest("[data-reset]");
      if (reset) { set(reset.dataset.path, JSON.parse(reset.dataset.reset)); return; }
      const act = e.target.closest("[data-details-action]");
      if (act) { this.detailsAction(act.dataset.detailsAction); return; }
      const lock = e.target.closest("[data-lock]");
      if (lock) { this.uniformScale = !this.uniformScale; lock.classList.toggle("on", this.uniformScale); lock.innerHTML = icon(this.uniformScale ? "lock" : "unlock"); return; }
      if (e.target.closest("[data-import-texture]")) $("#fileTexture").click();
      const pv = e.target.closest("[data-preview-sound]");
      if (pv) {
        const sel = pv.parentElement.querySelector("select");
        let value = sel?.value;
        if (value === "auto") value = this.autoSound(pv.dataset.previewSound);
        if (value && value !== "__mixed") this.engine.command({cmd: "previewSound", sound: value});
      }
    });
    // Scrubbing: drag a numeric label (or an unfocused number box) sideways.
    host.addEventListener("pointerdown", e => {
      const label = e.target.closest("label[data-scrub]:not([data-scrub=''])");
      const box = e.target.closest("input.num");
      if (!label && !(box && document.activeElement !== box)) return;
      const input = label ? label.parentElement.querySelector("input.num") : box;
      if (!input) return;
      this.scrub = {input, x: e.clientX, start: evalNumber(input.value) || 0, moved: false, id: e.pointerId, el: label || box};
      (label || box).setPointerCapture(e.pointerId);
      if (box) e.preventDefault();
    });
    host.addEventListener("pointermove", e => {
      const s = this.scrub;
      if (!s || e.pointerId !== s.id) return;
      const dx = e.clientX - s.x;
      if (!s.moved && Math.abs(dx) < 3) return;
      if (!s.moved) beginTxn("scrub");
      s.moved = true;
      const step = (+s.input.dataset.step || (s.input.dataset.type === "integer" ? 1 : 0.1)) * (e.shiftKey ? 10 : 1) * (e.ctrlKey || e.metaKey ? 0.1 : 1);
      let n = s.start + Math.round(dx / 2) * step;
      if (s.input.dataset.min != null) n = Math.max(+s.input.dataset.min, n);
      if (s.input.dataset.max != null) n = Math.min(+s.input.dataset.max, n);
      s.input.value = fmtNum(n, s.input.dataset.type === "integer");
      commit(s.input);
    });
    host.addEventListener("pointerup", e => {
      const s = this.scrub;
      if (!s || e.pointerId !== s.id) return;
      this.scrub = null;
      if (s.moved) endTxn();
      if (!s.moved && s.el === s.input) { s.input.focus(); s.input.select(); }
    });
    host.addEventListener("pointercancel", e => {
      if (this.scrub && e.pointerId === this.scrub.id) { this.scrub = null; endTxn(); }
    });
  }

  fieldByPath(path) {
    for (const sec of [...(this.state.details.sections || []), ...(this.state.world.sections || [])])
      for (const f of sec.fields) if (f.path === path) return f;
    return null;
  }

  liveTransform(t) {
    const host = $("#details");
    for (const [key, path] of [["position", "transform.position"], ["rotation", "transform.rotation"], ["scale", "transform.scale"]]) {
      const inputs = host.querySelectorAll(`input.num[data-path="${path}"]`);
      inputs.forEach((el, i) => { if (document.activeElement !== el) el.value = fmtNum(t[key][i]); });
    }
  }

  // ---- drawer ---------------------------------------------------------------------------
  toggleDrawer(tab) {
    this.bpRestoreDrawer = false;   // (what one does with the drawer oneself counts - see bpOpen)
    const d = $("#drawer");
    // The status bar's two buttons (and Ctrl+Space, Window > Output Log) work alike: each shows its side of the
    // drawer - the content, the log - and puts the drawer away when that side is already the one shown.
    const showing = d.hidden ? "" : this.dtab === "log" ? "log" : "content";
    if (tab === false) d.hidden = true;
    else if (tab === "log") { d.hidden = showing === "log"; if (!d.hidden) this.drawerTab("log"); }
    else if (typeof tab === "string") { d.hidden = false; this.drawerTab(tab); }
    else { d.hidden = showing === "content"; if (!d.hidden && this.dtab === "log") this.drawerTab(this.contentTab || "place"); }
    // (one sheet at a time on a phone: the drawer puts the panels away - a Lehrer's sheet folds to its head)
    if (!d.hidden && $("#app").classList.contains("compact")) this.setPanels?.(false);
    $("#drawerBtn").classList.toggle("on", !d.hidden && this.dtab !== "log");
    $("#logBtn").classList.toggle("on", !d.hidden && this.dtab === "log");
    this.saveLayout();
  }

  drawerTab(tab) {
    this.dtab = tab;
    if (tab !== "log") this.contentTab = tab;   // (the content side's tab: where Content Drawer comes back to)
    for (const t of $$("#drawer .tab")) t.classList.toggle("active", t.dataset.dtab === tab);
    $("#placePane").hidden = tab !== "place";
    $("#bpPane").hidden = tab !== "blueprints";
    $("#materialPane").hidden = tab !== "materials";
    $("#texturePane").hidden = tab !== "textures";
    $("#soundPane").hidden = tab !== "sounds";
    $("#logPane").hidden = tab !== "log";
    $("#drawerBtn").classList.toggle("on", tab !== "log");
    $("#logBtn").classList.toggle("on", tab === "log");
    if (tab === "log") { const b = $(".drawer-body"); b.scrollTop = b.scrollHeight; }
  }

  renderCatalog() {
    if (!this.catalog) return;
    const q = ($("#drawerFilter").value || "").toLowerCase();
    $("#placePane").innerHTML = this.catalog.map(g => {
      const items = g.items.filter(it => !q || it.label.toLowerCase().includes(q) || it.help.toLowerCase().includes(q));
      if (!items.length) return "";
      return `<div class="cat-group"><h4>${esc(g.label)}</h4><div class="cat-items">${items.map(it =>
        `<div class="tile" draggable="true" data-item="${esc(it.id)}" title="${esc(it.help)} - drag into a viewport or click"><div class="ti">${icon(it.icon)}</div><span>${esc(it.label)}</span></div>`).join("")}</div></div>`;
    }).join("");
    const pane = $("#placePane");
    if (!pane.dataset.wired) {
      pane.dataset.wired = "1";
      pane.addEventListener("dragstart", e => {
        const t = e.target.closest(".tile");
        if (!t) return;
        e.dataTransfer.setData("text/x-kern-actor", t.dataset.item);
        e.dataTransfer.effectAllowed = "copy";
      });
      pane.addEventListener("click", e => {
        const t = e.target.closest(".tile");
        if (t) this.engine.command({cmd: "spawn", item: t.dataset.item});
      });
    }
  }

  // ---- the standard materials in the Content Drawer -------------------------------------------
  // game::material_presets: a ball of each, drawn from its colour, roughness, metalness, emission and opacity. Dragged
  // onto an actor in a viewport it is put on that actor; a click or tap puts it on the selection.
  renderMaterials() {
    if (!this.materials) return;
    const q = ($("#drawerFilter").value || "").toLowerCase();
    const ball = m => {
      // (a light from the upper left: the highlight is small and bright on a smooth surface, wide and faint on a
      // rough one; a metal's is its own colour)
      const smooth = 1 - m.roughness, glint = m.metalness ? m.color : "#ffffff";
      const light = `radial-gradient(circle at 34% 28%, color-mix(in srgb, ${glint} ${Math.round(35 + 60 * smooth)}%, ${m.color}) 0, ${m.color} ${Math.round(18 + 34 * m.roughness)}%, color-mix(in srgb, ${m.color} ${m.metalness ? 30 : 45}%, #000) 100%)`;
      const glow = m.emissive ? `box-shadow: 0 0 10px 1px ${m.emissive};` : "";
      return `<div class="mat-ball" style="background:${light};opacity:${m.opacity < 1 ? 0.35 + 0.65 * m.opacity : 1};${glow}"></div>`;
    };
    $("#materialPane").innerHTML = this.materials.map(g => {
      const items = g.items.filter(m => !q || m.label.toLowerCase().includes(q) || g.label.toLowerCase().includes(q));
      if (!items.length) return "";
      return `<div class="cat-group"><h4>${esc(tr(g.label))}</h4><div class="cat-items">${items.map(m =>
        `<div class="tile mat" draggable="true" data-material="${esc(m.id)}" title="${esc(m.label)} - ${esc(tr("drag onto an actor, or click to put it on the selection"))}">${ball(m)}<span>${esc(m.label)}</span></div>`).join("")}</div></div>`;
    }).join("");
    const pane = $("#materialPane");
    if (pane.dataset.wired) return;
    pane.dataset.wired = "1";
    // Mobile browsers need a direct drag gesture. Only the ball captures it:
    // swiping a label or gap still scrolls the drawer.
    let drag = null, suppressClick = false;
    pane.addEventListener("pointerdown", e => {
      if (drag || !e.isPrimary || e.button !== 0) return;
      suppressClick = false;
      const ball = e.target.closest(".mat-ball");
      if (!ball || e.pointerType === "mouse") return;
      drag = {id: e.pointerId, x: e.clientX, y: e.clientY, ball, material: ball.closest(".tile").dataset.material};
      ball.setPointerCapture(e.pointerId);
    });
    const target = e => {
      const el = document.elementFromPoint(e.clientX, e.clientY);
      return el?.closest(".vp-bar") ? null : el?.closest("#viewports .vp");
    };
    pane.addEventListener("pointermove", e => {
      if (!drag || drag.id !== e.pointerId) return;
      if (!drag.ghost) {
        if (Math.hypot(e.clientX - drag.x, e.clientY - drag.y) < 7) return;
        suppressClick = true;
        drag.ghost = drag.ball.cloneNode(true);
        drag.ghost.classList.add("mat-drag");
        document.body.append(drag.ghost);
      }
      drag.ghost.style.transform = `translate(${e.clientX - 18}px,${e.clientY - 55}px)`;
      drag.view?.classList.remove("drop");
      drag.view = target(e);
      drag.view?.classList.add("drop");
    });
    const end = e => {
      if (!drag || (e.pointerId != null && drag.id !== e.pointerId)) return;
      const d = drag;
      drag = null;
      d.ghost?.remove();
      d.view?.classList.remove("drop");
      if (e.type !== "pointerup" || !d.ghost) return;
      const el = target(e);
      if (!el) return;
      const viewport = Number(el.dataset.index), rect = el.getBoundingClientRect();
      this.engine.command({cmd: "activeViewport", viewport});
      this.putMaterial(d.material, {viewport, x: e.clientX - rect.left, y: e.clientY - rect.top});
    };
    for (const type of ["pointerup", "pointercancel", "lostpointercapture"]) pane.addEventListener(type, end);
    window.addEventListener("blur", end);
    pane.addEventListener("contextmenu", e => { if (drag) e.preventDefault(); });
    pane.addEventListener("dragstart", e => {
      if (drag) { e.preventDefault(); return; }
      const t = e.target.closest(".tile");
      if (!t) return;
      e.dataTransfer.setData("text/x-kern-material", t.dataset.material);
      e.dataTransfer.effectAllowed = "copy";
    });
    pane.addEventListener("click", e => {
      const t = e.target.closest(".tile");
      if (suppressClick && e.detail) { suppressClick = false; return; }
      if (t) this.putMaterial(t.dataset.material);
    });
  }

  /** One of the standard materials onto the selection, or - `where`: a viewport and a place in it - onto the actor
   *  there. What cannot be is said (nothing selected, nothing with a mesh). */
  putMaterial(material, where = null) {
    const r = this.engine.command({cmd: "applyMaterial", material, ...(where || {})});
    this.flushUi();
    if (!r.ok) this.toast(`Material: ${tr(r.error)}`);
    return r;
  }

  // ---- the project's Blueprints in the Content Drawer ---------------------------------------
  // As Unreal's Content Browser: the program Blueprints of the project (kern/docs/project.md) as assets in their
  // folders - a double-click opens one in the Blueprint editor (its graphs, and its C++: the same thing in its second
  // notation), the context menu renames, copies, moves and deletes it; a tile dragged onto a folder moves it there.
  // Every change is a project command and a step of the undo history; Save Project writes them to the .kproject.
  bpKind(b) { return b.library ? "Function Library" : b.implements ? "Blueprint · " + b.implements : "Blueprint"; }

  /** The folders: every folder a Blueprint is in, their parents ("a/b" is in "a") and the new ones not yet used. */
  bpFolders(list) {
    const all = new Set(this.bpNewFolders || []);
    for (const b of list) for (let f = b.folder || ""; f; f = f.includes("/") ? f.slice(0, f.lastIndexOf("/")) : "") all.add(f);
    return [...all].sort((a, b) => a.localeCompare(b));
  }

  renderBlueprints(p) {
    if (!p) return;
    const list = p.blueprints || [];
    const q = ($("#drawerFilter").value || "").trim().toLowerCase();
    const folders = this.bpFolders(list);
    if (this.bpFolder != null && !folders.includes(this.bpFolder) && this.bpFolder !== "") this.bpFolder = null;
    const at = this.bpFolder;   // null: all; "": the ones in no folder; else a folder
    const key = JSON.stringify([list, p.dirty, q, at, folders, this.bpRenaming, this.bpFolderRenaming, $("#app")?.classList.contains("compact")]);   // (the selection: bpSelect, without drawing anew)
    if (key === this.panelKeys.blueprints) return;
    this.panelKeys.blueprints = key;
    const pane = $("#bpPane");
    const count = f => list.filter(b => (b.folder || "") === f || (b.folder || "").startsWith(f + "/")).length;
    const depth = f => f.split("/").length - 1, leaf = f => f.slice(f.lastIndexOf("/") + 1);
    const narrow = $("#app")?.classList.contains("compact");   // (the folders: a choice in the bar, named there too)
    const nav = `<div class="bp-frow${at == null ? " on" : ""}" data-folder-all>${icon("blueprint")}<span>All Blueprints</span><em>${list.length}</em></div>` +
      folders.map(f => `<div class="bp-frow${at === f ? " on" : ""}" data-folder="${esc(f)}" style="padding-left:${10 + depth(f) * 14}px" title="${esc(f)} - right-click: rename, new folder in it">${icon("folder")}${this.bpFolderRenaming === f && !narrow ? `<input class="bp-frename" value="${esc(leaf(f))}" spellcheck="false">` : `<span>${esc(leaf(f))}</span>`}<em>${count(f)}</em></div>`).join("") +
      (list.some(b => !b.folder) && folders.length ? `<div class="bp-frow${at === "" ? " on" : ""}" data-folder="">${icon("folder")}<span class="dim">(no folder)</span><em>${list.filter(b => !b.folder).length}</em></div>` : "") +
      `<button class="bp-newfolder" data-bp-newfolder>${icon("folderPlus")}<span>New Folder</span></button>`;
    // what the grid shows: a search - every Blueprint that matches; a folder - its Blueprints and its subfolders
    const shown = list.filter(b => q ? (b.name.toLowerCase().includes(q) || (b.folder || "").toLowerCase().includes(q) || this.bpKind(b).toLowerCase().includes(q))
                                      : at == null || (b.folder || "") === at).sort((a, b) => a.name.localeCompare(b.name));
    const subs = q || at == null ? [] : folders.filter(f => f.startsWith(at ? at + "/" : "") && depth(f) === (at ? depth(at) + 1 : 0) && f !== at);
    const tile = b => {
      const renaming = this.bpRenaming === b.name;
      return `<div class="bp-tile${b.library ? " lib" : ""}${this.bpSel === b.name ? " bp-on" : ""}${b.open ? " open" : ""}" draggable="${renaming ? "false" : "true"}" tabindex="0" data-bp="${esc(b.name)}"
        title="${esc(b.name)} - ${esc(this.bpKind(b))}, ${b.functions} functions, ${b.nodes} nodes${b.folder ? " - in " + esc(b.folder) : ""}. Double-click: open in the Blueprint editor">
        <div class="bp-thumb">${icon(b.library ? "library" : "blueprint")}${b.open ? '<i class="bp-dot" title="Open in the Blueprint editor"></i>' : ""}</div>
        ${renaming ? `<input class="bp-rename" value="${esc(b.name)}" spellcheck="false">` : `<span class="bp-name">${esc(b.name)}</span>`}
        <span class="bp-kind">${esc(this.bpKind(b))}</span><span class="bp-meta">${b.functions} ƒ · ${b.nodes} nodes</span></div>`;
    };
    const where = q ? `Search: “${esc(q)}”` : at == null ? "All Blueprints" : at === "" ? "(no folder)" : esc(at).split("/").join(" › ");
    const grid = subs.map(f => `<div class="bp-tile folder" data-folder="${esc(f)}" title="${esc(f)} - double-click: open"><div class="bp-thumb">${icon("folder")}</div><span class="bp-name">${esc(leaf(f))}</span><span class="bp-kind">Folder</span><span class="bp-meta">${count(f)} Blueprints</span></div>`).join("") +
      shown.map(tile).join("");
    const hadFocus = pane.contains(document.activeElement) && !document.activeElement.matches(".bp-rename");
    pane.innerHTML = `<div class="bp-browser"><nav class="bp-folders">${nav}</nav><div class="bp-main">
      <div class="bp-bar"><button class="btn" data-bp-add>${icon("plus")}<span>Add</span></button>
        ${narrow && this.bpFolderRenaming != null ? `<input class="bp-frename bp-fbar" value="${esc(leaf(this.bpFolderRenaming))}" spellcheck="false">` : ""}<select class="bp-fselect" title="Folder"${narrow && this.bpFolderRenaming != null ? " hidden" : ""}>${[["\u0001", tr("All Blueprints")], ...folders.map(f => [f, f.split("/").join(" › ")]), ...(list.some(b => !b.folder) && folders.length ? [["", tr("(no folder)")]] : [])]
          .map(([v, l]) => `<option value="${esc(v)}"${(at == null ? "\u0001" : at) === v ? " selected" : ""}>${esc(l)}</option>`).join("")}</select><span class="bp-where">${where}</span><span class="dim">${shown.length} ${shown.length === 1 ? "item" : "items"}</span>
        <span class="spacer"></span><span class="dim bp-hint">Double-click opens · right-click for more · drag onto a folder moves</span>
        <button class="btn" data-bp-save title="Save Project: the .kproject with its Blueprints"${p.dirty ? "" : " disabled"}>${icon("save")}<span>Save Project${p.dirty ? " *" : ""}</span></button></div>
      <div class="bp-grid">${grid || `<div class="empty dim">${!list.length ? "The project has no Blueprints yet - Add makes one" : q ? "No Blueprint matches" : narrow ? "An empty folder: a Blueprint's menu (long press) › Move to, or Add makes one here" : "An empty folder: drag Blueprints onto it, or Add makes one here"}</div>`}</div></div></div>`;
    if (hadFocus && this.bpSel != null) pane.querySelector(`.bp-tile[data-bp="${CSS.escape(this.bpSel)}"]`)?.focus();
    const finput = pane.querySelector(".bp-frename");
    if (finput) {
      finput.focus();
      finput.select();
      const done = ok => {
        if (this.bpFolderRenaming == null) return;
        const from = this.bpFolderRenaming, name = finput.value.trim().replace(/\//g, "-");
        this.bpFolderRenaming = null;
        const to = (from.includes("/") ? from.slice(0, from.lastIndexOf("/") + 1) : "") + name;
        if (ok && name && to !== from) {
          if (this.bpNewFolders?.has(from) && !this.state.project.blueprints.some(b => (b.folder || "") === from || (b.folder || "").startsWith(from + "/"))) {
            this.bpNewFolders.delete(from);   // (a folder the page holds: nothing of the project is in it yet)
            this.bpNewFolders.add(to);
          } else if (!this.projectCommand({cmd: "projectFolder", from, to})?.ok) { this.panelKeys.blueprints = ""; return this.renderBlueprints(this.engine.state().project); }
          if (this.bpFolder === from) this.bpFolder = to;
        }
        this.panelKeys.blueprints = "";
        this.flushUi();
        this.renderBlueprints(this.engine.state().project);
      };
      finput.addEventListener("keydown", e => { e.stopPropagation(); if (e.key === "Enter") done(true); if (e.key === "Escape") done(false); });
      finput.addEventListener("blur", () => done(true));
    }
    const input = pane.querySelector(".bp-rename");
    if (input) {
      input.focus();
      input.select();
      const done = ok => {
        if (this.bpRenaming == null) return;
        const from = this.bpRenaming, to = input.value.trim();
        this.bpRenaming = null;
        if (ok && to && to !== from && this.projectCommand({cmd: "projectBlueprint", op: "rename", name: from, to})?.ok) this.bpSel = to;
        this.panelKeys.blueprints = "";
        this.flushUi();
        this.renderBlueprints(this.engine.state().project);
        if (this.bpSel != null) this.bpSelect(this.bpSel);   // (the named one stays chosen, in view, with the keys)
      };
      input.addEventListener("keydown", e => { e.stopPropagation(); if (e.key === "Enter") done(true); if (e.key === "Escape") done(false); });
      input.addEventListener("blur", () => done(true));
    }
    if (pane.dataset.wired) return;
    pane.dataset.wired = "1";
    const bpOf = e => e.target.closest?.("[data-bp]")?.dataset.bp;
    const folderOf = e => { const f = e.target.closest?.("[data-folder], [data-folder-all]"); return !f ? undefined : "folderAll" in f.dataset ? null : f.dataset.folder; };
    pane.addEventListener("click", e => {
      if (e.target.closest(".bp-rename, .bp-frename")) return;
      if (e.target.closest("[data-bp-newfolder]")) return this.bpNewFolder();
      if (e.target.closest("[data-bp-save]")) return this.saveProject();
      const add = e.target.closest("[data-bp-add]");
      if (add) { const r = add.getBoundingClientRect(); return this.openMenu(this.bpAddMenu(), r.left, r.bottom + 2); }
      // (with a finger, a tap on the tile that was selected opens it - a double tap is no double-click there)
      const name = bpOf(e);
      if (name != null && this.bpTapAgain === name) this.bpOpen(name);
    });
    // Choosing a tile or a folder happens as it is pressed, not when it is let go: a name being typed is taken on
    // that press (its field loses the focus), the grid is drawn anew - and a click whose press and release land on
    // different elements would be lost.
    pane.addEventListener("pointerdown", e => {
      this.bpPointer = e.pointerType;
      if (e.button !== 0 || e.target.closest(".bp-rename, .bp-frename, button")) return;
      pane.querySelector(".bp-rename, .bp-frename")?.blur();   // (the name being typed is taken first)
      const name = bpOf(e);
      if (name != null) {
        this.bpTapAgain = e.pointerType === "touch" && this.bpSel === name ? name : null;
        this.bpSelect(name);
        // (and the keys stay the tile's once the press is done: drawn anew under it, the pressed element is gone -
        // Delete, F2, Enter must not reach the level)
        setTimeout(() => { if (!pane.querySelector(".bp-rename, .bp-frename")) this.bpSelect(name); }, 0);
        return;
      }
      const f = folderOf(e);
      if (f !== undefined && !e.target.closest(".bp-tile")) { this.bpFolder = f; $("#drawerFilter").value = ""; this.panelKeys.blueprints = ""; this.renderBlueprints(this.state.project); }
    });
    pane.addEventListener("dblclick", e => {
      const name = bpOf(e);
      if (name != null) return this.bpOpen(name);
      const f = e.target.closest(".bp-tile.folder")?.dataset.folder;
      if (f != null) { this.bpFolder = f; this.renderBlueprints(this.state.project); }
    });
    pane.addEventListener("contextmenu", e => {
      e.preventDefault();
      e.stopPropagation();
      const name = bpOf(e), folder = folderOf(e);
      if (name != null) { this.bpSelect(name); this.openMenu(this.bpMenu(name), e.clientX, e.clientY); }
      else if (folder) this.openMenu(this.bpFolderMenu(folder), e.clientX, e.clientY);
      else this.openMenu(this.bpAddMenu(), e.clientX, e.clientY);
    });
    pane.addEventListener("keydown", e => {
      const name = bpOf(e);
      if (name == null || e.target.closest(".bp-rename, .bp-frename")) return;
      const mod = e.ctrlKey || e.metaKey;
      let done = true;
      if (e.key === "Enter") this.bpOpen(name);
      else if (e.key === "F2") this.bpRename(name);
      else if (e.key === "Delete") this.bpDelete(name);
      else if (mod && e.key.toLowerCase() === "d") this.bpDuplicate(name);
      else done = false;
      if (done) { e.preventDefault(); e.stopPropagation(); }
    });
    // (a narrow window: the folders are a choice in the bar, not a column)
    pane.addEventListener("change", e => {
      const sel = e.target.closest("select.bp-fselect");
      if (!sel) return;
      this.bpFolder = sel.value === "\u0001" ? null : sel.value;
      $("#drawerFilter").value = "";
      this.panelKeys.blueprints = "";
      this.renderBlueprints(this.state.project);
    });
    pane.addEventListener("dragstart", e => {
      const name = bpOf(e);
      if (name == null) return;
      e.dataTransfer.setData("text/x-kern-blueprint", name);
      e.dataTransfer.effectAllowed = "move";
    });
    pane.addEventListener("dragover", e => {
      if (!e.dataTransfer.types.includes("text/x-kern-blueprint") || folderOf(e) === undefined) return;
      e.preventDefault();
      e.dataTransfer.dropEffect = "move";
    });
    pane.addEventListener("drop", e => {
      const name = e.dataTransfer.getData("text/x-kern-blueprint"), f = folderOf(e);
      if (!name || f === undefined) return;
      e.preventDefault();
      this.bpMove(name, f ?? "");
    });
  }

  /** Selects a tile - and gives it the keys (Enter, F2, Delete, Ctrl+D are its, not the level's). */
  bpSelect(name) {
    this.bpSel = name;
    for (const t of $$("#bpPane .bp-tile[data-bp]")) t.classList.toggle("bp-on", t.dataset.bp === name);
    $(`#bpPane .bp-tile[data-bp="${CSS.escape(name)}"]`)?.focus();
  }
  bpOpen(name, cpp = false) {
    if (!this.projectCommand({cmd: "logicOpen", program: name})?.ok) return;
    // (the Blueprint editor gets the room - Ctrl+Space brings the Blueprints back; back at the viewport the drawer is
    // open again, as it was)
    const wasOpen = !$("#drawer").hidden;
    this.toggleDrawer(false);
    this.bpRestoreDrawer = wasOpen;
    this.flushUi();
    if (cpp) this.logic.openCpp();
  }
  bpRename(name) { this.bpSel = name; this.bpRenaming = name; this.panelKeys.blueprints = ""; this.renderBlueprints(this.state.project); }
  bpDelete(name) {
    if (!this.projectCommand({cmd: "projectBlueprint", op: "remove", name})?.ok) return;
    this.flushUi();
    this.toast(`Deleted ${name}`, [{label: "Undo", run: () => this.runCommand({cmd: "undo"})}]);
  }
  bpDuplicate(name) {
    const names = new Set(this.state.project.blueprints.map(b => b.name));
    let to = name + "_Copy";
    for (let i = 2; names.has(to); i++) to = `${name}_Copy${i}`;
    if (this.projectCommand({cmd: "projectBlueprint", op: "duplicate", name, to})?.ok) { this.flushUi(); this.bpRename(to); }
  }
  bpMove(name, folder) {
    if (this.projectCommand({cmd: "projectBlueprint", op: "move", name, folder})?.ok) { this.bpNewFolders?.delete(folder); this.flushUi(); }
  }
  bpNew(library) {
    const names = new Set(this.state.project.blueprints.map(b => b.name));
    const base = library ? "NewFunctionLibrary" : "NewBlueprint";
    let name = base;
    for (let i = 2; names.has(name); i++) name = base + i;
    if (this.projectCommand({cmd: "projectBlueprint", op: "add", name, library, folder: this.bpFolder || ""})?.ok) { this.flushUi(); this.bpRename(name); }
  }
  bpNewFolder(parent = this.bpFolder) {
    const where = parent ? parent + "/" : "";
    const taken = new Set(this.bpFolders(this.state.project.blueprints));
    let f = where + "NewFolder";
    for (let i = 2; taken.has(f); i++) f = where + "NewFolder" + i;
    // (a folder is where Blueprints are: a new one is the page's until a Blueprint is moved into it; it is named
    // right away - and the view stays where it is, with the Blueprints one drags onto it in sight)
    (this.bpNewFolders ??= new Set()).add(f);
    this.bpFolderRenaming = f;
    this.panelKeys.blueprints = "";
    this.renderBlueprints(this.state.project);
  }
  bpFolderMenu(folder) {
    return [{header: folder},
      {label: "Open", run: () => { this.bpFolder = folder; $("#drawerFilter").value = ""; this.renderBlueprints(this.state.project); }},
      {label: "Rename", run: () => { this.bpFolderRenaming = folder; this.panelKeys.blueprints = ""; this.renderBlueprints(this.state.project); }},
      {label: "New Folder in it", icon: "folderPlus", run: () => this.bpNewFolder(folder)},
      {label: "New Blueprint in it", icon: "blueprint", run: () => { this.bpFolder = folder; this.bpNew(false); }},
      {label: "New Function Library in it", icon: "library", run: () => { this.bpFolder = folder; this.bpNew(true); }}];
  }
  bpAddMenu() {
    return [{header: this.bpFolder ? "Add in " + this.bpFolder : "Add"},
      {label: "Blueprint", icon: "blueprint", run: () => this.bpNew(false)},
      {label: "Function Library", icon: "library", run: () => this.bpNew(true)},
      {separator: true},
      {label: "New Folder", icon: "folderPlus", run: () => this.bpNewFolder()},
      ...(this.bpFolder ? [{label: "Rename Folder", run: () => { this.bpFolderRenaming = this.bpFolder; this.panelKeys.blueprints = ""; this.renderBlueprints(this.state.project); }}] : [])];
  }
  bpMenu(name) {
    const folders = this.bpFolders(this.state.project.blueprints);
    const here = this.state.project.blueprints.find(b => b.name === name)?.folder || "";
    return [{header: name},
      {label: "Open", shortcut: "Enter", run: () => this.bpOpen(name)},
      {label: "Open as C++", icon: "code", run: () => this.bpOpen(name, true)},
      {separator: true},
      {label: "Rename", shortcut: "F2", run: () => this.bpRename(name)},
      {label: "Duplicate", shortcut: "Ctrl+D", run: () => this.bpDuplicate(name)},
      {label: "Move to", submenu: [{label: "(no folder)", checked: !here, disabled: !here, run: () => this.bpMove(name, "")},
        ...folders.map(f => ({label: f, checked: f === here, disabled: f === here, run: () => this.bpMove(name, f)}))]},
      {separator: true},
      {label: "Delete", icon: "trash", shortcut: "Delete", run: () => this.bpDelete(name)}];
  }

  renderTextures(list) {
    const key = JSON.stringify(list);
    if (key === this.panelKeys.textures) return;
    this.panelKeys.textures = key;
    const html = list.map(t => {
      if (!this.textureThumbs.has(t.id)) this.textureThumbs.set(t.id, this.engine.textureSource(t.id));
      return `<div class="tex" data-tex="${esc(t.id)}"><img alt="" src="${esc(this.textureThumbs.get(t.id))}"><div><span title="${esc(t.name)}">${esc(t.name)}</span><span class="dim">${t.width}×${t.height}</span>` +
        `<button class="ph" data-remove-tex="${esc(t.id)}" title="Remove">${icon("trash")}</button></div></div>`;
    }).join("");
    $("#texturePane").innerHTML = `<div class="tex-grid">${html}<button class="tex-add" data-add-tex>${icon("plus")}<span>Import image</span></button></div>`;
    $("#texturePane").onclick = e => {
      if (e.target.closest("[data-add-tex]")) $("#fileTexture").click();
      const rm = e.target.closest("[data-remove-tex]");
      if (rm) { this.engine.command({cmd: "removeTexture", id: rm.dataset.removeTex}); this.textureThumbs.delete(rm.dataset.removeTex); }
    };
    $("#texturePane").ondblclick = e => {
      const t = e.target.closest("[data-tex]");
      if (t && this.state.selection.length) this.setProp("components.mesh.material.texture", t.dataset.tex);
    };
  }

  /** What "Automatic" means for a sound field (for the preview button). */
  autoSound(path) {
    const field = this.fieldByPath(path);
    if (path.endsWith("engineSound")) {
      const mode = this.fieldByPath("components.controller.mode")?.value;
      return mode === "vehicle" ? "builtin:engine" : mode === "hovercar" || mode === "flyer" ? "builtin:hover" : "";
    }
    if (path.endsWith("trigger.sound")) {
      const action = this.fieldByPath("components.trigger.action")?.value;
      return {goal: "builtin:goal", hazard: "builtin:hazard", checkpoint: "builtin:checkpoint", message: "builtin:confirm"}[action] || "";
    }
    return field?.value || "";
  }

  renderSounds(s) {
    if (!s) return;
    const q = ($("#drawerFilter").value || "").toLowerCase();
    const key = JSON.stringify([s.imported, s.previewing, q, s.ready]);
    if (key === this.panelKeys.sounds) return;
    this.panelKeys.sounds = key;
    const match = x => !q || x.name.toLowerCase().includes(q) || (x.category || "").toLowerCase().includes(q) || x.id.toLowerCase().includes(q);
    const tile = (x, imported) => `<div class="snd" draggable="true" data-sound="${esc(x.id)}" title="${esc(x.id)} - click to listen, double-click to use on the selection">` +
      `<button class="ph" data-play="${esc(x.id)}" title="Preview">${icon("play")}</button>` +
      `<span class="ti">${icon(x.loop ? "wave" : imported ? "note" : "speaker")}</span><span class="nm">${esc(x.name)}</span>` +
      `<span class="dim">${imported ? (x.duration ? x.duration.toFixed(1) + " s" : "") : x.loop ? "loop" : ""}</span>` +
      (imported ? `<button class="ph" data-remove-sound="${esc(x.id)}" title="Remove">${icon("trash")}</button>` : "") + `</div>`;
    let html = "";
    if (!s.ready) html += `<div class="note dim">Sound starts after the first click or key press (browser rule). ${this.audio ? "" : "This browser has no Web Audio: the editor works silently."}</div>`;
    const imported = (s.imported || []).filter(match);
    html += `<div class="cat-group"><h4>Imported</h4><div class="snd-list">${imported.map(x => tile(x, true)).join("")}` +
      `<button class="snd-add" data-add-sound>${icon("plus")}<span>Import audio (WAV, MP3, OGG, M4A, FLAC)</span></button></div></div>`;
    const groups = new Map();
    for (const b of s.builtin || []) if (match(b)) { if (!groups.has(b.category)) groups.set(b.category, []); groups.get(b.category).push(b); }
    for (const [cat, list] of groups) html += `<div class="cat-group"><h4>${esc(cat)} <span class="dim">built-in</span></h4><div class="snd-list">${list.map(x => tile(x, false)).join("")}</div></div>`;
    if (s.previewing) html = `<div class="note"><button class="ph" data-stop-sound>${icon("stop")}</button> Playing preview</div>` + html;
    const pane = $("#soundPane");
    pane.innerHTML = html;
    if (pane.dataset.wired) return;
    pane.dataset.wired = "1";
    pane.addEventListener("click", e => {
      if (e.target.closest("[data-add-sound]")) { $("#fileSound").click(); return; }
      if (e.target.closest("[data-stop-sound]")) { this.engine.command({cmd: "stopSound"}); return; }
      const rm = e.target.closest("[data-remove-sound]");
      if (rm) { this.engine.command({cmd: "removeSound", id: rm.dataset.removeSound}); return; }
      const t = e.target.closest("[data-sound]");
      if (t) this.engine.command({cmd: "previewSound", sound: t.dataset.sound});
    });
    pane.addEventListener("dblclick", e => {
      const t = e.target.closest("[data-sound]");
      if (!t || !this.state.selection.length) return;
      // Use it on the selection: an Audio Source's sound (added when missing).
      if (!this.state.details.sections?.some(sec => sec.id === "audio")) this.engine.command({cmd: "addComponent", type: "audio"});
      this.setProp("components.audio.sound", t.dataset.sound);
    });
    pane.addEventListener("dragstart", e => {
      const t = e.target.closest("[data-sound]");
      if (t) { e.dataTransfer.setData("text/x-kern-sound", t.dataset.sound); e.dataTransfer.effectAllowed = "copy"; }
    });
  }

  async importSound(file) {
    if (file.size > MAX_SOUND_BYTES) { this.toast(`${file.name} is larger than ${MAX_SOUND_BYTES >> 20} MB - shorten or compress it (OGG / MP3)`); return null; }
    const src = await new Promise((res, rej) => { const fr = new FileReader(); fr.onload = () => res(fr.result); fr.onerror = rej; fr.readAsDataURL(file); });
    let duration = 0;
    let dataUrl = src;
    if (!/^data:(audio|video)\//.test(dataUrl)) dataUrl = "data:audio/" + (file.name.split(".").pop() || "wav").toLowerCase() + ";base64," + src.slice(src.indexOf(",") + 1);
    if (this.audio) {
      try { duration = (await this.audio.decode(dataUrl)).duration; }
      catch { this.toast(`${file.name} is not an audio file this browser can play`); return null; }
    }
    const r = this.engine.command({cmd: "importSound", name: file.name.replace(/\.[^.]+$/, ""), src: dataUrl, duration});
    if (r?.ok) {
      this.toast(`Imported ${file.name}`);
      this.toggleDrawer("sounds");
    }
    return r?.id || null;
  }

  renderLog(log) {
    const last = log.at(-1);
    const key = `${log.length}:${last?.[1]}:${last?.[2]}`;
    if (key === this.panelKeys.log) return;
    this.panelKeys.log = key;
    const el = $("#log"), body = $(".drawer-body");
    const atEnd = body.scrollTop + body.clientHeight >= body.scrollHeight - 20;
    el.innerHTML = log.map(([level, text, t]) => `<div class="${level}"><span class="t">${fmtClock(t)}</span>${esc(text)}</div>`).join("");
    if (atEnd && this.dtab === "log") body.scrollTop = body.scrollHeight;
  }

  // ---- menus ------------------------------------------------------------------------------
  /**
   * A popup menu. With a mouse, submenus cascade on hover (beside the parent, never on top of it).
   * With touch, or where a submenu would not fit beside its parent, a tap on the entry drills
   * down in place instead: the submenu replaces the menu, with a back row at the top. A menu
   * therefore never opens under the finger that opened it, and every entry stays reachable.
   */
  openMenu(entries, x, y, fromBar = false, level = 0, back = null) {
    if (level === 0) this.closeMenus(fromBar);
    else while (this.menuStack.length > level) this.menuStack.pop().remove();
    if (!entries?.length) return;
    const m = document.createElement("div");
    m.className = "menu" + (back ? " drill" : "");
    m.setAttribute("role", "menu");
    m.innerHTML = (back ? `<div class="mi mback" data-back="1" role="menuitem"><span class="chk-mark">${icon("chevron")}</span><span>${esc(back.label)}</span><span class="k"></span><span class="sub"></span></div><div class="msep"></div>` : "") +
      entries.map((e, i) => {
        if (e.separator) return `<div class="msep"></div>`;
        if (e.header) return `<div class="mh">${esc(e.header)}</div>`;
        const mark = e.checked ? icon("check") : e.icon ? icon(e.icon) : "";
        return `<div class="mi${e.disabled ? " disabled" : ""}${e.submenu ? " has-sub" : ""}" data-i="${i}" role="menuitem"${e.submenu ? ' aria-haspopup="menu"' : ""}><span class="chk-mark">${mark}</span><span>${esc(e.label)}</span><span class="k">${esc(e.shortcut || "")}</span><span class="sub">${e.submenu ? icon("chevron") : ""}</span></div>`;
      }).join("");
    $("#menuLayer").append(m);
    const r = m.getBoundingClientRect();
    m.style.left = Math.max(4, Math.min(x, innerWidth - r.width - 4)) + "px";
    m.style.top = Math.max(4, Math.min(y, innerHeight - r.height - 4)) + "px";
    this.menuStack ??= [];
    this.menuStack.push(m);
    const closeChildren = () => { while (this.menuStack.length > level + 1) this.menuStack.pop().remove(); };
    // A cascading submenu beside the parent: right of it, else left of it; null when neither fits
    // without covering the parent menu.
    const cascade = (entry, it) => {
      const ir = it.getBoundingClientRect(), mr = m.getBoundingClientRect();
      for (const o of m.querySelectorAll(".mi.hover")) o.classList.remove("hover");
      it.classList.add("hover");
      this.openMenu(entry.submenu, mr.right - 2, ir.top - 4, false, level + 1);
      const sub = this.menuStack[level + 1], sr = sub?.getBoundingClientRect();
      if (!sub) return false;
      if (mr.right - 2 + sr.width <= innerWidth - 4) return true;
      if (mr.left + 2 - sr.width >= 4) { sub.style.left = (mr.left + 2 - sr.width) + "px"; return true; }
      closeChildren();
      return false;
    };
    const drill = entry => {
      const mr = m.getBoundingClientRect();
      const label = entry.label;
      const parent = {entries, x: mr.left, y: mr.top, fromBar, back};
      closeChildren();
      m.remove();
      this.menuStack.splice(level, 1);
      this.openMenu(entry.submenu, mr.left, mr.top, fromBar, level, {label, ...parent});
      // The stack slot of the drilled menu keeps the level; the back row reopens the parent there.
    };
    m.addEventListener("pointerover", e => {
      if (e.pointerType !== "mouse") return;  // touch and pen: taps decide, not hover
      const it = e.target.closest(".mi");
      if (!it || it.dataset.back) return;
      const entry = entries[+it.dataset.i];
      for (const o of m.querySelectorAll(".mi.hover")) o.classList.remove("hover");
      if (entry.submenu && !entry.disabled) cascade(entry, it);
      else closeChildren();
    });
    // Remember how the menu was last pressed (click events do not say).
    let lastPointer = "mouse";
    m.addEventListener("pointerdown", e => { lastPointer = e.pointerType || "mouse"; });
    m.addEventListener("click", e => {
      const it = e.target.closest(".mi");
      if (!it) return;
      if (it.dataset.back) {
        const b = back;
        closeChildren();
        m.remove();
        this.menuStack.splice(level, 1);
        this.openMenu(b.entries, b.x, b.y, b.fromBar, level, b.back);
        return;
      }
      const entry = entries[+it.dataset.i];
      if (entry.disabled) return;
      if (entry.submenu) {
        // Touch: drill down. Mouse: the hover already cascaded it; if it could not, drill down.
        const open = this.menuStack.length > level + 1;
        if (lastPointer === "mouse" && open) return;
        if (lastPointer !== "mouse" || !cascade(entry, it)) drill(entry);
        return;
      }
      if (!entry.keepOpen) this.closeMenus();
      if (entry.run) entry.run();
      else if (entry.cmd) this.runCommand(entry.cmd);
      if (entry.keepOpen) {
        // Toggle entries (show flags) stay open and flip their check mark.
        it.querySelector(".chk-mark").innerHTML = entry.checked ? "" : icon("check");
        entry.checked = !entry.checked;
        if (entry.cmd && "value" in entry.cmd) entry.cmd.value = !entry.cmd.value;
      }
    });
    m.addEventListener("contextmenu", e => e.preventDefault());
  }

  /** Engine context menu for places without a menu of their own: text fields, details rows, the rest of the window. */
  fallbackMenu(target) {
    const entries = [];
    const field = target.closest?.("input, textarea");
    const editable = field && !field.readOnly && !field.disabled && /^(text|search|number|)$/.test(field.type || "");
    if (editable) {
      const sel = () => field.value.slice(field.selectionStart ?? 0, field.selectionEnd ?? 0);
      const insert = text => {
        field.focus();
        field.setRangeText(text, field.selectionStart ?? field.value.length, field.selectionEnd ?? field.value.length, "end");
        field.dispatchEvent(new Event("input", {bubbles: true}));
      };
      const hasSel = (field.selectionEnd ?? 0) > (field.selectionStart ?? 0);
      entries.push(
        {label: "Cut", shortcut: "Ctrl+X", disabled: !hasSel, run: () => { navigator.clipboard?.writeText(sel()).catch(() => {}); insert(""); }},
        {label: "Copy", shortcut: "Ctrl+C", disabled: !hasSel, run: () => navigator.clipboard?.writeText(sel()).catch(() => {})},
        {label: "Paste", shortcut: "Ctrl+V", run: () => navigator.clipboard?.readText().then(insert).catch(() => {})},
        {label: "Select All", shortcut: "Ctrl+A", run: () => { field.focus(); field.select(); }});
    }
    const row = target.closest?.(".f");
    const path = row?.querySelector("[data-path]")?.dataset.path || row?.querySelector("[data-scrub]")?.dataset.scrub;
    const info = path && this.fieldInfo?.get(path);
    if (info) {
      if (entries.length) entries.push({separator: true});
      entries.push({header: info.label || path},
        {label: "Reset to Default", icon: "reset", disabled: info.reset == null || JSON.stringify(info.reset) === JSON.stringify(info.value),
         run: () => { this.engine.command({cmd: "set", path, value: info.reset}); this.flushUi(); }},
        {label: "Copy Value", disabled: info.mixed, run: () => { this.fieldClipboard = info.value; navigator.clipboard?.writeText(JSON.stringify(info.value)).catch(() => {}); }},
        {label: "Paste Value", disabled: this.fieldClipboard === undefined, run: () => { this.engine.command({cmd: "set", path, value: this.fieldClipboard}); this.flushUi(); }});
    }
    if (!entries.length) {
      const edit = this.state?.menus?.edit;
      if (edit?.length) return edit;
    }
    return entries;
  }

  runCommand(cmd) {
    if (cmd.cmd === "ui") { const {cmd: _, ...a} = cmd; this.uiAction(a); }   // (with what the entry carries: openExample's project)
    else if (cmd.cmd === "dialog") this.engine.command(cmd);
    else this.engine.command(cmd);
    this.flushUi();
  }

  closeMenus(keepBar = false) {
    for (const m of this.menuStack || []) m.remove();
    this.menuStack = [];
    if (!keepBar && this.menubarOpen) { this.menubarOpen.classList.remove("open"); this.menubarOpen = null; }
    else if (keepBar) for (const b of $$(".mb.open")) if (b !== this.menubarOpen) b.classList.remove("open");
  }

  // ---- dialogs ----------------------------------------------------------------------------
  openDialog(name, d) {
    if (!d) return;
    const layer = $("#dialogLayer");
    const values = {};
    let body = "";
    if (d.text) body += `<p>${esc(d.text)}</p>`;
    if (d.templates) {
      values.template = d.templates[0].id;
      body += `<div class="templates">${d.templates.map((t, i) => `<button class="tpl${i === 0 ? " on" : ""}" data-tpl="${esc(t.id)}"><b>${esc(t.label)}</b><span>${esc(t.help)}</span></button>`).join("")}</div>`;
    }
    if (d.projects?.length) body += `<h4 class="tpl-head">Example Projects</h4><div class="templates">${d.projects.map(p => `<button class="tpl proj" data-project="${esc(p.id)}"><b>${esc(p.label)}</b><span>${esc(p.help)}</span></button>`).join("")}</div>`;
    if (d.table) body += `<table class="keys">${d.table.map(([k, v]) => `<tr><td>${esc(k)}</td><td>${esc(v)}</td></tr>`).join("")}</table>`;
    if (d.history) body += `<div class="hist">${d.history.map(h => `<button data-hist="${h.index}" class="${h.current ? "cur" : d.history.findIndex(x => x.current) < h.index ? "future" : ""}">${esc(h.label)}</button>`).join("")}</div>`;
    for (const f of d.fields || []) {
      values[f.path] = f.value;
      const attrs = `data-dpath="${esc(f.path)}"`;
      let ed;
      if (f.type === "bool") ed = `<input type="checkbox" class="chk" ${attrs} ${f.value ? "checked" : ""}>`;
      else if (f.type === "number" || f.type === "integer") ed = `<input class="num" ${attrs} value="${fmtNum(f.value, f.type === "integer")}">`;
      else ed = `<input class="txt" ${attrs} value="${esc(f.value)}" spellcheck="false">`;
      body += `<div class="f"><label>${esc(f.label)}${f.unit ? ` <span class="dim">(${esc(f.unit)})</span>` : ""}</label><div class="v">${ed}</div><span></span></div>`;
    }
    const buttons = (d.buttons || [{label: "Close", primary: true}]).map((b, i) => `<button class="btn${b.primary ? " primary" : ""}" data-btn="${i}">${esc(b.label)}</button>`).join("");
    layer.innerHTML = `<div class="dialog${d.table ? " wide" : ""}" role="dialog" aria-label="${esc(d.title)}"><h3>${esc(d.title)}</h3><div class="dbody">${body}</div><div class="dfoot">${buttons}</div></div>`;
    this.dialog = {name, d, values};
    const dlg = layer.firstElementChild;
    const close = () => { layer.innerHTML = ""; this.dialog = null; };
    const submit = () => {
      for (const el of dlg.querySelectorAll("[data-dpath]")) {
        const f = d.fields.find(x => x.path === el.dataset.dpath);
        values[el.dataset.dpath] = el.type === "checkbox" ? el.checked : f.type === "number" || f.type === "integer" ? evalNumber(el.value) : el.value;
      }
      if (d.id != null) values.id = d.id;
      close();
      if (d.buttons?.length > 1) { this.engine.command({cmd: "submitDialog", name, values}); this.flushUi(); }
    };
    this.dialog.submit = submit;
    this.dialog.close = close;
    dlg.addEventListener("click", e => {
      const proj = e.target.closest("[data-project]");
      if (proj) { close(); return this.openProjectAt(proj.dataset.project); }
      const tpl = e.target.closest("[data-tpl]");
      if (tpl) { for (const t of dlg.querySelectorAll(".tpl")) t.classList.toggle("on", t === tpl); values.template = tpl.dataset.tpl; }
      const h = e.target.closest("[data-hist]");
      if (h) { this.engine.command({cmd: "historyJump", index: +h.dataset.hist}); close(); }
      const b = e.target.closest("[data-btn]");
      if (b) { if (d.buttons?.[+b.dataset.btn]?.primary) submit(); else close(); }
    });
    dlg.addEventListener("dblclick", e => { if (e.target.closest("[data-tpl]")) submit(); });
    layer.onclick = e => { if (e.target === layer) close(); };
    dlg.querySelector("input")?.focus();
    dlg.querySelector("input")?.select?.();
  }

  // ---- files -------------------------------------------------------------------------------
  async save(as) {
    const r = this.engine.command({cmd: "save"});
    if (!r?.ok) return;
    try {
      if (window.showSaveFilePicker) {
        if (as || !this.fileHandle) {
          this.fileHandle = await window.showSaveFilePicker({suggestedName: r.file, types: [{description: "Kern level", accept: {"application/json": [".klevel"]}}]});
        }
        const w = await this.fileHandle.createWritable();
        await w.write(r.text);
        await w.close();
      } else {
        download(r.file, r.text, "application/json");
      }
      this.engine.command({cmd: "saved"});
      this.autosave(Infinity);  // the engine drops the stored copy if it was this level's
    } catch (error) {
      if (error?.name !== "AbortError") this.toast("Saving failed: " + error.message);
    }
  }

  async openFile() {
    if (window.showOpenFilePicker) {
      try {
        const [h] = await window.showOpenFilePicker({types: [{description: "Kern level", accept: {"application/json": [".klevel", ".json"]}}]});
        const f = await h.getFile();
        const r = this.engine.command({cmd: "open", text: await f.text(), name: f.name});
        if (r?.ok) this.fileHandle = h;
      } catch (error) {
        if (error?.name !== "AbortError") this.toast("Opening failed: " + error.message);
      }
    } else {
      // Android's file picker knows no ".klevel": with that filter it greys out every saved level
      // and only Back leads out. There (and wherever a picker cannot filter by extension) any file
      // may be picked; opening checks that it is a level.
      const input = $("#fileOpen");
      if (/Android/i.test(navigator.userAgent)) input.removeAttribute("accept");
      input.click();
    }
  }

  async importTexture(file) {
    const url = await new Promise((res, rej) => { const fr = new FileReader(); fr.onload = () => res(fr.result); fr.onerror = rej; fr.readAsDataURL(file); });
    const img = await new Promise((res, rej) => { const i = new Image(); i.onload = () => res(i); i.onerror = () => rej(Error("not an image")); i.src = url; });
    let src = url, w = img.naturalWidth, h = img.naturalHeight;
    if (Math.max(w, h) > MAX_TEXTURE_SIDE) {
      const k = MAX_TEXTURE_SIDE / Math.max(w, h);
      const c = document.createElement("canvas");
      c.width = Math.round(w * k); c.height = Math.round(h * k);
      c.getContext("2d").drawImage(img, 0, 0, c.width, c.height);
      src = c.toDataURL(file.type === "image/png" ? "image/png" : "image/jpeg", 0.9);
      w = c.width; h = c.height;
    }
    const r = this.engine.command({cmd: "importTexture", name: file.name.replace(/\.[^.]+$/, ""), src, width: w, height: h});
    if (r?.ok) this.toast(`Imported ${file.name}${this.state.selection.length ? " and applied it to the selection" : ""}`);
  }

  /** `files`: the networks the level's ducks walk on (packageText, "networks"); the game carries them. */
  async gameHtml(levelText, title, files = []) {
    const sources = await moduleSources(), networks = {};
    for (const file of files) {
      const bytes = await this.engine.networkBytes(file);
      if (!bytes) throw Error(file + " (a network of the level's duck) could not be loaded");
      networks[file] = toBase64(bytes);
    }
    return buildGameHtml({sources, wasmBase64: this.wasmBase64(), levelText, title, networks});
  }

  async packageGame(levelText, title, networks) {
    try {
      const html = await this.gameHtml(levelText, title, networks);
      const file = (title || "game").replace(/[^\w.-]+/g, "_") + ".html";
      download(file, html, "text/html");
      const url = URL.createObjectURL(new Blob([html], {type: "text/html"}));
      this.toast(`Packaged ${file} (${(html.length / 1048576).toFixed(1)} MB)`, [{label: "Play it", primary: true, run: () => open(url, "_blank")}, {label: "Close", run: () => {}}], 12000);
    } catch (error) {
      this.toast("Packaging failed: " + error.message);
    }
  }

  // ---- input ---------------------------------------------------------------------------------
  initInput() {
    const editable = el => el && (el.isContentEditable || (el.matches?.("input, textarea, select") && !el.matches("input[type=checkbox], input[type=range], input[type=color]")));
    const onKey = (e, down) => {
      if (down) this.device.onKey();
      if (this.dialog && !$("#dialogLayer").firstElementChild) this.dialog = null;  // a dialog that is gone takes no keys
      if (this.dialog) {
        if (down && e.key === "Escape") { this.dialog.close(); e.preventDefault(); }
        else if (down && e.key === "Enter" && !e.target.matches?.("textarea")) { this.dialog.submit(); e.preventDefault(); }
        return;
      }
      if (this.menuStack?.length && down && e.key === "Escape") { this.closeMenus(); e.preventDefault(); return; }
      if (editable(e.target)) return;
      // Inside the logic editor only undo / redo / save reach the level (Delete, letters... are the graph's).
      if (this.state?.logic?.open && !e.target.closest?.("#logicEditor:not([hidden]) .lg-canvas")) {
        // The Blueprint editor covers the level: keys with no focused control are the graph's.
        this.logic.onKey(e, down);
        if (e.defaultPrevented) return;
      }
      if (this.state?.logic?.open) {
        const k = e.key.toLowerCase(), mod = e.ctrlKey || e.metaKey;
        // (and Ctrl+Space: the Content Drawer - the project's Blueprints - opens over the Blueprint editor too)
        if (!(mod && (k === "z" || k === "y" || k === "s" || e.code === "Space")) && e.code !== "F1") return;
      }
      if (e.key === "Alt") e.preventDefault();  // keep the browser's menu bar out of Alt shortcuts
      if (down && e.code === "F1" && !e.shiftKey) { e.preventDefault(); this.engine.command({cmd: "dialog", name: "controls"}); this.flushUi(); return; }
      const r = this.engine.key(e.key, e.code, down, modifiers(e), e.repeat);
      if (r?.handled) e.preventDefault();
      this.flushUi();
    };
    // The keyboard, the focus and the locked pointer (kern.mjs' BrowserInput, as in every Kern host).
    // While the mouse is locked the browser sends every click to the locked canvas, not to the
    // viewport under the (hidden) cursor: its buttons go to the active viewport (fire, aim...).
    const lockedButton = (type, e) => {
      if (document.pointerLockElement !== this.canvas) return;
      const vp = this.state?.viewports?.findIndex?.(v => v.active) ?? 0;
      const v = this.views[Math.max(0, vp)];
      const r = v.el.getBoundingClientRect();
      this.engine.pointer(v.index, type, r.width / 2, r.height / 2, {button: e.button, buttons: this.input.buttons, mods: modifiers(e)});
      this.flushUi();
      e.preventDefault();
    };
    this.input = new BrowserInput({
      surface: this.canvas,
      capture: false,
      onKey: onKey,
      onFocus: focused => { if (!focused) this.engine.blur(); },
      onVisibility: hidden => { if (hidden) this.engine.blur(); },
      onDevice: (kind, e) => this.device.onDevice(kind, e),
      // No finger left on the screen: nothing can still be held (as in the packaged game).
      onFingersGone: () => this.engine.command({cmd: "touchRelease"}),
      onMouseButton: (button, down, m, e) => lockedButton(down ? POINTER.down : POINTER.up, e),
      // Pointer lock while playing: mouse movement looks around.
      onLook: (dx, dy) => this.engine.look(dx, dy),
      // The browser takes the first Escape to end pointer lock (the page never sees that key).
      // Losing the lock while this tab keeps the focus therefore *is* that Escape: stop playing
      // right away, so one press is enough (switching windows only frees the mouse).
      // Play Project too: Escape ends the game in the viewport, as in Unreal (Shift+F1 frees the mouse instead).
      onLock: (locked, {focused}) => {
        this.lockChanges = (this.lockChanges || 0) + 1;
        this.engine.command({cmd: "pointerLocked", value: locked});   // (a game asks Input::pointer_locked)
        if (locked && this.relocked) { this.relocked = false; this.engine.command({cmd: "pointerCaptured", value: true}); }
        if (this.locked && !locked) {
          this.engine.command({cmd: "pointerCaptured", value: false});
          const play = this.state?.play?.state;
          if (!this.releasingLock && focused && (play === "playing" || play === "simulating" || this.status?.projectPlay)) this.engine.command({cmd: "stop"});
        }
        this.releasingLock = false;
        this.locked = locked;
        if (locked && this.releaseWhenLocked) {   // (a lock asked for by a Play that has stopped since: given back)
          this.releaseWhenLocked = false;
          this.releasingLock = true;
          document.exitPointerLock();
        }
      },
    });
    addEventListener("pointerdown", e => {
      if (!e.target.closest(".menu, #menubar")) this.closeMenus();
    }, true);
    // Right-click belongs to the engine: the browser's own context menu never opens in the editor.
    // Panels with their own menus (viewports, outliner, menus) handle the event first; everything
    // else gets the engine's fallback menu here.
    document.addEventListener("contextmenu", e => {
      if (e.defaultPrevented) return;
      e.preventDefault();
      const entries = this.fallbackMenu(e.target);
      if (entries.length) this.openMenu(entries, e.clientX, e.clientY);
    });
    this.canvas.addEventListener("mousedown", e => { if (document.pointerLockElement === this.canvas) e.preventDefault(); });
    // The browser left fullscreen (its Escape, its own F11): the immersive view ends with it.
    document.addEventListener("fullscreenchange", () => {
      if (!document.fullscreenElement && this.immersiveView) this.toggleImmersive(false);
      // (which comes first - this event or the lock's loss - is the browser's: decided once both have come)
      if (this.relockAfterFullscreen) setTimeout(() => {
        if (!this.relockAfterFullscreen) return;
        this.relockAfterFullscreen = false;
        if (!document.pointerLockElement) { this.relocked = true; this.releaseWhenLocked = false; this.input.lock(); }   // (the F11 key's gesture still holds)
        else this.releasingLock = false;
      }, 100);
    });
  }

  /**
   * Phones and small windows: the viewport gets the whole main area, and the Outliner, Details and
   * World Settings open as one sheet over it (beside the viewport in landscape, from the bottom in
   * portrait) from the toolbar's panels button, one at a time behind large tabs.
   */
  initCompact() {
    const app = $("#app"), main = $("#main"), side = $("#side");
    const small = matchMedia("(max-width: 900px), (pointer: coarse) and (max-height: 600px)");
    const wide = matchMedia("(orientation: landscape)");
    // Play / Simulate (Pause / Stop while running) and the panels button stay one tap away on
    // phones: in the compact layout they move into a dock pinned to the toolbar's right edge,
    // which never scrolls away with the rest of the toolbar (docs/studio.md, "Handy").
    const dock = document.createElement("div");
    dock.id = "toolDock";
    dock.className = "dock";
    $("#toolbar").append(dock);
    const homes = ["#playGroup", "#panelsBtn"].map(sel => { const el = $(sel), mark = document.createComment(sel); el.before(mark); return [el, mark]; });
    const apply = () => {
      app.classList.toggle("compact", small.matches);
      if (small.matches) dock.append(...homes.map(([el]) => el));
      else for (const [el, mark] of homes) mark.after(el);
      app.classList.toggle("landscape", wide.matches);
      if (!small.matches) main.classList.remove("panels-open");
      $("#panelsBtn").classList.toggle("on", main.classList.contains("panels-open"));
    };
    small.addEventListener?.("change", apply);
    wide.addEventListener?.("change", apply);
    apply();
    this.showPane = pane => {
      side.dataset.pane = pane;
      for (const t of $$("#sideTabs .tab")) t.classList.toggle("active", t.dataset.pane === pane);
      if (pane !== "outliner") $(`#detailsPanel .tab[data-tab="${pane}"]`)?.click();
    };
    this.setPanels = open => {
      main.classList.toggle("panels-open", open);
      $("#panelsBtn").classList.toggle("on", open);
      // (one sheet at a time on a phone: the panels put the drawer away - toggleDrawer does the same the other way)
      if (open && app.classList.contains("compact") && !$("#drawer").hidden) this.toggleDrawer(false);
    };
    // The Lehrer's and the Roboter's sheet: folded to its head or unfolded - by its fold button, or a tap on the
    // folded head. Leaving them (their close button) leaves the editor without a sheet, as it was.
    for (const panel of ["#trainerPanel", "#robotPanel"]) $(panel + " > .panel-head").addEventListener("click", e => {
      if (!app.classList.contains("compact") || e.target.closest(".ph:not(.sheet-fold)")) return;
      const open = main.classList.contains("panels-open");
      if (e.target.closest(".sheet-fold") || !open) this.setPanels(!open);
    });
    for (const close of ["#trainerClose", "#robotClose"]) $(close).addEventListener("click", () => this.setPanels(false));
    for (const t of $$("#sideTabs .tab")) t.onclick = () => this.showPane(t.dataset.pane);
    $("#sideClose").onclick = () => this.setPanels(false);
    $("#panelsBtn").onclick = () => {
      const open = !main.classList.contains("panels-open");
      if (open && side.dataset.pane === "details" && !this.state?.selection?.length) this.showPane("outliner");
      this.setPanels(open);
    };
  }

  initSplitters() {
    const drag = (el, onMove) => {
      el.addEventListener("pointerdown", e => {
        el.setPointerCapture(e.pointerId);
        el.classList.add("drag");
        const move = ev => onMove(ev);
        const up = () => { el.classList.remove("drag"); el.removeEventListener("pointermove", move); el.removeEventListener("pointerup", up); this.saveLayout(); };
        el.addEventListener("pointermove", move);
        el.addEventListener("pointerup", up);
        e.preventDefault();
      });
    };
    drag($("#sideSplit"), e => {
      const w = Math.max(240, Math.min(innerWidth * 0.6, innerWidth - e.clientX));
      document.documentElement.style.setProperty("--side", w + "px");
    });
    drag($("#drawerSplit"), e => {   // (the Content Drawer: as high as one drags it - between a strip and most of the window)
      const h = Math.max(140, Math.min(innerHeight * 0.75, innerHeight - e.clientY - ($("#statusbar")?.offsetHeight || 0)));
      document.documentElement.style.setProperty("--drawer", h + "px");
    });
    drag($("#panelSplit"), e => {
      const r = $("#side").getBoundingClientRect();
      const h = Math.max(80, Math.min(r.height - 120, e.clientY - r.top));
      document.documentElement.style.setProperty("--outliner", h + "px");
    });
  }

  saveLayout() {
    const root = document.documentElement.style;
    try {
      localStorage.setItem(LAYOUT_KEY, JSON.stringify({side: root.getPropertyValue("--side"), outliner: root.getPropertyValue("--outliner"), drawerHeight: root.getPropertyValue("--drawer"), drawer: !$("#drawer").hidden, dtab: this.dtab}));
    } catch { /* ignore */ }
  }

  restoreLayout() {
    let l = null;
    try { l = JSON.parse(localStorage.getItem(LAYOUT_KEY) || "null"); } catch { /* ignore */ }
    this.dtab = "place";
    if (!l) return;
    if (l.side) document.documentElement.style.setProperty("--side", l.side);
    if (l.outliner) document.documentElement.style.setProperty("--outliner", l.outliner);
    if (l.drawerHeight) document.documentElement.style.setProperty("--drawer", l.drawerHeight);
    if (l.drawer) { $("#drawer").hidden = false; }
    if (l.dtab) this.drawerTab(l.dtab);
  }

  toast(text, actions = [], ms = 5000) {
    const t = $("#toast");
    clearTimeout(this.toastTimer);
    t.innerHTML = `<span>${esc(text)}</span>` + actions.map((a, i) => `<button class="btn${a.primary ? " primary" : ""}" data-a="${i}">${esc(a.label)}</button>`).join("");
    t.hidden = false;
    t.onclick = e => {
      const b = e.target.closest("[data-a]");
      if (!b) return;
      t.hidden = true;
      actions[+b.dataset.a].run();
    };
    this.toastTimer = setTimeout(() => { t.hidden = true; }, ms);
  }
}

// ---------------------------------------------------------------------------
// helpers

function fmtNum(v, integer = false) {
  if (v == null || !isFinite(v)) return "";
  if (integer) return String(Math.round(v));
  const r = Math.round(v * 1e4) / 1e4;
  return String(Object.is(r, -0) ? 0 : r);
}

/** Numbers typed into fields may be simple arithmetic: "2*3", "10/4+1". */
function evalNumber(text) {
  const s = String(text).trim().replace(/,/g, ".");
  if (/^[-+]?(\d+\.?\d*|\.\d+)(e[-+]?\d+)?$/i.test(s)) return +s;
  if (!/^[\d\s.+\-*/()e]+$/i.test(s)) return NaN;
  try { const v = Function(`"use strict";return (${s});`)(); return typeof v === "number" ? v : NaN; } catch { return NaN; }
}

function fmtClock(t) {
  const s = Math.max(0, t || 0), m = Math.floor(s / 60);
  return `${String(m).padStart(2, "0")}:${(s - m * 60).toFixed(1).padStart(4, "0")}`;
}

function download(name, text, type) {
  const url = URL.createObjectURL(new Blob([text], {type}));
  const a = document.createElement("a");
  a.href = url;
  a.download = name;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 30000);
}

/** The world axes as seen by a camera with this yaw / pitch (degrees). */
function axesSvg(yaw, pitch) {
  const y = yaw * Math.PI / 180, p = pitch * Math.PI / 180;
  const f = [Math.cos(y) * Math.cos(p), Math.sin(y) * Math.cos(p), Math.sin(p)];
  const r = [Math.sin(y), -Math.cos(y), 0];
  const u = [r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]];
  const axes = [[[1, 0, 0], "#e5484d", "X"], [[0, 1, 0], "#46a758", "Y"], [[0, 0, 1], "#3e7bfa", "Z"]]
    .map(([a, color, label]) => ({x: (a[0] * r[0] + a[1] * r[1] + a[2] * r[2]) * 15, y: -(a[0] * u[0] + a[1] * u[1] + a[2] * u[2]) * 15, depth: a[0] * f[0] + a[1] * f[1] + a[2] * f[2], color, label}))
    .sort((a, b) => b.depth - a.depth);
  return axes.map(a => `<line x1="0" y1="0" x2="${a.x.toFixed(1)}" y2="${a.y.toFixed(1)}" stroke="${a.color}" stroke-width="2" stroke-linecap="round"/>` +
    `<text x="${(a.x * 1.28).toFixed(1)}" y="${(a.y * 1.28 + 3).toFixed(1)}" fill="${a.color}" font-size="8" font-weight="700" text-anchor="middle" font-family="system-ui">${a.label}</text>`).join("");
}
