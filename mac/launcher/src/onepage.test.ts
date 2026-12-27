// @vitest-environment happy-dom
// The one open Play page (gui_onepage_spec.md): what is where in index.html, the old page names, and
// the words of every section.
import { describe, expect, it } from "vitest";
import html from "../index.html?raw";
import { Key, STRINGS, setLang, setOs, t } from "./i18n";
import { VIEWS, resolveGo, withOpen } from "./nav";

// (the head's stylesheet and script are left out: happy-dom would try to load them)
const doc = new DOMParser().parseFromString(html.replace(/<link [^>]*>|<script [^>]*><\/script>/g, ""), "text/html");
const byId = (id: string) => doc.getElementById(id);
const inside = (id: string, sel: string) => !!byId(id)?.closest(sel);

/** Every control the launcher had before the one page (index.html's buttons, inputs, selects and text
 *  boxes, less Home's four quick-settings copies). */
const CONTROLS = `ui-lang play hero-capture home-blocker-act inst-key inst-redump inst-dest-reset inst-update inst-start
  inst-cancel inst-copy inst-showlog home-winupdate-go home-update-go go-saves open-saves open-log make-shortcut steam-add
  steam-remove window-mode window-size display vsync game-window-icon game-icon finder-icon preset res-scale upscale aa
  sharpen aniso gamma-on gamma vibrance contrast vignette grain lut-pick lut-clear lut-preset lut-strength mods-refresh
  mods-open mods-dump mods-dump-open fps-rate show-fps keep-awake sc-clear disc-open game-copy random-run br-souls random-hp coop coop-join
  god-mode easy-mode omniroll mana-regen char-name skip-intro game-lang video ffmpeg-avcodec pick-avcodec ffmpeg-avutil
  pick-avutil audio-mute trophy-refresh saves-refresh saves-backup-all saves-export-zip saves-import-zip saves-open-port
  saves-user saves-open-rpcs3 saves-open-backups saves-keep controls-reset controls-open input-mode mouse-on mouse-sens
  mouse-invert mouse-invert-x mouse-dz mouse-capture rumble-on rumble-strength rumble-test win-setup-go win-check-go
  win-deep-go prereq-fix prereq-brew setup-cancel prereq-recheck port-dir pick-port-dir find-port-dirs jobs
  start cancel copy-log src-pull src-rebuild update-check app-open update-auto glog-refresh glog-follow glog-filter
  glog-errors glog-copy glog-open glog-sessions report-play report-capture report-refresh report-notes extra-env pad-log
  stall-sample verbose-log reset`.split(/\s+/);

/** The everyday settings, open on the Play page, card by card (the classic launcher's sections). */
const CARDS: Record<string, string[]> = {
  "sec-picture": ["fps-rate", "custom-fps", "res-scale", "window-mode", "window-size", "aspect", "screen-shape", "display", "vsync", "preset", "q-aa", "q-sharpen", "q-aniso", "show-fps"],
  "sec-world": ["game-copy", "random-run", "br-souls", "random-hp", "game-lang", "char-name", "video", "ffmpeg-warn", "skip-intro"],
  "sec-options": ["god-mode", "easy-mode", "omniroll", "mana-regen", "mod-menu", "vrr", "power-save", "audio-mute", "keep-awake"],
  "sec-coop": ["coop", "coop-join", "coop-code"],
};

/** The rarer ones, in folded sections of the same page. */
const FOLDS: Record<string, string[]> = {
  "more-picture": ["upscale", "aa", "sharpen", "aniso", "gamma-on", "gamma", "vibrance", "contrast", "vignette", "grain", "lut-pick", "lut-clear", "lut-preset", "lut-strength", "hdr"],
  "more-window": ["game-window-icon", "game-icon", "finder-icon", "shadow-scale", "pin-cores", "gpu-warm", "keys-by-letter", "record", "no-rebuild", "tex-dump", "sc-clear", "make-shortcut", "steam-add", "steam-remove"],
  "more-media": ["ffmpeg-avcodec", "pick-avcodec", "ffmpeg-avutil", "pick-avutil"],
  "more-mods": ["mods-open-win", "mods-archive-list", "mods-refresh", "mods-open", "mods-list", "mods-dump", "mods-dump-open"],
  "more-status": ["disc-path", "disc-open", "status-list", "open-log"],
  "more-trouble": ["report-play", "report-capture", "report-notes", "report-sessions", "glog", "glog-filter", "pad-log", "stall-sample", "verbose-log", "extra-env", "preview", "reset"],
};

