import { sizeOptionText } from "./shape";
import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
import { open } from "@tauri-apps/plugin-dialog";
import { ask } from "./ask";
import { initPadNav } from "./padnav";
import { booted, loadSettings, markOs } from "./boot";
import { CONSOLE_LANGS, Key, Lang, currentOs, lang, setLang, t, translateDom } from "./i18n";
import { initControls, renderControls, showControls } from "./controls";
import { PICK_IDS, RebuildProgress } from "./progress";
import { initSaves, refresh as refreshSaves, render as renderSaves } from "./saves";
import { initUpdates, refreshUpdates, renderUpdates } from "./update";
import { initLog, renderLog, showLog } from "./gamelog";
import { initMods, refreshMods, renderMods } from "./mods";
import { initTrophies, refreshTrophies, renderTrophies } from "./trophies";
import { flashSaved, human } from "./ui";
import { createSaver } from "./saver";
import { numberSteps } from "./steps";
import { Runs, isRandom, restoreRun, runEntries, selectRun } from "./runs";
import { showCredits } from "./credits";
import { initWinKeys, renderWinKeys } from "./winkeys";
import { scheduleFit, watchFit } from "./fit";
import { AndroidPage } from "./android/page";
import { initWindowsSetup, openSetup, tauriApi, playChecked, rebuildInSetup, relabelWindowsSetup, setupBusy, setupRebuilds, setupSupported } from "./setup/wire";
import { RebuildOutcome, compileFraction, outcomeOf, renderRebuildResult } from "./rebuildResult";
import { resolveGo, withOpen } from "./nav";

// ---- types shared with src-tauri/src/lib.rs (camelCase) ----------------------
export interface Settings {
  uiLang: string;
  portDir: string;
  gameLang: string;
  fps: string;
  movies: boolean;
  charName: string;
  skipIntro: boolean;
  gameCopy: string;
  brSouls: string;
  randomHp: string;
  godMode: boolean;
  easyMode: boolean;
  omniroll: boolean;
  manaRegen: boolean;
  /** Those of the four above that the game's own menu turned on (lib.rs menu_play). */
  menuPlay: string[];
  coop: string;
  coopJoin: string;
  windowSize: string;
  windowMode: string;
  display: string;
  vsync: boolean;
  resScale: string;
  upscale: string;
  aspect: string;
  screenShape: string;
  modMenu: boolean;
  scaleFilter: string;
  gameWindowIcon: boolean;
  gameIcon: boolean;
  aa: string;
  sharpen: number;
  aniso: number;
  gammaOverride: boolean;
  gamma: number;
  vibrance: number;
  contrast: number;
  vignette: number;
  grain: number;
  lutPath: string;
  lutStrength: number;
  lutPreset: string;
  mods: string[];
  modsDump: boolean;
  inputMode: string;
  mouse: boolean;
  mouseSens: number;
  mouseInvertY: boolean;
  mouseInvertX: boolean;
  mouseDeadzone: number;
  mouseCapture: boolean;
  rumble: boolean;
  rumbleStrength: number;
  audioMute: boolean;
  showFps: boolean;
  keepAwake: boolean;
  ffmpegAvcodec: string;
  ffmpegAvutil: string;
  verboseLog: boolean;
  padLog: boolean;
  stallSampleMs: number;
  extraEnv: string;
  rebuildSteps: string[];
  jobs: number;
  saveBackupsKeep: number;
  autoUpdateCheck: boolean;
  install: InstallInputs;
  /** The Play page's folded sections that are open (details.more ids). */
  uiOpen: string[];
  /** Windows only (launcher.ini, the classic launcher's choices): fps "custom"'s rate and the rest. */
  customFps: number;
  vrr: boolean;
  powerSave: boolean;
  hdr: string;
  pinCores: boolean;
  shadowScale: boolean;
  keysByLetter: boolean;
  record: boolean;
  noRebuild: boolean;
  gpuWarm: boolean;
  texDump: boolean;
  /** Linux: new shaders in the background; the Steam Deck's GPU clock (MHz or "auto"). */
  asyncShaders: boolean;
  gpuClock: string;
}
interface Builds {
  root: string;
  eboot: string | null;
  window: string | null;
  ebootElf: string | null;
  playSh: string | null;
  ok: boolean;
  missing: string[];
  rebuildSh: string | null;
  builtAt: number;
}
/** The game files extracted from the player's disc image (<port>/game). */
interface GameInfo {
  root: string | null;
  title: string;
  titleId: string;
  appVer: string;
  image: string | null;
  ours: boolean;
  extracted: boolean;
}
interface SaveInfo {
  name: string;
  title: string;
  subtitle: string;
  modified: number;
  folder: string;
}
interface Status {
  builds: Builds | null;
  game: GameInfo;
  icon: string | null;
  background: string | null;
  lastSave: SaveInfo | null;
  savesDir: string | null;
  gameRunning: boolean;
  otherGameRunning: boolean;
  rebuildRunning: boolean;
  dataRoot: string;
  hostSupported: boolean;
  /** A Steam Deck (its GPU clock row). */
  deck?: boolean;
  os: string;
  osName: string;
  appBundle: string | null;
  finderIcon: boolean;
  version: string;
  /** The feature markers (environment variable names) the build contains. */
  features: string[];
  /** libavcodec for the movies, as mac/play.sh finds it (the Mac and Linux; Windows uses Media Foundation). */
  ffmpeg: string | null;
}
interface CheckItem {
  /** "info": only to know; "optional": absent and not needed. */
  level: "ok" | "warn" | "fail" | "info" | "optional";
  name: string;
  /** English fallback for `key`. */
  message: string;
  /** i18n key under prereq.msg. ("" = the detail is only the path). */
  key: string;
  vars: Record<string, string>;
  path: string | null;
  /** Only some features need it. */
  optional: boolean;
}
interface Prereqs {
  supported: boolean;
  clt: boolean;
  checks: CheckItem[];
  ok: boolean;
  buildsOk: boolean;
  freeGb: number | null;
  brew: boolean;
  brewMissing: string[];
  needGb: number;
  installDir: string;
  /** installDir is the port folder in use: the install goes there and can't be moved. */
  destFixed: boolean;
  /** game/ is extracted there already: the disc image is not needed. */
  extracted: boolean;
  /** The sources are there already (nothing to clone). */
  sources: boolean;
  sourcesUrl: string;
}
/** What the Install card is given (install.rs Inputs). */
interface InstallInputs {
  iso: string;
  key: string;
  /** the Asian / Japanese discs' update 1.04 is not installed (install.rs Inputs.no_update) */
  noUpdate: boolean;
  /** the folder chosen under "Install into" ("" = the app's data folder; install.rs dest_root) */
  dest: string;
}
interface ReportInfo {
  dir: string;
  id: string;
  live: boolean;
  debug: boolean;
  captures: number;
  pending: boolean;
  passes: number;
  bytes: number;
  logBytes: number;
  duration: number | null;
  exit: string | null;
  stopped: boolean;
  crashReport: boolean;
  zip: string | null;
  zipBytes: number;
  triage: Triage | null;
}
interface Triage {
  errors: number;
  warnings: number;
  lines: number;
  fpsAvg: number | null;
  fpsMin: number | null;
  stale: boolean;
  md: string;
  top: { severity: string; title: string; count: number; firstLine: number }[];
}

const $ = <T extends HTMLElement = HTMLElement>(id: string) => document.getElementById(id) as T;
const show = (el: HTMLElement, on: boolean) => el.classList.toggle("hidden", !on);
const tilde = (p: string) => p.replace(/^\/Users\/[^/]+/, "~");

let settings: Settings;
let status: Status | null = null;
let gameRunning = false;
let rebuildRunning = false;
/** The Android page (Windows only), made when the launcher starts. */
let android: AndroidPage | null = null;
const progress = new RebuildProgress();
/** Play is putting a translation into the game folder. */
let preparing = false;

// ---- navigation ----------------------------------------------------------------
// Play is one open page: the everyday settings in cards, the rarer ones in folded sections
// (details.more) under them. Saves & trophies, Controls, Updates and Credits are pages of their own.

function showView(view: string) {
  document.querySelectorAll<HTMLElement>(".view").forEach((v) => v.classList.toggle("active", v.id === `view-${view}`));
  document.querySelectorAll<HTMLElement>(".nav").forEach((b) => b.classList.toggle("active", b.dataset.view === view));
  document.querySelector("main")!.scrollTop = 0;
  if (view === "home") {
    refreshStatus();
    refreshScreens();
    refreshGame();
    moreSections().forEach((d) => d.open && moreOpened(d.id));
  }
  if (view === "saves") {
    refreshSaves();
    refreshTrophies();
  }
  showControls(view === "controls");
  if (view === "controls" && currentOs() === "windows") void renderWinKeys();
  if (view === "updates") {
    renderUpdates();
    refreshPrereqs();
    renderPort();
  }
  if (view === "credits") showCredits();
  if (view === "android") android?.show();
  else android?.hide();
}

/** A page by name, old names included (nav.ts): opens the folded section it is in and scrolls to it. */
function goTo(name: string): boolean {
  const to = resolveGo(name);
  if (!to) return false;
  showView(to.view);
  const fold = to.open ? document.getElementById(to.open) : null;
  if (fold instanceof HTMLDetailsElement && !fold.open) {
    // opened for this visit only (a --view run, a link): the next start shows it as the player left it
    navOpened.add(fold.id);
    fold.open = true;
  }
  const anchor = document.getElementById(to.anchor ?? to.open ?? "");
  if (anchor) requestAnimationFrame(() => anchor.scrollIntoView({ block: "start" }));
  return true;
}

const moreSections = () => Array.from(document.querySelectorAll<HTMLDetailsElement>("details.more"));
/** Folded sections goTo opened: their toggle is not saved in settings.uiOpen. */
const navOpened = new Set<string>();
/** Troubleshooting's body is on screen (scrolled into the window), not only open. */
let troubleInView = true;
const troubleOpen = () => $<HTMLDetailsElement>("more-trouble").open && $("view-home").classList.contains("active") && troubleInView;

/** What a folded section shows is read when it opens. */
function moreOpened(id: string) {
  if (id === "more-trouble") {
    showLog();
    refreshReport();
    updatePreview();
  }
  if (id === "more-mods") refreshMods();
  if (id === "more-window") refreshShaderCache();
  if (id === "more-status") refreshGame();
}

/** Each folded section opens as it was left (settings.uiOpen). */
function initMoreSections() {
  for (const d of moreSections()) {
    d.open = (settings.uiOpen ?? []).includes(d.id);
    d.addEventListener("toggle", () => {
      const was = settings.uiOpen ?? [];
      const now = withOpen(was, d.id, d.open);
      const fromNav = navOpened.delete(d.id) && d.open;
      if (!fromNav && now.join() !== was.join()) {
        settings.uiOpen = now;
        persist();
      }
      if (d.open) moreOpened(d.id);
    });
  }
  // the debug sessions and the variables are read again when Troubleshooting scrolls into view, not
  // while it is open far below the cards
  if (typeof IntersectionObserver !== "undefined") {
    troubleInView = false;
    new IntersectionObserver((es) => {
      const was = troubleInView;
      troubleInView = es.some((e) => e.isIntersecting);
      if (troubleInView && !was && troubleOpen()) {
        refreshSessions();
        updatePreview();
      }
    }).observe(document.querySelector("#more-trouble > .more-body")!);
  }
}

/** The everyday cards show only the setting's name: its hint (and a note that the build lacks it)
 *  go in the tooltip, and stay in the page for screen readers (visually hidden, the control's
 *  aria-describedby). */
let hintSeq = 0;
function compactTooltips() {
  document.querySelectorAll<HTMLElement>(".set-card .opt-text").forEach((txt) => {
    const name = txt.querySelector(".opt-label")?.textContent?.trim() ?? "";
    const parts = Array.from(txt.querySelectorAll<HTMLElement>(":scope > .hint, :scope > .small, .pill"))
      .filter((h) => !h.classList.contains("hidden") && h.textContent?.trim());
    txt.title = [name, ...parts.map((h) => h.textContent!.trim())].join("\n\n");
    const control = txt.parentElement?.querySelector<HTMLElement>(":scope > select, :scope > input, :scope > .switch > input");
    if (!control) return;
    const ids = parts.filter((h) => !h.classList.contains("pill")).map((h) => (h.id ||= `opt-hint-${++hintSeq}`));
    if (ids.length) control.setAttribute("aria-describedby", ids.join(" "));
    else control.removeAttribute("aria-describedby");
  });
  // the words or values in the cards just changed
  scheduleFit();
}

document.querySelectorAll<HTMLElement>(".nav").forEach((b) => b.addEventListener("click", () => showView(b.dataset.view!)));
document.querySelectorAll<HTMLElement>("[data-go]").forEach((b) => b.addEventListener("click", () => goTo(b.dataset.go!)));
document.querySelectorAll<HTMLElement>("[data-url]").forEach((b) =>
  b.addEventListener("click", () => invoke("open_url", { url: b.dataset.url })));

