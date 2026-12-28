// @vitest-environment happy-dom
// The launcher as a whole (main.ts on index.html, the backend stubbed), and REPORT.bat's end.
import { beforeAll, describe, expect, it, vi } from "vitest";
import html from "../index.html?raw";
import conf from "../src-tauri/tauri.conf.json";
import { pickLang } from "./i18n";
import { createSaver } from "./saver";
import { numberSteps } from "./steps";

const calls: [string, Record<string, unknown> | undefined][] = [];
const slot = { name: "BLUS30443DEMONSS005", kind: "save", title: "", subtitle: "Hero", detail: "", modified: 1, bytes: 1, path: "p", icon: null, hash: "" };
const game = { root: null, title: "", titleId: "", appVer: "", image: null, ours: false, extracted: false };
const status = {
  builds: null, game, icon: null, background: null, lastSave: null, savesDir: null, gameRunning: false, otherGameRunning: false,
  rebuildRunning: false, dataRoot: "", hostSupported: true, os: "windows", osName: "Windows", appBundle: null, finderIcon: false,
  version: "1", features: [], ffmpeg: null,
};
const settings = {
  uiLang: "", gameCopy: "random", coop: "off", coopJoin: "", randomHp: "", fps: "auto", extraEnv: "", portDir: "", display: "",
  lutPath: "", mods: [], uiOpen: [], menuPlay: [], rebuildSteps: [], install: {}, aniso: 0, aa: "", sharpen: 0, gamma: 1, vibrance: 0, contrast: 1,
  vignette: 0, grain: 0, lutStrength: 1, mouseSens: 1, mouseDeadzone: 0, rumbleStrength: 100, saveBackupsKeep: 10, jobs: 0,
};
const answers: Record<string, unknown> = {
  get_settings: settings,
  list_mod_archives: ["A mod.zip", "b.7z"],
  get_status: status,
  random_runs: { runs: [{ number: 1, mode: "items", hp: "" }, { number: 2, mode: "items", hp: "" }], last: 1 },
  win_keys: { actions: [["roll", ["SPACE", ""]]], byLetter: false, moved: null, editable: true },
  saves_overview: { port: [slot], rpcs3: [], rpcs3Users: [], rpcs3User: "", backups: [], portDir: "", rpcs3Dir: "", backupsDir: "", gameRunning: false, rpcs3Running: false, run: 2, runNew: false },
  list_trophies: { commId: "", title: "", trophies: [], run: 2 },
  saves_backup: null,
  save_settings: null,
  launch_preview: "",
};
vi.mock("@tauri-apps/api/core", () => ({
  invoke: (cmd: string, args?: Record<string, unknown>) => {
    calls.push([cmd, args]);
    return cmd in answers ? Promise.resolve(answers[cmd]) : Promise.reject(new Error(cmd));
  },
}));
const listeners: Record<string, (e: { payload: unknown }) => void> = {};
vi.mock("@tauri-apps/api/event", () => ({
  listen: (name: string, f: (e: { payload: unknown }) => void) => {
    listeners[name] = f;
    return Promise.resolve(() => {});
  },
}));
vi.mock("@tauri-apps/plugin-dialog", () => ({ ask: () => Promise.resolve(false), open: () => Promise.resolve(null), save: () => Promise.resolve(null) }));

const wait = (ms = 50) => new Promise((r) => setTimeout(r, ms));
const byId = <T extends HTMLElement = HTMLSelectElement>(id: string) => document.getElementById(id) as T;
const change = (id: string, value: string) => {
  byId(id).value = value;
  byId(id).dispatchEvent(new Event("change"));
};
const argsOf = (cmd: string) => calls.filter((c) => c[0] === cmd).slice(-1)[0]?.[1];

let first: unknown[] = [];