describe("the one Play page", () => {
  it("is well-formed: every attribute value is closed before the next attribute or the tag's end", () => {
    // a lost ">" or space lets a browser swallow what follows (happy-dom forgives more than WebView2)
    const bad = html.split("\n").map((l, i) => [i + 1, l] as const).filter(([, l]) => /="[^"]*"[^\s>/]/.test(l));
    expect(bad).toEqual([]);
  });

  it("keeps every control there was, once, and drops only the quick-settings copies", () => {
    const ids = Array.from(doc.querySelectorAll("[id]")).map((e) => e.id);
    expect(ids.filter((id, i) => ids.indexOf(id) !== i)).toEqual([]);
    for (const id of CONTROLS) expect(byId(id), id).not.toBeNull();
    for (const id of ["q-fps-rate", "q-window-size", "q-fps", "q-awake"]) expect(byId(id), id).toBeNull();
  });

  it("has the sidebar's pages (Android on Windows only) and no tabs", () => {
    const navs = Array.from(doc.querySelectorAll<HTMLElement>(".nav")).map((b) => b.dataset.view);
    expect(navs).toEqual(["home", "saves", "controls", "android", "updates", "credits"]);
    expect(doc.querySelector('.nav[data-view="android"]')!.getAttribute("data-os")).toBe("windows");
    expect(byId("view-android")!.getAttribute("data-os")).toBe("windows");
    expect(navs).toEqual(VIEWS);
    for (const v of navs) expect(byId(`view-${v}`), v).not.toBeNull();
    expect(byId("view-setup")).not.toBeNull();
    expect(doc.querySelectorAll(".tab, .tab-panel").length).toBe(0);
    for (const old of ["graphics", "performance", "game", "advanced"]) expect(byId(`view-${old}`)).toBeNull();
  });

  it("puts Play and the everyday settings at the top, open", () => {
    expect(inside("play", "#view-home .hero")).toBe(true);
    for (const id of ["game-meta", "save-info", "go-saves", "home-msg"]) expect(inside(id, "#hero"), id).toBe(true);
    for (const [card, ids] of Object.entries(CARDS)) {
      expect(inside(card, "#view-home .main-grid"), card).toBe(true);
      for (const id of ids) expect(inside(id, `#${card}`), `${id} in ${card}`).toBe(true);
    }
    for (const id of Object.values(CARDS).flat()) expect(byId(id)!.closest("details"), id).toBeNull();
    // the QoL fixes together, as in the classic launcher's ring
    for (const id of ["easy-mode", "omniroll", "mana-regen"]) expect(inside(id, ".qol-group"), id).toBe(true);
    // the grid comes before the folded sections, the notices before the grid
    const order = ["hero", "home-blocker", "home-winupdate", "home-update", "home-install", "sec-picture", "more-picture", "more-trouble"].map(byId);
    for (let i = 1; i < order.length; i++) expect(order[i - 1]!.compareDocumentPosition(order[i]!) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
  });

  it("folds the rarer settings into closed sections of the same page", () => {
    const folds = Array.from(doc.querySelectorAll<HTMLDetailsElement>("#view-home details.more"));
    expect(folds.map((d) => d.id)).toEqual(Object.keys(FOLDS));
    for (const d of folds) {
      expect(d.hasAttribute("open"), d.id).toBe(false);
      expect(d.querySelector(":scope > summary .more-title"), d.id).not.toBeNull();
    }
    for (const [fold, ids] of Object.entries(FOLDS)) for (const id of ids) expect(inside(id, `#${fold}`), `${id} in ${fold}`).toBe(true);
  });

  it("keeps Saves & trophies, Controls and Updates (with install / rebuild) as pages", () => {
    for (const id of ["saves-section", "saves-port", "saves-backups", "saves-keep", "trophy-list"]) expect(inside(id, "#view-saves"), id).toBe(true);
    for (const id of ["controls-body", "input-mode", "mouse-on", "rumble-on"]) expect(inside(id, "#view-controls"), id).toBe(true);
    for (const id of ["src-info", "update-check", "update-auto", "upd-install", "rebuild-result", "win-setup-card", "card-prereqs", "card-port", "card-run", "log", "start"])
      expect(inside(id, "#view-updates"), id).toBe(true);
    expect(inside("card-run", "#upd-install")).toBe(true);
  });

  it("shows no other language before the script runs: the words in the page are the English ones, hidden until then", () => {
    const en = STRINGS.en as Record<string, string>;
    const bad = Array.from(doc.querySelectorAll<HTMLElement>("[data-i18n]"))
      .filter((e) => e.textContent!.trim() && e.textContent !== en[e.dataset.i18n!])
      .map((e) => `${e.dataset.i18n}: ${e.textContent}`);
    expect(bad).toEqual([]);
    expect(html).toContain('<html lang="en" class="booting">');
  });

  it("shows the mod archives on every system", () => {
    for (const id of ["mods-open-win", "mods-archive-list", "mods-archive-count"]) expect(byId(id)!.closest("[data-os]"), id).toBeNull();
  });

  it("offers macOS's own fullscreen on macOS only", () => {
    const o = doc.querySelector<HTMLOptionElement>('#window-mode option[value="fullscreen"]')!;
    expect(o.dataset.os).toBe("macos");
    expect(doc.querySelector<HTMLOptionElement>('#window-mode option[value="borderless"]')!.dataset.os).toBeUndefined();
  });

  it("has words for every key it shows, and Portuguese for the new sections", () => {
    const keys = new Set<string>();
    doc.querySelectorAll<HTMLElement>("[data-i18n], [data-i18n-title], [data-i18n-placeholder]").forEach((e) => {
      for (const k of [e.dataset.i18n, e.dataset.i18nTitle, e.dataset.i18nPlaceholder]) if (k) keys.add(k);
    });
    const en = STRINGS.en as Record<string, string>;
    const pt = STRINGS.ptBR as Record<string, string>;
    for (const k of keys) expect(en[k], k).toBeTruthy();
    const added = ["nav.play", "nav.saves", "page.saves", "page.updates", "sec.picture", "sec.world", "sec.options", "sec.qol", "sec.coop", "settings.presetShort"];
    for (const f of Object.keys(FOLDS)) if (f !== "more-mods") added.push(f.replace("-", "."), `${f.replace("-", ".")}Desc`);
    added.push("more.modsDesc");
    for (const k of added) {
      expect(en[k], `en ${k}`).toBeTruthy();
      expect(pt[k], `pt-BR ${k}`).toBeTruthy();
      expect(keys.has(k), `${k} used`).toBe(true);
    }
  });
});

describe("old page names (nav.ts)", () => {
  it("lead to the page and section that hold what they had", () => {
    expect(resolveGo("home")).toEqual({ view: "home" });
    expect(resolveGo("graphics")).toEqual({ view: "home", anchor: "sec-picture" });
    expect(resolveGo("performance")).toEqual({ view: "home", anchor: "sec-picture" });
    expect(resolveGo("game")).toEqual({ view: "home", anchor: "sec-world" });
    expect(resolveGo("advanced")).toEqual({ view: "updates", anchor: "upd-install" });
    expect(resolveGo("advanced:install")).toEqual({ view: "updates", anchor: "upd-install" });
    expect(resolveGo("updates:install")).toEqual({ view: "updates", anchor: "upd-install" });
    expect(resolveGo("advanced:updates")).toEqual({ view: "updates" });
    expect(resolveGo("advanced:log")).toEqual({ view: "home", open: "more-trouble", anchor: "trouble-log" });
    expect(resolveGo("advanced:diagnostics")).toEqual({ view: "home", open: "more-trouble", anchor: "report-card" });
    expect(resolveGo("advanced:env")).toEqual({ view: "home", open: "more-trouble", anchor: "trouble-env" });
    expect(resolveGo("game:saves")).toEqual({ view: "saves" });
    expect(resolveGo("graphics:nothing")).toEqual({ view: "home", anchor: "sec-picture" });
  });

  it("take the new names, the folded sections, and refuse the rest", () => {
    for (const v of VIEWS) expect(resolveGo(v)).toEqual({ view: v });
    expect(resolveGo("more-mods")).toEqual({ view: "home", open: "more-mods" });
    expect(resolveGo("home:more-trouble")).toEqual({ view: "home", open: "more-trouble" });
    expect(resolveGo("home:sec-coop")).toEqual({ view: "home", anchor: "sec-coop" });
    expect(resolveGo(" controls ")).toEqual({ view: "controls" });
    for (const bad of ["", "setup", "nowhere", "advanced-x"]) expect(resolveGo(bad), bad).toBeNull();
  });

  it("point at elements that exist", () => {
    const names = ["graphics", "performance", "game", "game:saves", "game:trophies", "advanced", "advanced:install", "advanced:updates", "advanced:log", "advanced:diagnostics", "advanced:env", ...VIEWS];
    for (const n of names) {
      const to = resolveGo(n)!;
      expect(byId(`view-${to.view}`), n).not.toBeNull();
      if (to.anchor) expect(inside(to.anchor, `#view-${to.view}`), `${n} -> ${to.anchor}`).toBe(true);
      if (to.open) expect(byId(to.open)?.tagName, `${n} -> ${to.open}`).toBe("DETAILS");
    }
    doc.querySelectorAll<HTMLElement>("[data-go]").forEach((b) => expect(resolveGo(b.dataset.go!), b.dataset.go).not.toBeNull());
  });
});

describe("open sections (settings.uiOpen)", () => {
  it("are added once and taken out", () => {
    expect(withOpen([], "more-mods", true)).toEqual(["more-mods"]);
    expect(withOpen(["more-mods"], "more-mods", true)).toEqual(["more-mods"]);
    expect(withOpen(["more-mods", "more-trouble"], "more-mods", false)).toEqual(["more-trouble"]);
    expect(withOpen(["more-trouble"], "more-mods", false)).toEqual(["more-trouble"]);
  });
});

describe("the classic launcher's Windows-only choices (launcher.ini)", () => {
  /** On the classic's main page: everyday cards; on its Advanced page: folded sections. */
  const WIN: Record<string, string> = {
    vrr: "sec-options", "power-save": "sec-options", hdr: "more-picture", "shadow-scale": "more-window", "pin-cores": "more-window",
    "gpu-warm": "more-window", "keys-by-letter": "more-window", record: "more-window", "no-rebuild": "more-window", "tex-dump": "more-window",
  };
  it("are on the page, shown on Windows only", () => {
    for (const [id, where] of Object.entries(WIN)) {
      expect(inside(id, `#${where}`), `${id} in ${where}`).toBe(true);
      expect(byId(id)!.closest("[data-os]")?.getAttribute("data-os"), id).toBe("windows");
    }
  });
  it("offer the true aspect ratio on Linux and Windows, the mod menu on Linux, the Mac and Windows", () => {
    expect(byId("screen-shape")!.closest("[data-os]")?.getAttribute("data-os")).toBe("linux windows");
    expect(byId("mod-menu")!.closest("[data-os]")?.getAttribute("data-os")).toBe("linux macos windows");
    for (const id of ["screen-shape-row", "mod-menu-row"]) expect(byId(id)!.getAttribute("data-feature"), id).toMatch(/^DES_(SCREEN|MODMENU)$/);
  });
  it("include the 1.25x and 4x resolutions and 360p / 480p off the Mac", () => {
    const opts = Array.from(doc.querySelectorAll<HTMLOptionElement>("#res-scale option"));
    expect(opts.map((o) => o.value)).toEqual(["0.5", "0.6667", "", "1.25", "1.5", "2", "3", "4"]);
    for (const o of opts) expect(o.dataset.os, o.value).toBe(o.value.startsWith("0.") || o.value === "1.25" || o.value === "4" ? "windows linux" : undefined);
  });
  it("have words in both languages", () => {
    const keys = Array.from(doc.querySelectorAll<HTMLElement>("#sec-options [data-os=windows] [data-i18n], #more-window [data-os=windows] [data-i18n], #more-picture [data-os=windows] [data-i18n], #custom-fps-row [data-i18n]")).map((e) => e.dataset.i18n!);
    expect(keys.length).toBeGreaterThan(20);
    for (const k of keys) {
      expect(STRINGS.en[k as keyof typeof STRINGS.en], k).toBeTruthy();
      expect(STRINGS.ptBR[k as keyof typeof STRINGS.en], k).toBeTruthy();
    }
  });
});

describe("Windows (the build has no SDL, Metal or texture packs)", () => {
  it("hides those rows there and offers its own cards", () => {
    for (const id of ["mods-section", "input-mode", "mouse-on", "stall-sample", "controls-test", "report-card"])
      expect(byId(id)!.closest("[data-os]")?.getAttribute("data-os"), id).toBe("macos linux");
    // the Linux build has none of these either
    for (const id of ["vsync", "display", "show-fps", "game-window-icon", "upscale-mode"].filter((i) => byId(i)))
      expect(byId(id)!.closest("[data-os]")?.getAttribute("data-os"), id).toBe("macos");
    for (const id of ["textures-open-win", "repair-win", "report-win", "win-keys", "win-keys-reset"])
      expect(byId(id)!.closest("[data-os]")?.getAttribute("data-os"), id).toBe("windows");
  });

  it("says nothing about the Mac in the words it shows", () => {
    setOs("windows");
    const bad: string[] = [];
    const shown = Array.from(doc.querySelectorAll<HTMLElement>("[data-i18n]")).filter((e) => !e.closest("[data-os]") || /windows/.test(e.closest("[data-os]")!.getAttribute("data-os")!));
    for (const l of ["en", "pt-BR"] as const) {
      setLang(l);
      for (const e of shown) {
        const s = t(e.dataset.i18n as Key);
        if (/\bMac\b|macOS|mac\/|Cmd\b|FFmpeg|SDL2/.test(s) && !/libav|credits|^unsupported\./.test(e.dataset.i18n!)) bad.push(`${l} ${e.dataset.i18n}: ${s}`);
      }
    }
    setLang("en");
    setOs("macos");
    expect(bad).toEqual([]);
  });
});

describe("Linux", () => {
  it("says nothing about the Mac in the words it shows", () => {
    setOs("linux");
    const bad: string[] = [];
    const shown = Array.from(doc.querySelectorAll<HTMLElement>("[data-i18n]")).filter((e) => !e.closest("[data-os]") || /linux/.test(e.closest("[data-os]")!.getAttribute("data-os")!));
    for (const l of ["en", "pt-BR"] as const) {
      setLang(l);
      for (const e of shown) {
        const s = t(e.dataset.i18n as Key);
        if (/\bMac\b|macOS|mac\/|Cmd\b|MetalFX|\bMetal\b|Finder|\bDock\b/.test(s) && !/credits|^unsupported\./.test(e.dataset.i18n!)) bad.push(`${l} ${e.dataset.i18n}: ${s}`);
      }
    }
    setLang("en");
    setOs("macos");
    expect(bad.join("\n")).toBe("");
  });
});
