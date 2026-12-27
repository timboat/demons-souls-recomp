// The controller works the launcher (Linux: Game Mode and the Deck on the desktop). gamepad.rs sends the
// presses as "pad" events: the D-pad or left stick moves to the nearest control that way, A presses it, B
// goes back, L1 / R1 change the page, Start plays. A list opens in the page, since the system's own list
// takes no controller.
import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";

export type Act = "up" | "down" | "left" | "right" | "a" | "b" | "lb" | "rb" | "start";
export interface Box {
  left: number;
  top: number;
  right: number;
  bottom: number;
}

const FOCUSABLE = "button, a[href], input, select, textarea, summary, [tabindex='0']";

/** The index of the control nearest to `from` in a direction; -1 when there is none. What lies beside the
 *  way counts double, and a control that overlaps the row (or column) one is on comes first. */
export function nearest(from: Box, boxes: Box[], dir: "up" | "down" | "left" | "right"): number {
  const flat = dir === "left" || dir === "right";
  const back = dir === "up" || dir === "left";
  const [a0, a1, c0, c1]: (keyof Box)[] = flat ? ["left", "right", "top", "bottom"] : ["top", "bottom", "left", "right"];
  let best = -1;
  let score = Infinity;
  boxes.forEach((b, i) => {
    const mid = (x: Box) => (x[a0] + x[a1]) / 2;
    if (back ? mid(b) >= mid(from) - 1 : mid(b) <= mid(from) + 1) return;
    const way = Math.max(0, back ? from[a0] - b[a1] : b[a0] - from[a1]);
    const beside = Math.max(0, b[c0] - from[c1], from[c0] - b[c1]);
    // left and right stay on their row: a jump to another line is not what was asked for
    if (flat && beside > 60) return;
    const s = way + beside * 2 + (beside ? 40 : 0) + Math.abs((b[c0] + b[c1] - from[c0] - from[c1]) / 2) * 0.05;
    if (s < score) [best, score] = [i, s];
  });
  return best;
}

const layer = () => document.querySelector<HTMLElement>(".ask-layer");

function controls(): HTMLElement[] {
  const root: ParentNode = layer() ?? document;
  return Array.from(root.querySelectorAll<HTMLElement>(FOCUSABLE)).filter((e) => {
    if ((e as HTMLButtonElement).disabled || e.getAttribute("aria-hidden") === "true") return false;
    return shown(e).getClientRects().length > 0;
  });
}

/** What the player sees of a control: a switch's input is invisible, its row is not. */
function shown(e: HTMLElement): HTMLElement {
  return (e instanceof HTMLInputElement && e.type === "checkbox" && e.closest<HTMLElement>("label, .switch")) || e;
}

function mark(e: HTMLElement | null) {
  document.querySelectorAll(".pad-focus").forEach((x) => x.classList.remove("pad-focus"));
  if (!e) return;
  e.focus({ preventScroll: true });
  shown(e).classList.add("pad-focus");
  shown(e).scrollIntoView({ block: "nearest" });
}

function current(list: HTMLElement[]): HTMLElement | null {
  const e = document.activeElement as HTMLElement | null;
  return e && list.includes(e) ? e : null;
}

const change = (e: HTMLElement) => ["input", "change"].forEach((n) => e.dispatchEvent(new Event(n, { bubbles: true })));

/** A <select>'s choices as buttons over the page. */
export function openList(sel: HTMLSelectElement) {
  const l = document.createElement("div");
  l.className = "ask-layer";
  const box = document.createElement("div");
  box.className = "ask-box pad-list";
  const close = () => {
    l.remove();
    mark(sel);
  };
  for (const o of Array.from(sel.options)) {
    if (o.hidden || o.classList.contains("hidden")) continue;
    const b = document.createElement("button");
    b.textContent = o.textContent;
    b.disabled = o.disabled;
    if (o.value === sel.value) b.className = "primary";
    b.addEventListener("click", () => {
      sel.value = o.value;
      close();
      change(sel);
    });
    box.append(b);
  }
  l.addEventListener("click", (e) => e.target === l && close());
  l.addEventListener("pad-back", close);
  l.append(box);
  document.body.append(l);
  mark(box.querySelector<HTMLElement>("button.primary") ?? box.querySelector("button"));
}

function press(e: HTMLElement) {
  if (e instanceof HTMLSelectElement) return openList(e);
  const typed = e instanceof HTMLTextAreaElement || (e instanceof HTMLInputElement && !["checkbox", "radio", "range", "button"].includes(e.type));
  if (typed) {
    e.focus();
    void invoke("open_url", { url: "steam://open/keyboard" }).catch(() => {});
    return;
  }
  e.click();
}

function page(step: number, goTo: (name: string) => void) {
  const navs = Array.from(document.querySelectorAll<HTMLElement>(".nav")).filter((n) => n.getClientRects().length > 0);
  const at = navs.findIndex((n) => n.classList.contains("active"));
  const to = navs[(at + step + navs.length) % navs.length];
  if (!to) return;
  goTo(to.dataset.view ?? "home");
  mark(to);
}

export function onPad(act: Act, goTo: (name: string) => void) {
  const list = controls();
  const at = current(list);
  const l = layer();
  if (act === "b") {
    if (l) {
      if (l.querySelector(".pad-list")) l.dispatchEvent(new Event("pad-back"));
      else window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" }));
    } else if (!document.querySelector("#view-home.active")) goTo("home");
    else mark(document.querySelector<HTMLElement>("#play"));
    return;
  }
  if (act === "a") return at ? press(at) : mark(list[0] ?? null);
  if (act === "lb" || act === "rb") return l ? undefined : page(act === "rb" ? 1 : -1, goTo);
  if (act === "start") {
    const play = document.querySelector<HTMLButtonElement>("#play");
    if (!l && play && !play.disabled && document.querySelector("#view-home.active")) play.click();
    return;
  }
  if (!at) return mark(document.querySelector<HTMLElement>("#view-home.active #play:enabled") ?? list[0] ?? null);
  if (at instanceof HTMLInputElement && at.type === "range" && (act === "left" || act === "right")) {
    if (act === "left") at.stepDown();
    else at.stepUp();
    return change(at);
  }
  const others = list.filter((e) => e !== at);
  const i = nearest(shown(at).getBoundingClientRect(), others.map((e) => shown(e).getBoundingClientRect()), act);
  if (i >= 0) mark(others[i]);
}

export function initPadNav(goTo: (name: string) => void) {
  void listen<Act>("pad", (e) => onPad(e.payload, goTo));
  // the mouse takes over: no frame left behind
  window.addEventListener("pointerdown", () => document.querySelectorAll(".pad-focus").forEach((x) => x.classList.remove("pad-focus")));
  if (!document.activeElement || document.activeElement === document.body) mark(document.querySelector<HTMLElement>("#play:enabled"));
}