// ---- settings persistence --------------------------------------------------------
let saves = 0; // sent so far
let saving = 0; // sent and not answered yet
async function saveNow() {
  saves++;
  saving++;
  try {
    await invoke("save_settings", { settings });
  } finally {
    saving--;
  }
}
const persist = createSaver(
  saveNow,
  () => {
    flashSaved();
    updatePreview();
  },
);

/** The game's Settings menu (lib.rs menu_changes): what the player changed there goes into the controls here. The
 *  backend takes nothing while a game runs. What the player changed here while it was looking stays. True when
 *  something came. */
async function takeMenuChanges(): Promise<boolean> {
  if (gameRunning) return false;
  for (let p; (p = persist.flush()); ) await p.catch(() => {}); // changed here a moment ago: the backend has to know that it is newer
  const [before, sent, busy] = [structuredClone(settings), saves, saving > 0];
  const m = await invoke<Partial<Settings> | null>("menu_changes").catch(() => null);
  if (!m || !Object.keys(m).length) return false;
  const text = (s: Settings, k: string) => JSON.stringify(s[k as keyof Settings]);
  const mine = Object.keys(m).filter((k) => text(settings, k) !== text(before, k));
  const marks = [...settings.menuPlay.filter((k) => mine.includes(k)), ...(m.menuPlay ?? settings.menuPlay).filter((k) => !mine.includes(k))];
  Object.assign(settings, Object.fromEntries(Object.entries(m).filter(([k]) => !mine.includes(k))), { menuPlay: marks });
  // a save sent before this has the old values, and may have come after the backend's
  if (mine.length || busy || saves !== sent) await saveNow().catch(() => {});
  syncAll();
  renderGame();
  void updatePreview();
  return true;
}

async function updatePreview() {
  try {
    $("preview").textContent = await invoke<string>("launch_preview", { settings, run: playRun() });
  } catch (e) {
    $("preview").textContent = String(e);
  }
}

// ---- shader cache ----------------------------------------------------------------
interface ShaderCacheInfo {
  path: string | null;
  bytes: number;
  files: number;
}
async function refreshShaderCache(msg = "") {
  try {
    const c = await invoke<ShaderCacheInfo>("shader_cache_info");
    $("sc-info").textContent =
      (c.path ? t("sc.size", { size: human(c.bytes), files: c.files, path: tilde(c.path) }) : t("sc.off")) + (msg ? ` — ${msg}` : "");
    $<HTMLButtonElement>("sc-clear").disabled = !c.path || c.files === 0;
  } catch (e) {
    $("sc-info").textContent = String(e);
  }
}
$("sc-clear").addEventListener("click", async () => {
  try {
    await invoke("shader_cache_clear");
    refreshShaderCache(t("sc.cleared"));
  } catch (e) {
    refreshShaderCache(String(e));
  }
});

/** After every change each control is set again (a change can move others: the profile, boss rush). */
const syncers: (() => void)[] = [];
function syncAll() {
  for (const f of syncers) f();
  syncDependent();
}

const WINDOW_SIZES = ["", "1600x900", "1920x1080", "2560x1440", "3840x2160"];
/** Windows and Linux: the classic's list (launcher_res.h pic_size), 4:3 sizes and the Deck's among them. */
const WINDOW_SIZES_PC = ["", "640x480", "800x600", "960x720", "1024x768", "1280x960", "1440x1080", "1280x800", "1600x900", "1920x1080", "2560x1440"];
/** The Frame rate list: the Mac and Linux builds have 60 and 30; Windows has the classic's whole list. */
const FPS_RATES: Record<string, Key> = { "60": "settings.fps60", "30": "settings.fps30" };
const FPS_RATES_WIN: Record<string, Key> = {
  auto: "settings.fpsAuto", "30": "settings.fps30", "50": "settings.fps50", "60": "settings.fps60", unlimited: "settings.fpsUnlimited", custom: "settings.fpsCustom",
};
const FPS_RATES_LINUX: Record<string, Key> = { ...FPS_RATES, unlimited: "settings.fpsUnlimited" };
const fpsRates = () => (currentOs() === "windows" ? FPS_RATES_WIN : currentOs() === "linux" ? FPS_RATES_LINUX : FPS_RATES);
/** The rate as the header says it. */
function fpsLabel(): string {
  if (settings.fps === "custom") return `${settings.customFps || 72} fps`;
  if (settings.fps === "auto" && currentOs() === "windows") return t("settings.fpsAutoMeta");
  return t(fpsRates()[settings.fps] ?? "settings.fps60");
}

/** Windows: the classic launcher's Language list (translations.py list for the game folder; the
 *  choice goes to launcher.ini `language`). */
let winLangs: { id: string; label: string; available: boolean; note: string }[] = [];
function fillWinLangs(gl: HTMLSelectElement) {
  const list = winLangs.length ? winLangs : [{ id: "en", label: "English", available: true, note: "" }];
  for (const l of list) {
    const o = new Option(l.available || !l.note ? l.label : `${l.label} - ${l.note}`, l.id);
    o.disabled = !l.available;
    gl.appendChild(o);
  }
  const cur = settings.gameLang;
  if (cur && !list.some((l) => l.id === cur)) gl.appendChild(new Option(cur, cur));
  gl.value = cur || "en";
}
async function refreshWinLangs() {
  if (currentOs() === "macos") return;
  const got = await invoke<{ choices?: typeof winLangs } | null>("win_languages").catch(() => null);
  winLangs = got?.choices ?? [];
  fillFixedSelects();
  syncAll();
}

function fillFixedSelects() {
  document.querySelectorAll<HTMLSelectElement>("select.size-select").forEach((sel) => {
    sel.innerHTML = "";
    for (const v of currentOs() === "macos" ? WINDOW_SIZES : WINDOW_SIZES_PC) {
      const o = document.createElement("option");
      o.value = v;
      o.textContent = sizeOptionText(v, t("settings.windowSizeDefault"));
      sel.appendChild(o);
    }
  });
  document.querySelectorAll<HTMLSelectElement>("select.fps-select").forEach((sel) => {
    sel.replaceChildren(...Object.entries(fpsRates()).map(([v, k]) => new Option(t(k), v)));
  });
  const gl = $<HTMLSelectElement>("game-lang");
  gl.innerHTML = "";
  if (currentOs() !== "macos") return fillWinLangs(gl);
  const def = document.createElement("option");
  def.value = "";
  def.textContent = t("settings.langDefault");
  gl.appendChild(def);
  for (const l of CONSOLE_LANGS) {
    const o = document.createElement("option");
    o.value = l.code;
    o.textContent = lang() === "en" ? l.en : l.pt;
    gl.appendChild(o);
  }
}

type BoolKey = { [K in keyof Settings]: Settings[K] extends boolean ? K : never }[keyof Settings];
type NumKey = { [K in keyof Settings]: Settings[K] extends number ? K : never }[keyof Settings];
type StrKey = { [K in keyof Settings]: Settings[K] extends string ? K : never }[keyof Settings];

function bindCheck(id: string, key: BoolKey) {
  const el = $<HTMLInputElement>(id);
  const sync = () => (el.checked = settings[key]);
  syncers.push(sync);
  sync();
  el.addEventListener("change", () => {
    settings[key] = el.checked;
    // the launcher's own choice now, for boss rush and co-op too
    settings.menuPlay = settings.menuPlay.filter((k) => k !== key);
    syncAll();
    persist(key === "gameIcon" ? () => refreshStatus() : undefined);
  });
}

function bindRange(id: string, key: NumKey, fmt: (v: number) => string) {
  const el = $<HTMLInputElement>(id);
  const out = $(`${id}-out`);
  const sync = () => {
    el.value = String(settings[key]);
    out.textContent = fmt(Number(el.value));
  };
  syncers.push(sync);
  sync();
  el.addEventListener("input", () => {
    settings[key] = Number(el.value);
    out.textContent = fmt(Number(el.value));
    syncPreset();
    persist();
  });
  el.addEventListener("change", syncAll); // let go: the setting's other slider follows
}

type NumSelectKey = "aniso" | "stallSampleMs";
const NUM_SELECTS: string[] = ["aniso", "stallSampleMs"];

function bindSelect(id: string, key: StrKey | NumSelectKey) {
  const el = $<HTMLSelectElement>(id);
  const sync = () => {
    el.value = String(settings[key]);
    if (el.value !== String(settings[key])) el.selectedIndex = Math.max(0, Array.from(el.options).findIndex((o) => o.value === ""));
  };
  syncers.push(sync);
  sync();
  el.addEventListener("change", () => {
    if (NUM_SELECTS.includes(key)) (settings as unknown as Record<string, number>)[key] = Number(el.value);
    else (settings as unknown as Record<string, string>)[key] = el.value;
    syncAll();
    persist();
  });
}

function bindText(id: string, key: StrKey, after?: () => void) {
  const el = $<HTMLInputElement | HTMLTextAreaElement>(id);
  const sync = () => (el.value = settings[key]);
  syncers.push(sync);
  sync();
  el.addEventListener("change", () => {
    settings[key] = el.value.trim();
    persist(after);
  });
}

/** Image-quality profiles over the three image options (the PS3 look,
 * a light clean-up, everything on). The list shows the one the values match. */
const PRESETS: Record<string, Pick<Settings, "aniso" | "aa" | "sharpen">> = {
  native: { aniso: 0, aa: "", sharpen: 0 },
  balanced: { aniso: 4, aa: "fxaa", sharpen: 0.2 },
  quality: { aniso: 16, aa: "smaa", sharpen: 0.35 },
};
function currentPreset(): string {
  for (const [name, p] of Object.entries(PRESETS)) {
    if (settings.aniso === p.aniso && settings.aa === p.aa && Math.abs(settings.sharpen - p.sharpen) < 0.005) return name;
  }
  return "custom";
}
/** Custom was picked or its rows were used: it stays, even where the values match a profile. */
let customQuality = false;
function syncPreset() {
  const now = customQuality ? "custom" : currentPreset();
  $<HTMLSelectElement>("preset").value = now;
  document.querySelectorAll<HTMLElement>(".custom-quality").forEach((row) => show(row, now === "custom"));
}

// ---- screens (PS3_DISPLAY) --------------------------------------------------------
let screens: string[] = [];
async function refreshScreens() {
  screens = await invoke<string[]>("list_screens").catch(() => []);
  fillScreens();
}
/** The main screen (the default), the connected ones, and the saved one when it is not
 * connected now. */
function fillScreens() {
  const sel = $<HTMLSelectElement>("display");
  sel.replaceChildren(new Option(t("settings.screenMain"), ""));
  for (const n of screens) sel.append(new Option(n, n));
  const cur = settings.display;
  if (cur && !screens.includes(cur)) sel.append(new Option(t("settings.screenMissing", { name: cur }), cur));
  sel.value = cur;
}

// ---- what the build supports ------------------------------------------------------
/** A control whose variable the build does not read says so and is disabled:
 * `data-feature` names the variable, or several as A|B when any of them will do.
 * An <option> is disabled and marked instead. No executable yet: nothing to say. */
function renderFeatures() {
  const have = new Set(status?.features ?? []);
  const known = !!status?.builds?.eboot;
  const lacks = (spec: string) => known && !spec.split("|").some((m) => have.has(m));
  document.querySelectorAll<HTMLOptionElement>("option[data-feature]").forEach((o) => {
    const off = lacks(o.dataset.feature!);
    o.disabled = off;
    o.textContent = (o.dataset.label ??= o.textContent ?? "") + (off ? ` (${t("feature.short")})` : "");
  });
  document.querySelectorAll<HTMLElement>("[data-feature]:not(option)").forEach((el) => {
    const missing = lacks(el.dataset.feature!);
    el.classList.toggle("feature-off", missing);
    if (missing) el.title = t("feature.unavailable", { name: el.dataset.feature!.split("|")[0] });
    else el.removeAttribute("title");
    let note = el.querySelector<HTMLElement>(":scope > .needs-rebuild, :scope > .opt-text > .needs-rebuild");
    if (missing && !note) {
      note = document.createElement("p");
      note.className = "hint hint-warn needs-rebuild";
      const head = el.querySelector(":scope > h2, :scope > .section-head");
      if (head) head.after(note);
      else el.querySelector(".opt-text")?.append(note);
    }
    if (note) {
      note.textContent = t("feature.unavailable", { name: el.dataset.feature!.split("|")[0] });
      show(note, missing);
    }
  });
  document.querySelectorAll<HTMLElement>("details.more[data-hide-if-off]").forEach((d) => {
    const parts = Array.from(d.querySelectorAll<HTMLElement>("[data-feature]:not(option)"));
    show(d, !parts.length || parts.some((p) => !p.classList.contains("feature-off")));
  });
  compactTooltips();
  lockFeatures();
}

