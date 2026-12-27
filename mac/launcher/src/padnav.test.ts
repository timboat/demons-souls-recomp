// @vitest-environment happy-dom
import { beforeEach, describe, expect, it, vi } from "vitest";
vi.mock("@tauri-apps/api/core", () => ({ invoke: vi.fn(async () => null) }));
vi.mock("@tauri-apps/api/event", () => ({ listen: vi.fn(async () => () => {}) }));
vi.mock("@tauri-apps/plugin-dialog", () => ({ ask: vi.fn(async () => true) }));
import { ask as systemAsk } from "@tauri-apps/plugin-dialog";
import { ask, pageAsk } from "./ask";
import { setOs } from "./i18n";
import { nearest, onPad, openList, type Box } from "./padnav";

const box = (left: number, top: number, w = 100, h = 30): Box => ({ left, top, right: left + w, bottom: top + h });

describe("the controller's way through the page", () => {
  it("takes the control straight below, not a nearer one in the next column", () => {
    expect(nearest(box(0, 0), [box(300, 35), box(0, 80)], "down")).toBe(1);
  });
  it("goes to the next column on the same row, and nowhere without one", () => {
    expect(nearest(box(0, 0), [box(300, 5), box(150, 300)], "right")).toBe(0);
    expect(nearest(box(0, 0), [box(150, 300)], "right")).toBe(-1);
  });
  it("never goes back the other way", () => {
    expect(nearest(box(0, 100), [box(0, 200)], "up")).toBe(-1);
  });
});

describe("questions and lists", () => {
  beforeEach(() => {
    document.body.innerHTML = "";
    // happy-dom lays nothing out
    HTMLElement.prototype.getClientRects = () => [{}] as unknown as DOMRectList;
    HTMLElement.prototype.scrollIntoView = () => {};
  });
  it("asks in the page on Linux and with the system's dialog elsewhere", async () => {
    setOs("windows");
    await ask("x");
    expect(systemAsk).toHaveBeenCalledTimes(1);
    setOs("linux");
    const p = ask("x", { okLabel: "Go" });
    document.querySelector<HTMLElement>(".ask-box .primary")!.click();
    expect(await p).toBe(true);
    expect(systemAsk).toHaveBeenCalledTimes(1);
  });
  it("B is No, and a warning starts on No", async () => {
    const p = pageAsk("lose it?", { kind: "warning", cancelLabel: "Keep" });
    expect(document.activeElement?.textContent).toBe("Keep");
    onPad("b", () => {});
    expect(await p).toBe(false);
    expect(document.querySelector(".ask-layer")).toBeNull();
  });
  it("picks from a list with A and tells the setting", () => {
    document.body.innerHTML = `<select><option value="1">One</option><option value="2">Two</option></select>`;
    const sel = document.querySelector("select")!;
    const seen = vi.fn();
    sel.addEventListener("change", seen);
    openList(sel);
    const two = Array.from(document.querySelectorAll<HTMLElement>(".pad-list button"))[1];
    two.focus();
    onPad("a", () => {});
    expect([sel.value, seen.mock.calls.length, document.querySelector(".ask-layer")]).toEqual(["2", 1, null]);
  });
  it("B leaves a list as it was", () => {
    document.body.innerHTML = `<select><option value="1">One</option><option value="2">Two</option></select>`;
    const sel = document.querySelector("select")!;
    openList(sel);
    onPad("b", () => {});
    expect([sel.value, document.querySelector(".ask-layer")]).toEqual(["1", null]);
  });
});
