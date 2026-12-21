// The Controls page on Windows: the classic launcher's keyboard and mouse bindings (launcher.ini
// [controls], rules in src-tauri/src/launcher_ini.rs). Click a slot, then press a key or mouse button;
// right-click clears it. The names are launcher.cpp's KEYDEFS.
import { invoke } from "@tauri-apps/api/core";
import { Key, t } from "./i18n";
import { flashSaved } from "./ui";

export interface WinKeys {
  actions: [string, [string, string]][];
  byLetter: boolean;
  moved: string | null;
  editable: boolean;
}

/** KeyboardEvent.keyCode (the Windows virtual key) -> KEYDEFS name. */
const VK: Record<number, string> = {
  8: "BACK", 9: "TAB", 13: "ENTER", 18: "ALT", 20: "CAPS", 32: "SPACE", 33: "PGUP", 34: "PGDN", 35: "END",
  36: "HOME", 37: "LEFT", 38: "UP", 39: "RIGHT", 40: "DOWN", 45: "INS", 46: "DEL",
  113: "F2", 114: "F3", 115: "F4", 116: "F5", 117: "F6", 121: "F10",
  166: "BBACK", 167: "BFWD", // what some mouse software makes of the side buttons
  186: "SEMICOLON", 187: "EQUALS", 188: "COMMA", 189: "MINUS", 190: "PERIOD", 191: "SLASH", 192: "GRAVE",
  219: "LBRACKET", 220: "BACKSLASH", 221: "RBRACKET", 222: "QUOTE",
};
/** F1, F7, F8, F9, F11, F12 and the Windows keys do something else in the game. */
const TAKEN = new Set([91, 92, 112, 118, 119, 120, 122, 123]);
export const MOUSE = ["LMB", "MMB", "RMB", "MB4", "MB5"];

/** The key's name as launcher.cpp's key_name_of_vk gives it: "" = not a key the game takes, null =
 *  taken. Letters are stored by their place on a US keyboard unless `byLetter`. */
export function keyNameOf(ev: { code: string; keyCode: number }, byLetter: boolean): string | null {
  const vk = ev.keyCode;
  if (TAKEN.has(vk)) return null;
  if (vk === 16) return ev.code === "ShiftRight" ? "RSHIFT" : "SHIFT";
  if (vk === 17) return ev.code === "ControlRight" ? "RCTRL" : "CTRL";
  if (vk === 18 && ev.code === "AltRight") return "RALT";
  if (vk >= 48 && vk <= 57) return String(vk - 48);
  if (vk >= 96 && vk <= 105) return `NUM${vk - 96}`;
  if (vk >= 124 && vk <= 135) return `F${vk - 111}`; // F13..F24: extra mouse buttons
  if (vk >= 65 && vk <= 90) {
    const at = /^Key([A-Z])$/.exec(ev.code);
    return at && !byLetter ? at[1] : String.fromCharCode(vk);
  }
  return VK[vk] ?? "";
}

const SYMBOLS: Record<string, string> = {
  MINUS: "-", EQUALS: "=", LBRACKET: "[", RBRACKET: "]", BACKSLASH: "\\", SEMICOLON: ";", QUOTE: "'",
  COMMA: ",", PERIOD: ".", SLASH: "/", GRAVE: "`",
};
/** This keyboard's letter at each place (WebView2 has the map). */
let layout: Map<string, string> | null = null;

export function keyLabel(name: string, byLetter: boolean): string {
  if (!name) return "—";
  if (/^[A-Z]$/.test(name)) return (!byLetter && layout?.get(`Key${name}`)?.toUpperCase()) || name;
  if (name in SYMBOLS) return SYMBOLS[name];
  const num = /^NUM([0-9])$/.exec(name);
  if (num) return `Num ${num[1]}`;
  const key = `key.${name}` as Key;
  const v = t(key);
  return v === key ? name : v;
}

// ---- the page -----------------------------------------------------------------
const $ = (id: string) => document.getElementById(id) as HTMLElement;
let view: WinKeys | null = null;
/** The slot waiting for a key. */
let listening: { action: string; slot: number } | null = null;
/** A mouse button was just bound: the right-click it makes is not a command too, and a second click
 *  right away does not start listening again. */
let boundAt = 0;
/** The left button was just bound: the click that follows is not a command, whatever it is over. */
let eatClick = false;

const note = (text: string) => ($("win-keys-msg").textContent = text);
const actionLabel = (name: string) => t(`winkey.${name}` as Key);