/** Disabled wins over whatever syncDependent decided: run after it. */
function lockFeatures() {
  document.querySelectorAll<HTMLElement>(".feature-off").forEach((el) => {
    el.querySelectorAll<HTMLInputElement | HTMLSelectElement | HTMLButtonElement | HTMLTextAreaElement>("input, select, textarea, button").forEach((c) => (c.disabled = true));
  });
}

function bindSettings() {
  fillFixedSelects();
  bindCheck("game-icon", "gameIcon");
  bindCheck("gamma-on", "gammaOverride");
  bindCheck("show-fps", "showFps");
  bindCheck("keep-awake", "keepAwake");
  bindCheck("pad-log", "padLog");
  bindCheck("video", "movies");
  bindCheck("skip-intro", "skipIntro");
  // before bindSelect's own listener: it needs the Game that was chosen until now
  $<HTMLSelectElement>("game-copy").addEventListener("change", () => gameChosen($<HTMLSelectElement>("game-copy").value));
  bindSelect("game-copy", "gameCopy");
  // the saves shown and the languages offered are this Game's
  for (const id of ["game-copy", "coop"]) $(id).addEventListener("change", () => persist(() => {
    void refreshStatus();
    void refreshWinLangs();
  }));
  $<HTMLSelectElement>("random-run").addEventListener("change", () => runChosen(Number($<HTMLSelectElement>("random-run").value)));
  bindSelect("br-souls", "brSouls");
  bindSelect("random-hp", "randomHp");
  bindSelect("coop", "coop");
  bindText("coop-join", "coopJoin");
  $("coop-join").addEventListener("input", () => $("coop-join").removeAttribute("aria-invalid"));
  bindCheck("god-mode", "godMode");
  bindCheck("easy-mode", "easyMode");
  bindCheck("omniroll", "omniroll");
  bindCheck("mana-regen", "manaRegen");
  syncers.push(renderPlayMode);
  // Windows (launcher.ini): the classic launcher's own choices
  for (const [id, key] of [
    ["vrr", "vrr"], ["power-save", "powerSave"], ["pin-cores", "pinCores"], ["shadow-scale", "shadowScale"], ["keys-by-letter", "keysByLetter"],
    ["record", "record"], ["no-rebuild", "noRebuild"], ["gpu-warm", "gpuWarm"], ["tex-dump", "texDump"],
  ] as const) bindCheck(id, key);
  bindSelect("hdr", "hdr");
  bindCheck("shadow-scale-linux", "shadowScale");
  bindCheck("async-shaders", "asyncShaders");
  bindSelect("gpu-clock", "gpuClock");
  const customFps = $<HTMLInputElement>("custom-fps");
  const customSync = () => {
    customFps.value = String(settings.customFps || 72);
    show($("custom-fps-row"), currentOs() === "windows" && settings.fps === "custom");
  };
  syncers.push(customSync);
  customSync();
  customFps.addEventListener("change", () => {
    const n = Math.round(Number(customFps.value));
    settings.customFps = Number.isFinite(n) && n > 0 ? Math.min(240, Math.max(31, n)) : 72;
    syncAll();
    persist(() => renderHome());
  });
  syncers.push(renderFfmpegWarn);
  bindCheck("verbose-log", "verboseLog");
  bindCheck("update-auto", "autoUpdateCheck");
  bindCheck("mouse-on", "mouse");
  bindCheck("mouse-invert", "mouseInvertY");
  bindCheck("mouse-invert-x", "mouseInvertX");
  bindCheck("mouse-capture", "mouseCapture");
  bindCheck("rumble-on", "rumble");
  bindCheck("audio-mute", "audioMute");
  bindCheck("vsync", "vsync");
  bindCheck("game-window-icon", "gameWindowIcon");
  bindCheck("mods-dump", "modsDump");
  bindSelect("window-mode", "windowMode");
  bindSelect("display", "display");
  bindSelect("res-scale", "resScale");
  bindSelect("upscale", "upscale");
  bindSelect("aspect", "aspect");
  bindSelect("screen-shape", "screenShape");
  bindCheck("mod-menu", "modMenu");
  bindSelect("scale-filter", "scaleFilter");
  bindSelect("lut-preset", "lutPreset");
  bindSelect("fps-rate", "fps");
  bindSelect("input-mode", "inputMode");
  bindSelect("window-size", "windowSize");
  bindSelect("game-lang", "gameLang");
  // the profile's three options are also under Quality: Custom (this before their own listeners, which update the list)
  for (const id of ["q-aa", "q-sharpen", "q-aniso"]) for (const ev of ["input", "change"]) $(id).addEventListener(ev, () => (customQuality = true));
  bindSelect("aa", "aa");
  bindSelect("aniso", "aniso");
  bindSelect("q-aa", "aa");
  bindSelect("q-aniso", "aniso");
  bindSelect("stall-sample", "stallSampleMs");
  for (const id of ["sharpen", "q-sharpen"]) bindRange(id, "sharpen", (v) => (v > 0 ? `${Math.round(v * 100)}%` : t("settings.off")));
  bindRange("gamma", "gamma", (v) => v.toFixed(2));
  bindRange("vibrance", "vibrance", (v) => (Math.abs(v) < 0.005 ? t("settings.off") : `${v > 0 ? "+" : ""}${Math.round(v * 100)}%`));
  bindRange("contrast", "contrast", (v) => (Math.abs(v - 1) < 0.005 ? t("settings.off") : `${Math.round(v * 100)}%`));
  const pct = (v: number) => (v > 0.005 ? `${Math.round(v * 100)}%` : t("settings.off"));
  bindRange("vignette", "vignette", pct);
  bindRange("grain", "grain", pct);
  bindRange("lut-strength", "lutStrength", (v) => `${Math.round(v * 100)}%`);
  const lutSync = () => {
    $("lut-file").textContent = settings.lutPath ? tilde(settings.lutPath) : t("settings.lutNone");
  };
  syncers.push(lutSync);
  lutSync();
  $("lut-pick").addEventListener("click", async () => {
    const p = await open({ title: t("settings.lut"), filters: [{ name: "PNG", extensions: ["png"] }] });
    if (typeof p === "string") {
      settings.lutPath = p;
      syncAll();
      persist();
    }
  });
  $("lut-clear").addEventListener("click", () => {
    settings.lutPath = "";
    syncAll();
    persist();
  });
  bindRange("mouse-sens", "mouseSens", (v) => `${v.toFixed(2)}×`);
  bindRange("mouse-dz", "mouseDeadzone", (v) => String(v));
  bindRange("rumble-strength", "rumbleStrength", (v) => `${v}%`);
  bindText("ffmpeg-avcodec", "ffmpegAvcodec");
  bindText("ffmpeg-avutil", "ffmpegAvutil");
  bindText("extra-env", "extraEnv");
  bindText("char-name", "charName");
  syncers.push(syncPreset);
  syncPreset();
  $("preset").addEventListener("change", () => {
    const p = PRESETS[$<HTMLSelectElement>("preset").value];
    customQuality = !p;
    if (!p) return syncAll(); // Custom: the values stay, its rows open
    Object.assign(settings, p);
    // SMAA only where the build has it
    if (settings.aa === "smaa" && status?.builds?.eboot && !(status.features ?? []).includes("smaa")) settings.aa = "fxaa";
    syncAll();
    persist();
  });
  // the extra variables are saved as they are typed
  $("extra-env").addEventListener("input", () => {
    settings.extraEnv = $<HTMLTextAreaElement>("extra-env").value;
    persist();
  });
  for (const [btn, key, name] of [["pick-avcodec", "ffmpegAvcodec", "libavcodec"], ["pick-avutil", "ffmpegAvutil", "libavutil"]] as const) {
    $(btn).addEventListener("click", async () => {
      const p = await open({ title: name, defaultPath: "/opt/homebrew/lib", filters: [{ name: "dylib", extensions: ["dylib"] }] });
      if (typeof p === "string") {
        settings[key] = p;
        syncAll();
        persist();
      }
    });
  }
  $("rumble-test").addEventListener("click", testRumble);
  $("finder-icon").addEventListener("click", toggleFinderIcon);
  const ui = $<HTMLSelectElement>("ui-lang");
  ui.value = settings.uiLang;
  ui.addEventListener("change", () => {
    settings.uiLang = ui.value;
    sessionStorage.setItem("uiLang", ui.value); // for a reload (Restore defaults): boot.ts
    applyLang(ui.value as Lang);
    persist();
  });
  $("reset").addEventListener("click", async () => {
    const yes = await ask(t("settings.resetAsk"), { title: t("settings.reset"), kind: "warning" });
    if (!yes) return;
    const keep: Partial<Settings> = {
      uiLang: settings.uiLang,
      portDir: settings.portDir,
      install: settings.install,
      saveBackupsKeep: settings.saveBackupsKeep,
      charName: settings.charName,
      uiOpen: settings.uiOpen,
    };
    // Windows: launcher.ini's (the classic launcher's) own defaults
    const win: Partial<Settings> = currentOs() === "windows" ? { fps: "auto", brSouls: "2", gameLang: "en" } : {};
    Object.assign(settings, DEFAULTS, win, keep);
    await invoke("save_settings", { settings });
    location.reload();
  });
  syncDependent();
}

/** lib.rs Settings::default() for the options the Restore button resets. */
const DEFAULTS: Partial<Settings> = {
  gameLang: "",
  fps: "60",
  movies: true,
  skipIntro: false,
  gameCopy: "game",
  brSouls: "1",
  randomHp: "",
  godMode: false,
  easyMode: false,
  omniroll: false,
  manaRegen: false,
  menuPlay: [],
  coop: "off",
  coopJoin: "",
  windowSize: "",
  windowMode: "windowed",
  display: "",
  vsync: true,
  resScale: "",
  upscale: "",
  aspect: "",
  screenShape: "",
  modMenu: false,
  scaleFilter: "",
  gameWindowIcon: true,
  gameIcon: false,
  aa: "",
  sharpen: 0,
  aniso: 0,
  gammaOverride: false,
  gamma: 1,
  vibrance: 0,
  contrast: 1,
  vignette: 0,
  grain: 0,
  lutPath: "",
  lutStrength: 1,
  lutPreset: "",
  mods: [],
  modsDump: false,
  inputMode: "both",
  mouse: true,
  mouseSens: 1,
  mouseInvertY: false,
  mouseInvertX: false,
  mouseDeadzone: 30,
  mouseCapture: true,
  rumble: true,
  rumbleStrength: 100,
  audioMute: false,
  showFps: false,
  keepAwake: true,
  ffmpegAvcodec: "",
  ffmpegAvutil: "",
  verboseLog: false,
  padLog: false,
  stallSampleMs: 0,
  extraEnv: "",
  rebuildSteps: [],
  jobs: 0,
  autoUpdateCheck: true,
  customFps: 72,
  vrr: false,
  powerSave: false,
  hdr: "",
  pinCores: true,
  shadowScale: false,
  asyncShaders: true,
  gpuClock: "800",
  keysByLetter: false,
  record: true,
  noRebuild: false,
  gpuWarm: false,
  texDump: false,
};

function syncDependent() {
  scheduleFit();
  $<HTMLInputElement>("gamma").disabled = !settings.gammaOverride;
  for (const id of ["mouse-sens", "mouse-invert", "mouse-invert-x", "mouse-dz", "mouse-capture"]) $<HTMLInputElement>(id).disabled = !settings.mouse;
  $<HTMLInputElement>("rumble-strength").disabled = !settings.rumble;
  $<HTMLInputElement>("lut-strength").disabled = !settings.lutPath && !settings.lutPreset;
  $<HTMLButtonElement>("lut-clear").disabled = !settings.lutPath;
  for (const id of ["ffmpeg-avcodec", "ffmpeg-avutil", "pick-avcodec", "pick-avutil"]) ($(id) as HTMLInputElement).disabled = !settings.movies;
  lockFeatures();
}

/** A short pulse through the web view's own Gamepad API, at the chosen strength,
 * so the player feels what the game will do. The game itself goes through SDL. */
async function testRumble() {
  const msg = $("rumble-test-msg");
  msg.textContent = "";
  const pads = (navigator.getGamepads ? Array.from(navigator.getGamepads()) : []).filter((p): p is Gamepad => !!p);
  if (!pads.length) {
    msg.textContent = t("settings.rumbleTestNoPad");
    return;
  }
  type Actuator = { playEffect?: (type: string, params: Record<string, number>) => Promise<unknown> };
  const act = (pads[0] as unknown as { vibrationActuator?: Actuator }).vibrationActuator;
  if (!act?.playEffect) {
    msg.textContent = t("settings.rumbleTestNoSupport");
    return;
  }
  const k = Math.min(1, settings.rumbleStrength / 100);
  try {
    await act.playEffect("dual-rumble", { duration: 500, startDelay: 0, strongMagnitude: k, weakMagnitude: k });
  } catch {
    msg.textContent = t("settings.rumbleTestNoSupport");
  }
}