describe("the launcher", () => {
  beforeAll(async () => {
    document.body.innerHTML = html.slice(html.indexOf("<body"), html.indexOf("</body>")).replace(/^<body[^>]*>|<script [^>]*><\/script>/g, "");
    // the test environment has no global `new Option()`
    vi.stubGlobal("Option", function (text = "", value = text) {
      return Object.assign(document.createElement("option"), { textContent: text, value });
    });
    // lib.rs start_script, with no language chosen yet and an English system
    document.documentElement.classList.add("booting");
    Object.assign(window, { __dsStart: { lang: "", os: "windows", osName: "Windows" } });
    vi.stubGlobal("navigator", Object.create(navigator, { languages: { value: ["en-GB"] }, language: { value: "en-GB" } }));
    byId("ui-lang").value = "pt-BR";
    answers.get_status = wait(150).then(() => status); // a slow first status
    const main = import("./main");
    await import("./boot");
    await wait();
    const gone = (sel: string) => document.querySelector(sel)!.classList.contains("hidden");
    first = [
      document.documentElement.classList.contains("booting"), document.querySelector('[data-i18n="nav.saves"]')!.textContent,
      document.querySelector(".brand-sub")!.textContent, byId("ui-lang").value, gone('[data-view="android"].nav'), gone('[data-feature="PS3_VSYNC"]'),
    ];
    await main;
    await wait(200);
  });

  it("takes over what the game's Settings menu changed once the game has closed, and keeps it when saving", async () => {
    answers.menu_changes = { fps: "30", aa: "smaa" };
    listeners["game-exit"]({ payload: 0 });
    await wait();
    expect([byId("fps-rate").value, byId("aa").value]).toEqual(["30", "smaa"]);
    expect(byId("home-msg").textContent).toContain("Settings menu");
    // nothing new: nothing changes, and the next save has the taken values
    answers.menu_changes = null;
    window.dispatchEvent(new Event("focus"));
    await wait();
    change("coop", "off");
    await wait(400);
    expect(argsOf("save_settings")!.settings).toMatchObject({ fps: "30", aa: "smaa" });
    change("fps-rate", "auto");
    change("aa", "");
    await wait(400);
    delete answers.menu_changes;
  });

  it("keeps what the player changes while the game's Settings menu is being read, and saves both", async () => {
    let answer = (_: unknown) => {};
    const slow = () => (answers.menu_changes = new Promise((r) => (answer = r)));
    slow();
    window.dispatchEvent(new Event("focus"));
    change("fps-rate", "60");
    calls.length = 0;
    answer({ fps: "30", aa: "smaa" }); // before the click's own save
    await wait();
    expect([byId("fps-rate").value, byId("aa").value]).toEqual(["60", "smaa"]);
    expect(argsOf("save_settings")!.settings).toMatchObject({ fps: "60", aa: "smaa" });
    // a save that ran meanwhile had the old values of the menu's rows
    await wait(400);
    slow();
    window.dispatchEvent(new Event("focus"));
    change("coop", "off");
    await wait(400);
    calls.length = 0;
    answer({ aa: "fxaa" });
    await wait();
    expect(argsOf("save_settings")!.settings).toMatchObject({ fps: "60", aa: "fxaa" });
    // nothing changed here: nothing to save
    answers.menu_changes = { aa: "" };
    calls.length = 0;
    window.dispatchEvent(new Event("focus"));
    await wait(400);
    expect(calls.map((c) => c[0])).not.toContain("save_settings");
    answers.menu_changes = null;
    change("fps-rate", "auto");
    await wait(400);
    delete answers.menu_changes;
  });

  it("saves a change that still waits before the game's Settings menu is read", async () => {
    answers.menu_changes = null;
    change("fps-rate", "60");
    calls.length = 0;
    window.dispatchEvent(new Event("focus"));
    await wait();
    expect(calls.map((c) => c[0]).filter((c) => c === "save_settings" || c === "menu_changes")).toEqual(["save_settings", "menu_changes"]);
    expect(calls[0][1]!.settings).toMatchObject({ fps: "60" });
    change("fps-rate", "auto");
    await wait(400);
    delete answers.menu_changes;
  });

  it("knows the gameplay options the game's menu turned on, until the player changes them here", async () => {
    const saved = () => argsOf("save_settings")!.settings as Record<string, unknown>;
    const flip = (id: string) => {
      byId<HTMLInputElement>(id).checked = !byId<HTMLInputElement>(id).checked;
      byId(id).dispatchEvent(new Event("change"));
    };
    answers.menu_changes = { godMode: true, omniroll: true, menuPlay: ["godMode", "omniroll"] };
    window.dispatchEvent(new Event("focus"));
    await wait();
    answers.menu_changes = null;
    flip("easy-mode");
    await wait(400);
    expect(saved()).toMatchObject({ godMode: true, easyMode: true, menuPlay: ["godMode", "omniroll"] });
    flip("god-mode");
    flip("god-mode");
    flip("omniroll");
    flip("easy-mode");
    await wait(400);
    expect(saved()).toMatchObject({ godMode: true, omniroll: false, menuPlay: [] });
    flip("god-mode");
    // turned on here while the menu's answer was on its way: the player's own
    let answer = (_: unknown) => {};
    await wait(400);
    answers.menu_changes = new Promise((r) => (answer = r));
    window.dispatchEvent(new Event("focus"));
    flip("god-mode");
    answer({ godMode: true, manaRegen: true, menuPlay: ["godMode", "manaRegen"] });
    await wait(400);
    expect(saved()).toMatchObject({ godMode: true, manaRegen: true, menuPlay: ["manaRegen"] });
    delete answers.menu_changes;
    flip("god-mode");
    flip("mana-regen");
    await wait(400);
  });

  it("reads the status again after Co-op is changed", async () => {
    change("game-copy", "game");
    await wait(400);
    calls.length = 0;
    change("coop", "host");
    await wait(400);
    expect(calls.map((c) => c[0])).toEqual(expect.arrayContaining(["save_settings", "get_status"]));
    change("game-copy", "random");
    await wait(400);
  });

  it("shows Host's internet join code, or why it can't host, and asks again each time", async () => {
    const pick = async (answer: unknown) => {
      answers.coop_internet_code = answer;
      change("coop", "off");
      await wait(100);
      change("coop", "host");
      await wait(100);
      return byId("coop-code").textContent!;
    };
    answers.coop_lan_code = "lan-lan-lan-lan";
    change("game-copy", "game");
    const good = await pick({ code: "amber-tiger-lake-moon", why: null });
    expect(good).toContain("Your join code: amber-tiger-lake-moon");
    expect(good).toContain("same network: lan-lan-lan-lan");
    expect(good).toContain("Send it to your friend");
    expect(Array.from(byId("coop-code").querySelectorAll(".join-code")).map((c) => c.textContent)).toEqual(["amber-tiger-lake-moon", "lan-lan-lan-lan"]);
    for (const [why, words] of [["router", "did not answer"], ["shared", "shares one address"], ["private", "behind another router"]]) {
      const bad = await pick({ code: null, why });
      expect(bad).toContain("can't host");
      expect(bad).toContain(words);
      expect(bad).toContain("lan-lan-lan-lan");
    }
    change("coop", "off");
    await wait(100);
    expect(byId("coop-code").textContent).toBe("");
    change("game-copy", "random");
    await wait(400);
  });

  it("has its words and the system's rows in before it shows, and takes the system's language when none was chosen", () => {
    expect(first).toEqual([true, "Saves & trophies", "recomp · Windows", "en", false, true]);
    expect(document.documentElement.classList.contains("booting")).toBe(false);
    expect(byId("ui-lang").value).toBe("en");
  });

  it("opens the three image options under Quality: Custom, and keeps them open", async () => {
    const open = () => Array.from(document.querySelectorAll(".custom-quality")).map((r) => !r.classList.contains("hidden"));
    expect([byId("preset").value, open()]).toEqual(["native", [false, false, false]]);
    change("preset", "custom");
    expect([byId("preset").value, open()]).toEqual(["custom", [true, true, true]]);
    calls.length = 0;
    change("q-aa", "fxaa");
    expect(byId("aa").value).toBe("fxaa");
    change("q-aa", ""); // the PS3 profile's values again: still Custom
    expect([byId("preset").value, open()]).toEqual(["custom", [true, true, true]]);
    byId("q-sharpen").setAttribute("value", "0.5");
    (byId("q-sharpen") as unknown as HTMLInputElement).value = "0.5";
    byId("q-sharpen").dispatchEvent(new Event("input"));
    byId("q-sharpen").dispatchEvent(new Event("change"));
    expect((byId("sharpen") as unknown as HTMLInputElement).value).toBe("0.5");
    await wait(400);
    expect((argsOf("save_settings")!.settings as Record<string, unknown>).sharpen).toBe(0.5);
    change("preset", "quality");
    expect([byId("preset").value, byId("q-aniso").value, open()]).toEqual(["quality", "16", [false, false, false]]);
    change("preset", "native");
    await wait(400);
  });

  it("says in the page's language, in the warning colour, why Join was refused", async () => {
    Object.assign(answers, { prepare_language: null });
    const type = (v: string) => {
      byId("coop-join").value = v as never;
      byId("coop-join").dispatchEvent(new Event("input"));
      byId("coop-join").dispatchEvent(new Event("change"));
    };
    const press = async (why: string) => {
      const no = Promise.reject(why);
      no.catch(() => {});
      answers.play = no;
      byId("home-msg").textContent = "";
      byId<HTMLButtonElement>("play").disabled = false; // the stubbed status has no build
      byId("play").click();
      await wait();
      return [byId("home-msg").textContent, byId("home-msg").classList.contains("refused")];
    };
    type("acorn-actor-adult-albun");
    expect(await press("join:misspelt")).toEqual(["A word in the join code is misspelt: acorn-actor-adult-albun. Check it with the host.", true]);
    expect(byId("coop-join").getAttribute("aria-invalid")).toBe("true");
    change("ui-lang", "pt-BR");
    expect((await press("join:misspelt"))[0]).toContain("escrita errada: acorn-actor-adult-albun");
    type("");
    expect(byId("coop-join").hasAttribute("aria-invalid")).toBe(false);
    for (const why of ["empty", "list", "spaces", "words"]) {
      const [text] = await press(`join:${why}`);
      expect([text === "", String(text).includes("coopBad")], why).toEqual([false, false]);
    }
    change("ui-lang", "en");
    await wait(400);
  });

  it("opens the window in the page's own dark colour", async () => {
    const fs = await import("node:fs" as string);
    const css: string = fs.readFileSync("src/styles.css", "utf8");
    expect(conf.app.windows[0].backgroundColor).toBe(css.match(/--bg: (#\w+);/)![1]);
  });

  it("lists the mod archives", async () => {
    window.dispatchEvent(new Event("focus"));
    await wait();
    expect(byId("mods-archive-count").textContent).toContain("2");
    expect(Array.from(byId("mods-archive-list").children).map((l) => l.textContent)).toEqual(["A mod.zip", "b.7z"]);
  });

  it("binds the side buttons, the keys mouse software sends, and names a key it cannot use", async () => {
    const slot = () => byId("win-keys").querySelector<HTMLButtonElement>("button.bind")!;
    const bound = () => argsOf("win_set_key")?.key;
    const key = (code: string, keyCode: number) => window.dispatchEvent(new KeyboardEvent("keydown", { code, key: code, keyCode, cancelable: true } as KeyboardEventInit));
    slot().click();
    const down = new MouseEvent("mousedown", { button: 3, bubbles: true, cancelable: true });
    document.body.dispatchEvent(down);
    const up = new MouseEvent("mouseup", { button: 3, bubbles: true, cancelable: true });
    document.body.dispatchEvent(up);
    expect([bound(), down.defaultPrevented, up.defaultPrevented]).toEqual(["MB4", true, true]);
    await wait(600);
    slot().click();
    key("F13", 124);
    expect(bound()).toBe("F13");
    await wait();
    slot().click();
    key("BrowserBack", 166);
    expect(bound()).toBe("BBACK");
    await wait();
    calls.length = 0;
    slot().click();
    key("AudioVolumeUp", 175);
    expect(byId("win-keys-msg").textContent).toContain("AudioVolumeUp");
    key("Escape", 27);
    expect(bound()).toBeUndefined();
  });

  it("numbers the Updates cards from 1 on Windows", () => {
    expect(byId("card-prereqs").classList.contains("hidden")).toBe(true);
    const no = (id: string) => byId(id).querySelector(".step-no")!.textContent;
    expect([no("card-port"), no("card-run")]).toEqual(["1", "2"]);
  });

  it("writes the Windows key table again in the new language", async () => {
    expect(byId("win-keys").textContent).toContain("Roll / back");
    change("ui-lang", "pt-BR");
    await wait();
    expect(byId("win-keys").textContent).toContain("Rolar / voltar");
    change("ui-lang", "en");
    await wait();
  });

  it("shows, names and acts on the Run box's run in Saves and trophies", async () => {
    change("random-run", "2");
    calls.length = 0;
    document.querySelector<HTMLElement>('.nav[data-view="saves"]')!.click();
    await wait();
    expect(argsOf("saves_overview")).toMatchObject({ run: 2 });
    expect(argsOf("list_trophies")).toEqual({ run: 2, uiLang: "en" });
    expect(byId("saves-run").textContent).toContain("run 2");
    expect(byId("trophy-run").textContent).toContain("run 2");
    byId("saves-backup-all").click();
    await wait();
    expect(argsOf("saves_backup")).toMatchObject({ run: 2 });
  });
});

describe("pickLang", () => {
  it("keeps the saved choice, else the first system language it has, else English", () => {
    expect(pickLang("pt-BR", ["en-US"])).toBe("pt-BR");
    expect(pickLang("en", ["pt-BR"])).toBe("en");
    expect(pickLang("", ["pt-PT", "en-US"])).toBe("pt-BR");
    expect(pickLang("", ["es-ES", "pt-BR"])).toBe("pt-BR");
    expect(pickLang("", ["es-ES"])).toBe("en");
    expect(pickLang(undefined, [])).toBe("en");
  });
});

describe("persist", () => {
  it("keeps an earlier call's follow-up when a later one has none", async () => {
    const saves = vi.fn(() => Promise.resolve());
    const after = vi.fn();
    const persist = createSaver(saves, () => {}, 5);
    persist(after);
    persist();
    await wait();
    expect([saves.mock.calls.length, after.mock.calls.length]).toEqual([1, 1]);
  });

  it("saves at once when asked, and not again later", async () => {
    const [saves, after] = [vi.fn(async () => {}), vi.fn()];
    const persist = createSaver(saves, () => {}, 20);
    expect(persist.flush()).toBeUndefined(); // nothing waits
    expect(saves).not.toHaveBeenCalled();
    persist(after);
    await persist.flush();
    expect([saves.mock.calls.length, after.mock.calls.length]).toEqual([1, 1]);
    await wait(40);
    expect(saves).toHaveBeenCalledTimes(1);
  });
});

describe("numberSteps", () => {
  it("skips hidden cards", () => {
    const d = document.createElement("div");
    d.innerHTML = ["card step hidden", "card step", "card step"].map((c) => `<div class="${c}"><span class="step-no">9</span></div>`).join("");
    numberSteps(d);
    expect(d.textContent).toBe("912");
  });
});

describe("REPORT.bat", () => {
  it("ends before the network-folder message, with CRLF lines", async () => {
    // (vite does not serve a .bat; the tests run in mac/launcher)
    const fs = await import("node:fs" as string);
    const report: string = fs.readFileSync("../../REPORT.bat", "utf8");
    const body = report.slice(report.indexOf("\n:ds_local"), report.indexOf("\n:ds_unc_failed"));
    expect(body.trimEnd().split(/\r?\n/).slice(-1)[0]).toMatch(/^exit \/b /);
    expect(report.split("\n").slice(0, -1).every((l) => l.endsWith("\r"))).toBe(true);
  });
});
