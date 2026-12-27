// The Windows setup in the launcher window: the SetupController on Tauri's API, the Setup view
// taking over Home while the kit has no build, updates of the game folder (checked at start and
// every 6 h; quiet when offline), Play's stale check, and Updates' Install / repair, Check for
// updates, Remove everything but the game.
import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { open, save } from "@tauri-apps/plugin-dialog";
import { ask } from "../ask";
import { Api, SetupController, SetupInfo } from "./controller";
import { st } from "./strings";

const $ = (id: string) => document.getElementById(id) as HTMLElement;
const show = (e: HTMLElement, on: boolean) => e.classList.toggle("hidden", !on);

export const tauriApi: Api = {
  invoke: (cmd, args) => invoke(cmd, args),
  listen: (event, cb) => listen(event, (e) => cb(e.payload as never)),
  pickFile: async () => {
    const p = await open({ multiple: false, directory: false, filters: [{ name: st("setup.fileFilter"), extensions: ["iso", "zip", "dkey", "key"] }, { name: "*", extensions: ["*"] }] });
    return typeof p === "string" ? p : null;
  },
  pickFolder: async () => {
    const p = await open({ multiple: false, directory: true });
    return typeof p === "string" ? p : null;
  },
  saveFile: async (name) => {
    const p = await save({ defaultPath: name, filters: [{ name: "Zip", extensions: ["zip"] }] });
    return typeof p === "string" ? p : null;
  },
  confirm: (text, ok, cancel) => ask(text, { title: "Demon's Souls", kind: "warning", okLabel: ok, cancelLabel: cancel }),
  copy: async (text) => {
    await navigator.clipboard.writeText(text);
  },
  setTitle: (title) => {
    void getCurrentWindow().setTitle(title).catch(() => undefined);
  },
  now: () => Date.now(),
};

export interface Hooks {
  showView: (view: string) => void;
  /** Home's Play as it is (the game starts with DES_BUILD_CHECKED=1). */
  startGame: () => Promise<void>;
  gameRunning: () => boolean;
}

let ctl: SetupController | null = null;
let info: SetupInfo | null = null;
let hooks: Hooks;
let updTimer = 0;
let update: Record<string, unknown> | null = null;

/** The setup screens run here (Windows; a debug build with the fake backend). */
export function setupSupported(): boolean {
  return !!info?.supported && !!info.kit;
}

/** Rebuild goes through the Setup view: the kit has setup\run.py (an older kit rebuilds with
 *  BUILD.bat in Updates > Install / rebuild). */
export function setupRebuilds(): boolean {
  return setupSupported() && !!info?.runPy && !!ctl;
}

/** Updates' Rebuild ("Rebuild the game", or Install / rebuild's Rebuild): build --plan-only,
 *  the plan card, build, the finished screen, as after an update. */
export async function rebuildInSetup(jobs = 0) {
  if (!ctl) return;
  // an update, install or build of the Setup view is still going on: show it instead of starting
  // a second run over it (setup_start would refuse, and its error would land on that run's screen)
  if (ctl.busy()) {
    hooks.showView("setup");
    if (ctl.screen !== "progress") ctl.go("progress");
    return;
  }
  if (hooks.gameRunning()) {
    $("win-check-msg").textContent = st("err.game_running.do");
    return;
  }
  hooks.showView("setup");
  await ctl.rebuild(jobs);
}

/** A run of the Setup view is going on (Rebuild buttons wait for it). */
export function setupBusy(): boolean {
  return !!ctl?.busy();
}

export function setupController(): SetupController | null {
  return ctl;
}

export async function initWindowsSetup(h: Hooks): Promise<boolean> {
  hooks = h;
  info = await invoke<SetupInfo>("setup_info").catch(() => null);
  if (!info?.supported) return false;
  ctl = new SetupController(tauriApi, $("setup-root"));
  await ctl.init();
  ctl.onLeave = () => hooks.showView("home");
  ctl.onPlay = () => {
    hooks.showView("home");
    void hooks.startGame();
  };
  // a disc image dropped on the window while the disc screen is open
  void listen<{ paths: string[] }>("tauri://drag-drop", (e) => {
    const p = e.payload?.paths?.[0];
    if (p && ctl?.screen === "disc") void ctl.checkDisc(p);
  });
  wireAdvanced();
  if (!info.kit) return true;
  // the Setup view takes over Home while there is no build (or a run is going on)
  if (!info.hasBuild || info.running) await openSetup();
  void checkUpdates(true);
  updTimer = window.setInterval(() => void checkUpdates(true), 6 * 3600 * 1000);
  return true;
}