function applyLang(l: Lang) {
  setLang(l);
  translateDom();
  android?.render();
  fillFixedSelects();
  syncAll();
  renderHome();
  renderFinderIcon();
  renderProgress();
  renderPrereqs();
  renderInstall();
  renderPort();
  renderGame();
  renderControls();
  void renderWinKeys();
  renderTrophies();
  renderMods();
  fillScreens();
  renderFeatures();
  renderSaves();
  renderReport();
  renderSessions();
  renderLog();
  renderUpdates();
  relabelWindowsSetup();
  compactTooltips();
}

// ---- the Dock / Finder icon from the disc ----------------------------------------
function renderFinderIcon(msg?: string) {
  const can = !!status?.appBundle && status.os === "macos" && (!!status.icon || status.finderIcon);
  show($("finder-icon-row"), can);
  $("finder-icon").textContent = t(status?.finderIcon ? "settings.finderIconUnset" : "settings.finderIconSet");
  $("finder-icon-msg").textContent = msg ?? t("settings.finderIconHint");
}

async function toggleFinderIcon() {
  if (!status) return;
  const btn = $<HTMLButtonElement>("finder-icon");
  btn.disabled = true;
  try {
    status.finderIcon = await invoke<boolean>("finder_icon", { set: !status.finderIcon });
    renderFinderIcon(t("settings.finderIconDone"));
  } catch (e) {
    renderFinderIcon(t("settings.finderIconFailed", { e: String(e) }));
  } finally {
    btn.disabled = false;
  }
}

// ---- home ---------------------------------------------------------------------
let statusSeq = 0;
let osApplied = false;
async function refreshStatus() {
  const seq = ++statusSeq;
  const s = await invoke<Status>("get_status");
  if (seq !== statusSeq) return;
  status = s;
  // the first status always: the words start as the Mac's, so on a Mac the systems would compare equal and the
  // rows of the other systems (data-os) would never be hidden
  if (!osApplied || s.os !== currentOs()) applyOs(s);
  osApplied = true;
  gameRunning = s.gameRunning;
  rebuildRunning = s.rebuildRunning || rebuildRunning;
  $("app-version").textContent = `v${s.version}`;
  renderHome();
  renderFinderIcon();
  renderPort();
  renderGame();
  renderFeatures();
  renderLinuxExtras();
  refreshSteam();
  await refreshRuns();
}

/** Boss rush and the Randomiser play copies of their own, which co-op cannot go with. */
const ownCopy = () => settings.gameCopy === "bossrush" || settings.gameCopy.startsWith("random");

// ---- the Randomiser's runs (runs.ts) -------------------------------------------
let randomRuns: Runs = { runs: [], last: 1 };
/** The run chosen in the box; 0 until it is first filled. Not a setting: never saved. */
let chosenRun = 0;
let runsRoot: string | undefined;
const playRun = () => (isRandom(settings.gameCopy) && chosenRun ? chosenRun : null);

function renderRuns() {
  const sel = $<HTMLSelectElement>("random-run");
  const names: Record<string, Key> = { items: "settings.run.items", enemies: "settings.run.enemies", both: "settings.run.both" };
  sel.replaceChildren(
    ...runEntries(randomRuns).map((e) => {
      const what = names[e.mode] ? `  (${t(names[e.mode])})` : "";
      return new Option(e.isNew ? t("settings.run.new", { n: e.number }) : t("settings.run.n", { n: e.number }) + what, String(e.number));
    }),
  );
  sel.value = String(chosenRun || selectRun(randomRuns, 0));
  scheduleFit();
}

/** Reads the runs again, keeping the chosen one. A port folder seen for the first time (the
 *  launcher's start too): its last played run, which brings back its mode and enemy HP. */
async function refreshRuns() {
  const root = status?.builds?.root ?? "";
  const list = await invoke<Runs>("random_runs").catch(() => null);
  if (!list) return;
  const first = root !== runsRoot;
  runsRoot = root;
  randomRuns = list;
  chosenRun = selectRun(list, first ? 0 : chosenRun);
  renderPlayMode();
  if (first && isRandom(settings.gameCopy)) {
    const next = restoreRun(list, chosenRun, settings);
    if (next.gameCopy !== settings.gameCopy || next.randomHp !== settings.randomHp) {
      Object.assign(settings, next);
      // at once, not debounced: Play (--play) reads the saved settings
      await invoke("save_settings", { settings });
      syncAll();
    }
  }
  updatePreview();
}

function runChosen(n: number) {
  chosenRun = n;
  Object.assign(settings, restoreRun(randomRuns, n, settings));
  syncAll();
  persist();
}

/** The Game switched to the Randomiser: the choice stands, the selected run's enemy HP comes back. */
function gameChosen(game: string) {
  if (isRandom(game) && !isRandom(settings.gameCopy)) {
    settings.randomHp = restoreRun(randomRuns, chosenRun, { gameCopy: game, randomHp: settings.randomHp }, true).randomHp;
  }
}

/** World and Co-op: boss rush's souls only with boss rush; enemy HP only with random enemies; co-op
 *  not with boss rush or the Randomiser; Join's code box
 *  only with Join; Host shows this PC's join code on its network. */
let coopCode: string | null | undefined;
/** "a X b" at X -> "a ", "X", " b". */
const splitAt = (s: string, at: string[]) => at.reduce((parts, x) => parts.flatMap((p) => p.split(x).flatMap((q, i) => (i ? [x, q] : [q]))), [s]);
/** Host over the internet: undefined = not asked, null = asking the router. */
let coopNet: { code: string | null; why: string | null } | null | undefined;
function renderPlayMode() {
  const own = ownCopy();
  show($("random-run-row"), isRandom(settings.gameCopy));
  renderRuns();
  show($("br-souls-row"), settings.gameCopy === "bossrush");
  show($("random-hp-row"), settings.gameCopy === "random_enemies" || settings.gameCopy === "random_both");
  $<HTMLSelectElement>("coop").disabled = own;
  show($("coop-join-row"), !own && settings.coop === "join");
  const host = !own && settings.coop === "host";
  if (host && coopCode === undefined) {
    coopCode = null;
    invoke<string | null>("coop_lan_code").then((c) => {
      coopCode = c;
      renderPlayMode();
    }).catch(() => {});
  }
  if (!host && coopNet) coopCode = coopNet = undefined; // the address can change: Host asks again next time
  if (host && coopNet === undefined) {
    coopNet = null;
    invoke<{ code: string | null; why: string | null }>("coop_internet_code").catch(() => ({ code: null, why: null })).then((r) => {
      coopNet = r;
      renderPlayMode();
    });
  }
  const net = !coopNet ? t("settings.coopNetAsking")
    : coopNet.code ? t("settings.coopNetCode", { code: coopNet.code })
    : [t("settings.coopNetNo"), coopNet.why ? t(`settings.coopNetNo.${coopNet.why}` as Key) : ""].join(" ").trim();
  const words = host ? [net, coopCode ? t("settings.coopCode", { code: coopCode }) : ""].filter(Boolean).join("\n") : "";
  // the codes stay on one line each: their hyphens are places to break
  const codes = [coopNet?.code, coopCode].filter((c): c is string => !!c);
  $("coop-code").replaceChildren(...splitAt(words, codes).map((p) => (codes.includes(p) ? el("span", "join-code", p) : p)));
  renderLinuxExtras();
}

/** True aspect ratio and the mod menu (Linux): the menu knows only the US disc's addresses, so its
 *  row goes away for another release; it is off with boss rush and co-op; a true shape replaces
 *  Picture shape. A row the build lacks stays disabled (renderFeatures). */
function renderLinuxExtras() {
  const id = status?.game.titleId;
  const otherDisc = !!id && id !== "BLUS30443";
  // the true shape has its camera hunks for every disc (US, Europe, Asia, Japan); the mod menu for the US one
  const noShape = !!id && !["BLUS30443", "BLES00932", "BCAS20071", "BCJS30022"].includes(id);
  $("screen-shape-row").classList.toggle("region-off", noShape);
  $("mod-menu-row").classList.toggle("region-off", otherDisc);
  const lacking = (row: string) => $(row).classList.contains("feature-off");
  $<HTMLInputElement>("mod-menu").disabled = lacking("mod-menu-row") || settings.gameCopy === "bossrush" || (!ownCopy() && settings.coop !== "off");
  $<HTMLSelectElement>("aspect").disabled =
    (currentOs() === "linux" || currentOs() === "windows") && !!settings.screenShape && !noShape && !lacking("screen-shape-row");
}

/** The system the launcher runs on: its rows (boot.ts), its words (i18n forOs) and its lists. */
function applyOs(s: Status) {
  markOs(s.os, s.osName);
  translateDom();
  // the lists and words that depend on the system (the Frame rate list, "this PC's language")
  fillFixedSelects();
  fillScreens();
  if (s.os === "windows") windowsSteps();
  numberSteps(document);
  syncAll();
  compactTooltips();
  void refreshWinLangs();
  void renderWinKeys();
}

/** Windows keeps these in launcher.ini, which has the classic launcher's steps (launcher_ini.rs PICS):
 *  the sliders offer the same ones, and the Character name has no "Slayer" (a text box opens). */
function windowsSteps() {
  for (const [id, min, max, step] of [["sharpen", 0, 1, 0.25], ["q-sharpen", 0, 1, 0.25], ["vibrance", -0.5, 0.5, 0.25], ["contrast", 0.9, 1.2, 0.1], ["vignette", 0, 0.75, 0.25], ["grain", 0, 0.75, 0.25]] as const) {
    const r = $<HTMLInputElement>(id);
    // step before value: the control snaps what it holds
    Object.assign(r, { min: String(min), step: String(step), max: String(max) });
  }
  PRESETS.balanced.sharpen = 0.25;
  PRESETS.quality.sharpen = 0.5;
  $<HTMLInputElement>("char-name").placeholder = "";
}

const TITLE_ID = "BLUS30443";

/** What keeps Play from working, the first one only. */
function blocker(): { title: Key; text: string; act: Key; run: () => void } | null {
  if (!status || !status.hostSupported) return null;
  const b = status.builds;
  if ((!b || !b.ok) && installCard()) return null; // the Install the game card says it all
  // Windows: the Setup view installs and repairs (src/setup)
  if ((!b || !b.ok) && setupSupported()) {
    return { title: "block.builds", text: t("block.noPort"), act: "block.buildsAct", run: () => void openSetup() };
  }
  if (!b || !b.ok) {
    return {
      title: "block.builds",
      text: b ? t("block.buildsText", { dir: tilde(b.root), missing: b.missing.join(", ") }) : t("block.noPort"),
      act: "block.buildsAct",
      run: () => void goTo("updates:install"),
    };
  }
  const g = status.game;
  if (g.root && !g.ours) {
    return { title: "block.notOurs", text: t("block.notOursText", { id: g.titleId || "?", dir: tilde(g.root) }), act: "block.buildsAct", run: () => void goTo("updates:install") };
  }
  return null;
}

function renderHome() {
  if (!status) return;
  const g = status.game;
  const b = status.builds;
  const cover = $<HTMLImageElement>("cover");
  if (status.icon) cover.src = status.icon;
  show(cover, !!status.icon);
  $("hero-art").style.backgroundImage = status.background ? `url(${status.background})` : "";
  $("hero").classList.toggle("no-art", !status.background);
  $("game-title").textContent = g.title || "Demon's Souls";
  $("game-id").textContent = `${g.titleId || TITLE_ID} · ${t("home.version")} ${g.appVer || "01.00"}`;
  const meta: string[] = [];
  if (b?.builtAt) meta.push(`${t("home.builtAt")} ${new Date(b.builtAt * 1000).toLocaleString(lang())}`);
  meta.push(fpsLabel());
  $("game-meta").textContent = meta.join(" · ");

  const block = blocker();
  show($("home-blocker"), !!block && !gameRunning);
  if (block) {
    $("home-blocker-title").textContent = t(block.title);
    $("home-blocker-text").textContent = block.text;
    $("home-blocker-act").textContent = t(block.act);
    $("home-blocker-act").onclick = block.run;
  }
  renderInstall();

  const play = $<HTMLButtonElement>("play");
  $("play-label").textContent = t(gameRunning ? "home.stop" : "home.play");
  play.classList.toggle("stop", gameRunning);
  play.disabled = !gameRunning && (preparing || rebuildRunning || !status.hostSupported || !b?.ok || status.otherGameRunning || !!block);
  show($("run-state"), gameRunning || status.otherGameRunning);
  $("run-state-text").textContent = t(gameRunning ? "home.running" : "home.otherRunning");
  show($("make-shortcut"), !!status.appBundle && status.os === "macos" && !!b?.ok);
  show($("home-unsupported"), !status.hostSupported);
  show($("gpu-clock-row"), !!status.deck);
  renderSteam();
  renderStatusList();
  renderReport();
  renderUpdates();

  // the last save, one line in the header: the character, the area, when
  const s = status.lastSave;
  const box = $("save-info");
  box.replaceChildren();
  box.classList.toggle("muted", !s);
  if (!s) box.textContent = t("home.noSave");
  else {
    const st = el("strong", "", s.subtitle || s.title || s.name);
    const rest = [s.subtitle && s.title ? s.title : "", s.modified ? new Date(s.modified * 1000).toLocaleString(lang()) : ""].filter(Boolean);
    box.append(st, rest.length ? ` · ${rest.join(" · ")}` : "");
  }
  box.title = box.textContent ?? "";
}