function draw() {
  const box = $("win-keys");
  box.replaceChildren(
    ...(view?.actions ?? []).map(([action, keys]) => {
      const row = document.createElement("div");
      row.className = "key-row";
      const label = document.createElement("span");
      label.textContent = actionLabel(action);
      row.append(label);
      keys.forEach((key, slot) => {
        const b = document.createElement("button");
        const on = listening?.action === action && listening.slot === slot;
        b.className = "bind" + (on ? " capturing" : "") + (key ? "" : " empty");
        b.textContent = on ? t("controls.pressKey") : keyLabel(key, view!.byLetter);
        b.title = t("controls.slotTitle", { action: actionLabel(action), n: slot + 1 });
        b.disabled = !view!.editable;
        b.addEventListener("click", () => {
          if (Date.now() - boundAt < 500) return;
          listening = { action, slot };
          (document.activeElement as HTMLElement | null)?.blur();
          note(t("controls.listen", { action: actionLabel(action) }));
          draw();
        });
        b.addEventListener("contextmenu", (ev) => {
          ev.preventDefault();
          if (listening || Date.now() - boundAt < 500 || !key) return;
          void change("win_set_key", { action, slot, key: null });
        });
        row.append(b);
      });
      return row;
    }),
  );
  ($("win-keys-reset") as HTMLButtonElement).disabled = !view?.editable;
}

async function change(cmd: string, args: Record<string, unknown>) {
  try {
    view = await invoke<WinKeys>(cmd, args);
    const key = args.key as string | null | undefined;
    note(
      cmd === "win_reset_keys" ? t("controls.keysReset")
      : !key ? ""
      : view.moved ? t("controls.keyMoved", { key: keyLabel(key, view.byLetter), action: actionLabel(args.action as string), from: actionLabel(view.moved) })
      : t("controls.keySet", { key: keyLabel(key, view.byLetter), action: actionLabel(args.action as string) }),
    );
    flashSaved();
  } catch (e) {
    note(String(e));
  }
  draw();
}

function stop(text = "") {
  if (!listening) return;
  listening = null;
  note(text);
  draw();
}

function take(key: string) {
  const to = listening!;
  listening = null;
  void change("win_set_key", { action: to.action, slot: to.slot, key });
}

export async function renderWinKeys() {
  listening = null;
  const kb = (navigator as Navigator & { keyboard?: { getLayoutMap?: () => Promise<Map<string, string>> } }).keyboard;
  layout = (await kb?.getLayoutMap?.().catch(() => null)) ?? layout;
  view = await invoke<WinKeys>("win_keys").catch(() => null);
  note(view && !view.editable ? t("controls.noKit") : "");
  draw();
}

export function initWinKeys() {
  $("win-keys-reset").addEventListener("click", () => void change("win_reset_keys", {}));
  window.addEventListener("keydown", (ev) => {
    if (!listening) return;
    ev.preventDefault();
    ev.stopPropagation();
    if (ev.repeat) return;
    if (ev.key === "Escape") return stop(t("controls.cancelled"));
    const name = keyNameOf(ev, view!.byLetter);
    if (name === null) note(t("controls.keyTaken"));
    else if (name) take(name);
    else note(t("controls.keyUnknown", { key: ev.key && ev.key !== "Unidentified" ? ev.key : `${ev.code || "?"} ${ev.keyCode}` }));
  }, true);
  window.addEventListener("mousedown", (ev) => {
    eatClick = false; // a bind whose click never came (the button was released elsewhere)
    const name = MOUSE[ev.button];
    if (!listening || !name) return;
    ev.preventDefault();
    ev.stopPropagation();
    boundAt = Date.now();
    eatClick = ev.button === 0;
    take(name);
  }, true);
  // preventDefault on mousedown does not cancel the click
  window.addEventListener("click", (ev) => {
    if (!eatClick || !ev.detail) return; // detail 0: from the keyboard
    eatClick = false;
    ev.preventDefault();
    ev.stopPropagation();
  }, true);
  // the side buttons would go back / forward
  window.addEventListener("mouseup", (ev) => ev.button > 2 && ev.preventDefault(), true);
  window.addEventListener("contextmenu", (ev) => Date.now() - boundAt < 500 && ev.preventDefault(), true);
  window.addEventListener("blur", () => stop());
  document.querySelectorAll(".nav").forEach((b) => b.addEventListener("click", () => stop()));
}