export async function openSetup() {
  if (!ctl) return;
  hooks.showView("setup");
  await ctl.open();
}

/** The words this file puts on other pages (the Updates page's cards, the Play page's update bar),
 *  again in the language just picked. */
export function relabelWindowsSetup() {
  if (!ctl || !info?.supported) return;
  wireAdvanced();
  renderUpdateBar();
}

function wireAdvanced() {
  show($("win-setup-card"), true);
  $("win-setup-title").textContent = st("adv.setup");
  $("win-setup-text").textContent = st("adv.setupText");
  $("win-setup-go").textContent = st("adv.setupGo");
  $("win-setup-go").onclick = () => void openSetup();
  $("win-check-title").textContent = st("upd.title");
  $("win-check-go").textContent = st("upd.check");
  $("win-check-go").onclick = () => void checkUpdates(false);
  $("win-deep-title").textContent = st("adv.deep");
  $("win-deep-text").textContent = st("adv.deepText");
  $("win-deep-go").textContent = st("adv.deepGo");
  $("win-deep-go").onclick = async () => {
    if (!ctl) return;
    if (hooks.gameRunning()) {
      $("win-check-msg").textContent = st("err.game_running.do");
      return;
    }
    if (!(await tauriApi.confirm(st("adv.deepAsk"), st("adv.deepGo"), st("play.cancel")))) return;
    hooks.showView("setup");
    await ctl.runAndShow({ op: "cleanup", args: ["--deep"] });
  };
}

/** run.py update --check (a git clone or a release ZIP alike). Offline: a quiet line, never an error. */
export async function checkUpdates(quiet: boolean) {
  if (!ctl || !info?.kit) return;
  const msg = $("win-check-msg");
  if (!quiet) msg.textContent = st("upd.checking");
  try {
    const r = await ctl.query("update", ["--check"]);
    const u = r.events.find((e) => e.ev === "update") ?? null;
    const err = r.events.find((e) => e.ev === "error");
    update = u && (u.available === true || (typeof u.behind === "number" && u.behind > 0)) ? u : null;
    msg.textContent = err ? st("upd.offline") : update ? st("upd.available", { latest: String(update.latest ?? "") }) : st("upd.none", { current: String(u?.current ?? "") });
  } catch {
    update = null;
    msg.textContent = st("upd.offline");
  }
  renderUpdateBar();
}

function renderUpdateBar() {
  const bar = $("home-winupdate");
  show(bar, !!update);
  if (!update) return;
  $("home-winupdate-title").textContent = st("upd.available", { latest: String(update.latest ?? update.behind ?? "") });
  const notes = typeof update.notes === "string" ? update.notes.trim() : "";
  show($("home-winupdate-notes"), !!notes);
  $("home-winupdate-notes-title").textContent = st("upd.notes");
  bar.querySelector("pre")!.textContent = notes;
  $("home-winupdate-msg").textContent = "";
  const go = $("home-winupdate-go") as HTMLButtonElement;
  go.textContent = st("upd.install");
  go.onclick = () => {
    // never while the game runs: an update replaces PLAY.bat and the exe
    if (hooks.gameRunning()) {
      $("home-winupdate-msg").textContent = st("upd.gameRunning");
      return;
    }
    hooks.showView("setup");
    void ctl!.update().then(() => {
      update = null;
      renderUpdateBar();
    });
  };
}

/** Play on Windows: `run.py status` first; a stale build gets the plan card (Rebuild now / Play
 *  the old build / Cancel); "Keep my build after updates" (no_rebuild) plays at once. */
export async function playChecked(): Promise<boolean> {
  if (!ctl || !info?.kit) return false;
  const r = await ctl.query("status", []).catch(() => null);
  const s = r?.events.find((e) => e.ev === "status");
  if (!s) return false;
  if (s.has_build === false) {
    await openSetup();
    return true;
  }
  if (s.stale === true && s.no_rebuild !== true) {
    hooks.showView("setup");
    await ctl.planThenCard("play");
    return true;
  }
  return false;
}

export function stopUpdateTimer() {
  window.clearInterval(updTimer);
}