function renderStatusList() {
  if (!status) return;
  const b = status.builds;
  const g = status.game;
  const live = !!report?.live && gameRunning;
  const rows: [Key, string, string?][] = [];
  rows.push([
    "home.st.state",
    rebuildRunning
      ? t("home.st.rebuilding")
      : gameRunning
        ? t(live ? "home.st.diag" : "home.st.running")
        : b?.ok
          ? t("home.st.ready")
          : t("home.st.notBuilt"),
    gameRunning || b?.ok ? "ok-text" : "warn-text",
  ]);
  rows.push(["home.st.disc", g.root ? (g.extracted ? tilde(g.root) : t("home.st.partial")) : t("home.st.noDisc"), g.root && g.extracted ? undefined : "warn-text"]);
  const decoder = !!status.ffmpeg || status.os === "windows"; // Windows: Media Foundation
  rows.push(["home.st.movies", decoder ? (settings.movies ? t(status.ffmpeg ? "home.st.moviesOn" : "home.st.moviesOnWin") : t("settings.off")) : t("home.st.noFfmpeg"), decoder || !settings.movies ? undefined : "warn-text"]);
  if (b) rows.push(["home.st.port", tilde(b.root)]);
  const dl = $("status-list");
  dl.replaceChildren();
  for (const [k, v, cls] of rows) {
    const dt = document.createElement("dt");
    dt.textContent = t(k);
    const dd = document.createElement("dd");
    dd.textContent = v;
    if (cls) dd.className = cls;
    dl.append(dt, dd);
  }
}

/** The line under the header. `refused`: why Play did not start, in the warning colour until the next message. */
function homeMsg(text: string, refused = false) {
  const msg = $("home-msg");
  msg.textContent = text;
  msg.classList.toggle("refused", refused);
}

// Play puts a translation into the game folder first (prepare_language): how far it is
let langSince = 0;
listen<{ id: string; frac: number }>("language-progress", ({ payload: { id, frac } }) => {
  if (!starting) return;
  if (!langSince) langSince = Date.now();
  const sel = $<HTMLSelectElement>("game-lang");
  const lang = Array.from(sel.options).find((o) => o.value === id)?.text ?? id;
  const adding = id !== "" && id !== "en";
  const secs = (Date.now() - langSince) / 1000;
  const min = frac > 0.06 && secs > 10 ? Math.max(1, Math.round((secs * (1 - frac)) / frac / 60)) : 0;
  homeMsg(adding ? t("home.langInstall", { lang, pct: Math.floor(frac * 100), eta: min ? `, ${t("install.eta", { min })}` : "" }) : t("home.langRemove"));
  show($("lang-progress"), adding);
  $("lang-bar").style.width = `${(frac * 100).toFixed(1)}%`;
});

let starting = false;
async function startGame(diagnostic: boolean) {
  if (starting) return;
  starting = true;
  try {
    await takeMenuChanges();
    // Windows: the chosen translation goes into the game folder first (Arabic: a few minutes)
    if (currentOs() !== "macos") {
      homeMsg(t("home.preparing"));
      langSince = 0;
      preparing = $<HTMLButtonElement>("play").disabled = true;
      try {
        await invoke("prepare_language");
      } finally {
        preparing = $<HTMLButtonElement>("play").disabled = false;
        show($("lang-progress"), false);
      }
    }
    const r = await invoke<{ log: string; backup: string | null; backupError: string | null; report: string | null }>("play", { diagnostic, run: playRun() });
    gameRunning = true;
    homeMsg(
      (r.report ? t("home.startedDiag", { dir: tilde(r.report) }) : t("home.started", { log: tilde(r.log) })) +
        (r.backup ? t("home.backedUp", { id: r.backup }) : "") +
        (r.backupError ? t("home.backupFailed", { e: r.backupError }) : ""),
    );
    $("report-msg").textContent = "";
  } catch (e) {
    const err = String(e);
    const join = err.startsWith("join:"); // coop.rs join_problem: "join:<why>"
    if (join) $("coop-join").setAttribute("aria-invalid", "true");
    homeMsg(
      err === "other-running" ? t("home.otherRunningRefused")
        : err.startsWith("no-copy:") ? t("home.noCopy")
        : join ? t(`settings.coopBad.${err.slice(5)}` as Key, { code: settings.coopJoin.trim() })
        : err,
      true,
    );
  } finally {
    starting = false;
  }
  await refreshStatus();
  refreshReport();
}

$("play").addEventListener("click", async () => {
  if (gameRunning) {
    await invoke("stop_game").catch((e) => homeMsg(String(e), true));
    return;
  }
  // Windows: run.py status first; a stale build gets the plan card instead (gui_design.md 3.8)
  if (setupSupported() && (await playChecked().catch(() => false))) return;
  await startGame(false);
});

$("make-shortcut").addEventListener("click", async () => {
  const btn = $<HTMLButtonElement>("make-shortcut");
  btn.disabled = true;
  try {
    const path = await invoke<string>("create_play_shortcut");
    homeMsg(t("home.shortcutDone", { path: tilde(path) }));
  } catch (e) {
    homeMsg(t("home.shortcutFailed", { e: String(e) }));
  } finally {
    btn.disabled = false;
  }
});
$("go-saves").addEventListener("click", () => showView("saves"));
$("open-saves").addEventListener("click", async () => {
  const p = await invoke<Record<string, string>>("log_paths");
  if (status?.lastSave?.folder ?? p.saves) invoke("reveal", { path: status?.lastSave?.folder ?? p.saves });
});
$("open-log").addEventListener("click", async () => {
  const p = await invoke<Record<string, string>>("log_paths");
  invoke("reveal", { path: p.game });
});

// ---- the game files ---------------------------------------------------------------
async function refreshGame() {
  try {
    const g = await invoke<GameInfo>("game_status");
    if (status) status.game = g;
  } catch {
    /* keep the last one */
  }
  renderGame();
}

function renderGame() {
  if (!status) return;
  const g = status.game;
  $("disc-path").textContent = g.root ? tilde(g.root) : t("disc.none");
  const st = $("disc-state");
  st.className = "pill " + (g.root ? (g.ours && g.extracted ? "" : g.ours ? "warn" : "bad") : "warn");
  st.textContent = g.root ? (g.ours ? (g.extracted ? `${g.titleId} ${g.appVer}`.trim() : t("disc.partial")) : t("disc.notOurs")) : t("disc.notMounted");
  $("disc-image").textContent = g.image ? t("disc.fromImage", { img: tilde(g.image) }) : "";
  show($("disc-open"), !!g.root);
  // Windows plays the movies through Media Foundation: no FFmpeg to find
  $("ffmpeg-state").textContent = status.os === "windows" ? "" : status.ffmpeg ? t("settings.ffmpegFound", { path: tilde(status.ffmpeg) }) : t("settings.ffmpegMissing");
  renderFfmpegWarn();
  compactTooltips();
}

/** Movies on and no FFmpeg (they are skipped): a line on the World card. The Mac and Linux only
 *  (Windows decodes them with Media Foundation), on Linux once there is a build. */
function renderFfmpegWarn() {
  const warn = $("ffmpeg-warn");
  const known = status?.os === "macos" || (status?.os === "linux" && !!status?.builds?.eboot);
  const missing = !!status && known && !status.ffmpeg && settings.movies;
  warn.textContent = missing ? t("settings.ffmpegMissing") : "";
  show(warn, missing);
}

for (const [btn, folder] of [["mods-open-win", "mods"], ["textures-open-win", "textures"]] as const) {
  $(btn).addEventListener("click", () => void invoke("open_kit_folder", { folder }).catch((e) => ($("mods-win-msg").textContent = String(e))));
}
$("repair-win").addEventListener("click", () => void invoke("run_repair").catch((e) => ($("repair-win-msg").textContent = String(e))));
$("report-win").addEventListener("click", () => void invoke("run_report").catch((e) => ($("report-win-msg").textContent = String(e))));
initWinKeys();
watchFit();
// the classic window may have changed them while this one was open
window.addEventListener("focus", () => void renderWinKeys());
// a game started without this window (PLAY.bat, a shortcut) may have ended meanwhile
window.addEventListener("focus", () => void takeMenuChanges());

$("disc-open").addEventListener("click", () => status?.game.root && invoke("reveal", { path: status.game.root }));

// ---- Add to Steam ----------------------------------------------------------------
interface SteamStatus {
  available: boolean;
  installed: boolean;
  running: boolean;
  users: number;
  added: number;
}
let steam: SteamStatus | null = null;
let steamBusy = false;

async function refreshSteam() {
  steam = await invoke<SteamStatus>("steam_status").catch(() => null);
  renderSteam();
}

function renderSteam() {
  const ok = !!steam?.available && steam.installed && status?.os !== "windows" && !!status?.builds?.ok;
  const add = $<HTMLButtonElement>("steam-add");
  const remove = $<HTMLButtonElement>("steam-remove");
  show(add, ok && steam!.added < steam!.users);
  show(remove, ok && steam!.added > 0);
  add.disabled = remove.disabled = steamBusy;
}

const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

async function steamClosed(msg: HTMLElement): Promise<boolean> {
  const st = await invoke<SteamStatus>("steam_status").catch(() => null);
  if (!st?.running) return true;
  const quit = await ask(t("steam.quitAsk"), { title: "Steam", kind: "warning", okLabel: t("steam.quit"), cancelLabel: t("install.cancel") });
  if (!quit) {
    msg.textContent = t("steam.running");
    return false;
  }
  msg.textContent = t("steam.quitting");
  await invoke("steam_quit").catch(() => {});
  for (let i = 0; i < 40; i++) {
    await sleep(500);
    const s = await invoke<SteamStatus>("steam_status").catch(() => null);
    if (!s?.running) {
      await sleep(1000);
      return true;
    }
  }
  msg.textContent = t("steam.quitFailed");
  return false;
}

async function steamAction(kind: "add" | "remove") {
  const msg = $("home-msg");
  if (steamBusy) return;
  if (kind === "add") {
    const yes = await ask(t("steam.confirmAdd"), { title: t("steam.add"), kind: "info", okLabel: t("steam.add"), cancelLabel: t("install.cancel") });
    if (!yes) return;
  }
  steamBusy = true;
  homeMsg("");
  renderSteam();
  try {
    if (!(await steamClosed(msg))) return;
    if (kind === "add") {
      const r = await invoke<{ users: number; art: boolean }>("steam_add");
      msg.textContent = t("steam.added", { n: r.users }) + (r.art ? "" : " " + t("steam.noArt"));
    } else {
      const n = await invoke<number>("steam_remove");
      msg.textContent = t(n ? "steam.removed" : "steam.notThere");
    }
  } catch (e) {
    msg.textContent = String(e) === "steam-running" ? t("steam.running") : t("steam.failed", { e: String(e) });
  } finally {
    steamBusy = false;
    await refreshSteam();
  }
}
$("steam-add").addEventListener("click", () => steamAction("add"));
$("steam-remove").addEventListener("click", () => steamAction("remove"));

// ---- debug mode (report.rs) --------------------------------------------------------
let report: ReportInfo | null = null;
let reportPoll = 0;
let sessions: ReportInfo[] = [];
const busy = new Map<string, string>();

async function refreshReport() {
  try {
    report = await invoke<ReportInfo | null>("report_info");
  } catch {
    report = null;
  }
  renderReport();
  const live = !!report?.live && gameRunning;
  if (live && !reportPoll) reportPoll = window.setInterval(refreshReport, 2000);
  if (!live && reportPoll) {
    window.clearInterval(reportPoll);
    reportPoll = 0;
  }
  if (troubleOpen()) refreshSessions();
}

function renderReport() {
  const r = report;
  const live = !!r?.live && gameRunning;
  $("report-hint").textContent = t(live ? "report.hintLive" : gameRunning ? "report.hintNotDiag" : "report.hintIdle");
  show($("report-play"), !gameRunning);
  $<HTMLButtonElement>("report-play").disabled = rebuildRunning || !status?.hostSupported || !status?.builds?.ok;
  show($("report-capture"), live);
  show($("hero-capture"), live);
  $("report-state").textContent =
    r && live ? t("report.state", { id: r.id, captures: r.captures, passes: r.passes, size: human(r.bytes) }) + (r.pending ? t("report.pending") : "") : "";
}

$("report-play").addEventListener("click", () => startGame(true));
async function captureFrame() {
  let text: string;
  try {
    report = await invoke<ReportInfo>("report_capture");
    text = t("report.captured", { n: report.captures });
  } catch (e) {
    text = String(e);
  }
  $("report-msg").textContent = text;
  homeMsg(text);
  renderReport();
}
$("report-capture").addEventListener("click", captureFrame);
$("hero-capture").addEventListener("click", captureFrame);
$("report-refresh").addEventListener("click", () => refreshSessions());
listen("report-changed", () => refreshSessions());

async function refreshSessions() {
  try {
    sessions = await invoke<ReportInfo[]>("report_list");
  } catch (e) {
    $("report-msg").textContent = String(e);
  }
  renderSessions();
}

function sessionTime(id: string): string {
  const m = id.match(/^(\d{4})(\d{2})(\d{2})-(\d{2})(\d{2})(\d{2})/);
  if (!m) return id;
  const d = new Date(Date.UTC(+m[1], +m[2] - 1, +m[3], +m[4], +m[5], +m[6]));
  return d.toLocaleString(lang(), { dateStyle: "medium", timeStyle: "short" });
}

function clock(secs: number | null): string {
  if (secs == null) return "-";
  const s = Math.round(secs);
  const h = Math.floor(s / 3600);
  const mm = String(Math.floor((s % 3600) / 60)).padStart(h ? 2 : 1, "0");
  const ss = String(s % 60).padStart(2, "0");
  return h ? `${h}:${mm}:${ss}` : `${mm}:${ss}`;
}

function el<K extends keyof HTMLElementTagNameMap>(tag: K, cls = "", text = ""): HTMLElementTagNameMap[K] {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text) e.textContent = text;
  return e;
}

function sessionEnd(r: ReportInfo): [string, string] {
  if (r.live && gameRunning) return [t("report.live"), "accent"];
  if (!r.debug) return [t("report.oldReport"), "muted-pill"];
  if (r.stopped) return [t("report.stopped"), "muted-pill"];
  if (r.exit && r.exit !== "code=0") return [t("report.crashed", { exit: r.exit }), "bad"];
  return [t("report.ended"), "muted-pill"];
}

function renderSessions() {
  const ul = $("report-sessions");
  ul.replaceChildren();
  show($("report-none"), sessions.length === 0);
  for (const r of sessions) {
    const li = el("li", "session");
    const head = el("div", "row session-head");
    head.append(el("strong", "", sessionTime(r.id)));
    if (r.duration != null) head.append(el("span", "small muted", clock(r.duration)));
    const [end, cls] = sessionEnd(r);
    head.append(el("span", `pill ${cls}`, end));
    if (r.crashReport) head.append(el("span", "pill bad", t("report.crashReport")));
    li.append(head);
    li.append(el("div", "small muted", t("report.rowMeta", { captures: r.captures, passes: r.passes, log: human(r.logBytes), size: human(r.bytes) })));
    const tr = r.triage;
    const sum = el("div", "session-triage");
    if (!tr) {
      sum.append(el("span", "small muted", t("report.triageNone")));
    } else {
      const counts = el("div", "row");
      counts.append(el("span", tr.errors ? "pill bad" : "pill muted-pill", t("report.triageCounts", { errors: tr.errors, warnings: tr.warnings, lines: tr.lines })));
      if (tr.fpsAvg != null) counts.append(el("span", "pill muted-pill", t("report.fps", { avg: tr.fpsAvg.toFixed(1), min: (tr.fpsMin ?? 0).toFixed(1) })));
      if (tr.stale) counts.append(el("span", "small warn-text", t("report.stale")));
      sum.append(counts);
      if (!tr.top.length) sum.append(el("p", "small muted", t("report.clean")));
      else {
        const ol = el("ol", "issues");
        for (const g of tr.top.slice(0, 8)) {
          const item = el("li", `sev-${g.severity === "error" ? "error" : "warn"}`);
          item.append(el("span", "issue-title", g.title));
          item.append(el("span", "small muted", ` ×${g.count} · ${t("report.line", { n: g.firstLine })}`));
          ol.append(item);
        }
        sum.append(ol);
      }
    }
    li.append(sum);
    const act = el("div", "row");
    const work = busy.get(r.id);
    const analyse = el("button", "", t(work === "triage" ? "report.analysing" : "report.analyse"));
    analyse.disabled = !!work;
    analyse.addEventListener("click", () => sessionAction(r, "triage"));
    const zip = el("button", "", t("report.zip") + (work === "zip" ? "…" : ""));
    zip.disabled = !!work || (r.live && gameRunning);
    zip.addEventListener("click", () => sessionAction(r, "zip"));
    const openB = el("button", "link", t("report.open"));
    openB.addEventListener("click", () => invoke("reveal", { path: r.dir }));
    act.append(analyse, zip, openB);
    if (tr) {
      const md = el("button", "link", t("report.openTriage"));
      md.addEventListener("click", () => invoke("reveal", { path: tr.md }));
      act.append(md);
    }
    if (r.zip) {
      const z = el("button", "link", t("report.showZip"));
      z.addEventListener("click", () => invoke("reveal", { path: r.zip! }));
      act.append(z);
    }
    if (!(r.live && gameRunning)) {
      const del = el("button", "link danger-link", t("report.delete"));
      del.addEventListener("click", async () => {
        if (!(await ask(t("report.deleteAsk"), { title: t("report.delete"), kind: "warning" }))) return;
        await invoke("report_delete", { id: r.id }).catch((e) => ($("report-msg").textContent = String(e)));
        refreshSessions();
      });
      act.append(del);
    }
    li.append(act);
    ul.append(li);
  }
}

async function sessionAction(r: ReportInfo, what: "triage" | "zip") {
  const msg = $("report-msg");
  busy.set(r.id, what);
  msg.textContent = t(what === "zip" ? "report.zipping" : "report.analysing");
  renderSessions();
  try {
    const got =
      what === "zip"
        ? await invoke<ReportInfo>("report_zip", { id: r.id, notes: $<HTMLTextAreaElement>("report-notes").value })
        : await invoke<ReportInfo>("report_triage", { id: r.id });
    sessions = sessions.map((s) => (s.id === got.id ? got : s));
    msg.textContent = what === "zip" ? t("report.zipped", { file: tilde(got.zip ?? ""), size: human(got.zipBytes) }) : "";
    if (what === "zip" && got.zip) invoke("reveal", { path: got.zip });
  } catch (e) {
    msg.textContent = String(e);
  }
  busy.delete(r.id);
  renderSessions();
}

// ---- Home: Install the game --------------------------------------------------------
// From the player's own disc image to Play in one go (src-tauri/src/install.zsh):
// the port's sources (cloned when there is no checkout), then the repository's
// mac/install.sh: the build tools check, a Python environment, the game files,
// EBOOT.elf, the ps3recomp toolkit, the lift and the build, with one progress
// bar. Pressing it again after a quit or a failure continues where it stopped.
const INSTALL_MINUTES = "20–60";
let installOutcome: "" | "done" | "failed" | "cancelled" = "";
let installFacts: Prereqs | null = null;
let installBusy = false;
let cltWait = 0;

/** The card shows on macOS while nothing is built, or while an install runs or
 * has just ended. */
function installCard(): boolean {
  if (!status || !status.hostSupported || setupSupported()) return false;
  return !status.builds?.ok || (progress.kind === "install" && (rebuildRunning || installOutcome !== ""));
}

async function refreshInstallFacts() {
  if (!installCard()) return;
  installFacts = await invoke<Prereqs>("check_prereqs").catch(() => installFacts);
  renderInstall();
}


function renderInstall() {
  const card = $("home-install");
  const on = installCard() && !gameRunning;
  show(card, on);
  if (!on) return;
  const live = progress.kind === "install" && rebuildRunning;
  const f = installFacts;
  const inp = settings.install;
  const iso = $("inst-iso");
  iso.textContent = inp.iso ? tilde(inp.iso) : t(f?.extracted ? "inst.notNeeded" : "inst.notChosen");
  iso.title = inp.iso;
  const key = $<HTMLInputElement>("inst-key");
  if (document.activeElement !== key) key.value = inp.key;
  key.disabled = live || installBusy;
  const upd = $<HTMLInputElement>("inst-update");
  upd.checked = !inp.noUpdate;
  upd.disabled = live || installBusy;
  card.querySelectorAll<HTMLButtonElement>("[data-pick]").forEach((b) => (b.disabled = live || installBusy));
  const dest = $("inst-dest");
  dest.textContent = f ? tilde(f.installDir) : "";
  dest.title = f ? (f.destFixed ? t("inst.destFixed") : f.installDir) : "";
  const fixed = !f || f.destFixed;
  card.querySelector<HTMLButtonElement>("[data-pick=dest]")!.disabled = live || installBusy || fixed;
  const reset = $<HTMLButtonElement>("inst-dest-reset");
  show(reset, !fixed && !!inp.dest);
  reset.disabled = live || installBusy;
  const pill = $("inst-pill");
  pill.className = "pill " + (installOutcome === "done" ? "" : "warm");
  show(pill, live || installOutcome === "done");
  pill.textContent = installOutcome === "done" ? t("inst.pillDone") : t("inst.pillRunning");
  $("inst-lead").textContent = live
    ? t("inst.leadRunning")
    : t("inst.lead", { min: INSTALL_MINUTES, gb: f?.needGb ?? 14 }) +
      (f ? " " + t(f.sources ? "inst.into" : "inst.clone", { dir: tilde(f.installDir), url: f.sourcesUrl }) : "");
  show($("inst-live"), live || installOutcome === "failed" || installOutcome === "cancelled");
  const st = progress.stage();
  $("inst-stage").textContent = cltWait ? t("inst.cltWaiting") : st ? t(`inst.stage.${st.id}` as Key) : t("inst.starting");
  const frac = progress.fraction();
  $("inst-bar").style.width = `${((live || installOutcome !== "" ? frac : 0) * 100).toFixed(1)}%`;
  const eta = progress.etaMinutes();
  const n = progress.steps.length;
  const i = st ? progress.steps.indexOf(st) + 1 : 0;
  $("inst-text").textContent = live
    ? `${t("inst.stepN", { i, n })} · ${Math.floor(frac * 100)}%` + (eta !== null ? ` · ${t("install.eta", { min: Math.max(1, Math.round(eta)) })}` : "")
    : "";
  const failed = installOutcome === "failed" && !live;
  show($("inst-error"), failed);
  if (failed) {
    const e = installError();
    $("inst-error-text").textContent = e.text;
    $("inst-error-detail").textContent = e.detail;
  }
  const start = $<HTMLButtonElement>("inst-start");
  const done = installOutcome === "done";
  show(start, !live && !cltWait && !done);
  start.disabled = installBusy || gameRunning || (rebuildRunning && !live);
  start.textContent = t(failed || installOutcome === "cancelled" ? "inst.retry" : "inst.start");
  show($("inst-cancel"), live || !!cltWait);
  for (const id of ["inst-copy", "inst-showlog"]) show($(id), progress.kind === "install" && progress.log.length > 0);
}

/** The plain-language reason an install stopped, from the stage and the log. */
function installError(): { text: string; detail: string } {
  const log = progress.log.slice(-400).join("\n");
  const detail = progress.errors[progress.errors.length - 1] ?? "";
  const stage = progress.stage()?.id;
  let key: Key = "inst.err.generic";
  if (/No space left on device|only \d+ GB free/i.test(log)) key = "inst.err.disk";
  else if (/needs its disc key|does not decrypt this image/i.test(log)) key = "inst.err.key";
  else if (/Could not resolve host|Failed to connect|unable to access|Connection timed out|Network is unreachable|could not install the Python packages|could not get the decryption keys|could not download the sources/i.test(log)) key = "inst.err.net";
  else if (/EBOOT.elf is not the tested one/.test(log)) key = "inst.err.eboot";
  else if (stage) key = `inst.err.${stage}` as Key;
  return { text: t(key), detail };
}

async function pickInput(k: string) {
  let p: string | string[] | null;
  if (k === "folder") p = await open({ directory: true, title: t("inst.iso") });
  else if (k === "dest") p = await open({ directory: true, title: t("inst.dest"), defaultPath: settings.install.dest || undefined });
  else if (k === "key") p = await open({ title: t("inst.key"), filters: [{ name: "DKEY", extensions: ["dkey", "key", "txt"] }] });
  else p = await open({ title: t("inst.iso"), filters: [{ name: t("disc.imageFilter"), extensions: ["iso", "ISO", "zip", "ZIP"] }] });
  if (typeof p !== "string") return;
  settings.install = { ...settings.install, [k === "key" ? "key" : k === "dest" ? "dest" : "iso"]: p };
  // the install folder shown comes from the backend (check_prereqs), once the setting is saved
  persist(k === "dest" ? () => void refreshInstallFacts() : undefined);
  renderInstall();
}

/** Wait for Apple's Command Line Tools installer: true once they are there. */
function waitForClt(): Promise<boolean> {
  return new Promise((resolve) => {
    const tick = async () => {
      if (!cltWait) return resolve(false); // cancelled
      const p = await invoke<Prereqs>("check_prereqs").catch(() => null);
      if (p?.clt) {
        window.clearInterval(cltWait);
        cltWait = 0;
        installFacts = p;
        renderInstall();
        resolve(true);
      }
    };
    cltWait = window.setInterval(tick, 5000);
    renderInstall();
  });
}

async function installGame() {
  if (installBusy || rebuildRunning) return;
  installBusy = true;
  const msg = $("inst-msg");
  msg.textContent = t("prereq.checking");
  renderInstall();
  try {
    let p = await invoke<Prereqs>("check_prereqs");
    installFacts = p;
    const inp = settings.install;
    if (!inp.iso && !p.extracted) {
      msg.textContent = t("inst.needInputs");
      return;
    }
    if (p.freeGb !== null && p.freeGb < (p.extracted ? p.needGb - 8 : p.needGb)) {
      msg.textContent = t("inst.diskLow", { free: p.freeGb, gb: p.needGb });
      return;
    }
    if (installOutcome === "") {
      const go = await ask(t("inst.ask", { min: INSTALL_MINUTES, gb: p.needGb }), { title: t("inst.title"), kind: "info", okLabel: t("inst.start"), cancelLabel: t("install.cancel") });
      if (!go) {
        msg.textContent = "";
        return;
      }
    }
    // Apple's Command Line Tools (the compiler and git): their installer, waited for
    if (!p.clt) {
      msg.textContent = t("inst.clt");
      await invoke("install_clt").catch(() => undefined);
      if (!(await waitForClt())) {
        msg.textContent = "";
        return;
      }
      p = await invoke<Prereqs>("check_prereqs");
    }
    // the build tools from Homebrew, only with the player's yes
    if (p.brewMissing.length) {
      if (!p.brew) {
        msg.textContent = t("inst.noBrew", { cmd: `brew install ${p.brewMissing.join(" ")}` });
        return;
      }
      const yes = await ask(t("inst.askBrew", { cmd: `brew install ${p.brewMissing.join(" ")}` }), { title: t("inst.title"), kind: "info", okLabel: t("prereq.brewInstall"), cancelLabel: t("install.cancel") });
      if (!yes) {
        msg.textContent = t("inst.brewNeeded", { cmd: `brew install ${p.brewMissing.join(" ")}` });
        return;
      }
      msg.textContent = t("inst.brewRunning");
      const ok = await brewInstall();
      if (!ok) {
        msg.textContent = t("inst.brewFailed");
        return;
      }
    }
    msg.textContent = "";
    progress.reset([], "install");
    installOutcome = "";
    $("log").textContent = "";
    $("install-msg").textContent = "";
    await invoke<string>("start_install", { inputs: inp });
    rebuildRunning = true;
  } catch (e) {
    const err = String(e);
    msg.textContent = err === "clt" ? t("inst.clt") : err === "brew" ? t("inst.brewNeeded", { cmd: `brew install ${installFacts?.brewMissing.join(" ") || "sdl2 glslang spirv-cross ffmpeg"}` }) : err.startsWith("disk:") ? t("inst.diskLow", { free: err.slice(5), gb: installFacts?.needGb ?? 14 }) : err;
  } finally {
    installBusy = false;
    renderProgress();
    renderHome();
  }
}

/** brew install of what is missing, followed in Updates > Install / rebuild; true when it ended well. */
let brewDone: ((ok: boolean) => void) | null = null;
function brewInstall(): Promise<boolean> {
  const pre = $("setup-log");
  pre.textContent = "";
  show(pre, true);
  return new Promise((resolve) => {
    brewDone = resolve;
    invoke("install_brew_deps").catch((e) => {
      brewDone = null;
      $("prereq-msg").textContent = String(e);
      resolve(false);
    });
  });
}
listen<string>("setup-line", (ev) => {
  const pre = $("setup-log");
  pre.textContent += ev.payload + "\n";
  pre.scrollTop = pre.scrollHeight;
});
listen<number>("setup-exit", (ev) => {
  show($("setup-cancel"), false);
  $("prereq-msg").textContent = ev.payload === 0 ? t("prereq.brewDone") : t("prereq.brewFailed", { code: ev.payload });
  brewDone?.(ev.payload === 0);
  brewDone = null;
  refreshPrereqs();
});

$("inst-start").addEventListener("click", installGame);
document.querySelectorAll<HTMLElement>("#home-install [data-pick]").forEach((b) => b.addEventListener("click", () => pickInput(b.dataset.pick!)));
$("inst-key").addEventListener("change", () => {
  settings.install = { ...settings.install, key: $<HTMLInputElement>("inst-key").value.trim() };
  persist();
});
$("inst-update").addEventListener("change", () => {
  settings.install = { ...settings.install, noUpdate: !$<HTMLInputElement>("inst-update").checked };
  persist();
});
$("inst-dest-reset").addEventListener("click", () => {
  settings.install = { ...settings.install, dest: "" };
  persist(() => void refreshInstallFacts());
});
$("inst-redump").addEventListener("click", () => invoke("open_url", { url: "http://redump.org/disc/16199/" }));
$("inst-cancel").addEventListener("click", async () => {
  if (cltWait) {
    window.clearInterval(cltWait);
    cltWait = 0;
    $("inst-msg").textContent = "";
    renderInstall();
    return;
  }
  const yes = await ask(t("inst.askCancel"), { title: t("install.cancel"), kind: "warning", okLabel: t("install.cancel"), cancelLabel: t("inst.keepGoing") });
  if (!yes) return;
  progress.cancelled = true;
  invoke("cancel_rebuild");
});
$("inst-copy").addEventListener("click", async () => {
  await navigator.clipboard.writeText(progress.log.join("\n"));
  $("inst-msg").textContent = t("inst.copied");
});
$("inst-showlog").addEventListener("click", async () => {
  invoke("reveal", { path: await invoke<string>("install_log_path") });
});

// ---- install: 1. requirements ------------------------------------------------------
let prereqs: Prereqs | null = null;
let cltPoll = 0;
const ICON: Record<string, string> = { ok: "✓", warn: "!", fail: "✕", info: "i", optional: "–" };

function checkLabel(name: string): string {
  const k = `prereq.name.${name}` as Key;
  const v = t(k);
  return v === k ? name : v;
}

/** A check's detail line, translated (the English text when there is no key). */
function checkDetail(c: CheckItem): string {
  if (!c.key) return c.path ? "" : c.message;
  const k = `prereq.msg.${c.key}` as Key;
  const v = t(k, c.vars);
  return v === k ? c.message : v;
}

let prereqSeq = 0;
async function refreshPrereqs() {
  $("prereq-msg").textContent = t("prereq.checking");
  const seq = ++prereqSeq;
  const p = await invoke<Prereqs>("check_prereqs");
  if (seq !== prereqSeq) return;
  prereqs = p;
  $("prereq-msg").textContent = "";
  renderPrereqs();
  if (cltPoll && prereqs.clt) {
    window.clearInterval(cltPoll);
    cltPoll = 0;
  }
}

function prereqActions(c: CheckItem): HTMLButtonElement[] {
  if (c.level !== "warn" && c.level !== "fail") return [];
  const button = (label: Key, run: () => unknown) => {
    const b = document.createElement("button");
    b.textContent = t(label);
    b.addEventListener("click", () => run());
    return b;
  };
  switch (c.name) {
    case "xcode-clt":
      return [button("prereq.installClt", installClt)];
    case "game":
      return [button("inst.title", () => showView("home"))];
    case "cmake":
    case "ninja":
    case "sdl2":
    case "glslang":
    case "spirv-cross":
    case "ffmpeg":
    case "python":
      return prereqs?.brew ? [] : [button("prereq.getBrew", () => invoke("open_url", { url: "https://brew.sh/" }))];
    case "builds":
      return [button("port.pickShort", pickPortDir)];
    default:
      return [];
  }
}

function renderPrereqs() {
  const p = prereqs;
  const list = $("prereqs");
  list.innerHTML = "";
  const supported = status?.hostSupported ?? p?.supported ?? true;
  show($("install-unsupported"), !supported);
  for (const id of ["card-prereqs", "card-port", "card-run"]) $(id).classList.toggle("disabled", !supported);
  if (!p || !p.supported) {
    $("prereq-summary").textContent = "";
    show($("prereq-fix"), false);
    return;
  }
  const fails = p.checks.filter((c) => c.level === "fail");
  const warns = p.checks.filter((c) => c.level === "warn");
  // what needs doing first, then the rest in their order
  for (const c of [...fails, ...warns, ...p.checks.filter((c) => c.level !== "fail" && c.level !== "warn")]) {
    const li = el("li", `check check-${c.level}`);
    li.append(el("span", "check-ico", ICON[c.level] ?? "·"));
    const body = el("div", "check-body");
    const title = el("div", "check-title");
    title.append(el("b", "", checkLabel(c.name)));
    if (c.optional) title.append(el("span", "check-tag", t("prereq.optionalTag")));
    body.append(title);
    const detail = checkDetail(c);
    if (detail) body.append(el("div", "check-detail", detail));
    if (c.path) {
      const path = el("div", "check-path", tilde(c.path));
      path.title = c.path;
      body.append(path);
    }
    const acts = prereqActions(c);
    if (acts.length) {
      const row = el("div", "check-actions");
      row.append(...acts);
      body.append(row);
    }
    li.append(body);
    list.appendChild(li);
  }
  const sum = $("prereq-summary");
  sum.className = "pill " + (fails.length ? "bad" : warns.length ? "warn" : "");
  sum.textContent = fails.length
    ? t("prereq.missingN", { n: fails.length })
    : warns.length
      ? t(warns.length === 1 ? "prereq.readyWarning" : "prereq.readyWarnings", { n: warns.length })
      : t("prereq.allOk");
  $("card-prereqs").classList.toggle("done", p.ok);
  show($("prereq-fix"), status?.os === "macos" && !p.clt);
  show($("prereq-brew"), p.clt && p.brew && p.brewMissing.length > 0);
}

async function installClt() {
  const yes = await ask(t("prereq.askClt"), { title: t("prereq.installClt"), kind: "info" });
  if (!yes) return;
  try {
    await invoke("install_clt");
    $("prereq-msg").textContent = t("prereq.cltStarted");
    if (!cltPoll) cltPoll = window.setInterval(refreshPrereqs, 15000);
  } catch (e) {
    $("prereq-msg").textContent = String(e);
  }
}

$("prereq-fix").addEventListener("click", installClt);
$("prereq-brew").addEventListener("click", async () => {
  if (!prereqs) return;
  const cmd = `brew install ${prereqs.brewMissing.join(" ")}`;
  if (!(await ask(t("inst.askBrew", { cmd }), { title: t("prereq.brewInstall"), kind: "info" }))) return;
  show($("setup-cancel"), true);
  await brewInstall();
});
$("setup-cancel").addEventListener("click", () => invoke("cancel_setup"));
$("prereq-recheck").addEventListener("click", refreshPrereqs);

// ---- install: 2. the port folder --------------------------------------------------
let found: Builds[] = [];

function buildsSummary(b: Builds): string {
  if (b.ok) {
    return t("port.ok", { date: b.builtAt ? new Date(b.builtAt * 1000).toLocaleString(lang()) : "?" });
  }
  return t("port.missing", { missing: b.missing.join(", ") });
}

function renderPort() {
  const input = $<HTMLInputElement>("port-dir");
  if (document.activeElement !== input) input.value = settings.portDir;
  const b = status?.builds ?? null;
  const box = $("port-builds");
  show(box, !!b);
  const sum = $("port-summary");
  if (b) {
    box.replaceChildren(
      el("div", "", (settings.portDir ? "" : t("port.autoFound") + " ") + tilde(b.root)),
      el("div", b.ok ? "ok-text small" : "warn-text small", buildsSummary(b)),
      el("div", "small muted", b.rebuildSh ? t("port.canRebuild") : t("port.noRebuild")),
    );
    sum.className = "pill " + (b.ok ? "" : "warn");
    sum.textContent = b.ok ? t("port.ready") : t("port.notReady");
  } else {
    sum.className = "pill warn";
    sum.textContent = t("port.none");
  }
  $("port-builds").closest(".card")!.classList.toggle("done", !!b?.ok);
  const ul = $("port-list");
  ul.replaceChildren();
  for (const f of found) {
    if (b && f.root === b.root) continue;
    const li = el("li");
    const what = el("div", "grow");
    what.append(el("div", "", tilde(f.root)), el("div", f.ok ? "ok-text small" : "small muted", buildsSummary(f)));
    const use = el("button", "", t("port.use"));
    use.addEventListener("click", () => setPortDir(f.root));
    li.append(what, use);
    ul.append(li);
  }
  // the rebuild card: only for a checkout that has mac/rebuild.sh
  const canRebuild = !!b?.rebuildSh;
  $<HTMLButtonElement>("start").disabled = rebuildRunning || !canRebuild || gameRunning || setupBusy();
  show($("steps-pick"), !setupRebuilds());
  $("run-lead-extra")?.remove();
  if (!canRebuild) {
    const p = el("p", "hint warn-text", t("run.needRepo"));
    p.id = "run-lead-extra";
    $("steps-pick").before(p);
  }
}

function setPortDir(p: string) {
  settings.portDir = p;
  $<HTMLInputElement>("port-dir").value = p;
  persist(async () => {
    await refreshStatus();
    refreshPrereqs();
  });
}

async function pickPortDir() {
  goTo("updates:install");
  const p = await open({ directory: true, title: t("port.title"), defaultPath: settings.portDir || undefined });
  if (typeof p === "string") setPortDir(p);
}

async function findPortDirs() {
  $("port-summary").textContent = t("port.searching");
  found = await invoke<Builds[]>("find_port_dirs").catch(() => []);
  renderPort();
  if (!found.length) $("port-summary").textContent = t("port.none");
}

$("pick-port-dir").addEventListener("click", pickPortDir);
$("find-port-dirs").addEventListener("click", findPortDirs);
$("port-dir").addEventListener("change", () => setPortDir($<HTMLInputElement>("port-dir").value.trim()));

// ---- install: 3. the rebuild -----------------------------------------------------
function renderStepsPick() {
  const box = $("steps-pick");
  box.replaceChildren();
  const chosen = settings.rebuildSteps?.length ? settings.rebuildSteps : PICK_IDS;
  for (const s of PICK_IDS) {
    const l = el("label", "check");
    const c = el("input");
    c.type = "checkbox";
    c.checked = chosen.includes(s);
    c.addEventListener("change", () => {
      const all = Array.from(box.querySelectorAll<HTMLInputElement>("input")).map((i, n) => [i.checked, PICK_IDS[n]] as const);
      const on = all.filter(([v]) => v).map(([, n]) => n);
      settings.rebuildSteps = on.length === all.length ? [] : on;
      persist();
    });
    l.append(c, el("span", "", t(`step.${s}` as Key)));
    box.append(l);
  }
  const jobs = $<HTMLInputElement>("jobs");
  jobs.value = String(settings.jobs || 0);
}
$("jobs").addEventListener("change", () => {
  settings.jobs = Math.max(0, Math.min(64, Number($<HTMLInputElement>("jobs").value) || 0));
  persist();
});

/** Rebuild: a kit with setup\run.py goes through the Setup view (build --plan-only, the plan card,
 *  build, the finished screen); anything else runs the old runner here, with its result on top. */
function rebuild() {
  if (setupRebuilds()) {
    // run.py build rebuilds every step; Parallel jobs carries over (0 = the Setup view's own choice)
    void rebuildInSetup(settings.jobs || 0);
    return;
  }
  goTo("updates:install");
  void startRebuild();
}

// the old runner's result card (src/rebuildResult.ts), at the top of Install / rebuild
let rebuildOutcome: RebuildOutcome | null = null;
let rebuildTicker = 0;
function renderRebuildCard() {
  if (progress.kind === "rebuild" && rebuildRunning) {
    // the steps' share, or the compile's own k/N when the output marks no steps (Windows' BUILD.bat)
    const f = Math.max(progress.fraction(), compileFraction(progress.log) ?? 0);
    const known = f > 0 || progress.steps.some((s) => s.state !== "pending");
    rebuildOutcome = { kind: "running", secs: progress.started ? (Date.now() - progress.started) / 1000 : 0, pct: known ? Math.floor(f * 100) : null };
    if (!rebuildTicker) rebuildTicker = window.setInterval(renderRebuildCard, 1000);
  } else if (rebuildTicker) {
    window.clearInterval(rebuildTicker);
    rebuildTicker = 0;
  }
  renderRebuildResult($("rebuild-result"), rebuildOutcome, {
    cancel: () => $("cancel").click(),
    copyLog: () => void navigator.clipboard.writeText(progress.log.join("\n")),
    showLog: () => $("log").scrollIntoView({ behavior: "smooth", block: "center" }),
    dismiss: () => {
      rebuildOutcome = null;
      renderRebuildCard();
    },
  });
}

/** `after`: the steps an update needs, without a question (the player pressed Install). */
async function startRebuild(after?: string[]) {
  const steps = after ?? (settings.rebuildSteps?.length ? settings.rebuildSteps : []);
  if (!after && !steps.length && !(await ask(t("run.askAll"), { title: t("run.start"), kind: "info" }))) return;
  if (!after && prereqs && !prereqs.ok && !(await ask(t("install.askMissing"), { title: t("run.start"), kind: "warning" }))) return;
  progress.reset(steps);
  $("log").textContent = "";
  $("install-msg").textContent = "";
  rebuildOutcome = null;
  try {
    await invoke("start_rebuild", { req: { steps, jobs: settings.jobs || null } });
    rebuildRunning = true;
  } catch (e) {
    $("install-msg").textContent = String(e);
    rebuildOutcome = { kind: "startFailed", error: String(e) };
  }
  renderProgress();
  renderHome();
  $("rebuild-result").scrollIntoView({ block: "nearest" });
}
$("start").addEventListener("click", rebuild);
$("cancel").addEventListener("click", () => {
  progress.cancelled = true;
  invoke("cancel_rebuild");
});
$("copy-log").addEventListener("click", () => navigator.clipboard.writeText(progress.log.join("\n")));

function renderProgress() {
  show($("cancel"), rebuildRunning);
  $<HTMLButtonElement>("start").disabled = rebuildRunning || !status?.builds?.rebuildSh || gameRunning || setupBusy();
  // a kit with setup\run.py rebuilds through the Setup view, which always runs every step
  show($("steps-pick"), !setupRebuilds());
  const steps = $("steps");
  steps.innerHTML = "";
  for (const s of progress.steps) {
    const li = document.createElement("li");
    li.className = `step-${s.state}`;
    li.innerHTML = `<span class="name"></span><span class="state"></span>`;
    li.querySelector(".name")!.textContent = t(`step.${s.id}` as Key);
    li.querySelector(".state")!.textContent = t(`state.${s.state}` as Key) + (s.secs ? ` · ${clock(s.secs)}` : "");
    steps.appendChild(li);
  }
  const frac = progress.fraction();
  $("bar").style.width = `${(frac * 100).toFixed(1)}%`;
  const eta = progress.etaMinutes();
  $("progress-text").textContent = rebuildRunning
    ? `${Math.floor(frac * 100)}%` + (eta !== null ? ` · ${t("install.eta", { min: Math.max(1, Math.round(eta)) })}` : "")
    : "";
  renderInstall();
  renderRebuildCard();
}

let frame = 0;
function flushLog() {
  frame = 0;
  const pre = $("log");
  const atBottom = pre.scrollTop + pre.clientHeight >= pre.scrollHeight - 30;
  pre.textContent = progress.log.slice(-2000).join("\n");
  if (atBottom) pre.scrollTop = pre.scrollHeight;
  renderProgress();
}
listen<string>("rebuild-line", (ev) => {
  progress.feed(ev.payload);
  if (!frame) frame = requestAnimationFrame(flushLog);
});
listen<number>("rebuild-exit", (ev) => {
  rebuildRunning = false;
  const code = ev.payload;
  const msg = $("install-msg");
  if (progress.cancelled) msg.textContent = t("install.cancelled");
  else if (code === 0) msg.textContent = t(progress.kind === "pull" || progress.kind === "release" ? "update.pulled" : "install.done");
  else msg.textContent = t("install.failed", { code });
  msg.className = code === 0 ? "ok" : "bad";
  progress.finish(code === 0);
  if (progress.kind === "rebuild") rebuildOutcome = outcomeOf(code, progress.cancelled, (Date.now() - progress.started) / 1000, progress.log);
  if (progress.kind === "install") {
    installOutcome = progress.cancelled ? "cancelled" : code === 0 ? "done" : "failed";
    $("inst-msg").textContent = installOutcome === "done" ? t("inst.done") : installOutcome === "cancelled" ? t("inst.cancelled") : "";
    if (installOutcome === "done") {
      invoke("install_finished")
        .then(async () => {
          settings = await loadSettings<Settings>();
          renderPort();
          refreshStatus();
        })
        .catch((e) => ($("inst-msg").textContent = String(e)));
    }
  }
  flushLog();
  refreshStatus();
  if (progress.kind === "release" && !progress.cancelled && code === 0) {
    // the new files are in: build them
    void startRebuild(["toolkit", "lift", "build"]);
    void refreshUpdates(true);
    return;
  }
  refreshUpdates(false);
});

const gameExitWaiters: (() => void)[] = [];
listen<number>("game-exit", (ev) => {
  gameRunning = false;
  gameExitWaiters.splice(0).forEach((f) => f());
  const closed = t("home.exited", { code: ev.payload });
  homeMsg(closed);
  void takeMenuChanges().then((taken) => taken && homeMsg(`${closed} ${t("home.menuTaken")}`));
  refreshStatus();
  refreshReport();
  if (troubleOpen()) showLog();
});

// ---- start ---------------------------------------------------------------------
// Uncaught errors go to the launcher's stderr too (the window has no console
// outside a development build).
const reportError = (what: unknown) => {
  const m = what instanceof Error ? `${what.message}\n${what.stack ?? ""}` : String(what);
  invoke("frontend_log", { message: m }).catch(() => undefined);
};
window.addEventListener("error", (e) => reportError(e.error ?? e.message));
window.addEventListener("unhandledrejection", (e) => reportError(e.reason));

async function main() {
  settings = await loadSettings<Settings>();
  setLang(settings.uiLang as Lang);
  translateDom();
  bindSettings();
  renderStepsPick();
  initControls();
  initMods({
    enabled: () => settings.mods ?? [],
    setEnabled: (names) => {
      settings.mods = names;
      persist();
    },
  });
  initLog();
  initSaves({
    run: playRun,
    keep: () => settings.saveBackupsKeep ?? 10,
    setKeep: (n) => {
      settings.saveBackupsKeep = n;
      persist();
    },
  });
  initUpdates({
    auto: () => settings.autoUpdateCheck ?? true,
    busy: () => rebuildRunning || gameRunning || setupBusy(),
    canRebuild: () => !rebuildRunning && !gameRunning && !setupBusy() && !!status?.builds?.rebuildSh,
    rebuild,
    pull: async () => {
      goTo("updates:install");
      progress.reset([], "pull");
      rebuildOutcome = null;
      $("log").textContent = "";
      try {
        await invoke("pull_sources");
        rebuildRunning = true;
      } catch (e) {
        $("install-msg").textContent = String(e);
      }
      renderProgress();
    },
    release: async () => {
      goTo("updates:install");
      progress.reset([], "release");
      rebuildOutcome = null;
      $("log").textContent = "";
      $("install-msg").className = "";
      $("install-msg").textContent = t("update.relRunning");
      try {
        await invoke("install_release");
        rebuildRunning = true;
      } catch (e) {
        $("install-msg").textContent = String(e);
      }
      renderProgress();
    },
  });
  initTrophies(playRun);
  initMoreSections();
  applyLang(settings.uiLang as Lang);
  await refreshStatus();
  booted();
  // the Play page's cards (showView("home") reads them again on every later visit; an open folded
  // section reads its own when initMoreSections opens it)
  refreshScreens();
  refreshGame();
  if (currentOs() === "windows") {
    android = new AndroidPage(tauriApi, $("android-root"));
    await android.init().catch(reportError);
    android.render();
    // the GUI smoke driver answers the page's dialogs through this (native dialogs cannot be clicked over CDP)
    (window as unknown as Record<string, unknown>).__dsAndroid = android;
  }
  // Windows: the Setup view (it takes over while the kit has no build)
  const winSetup = await initWindowsSetup({ showView, startGame: () => startGame(false), gameRunning: () => gameRunning }).catch((e) => {
    reportError(e);
    return false;
  });
  // a second start of the launcher (single instance) passes --play / --view on
  listen("play-request", async () => {
    if (await invoke<boolean>("take_play_request").catch(() => false)) {
      if (!gameRunning && !(setupSupported() && (await playChecked().catch(() => false)))) await startGame(false);
    }
  });
  if (status?.os === "linux") initPadNav((name) => void goTo(name));
  listen<string>("start-view", (e) => void goTo(e.payload ?? ""));
  void refreshInstallFacts();
  refreshReport();
  refreshShaderCache();
  // Windows checks the game folder through run.py update --check (src/setup/wire.ts)
  void refreshUpdates((settings.autoUpdateCheck ?? true) && !winSetup);
  if (status && !status.builds) void findPortDirs();
  // opened by the Play shortcut (--play): start the game as the Play button would
  const playNow = await invoke<boolean>("take_play_request").catch(() => false);
  // --view <page>[:<section>] on the command line (docs screenshots; the old page names still work, nav.ts)
  const view = await invoke<string | null>("take_start_view").catch(() => null);
  if (playNow && status?.builds?.ok && status.hostSupported && !gameRunning && !rebuildRunning) {
    if (!(winSetup && (await playChecked().catch(() => false)))) await startGame(false);
  } else if (winSetup && document.getElementById("view-setup")!.classList.contains("active")) {
    // the Setup view is open (no build yet, or a run is going on)
  } else if (status && !status.builds?.ok && !installCard() && !winSetup) goTo("updates:install");
  else if (view) goTo(view);
}
main().catch(reportError).finally(booted);
