// @vitest-environment happy-dom
import { beforeEach, describe, expect, it } from "vitest";
import { parseFixture, replay, ErrorInfo } from "./model";
import { cleanKey, cleanupSummary, discLine, errorPanel, errorWords, folderIssues, minutesRange, overall, stepsList } from "./view";
import { Api, SetupController, SetupInfo, StartRequest } from "./controller";
import { ERROR_CODES, DICTS, FOLDER_CODES, STEP_IDS } from "./strings";
import { setLang } from "../i18n";
import full from "./fixtures/full_install.jsonl?raw";
import resume from "./fixtures/resume.jsonl?raw";
import crash from "./fixtures/crash.jsonl?raw";
import network from "./fixtures/network_error.jsonl?raw";
import updateInstall from "./fixtures/update_install.jsonl?raw";
import planOnly from "./fixtures/build_plan_only.jsonl?raw";
import buildAfter from "./fixtures/build_after_update.jsonl?raw";
import checkSpace from "./fixtures/check_disk_space.jsonl?raw";
import cancel from "./fixtures/cancel_build.jsonl?raw";

beforeEach(() => setLang("en"));

describe("strings", () => {
  it("every step id, error code and folder check has words in English and Portuguese", () => {
    for (const lang of ["en", "pt-BR"]) {
      const d = DICTS[lang];
      for (const id of STEP_IDS) expect(d[`step.${id}`], `${lang} step.${id}`).toBeTruthy();
      for (const c of ERROR_CODES) {
        expect(d[`err.${c}`], `${lang} err.${c}`).toBeTruthy();
        expect(d[`err.${c}.do`], `${lang} err.${c}.do`).toBeTruthy();
      }
      for (const c of FOLDER_CODES) expect(d[`folder.${c}`], `${lang} folder.${c}`).toBeTruthy();
    }
    expect(Object.keys(DICTS["pt-BR"]).sort()).toEqual(Object.keys(DICTS.en).sort());
  });
});

describe("step rows and the bar", () => {
  it("a run in the middle of the build", () => {
    const inputs = parseFixture(full);
    const at = inputs.findIndex((x) => x.kind === "event" && x.ev.ev === "progress" && x.ev.id === "build" && x.ev.done === 160);
    const s = replay(inputs.slice(0, at + 1), "install");
    const ul = stepsList(s, 1797380600000);
    const rows = [...ul.querySelectorAll<HTMLLIElement>("li")];
    expect(rows.map((r) => r.dataset.step)).toEqual(["python", "git", "venv", "game", "decrypt", "toolkit", "lift", "patch", "compiler", "build", "launcher", "cleanup"]);
    const build = rows.find((r) => r.dataset.step === "build")!;
    expect(build.className).toContain("state-running");
    expect(build.textContent).toContain("Build the game");
    expect(build.textContent).toContain("This build compiles 322 files, about 45 minutes on 8 cores.");
    expect(build.querySelector<HTMLElement>(".setup-sub > div")!.style.width).toBe(`${((160 / 330) * 100).toFixed(1)}%`);
    expect(rows.filter((r) => r.className.includes("state-done")).length).toBe(9);
    const o = overall(s, 1797380600000);
    expect(o.pct).toBeGreaterThan(30);
    expect(o.pct).toBeLessThan(100);
  });
  it("a download row says how far and from where", () => {
    const inputs = parseFixture(network);
    const s = replay(inputs.slice(0, 4), "install");
    const row = stepsList(s, 0).querySelector<HTMLLIElement>('[data-step="compiler"]')!;
    expect(row.textContent).toContain("LLVM 23.1.4: 100 MB / 280 MB");
    expect(row.textContent).toContain("github.com");
  });
});

describe("error headlines", () => {
  const err = (code: string, extra: Record<string, unknown> = {}): ErrorInfo => ({ code, step: null, text: "backend text", hint: null, extra });
  it("one per code, with its numbers", () => {
    expect(errorWords(err("network", { host: "download.visualstudio.microsoft.com" })).title).toBe("No connection to download.visualstudio.microsoft.com");
    expect(errorWords(err("network", { host: "github.com" })).todo).toContain("VPN");
    const ds = errorWords(err("disk_space", { need: 15032385536, free: 9663676416, drive: "D:" }));
    expect(ds.todo).toContain("9.0 GB free on D:, 14 GB needed");
    expect(errorWords(err("locked", { pid: 5521, op: "build" })).todo).toContain("5521");
    expect(errorWords(err("not_demons_souls", { title_id: "BLUS30001" })).todo).toContain("BLUS30001");
    expect(errorWords(err("build_failed", { detail: "x.c(3): error C2065" })).todo).toBe("x.c(3): error C2065");
    for (const c of ERROR_CODES) expect(errorWords(err(c)).title).not.toBe("backend text");
  });
  it("an unknown code shows the backend's own text", () => {
    expect(errorWords({ code: "brand_new", step: null, text: "Something new", hint: "Do this", extra: {} })).toEqual({ title: "Something new", todo: "Do this" });
  });
  it("a crash names its exit code and the antivirus", () => {
    const s = replay(parseFixture(crash), "install");
    const p = errorPanel(s.error!, "Recompile the game code");
    expect(p.dataset.code).toBe("crashed");
    expect(p.textContent).toContain("0xC0000409");
    expect(p.textContent).toContain("antivirus");
  });
  it("in Portuguese", () => {
    setLang("pt-BR");
    expect(errorWords(err("network", { host: "github.com" })).title).toBe("Sem conexão com github.com");
  });
});

describe("the cleanup summary", () => {
  it("freed, kept, and the table", () => {
    const s = replay(parseFixture(full), "install");
    const box = cleanupSummary(s.cleanup!);
    expect(box.querySelector(".setup-freed")!.textContent).toBe("Freed 1.3 GB: download cache, RPCS3 fallback, PS3 keys file");
    expect(box.querySelector(".setup-kept")!.textContent).toBe("Kept: compiler 2.0 GB, lifted code 1.7 GB, game files 7.4 GB");
    const rows = box.querySelectorAll("table tr");
    expect(rows.length).toBe(1 + 6);
    expect(box.querySelector("tr.act-kept td:nth-child(3)")!.textContent).toBe("kept");
  });
});

describe("folder and disc", () => {
  it("folder problems first, then warnings", () => {
    const box = folderIssues({ path: "C:\\a[1]", problems: [{ code: "path_chars", detail: "[]" }], warnings: [{ code: "path_onedrive", detail: null }], free: 1, need: 2, exists: true, isKit: false });
    const ps = [...box.querySelectorAll("p")];
    expect(ps.map((p) => p.dataset.code)).toEqual(["path_chars", "path_onedrive"]);
    expect(ps[0].className).toContain("bad");
    expect(ps[0].textContent).toContain("[]");
  });
  it("the disc line", () => {
    const s = replay(parseFixture(checkSpace), "check");
    expect(discLine(s.status!.image as never)).toEqual({ ok: true, text: "Demon's Souls, Europe (BLES-00932)" });
    expect(discLine({ ...(s.status!.image as object), supported: false, title_id: "BLUS30001" } as never).text).toBe("This is not a Demon's Souls disc we support: BLUS30001");
  });
  it("keys and estimates", () => {
    expect(cleanKey("0011 2233-4455 6677 8899 aabb ccdd eeff")).toBe("00112233445566778899AABBCCDDEEFF");
    expect(cleanKey("xyz")).toBeNull();
    expect(minutesRange(8)).toEqual([30, 70]);
    expect(minutesRange(4)[0]).toBe(60);
  });
});

// ---- the controller with a fake window API ----------------------------------------------------

type Handler = (p: unknown) => void;

class FakeApi implements Api {
  handlers = new Map<string, Handler[]>();
  calls: { cmd: string; args?: Record<string, unknown> }[] = [];
  starts: StartRequest[] = [];
  copied = "";
  title = "";
  confirmAnswer = true;
  fixtures: Record<string, string> = {};
  queries: Record<string, Record<string, unknown>[]> = {};
  info: SetupInfo = {
    supported: true, kit: "D:\\Games\\DemonsSouls", defaultFolder: "D:\\Games\\DemonsSouls", needGb: 14, needGbAfterGame: 7,
    bootMissing: [], deps: [{ id: "llvm", name: "LLVM 23.1.4", sizeMb: 280, host: "github.com", present: false }, { id: "xwin", name: "xwin 0.10.0", sizeMb: 3, host: "github.com", present: false }],
    state: null, hasBuild: false, extracted: false, cores: 8, running: null, launcherVersion: "dev",
  };
  t = 0;
  now() {
    return (this.t += 1000);
  }
  async listen<T>(event: string, cb: (payload: T) => void) {
    const l = this.handlers.get(event) ?? [];
    l.push(cb as Handler);
    this.handlers.set(event, l);
    return () => undefined;
  }
  emit(event: string, p: unknown) {
    for (const h of this.handlers.get(event) ?? []) h(p);
  }
  play(text: string) {
    for (const x of parseFixture(text)) {
      if (x.kind === "event") this.emit("setup-event", x.ev);
      if (x.kind === "line") this.emit("setup-line", x.text);
      if (x.kind === "exit") this.emit("setup-exit", { code: x.code, sawDone: x.sawDone });
    }
  }
  async invoke<T>(cmd: string, args?: Record<string, unknown>): Promise<T> {
    this.calls.push({ cmd, args });
    if (cmd === "setup_info") return this.info as T;
    if (cmd === "setup_folder_check") return { path: args!.path, problems: [], warnings: [], free: 400e9, need: 15e9, exists: true, isKit: true } as T;
    if (cmd === "setup_query") {
      const op = args!.op as string;
      return { events: this.queries[op] ?? [], lines: [], code: 0, sawDone: true } as T;
    }
    if (cmd === "setup_start") {
      const req = args!.req as StartRequest;
      this.starts.push(req);
      const key = req.op + (req.args.includes("--plan-only") ? ":plan" : req.args.includes("--install") ? ":install" : "");
      const fx = this.fixtures[key];
      setTimeout(() => this.play(fx ?? '@@DS {"v":1,"ev":"done","ok":true,"exit":0}\n@@EXIT {"code":0,"sawDone":true}'), 0);
      return undefined as T;
    }
    if (cmd === "setup_report") return "REPORT" as T;
    if (cmd === "setup_last_events") return [] as T;
    return undefined as T;
  }
  async pickFile() {
    return "E:\\Dumps\\Demon's Souls (Europe).zip";
  }
  async pickFolder() {
    return "D:\\Games\\DemonsSouls";
  }
  async saveFile() {
    return "C:\\r.zip";
  }
  async confirm() {
    return this.confirmAnswer;
  }
  async copy(t: string) {
    this.copied = t;
  }
  setTitle(t: string) {
    this.title = t;
  }
}

const checkEvents = (s: Record<string, unknown>) => parseFixture(checkSpace).flatMap((x) => (x.kind === "event" && x.ev.ev === "status" ? [{ ...x.ev, ...s }] : []));

async function make(api = new FakeApi()) {
  document.body.innerHTML = '<section id="s"></section>';
  const c = new SetupController(api, document.getElementById("s")!);
  await c.init();
  return { api, c, root: document.getElementById("s")! };
}

describe("the install flow", () => {
  it("welcome -> disc -> ready -> progress -> finished, the key only in the environment", async () => {
    const { api, c, root } = await make();
    api.queries.check = checkEvents({ space: { need: 15e9, free: 400e9, drive: "D:" } });
    api.fixtures.install = full;
    expect(await c.open()).toBe("welcome");
    await c.checkFolder("D:\\Games\\DemonsSouls");
    expect(root.querySelector<HTMLButtonElement>(".setup-next")!.disabled).toBe(false);
    root.querySelector<HTMLButtonElement>(".setup-next")!.click();
    expect(c.screen).toBe("disc");
    await c.checkDisc("E:\\Dumps\\Demon's Souls (Europe).zip");
    expect(root.querySelector(".setup-disc-ok")!.textContent).toBe("Demon's Souls, Europe (BLES-00932)");
    // encrypted, no key beside it: Next waits for a key
    expect(root.querySelector<HTMLButtonElement>(".setup-next")!.disabled).toBe(true);
    const key = root.querySelector<HTMLInputElement>(".setup-key-input")!;
    key.value = "00112233445566778899aabbccddeeff";
    key.dispatchEvent(new Event("input"));
    expect(root.querySelector<HTMLButtonElement>(".setup-next")!.disabled).toBe(false);
    root.querySelector<HTMLButtonElement>(".setup-next")!.click();
    expect(c.screen).toBe("ready");
    expect(root.textContent).toContain("LLVM 23.1.4 (280 MB, github.com)");
    // the licence box gates Install
    const install = root.querySelector<HTMLButtonElement>(".setup-install")!;
    expect(install.disabled).toBe(true);
    const tick = root.querySelector<HTMLInputElement>(".setup-licence input")!;
    tick.checked = true;
    tick.dispatchEvent(new Event("change"));
    expect(install.disabled).toBe(false);
    const done = c.install();
    await new Promise((r) => setTimeout(r, 10));
    await done;
    expect(c.screen).toBe("finished");
    const req = api.starts[0];
    expect(req.op).toBe("install");
    expect(req.discKey).toBe("00112233445566778899AABBCCDDEEFF");
    expect(req.args.join(" ")).not.toMatch(/00112233/);
    expect(req.args).toEqual(["--image", "E:\\Dumps\\Demon's Souls (Europe).zip", "--jobs", "8", "--low-priority", "--accept-microsoft-license"]);
    expect(root.querySelector(".setup-ready")!.textContent).toBe("Ready to play");
    expect(root.querySelector(".setup-freed")).not.toBeNull();
    expect(api.title).toBe("Demon's Souls recomp");
  });

  it("another folder is passed as --target; no licence flag without the tick", async () => {
    const { c } = await make();
    await c.open();
    c.folder = "E:\\Games\\DS";
    c.image = "E:\\x.iso";
    c.check = checkEvents({})[0];
    expect(c.installArgs()).toEqual(["--image", "E:\\x.iso", "--target", "E:\\Games\\DS", "--jobs", "8", "--low-priority"]);
  });

  it("a failure shows the error screen; Try again resumes the same run; Copy report copies Rust's block", async () => {
    const { api, c, root } = await make();
    api.fixtures.install = network;
    await c.open();
    const p = c.runAndShow({ op: "install", args: ["--image", "x"] });
    await new Promise((r) => setTimeout(r, 5));
    await p;
    expect(c.screen).toBe("error");
    expect(root.querySelector(".setup-error-title")!.textContent).toBe("No connection to github.com");
    await c.copyReport();
    expect(api.copied).toBe("REPORT");
    const input = api.calls.find((x) => x.cmd === "setup_report")!.args!.input as Record<string, unknown>;
    expect(input).toMatchObject({ op: "install", code: "network", step: "compiler" });
    expect((input.lines as string[]).length).toBeLessThanOrEqual(60);
    api.fixtures.install = full;
    c.last = { op: "build", args: [] };
    const again = c.tryAgain();
    await new Promise((r) => setTimeout(r, 5));
    await again;
    expect(api.starts[api.starts.length - 1]).toEqual({ op: "build", args: [] });
  });

  it("cancel asks, then writes the request through setup_cancel", async () => {
    const { api, c } = await make();
    api.fixtures.build = cancel;
    await c.open();
    api.confirmAnswer = false;
    await c.cancel();
    expect(api.calls.some((x) => x.cmd === "setup_cancel")).toBe(false);
    api.confirmAnswer = true;
    await c.cancel();
    expect(api.calls.some((x) => x.cmd === "setup_cancel")).toBe(true);
    const p = c.runAndShow({ op: "build", args: [] });
    await new Promise((r) => setTimeout(r, 5));
    await p;
    expect(c.screen).toBe("error");
    expect(c.root.querySelector(".setup-again")!.textContent).toBe("Continue");
  });

  it("closing the window mid-run asks, and Stop and close quits", async () => {
    const { api } = await make();
    api.emit("setup-close-requested", null);
    await new Promise((r) => setTimeout(r, 0));
    expect(api.calls.some((x) => x.cmd === "setup_quit")).toBe(true);
  });
});

describe("resume and lock", () => {
  it("an unfinished install offers Continue with its inputs and steps", async () => {
    const api = new FakeApi();
    api.info.state = { op: "install", ok: false, step: "patch", code: "patch_failed", inputs: { image: "E:\\x.zip", update: "no", jobs: 6 } };
    api.invoke = (async function (this: FakeApi, cmd: string, args?: Record<string, unknown>) {
      if (cmd === "setup_last_events") return parseFixture(resume).flatMap((x) => (x.kind === "event" ? [x.ev] : []));
      return FakeApi.prototype.invoke.call(this, cmd, args);
    }) as Api["invoke"];
    const { c, root } = await make(api);
    expect(await c.open()).toBe("resume");
    expect(root.querySelector(".setup-resume")!.textContent).toBe("Setup did not finish (stopped at: Apply the port's edits). Continue?");
    expect(c.image).toBe("E:\\x.zip");
    expect(c.jobs).toBe(6);
    expect(root.querySelectorAll(".setup-step.state-done").length).toBeGreaterThan(3);
  });
  it("a live lock shows who holds it", async () => {
    const api = new FakeApi();
    api.queries.status = [{ v: 1, ev: "status", lock: { op: "build", pid: 5521 } }];
    const { c, root } = await make(api);
    expect(await c.open()).toBe("locked");
    expect(root.querySelector(".setup-locked")!.textContent).toBe("Another setup or build is running (pid 5521).");
  });
});

describe("the update: three processes", () => {
  it("update --install, then build --plan-only and the card, then build", async () => {
    const { api, c, root } = await make();
    api.info.hasBuild = true;
    api.fixtures["update:install"] = updateInstall;
    api.fixtures["build:plan"] = planOnly;
    api.fixtures.build = buildAfter;
    await c.open();
    await c.query("status", []); // a query before: the heading must still be the update's
    const u = c.update();
    expect(root.querySelector("h2")!.textContent).toBe("Updating Demon's Souls");
    for (let i = 0; i < 5; i++) await new Promise((r) => setTimeout(r, 5));
    await u;
    expect(c.screen).toBe("plancard");
    expect(root.querySelector(".setup-plan")!.textContent).toBe("This update recompiles 3 files, about 2 minutes.");
    const b = c.build();
    expect(root.querySelector("h2")!.textContent).toBe("Building the game");
    await new Promise((r) => setTimeout(r, 5));
    await b;
    expect(api.starts.map((s) => [s.op, ...s.args])).toEqual([["update", "--install"], ["build", "--plan-only"], ["build", "--jobs", "8"]]);
    expect(c.screen).toBe("finished");
  });
  it("Update now from Home's bar (the Setup view never opened): the finished screen says the update is in", async () => {
    const { api, c, root } = await make();
    api.fixtures["update:install"] = updateInstall;
    api.fixtures["build:plan"] = planOnly;
    api.fixtures.build = buildAfter;
    const u = c.update();
    for (let i = 0; i < 5; i++) await new Promise((r) => setTimeout(r, 5));
    await u;
    expect(c.screen).toBe("plancard");
    const b = c.build();
    await new Promise((r) => setTimeout(r, 5));
    await b;
    expect(c.screen).toBe("finished");
    expect(root.querySelector(".setup-ready")!.textContent).toBe("The update is installed.");
  });
  it("Play with a stale build: the plan card, Play the old build", async () => {
    const { api, c, root } = await make();
    api.fixtures["build:plan"] = planOnly;
    let played = 0;
    c.onPlay = () => played++;
    await c.open();
    const p = c.planThenCard("play");
    await new Promise((r) => setTimeout(r, 5));
    await p;
    expect(c.screen).toBe("stale");
    root.querySelector<HTMLButtonElement>(".setup-play-old")!.click();
    expect(played).toBe(1);
  });
});

describe("the offer to delete the disc image (finished screen)", () => {
  const offer = { ev: "image", eligible: true, token: "t1", path: "D:\\discs\\Demons Souls.iso", name: "Demons Souls.iso", size: 8 * 2 ** 30, kind: "iso", sidecar: { path: "D:\\discs\\Demons Souls.dkey" } };
  function make(answers: boolean[], trashed: Record<string, unknown>[]) {
    const calls: string[][] = [];
    const root = document.createElement("div");
    const api = {
      invoke: async (_cmd: string, a?: Record<string, unknown>) => {
        const args = (a?.args ?? []) as string[];
        calls.push(args);
        return { events: [args.includes("--trash") ? trashed.shift()! : offer], lines: [], code: 0, sawDone: true };
      },
      confirm: async () => answers.shift() ?? false,
    } as unknown as Api;
    const c = new SetupController(api, root);
    c.run = { ...c.run, op: "install" };
    c.go("finished");
    return { c, root, calls };
  }

  it("keep is one click and deletes nothing", async () => {
    const { c, root, calls } = make([], []);
    await c.loadImageOffer();
    expect(root.querySelector(".setup-image-offer")!.textContent).toContain("Demons Souls.iso (8.0 GB, in D:\\discs)");
    expect(root.querySelector<HTMLInputElement>(".setup-image-key")!.checked).toBe(false);
    root.querySelector<HTMLButtonElement>(".setup-image-keep")!.click();
    expect(root.querySelector(".setup-image-offer")).toBeNull();
    expect(calls).toEqual([[]]);
  });

  it("delete asks first, then moves the recorded file by its token", async () => {
    const no = make([false], []);
    await no.c.loadImageOffer();
    await no.c.deleteImage();
    expect(no.calls).toEqual([[]]);
    const yes = make([true], [{ ev: "trashed", ok: true, how: "recycle" }]);
    await yes.c.loadImageOffer();
    await yes.c.deleteImage();
    expect(yes.calls[1]).toEqual(["--trash", "--token", "t1"]);
    expect(yes.root.textContent).toContain("Recycle Bin. That frees no space");
  });

  it("a permanent delete is a second question", async () => {
    const need = { ev: "trashed", ok: false, code: "need_permanent" };
    const no = make([true, false], [need]);
    await no.c.loadImageOffer();
    await no.c.deleteImage();
    expect(no.calls.length).toBe(2);
    expect(no.root.textContent).toContain("Nothing was deleted");
    const yes = make([true, true], [need, { ev: "trashed", ok: true, how: "permanent" }]);
    await yes.c.loadImageOffer();
    await yes.c.deleteImage();
    expect(yes.calls[2]).toEqual(["--trash", "--token", "t1", "--allow-permanent"]);
  });
});

describe("Advanced's Rebuild (a kit with run.py): plan card, build, finished", () => {
  it("build --plan-only, the rebuild card, Build now, then 'The game is rebuilt.' with its time", async () => {
    const { api, c, root } = await make();
    api.info.hasBuild = true;
    api.fixtures["build:plan"] = planOnly;
    api.fixtures.build = buildAfter;
    let t = 1_000_000;
    api.now = () => t;
    await c.open();
    const r = c.rebuild();
    for (let i = 0; i < 5; i++) await new Promise((res) => setTimeout(res, 5));
    await r;
    expect(c.screen).toBe("plancard");
    expect(root.querySelector("h1")!.textContent).toBe("Rebuild the game?");
    expect(root.querySelector(".setup-plan")!.textContent).toBe("This rebuild recompiles 3 files, about 2 minutes.");
    expect(root.querySelector(".setup-later")!.textContent).toBe("Cancel");
    const b = c.build();
    t += 95_000;
    await new Promise((res) => setTimeout(res, 5));
    await b;
    expect(api.starts.map((s) => [s.op, ...s.args])).toEqual([["build", "--plan-only"], ["build", "--jobs", "8"]]);
    expect(c.screen).toBe("finished");
    expect(root.querySelector(".setup-ready")!.textContent).toBe("The game is rebuilt.");
    expect(root.querySelector(".setup-rebuilt")!.textContent).toBe("Finished in 1:35.");
    expect(root.querySelector("h1")!.textContent).toBe("Rebuild the game");
    expect(root.querySelector(".setup-nothing")).toBeNull();
    expect(root.querySelector(".setup-play")).not.toBeNull();
  });
  it("nothing to compile: the card says so, and the finished screen says nothing needed recompiling", async () => {
    const { api, c, root } = await make();
    api.info.hasBuild = true;
    api.fixtures["build:plan"] = planOnly.replace('"compiles":3', '"compiles":0');
    await c.open();
    const r = c.rebuild();
    for (let i = 0; i < 5; i++) await new Promise((res) => setTimeout(res, 5));
    await r;
    expect(root.querySelector(".setup-plan")!.textContent).toContain("Nothing needs recompiling");
    const b = c.build();
    await new Promise((res) => setTimeout(res, 5));
    await b;
    expect(root.querySelector(".setup-ready")!.textContent).toBe("The game is rebuilt.");
    expect(root.querySelector(".setup-nothing")!.textContent).toBe("Nothing needed recompiling.");
  });
  it("a failed rebuild ends on the error screen with Try again", async () => {
    const { api, c } = await make();
    api.fixtures["build:plan"] = planOnly;
    api.fixtures.build = cancel.replace(/"code":"cancelled"/g, '"code":"build_failed"');
    await c.open();
    const r = c.rebuild();
    for (let i = 0; i < 5; i++) await new Promise((res) => setTimeout(res, 5));
    await r;
    const b = c.build();
    await new Promise((res) => setTimeout(res, 5));
    await b;
    expect(c.screen).toBe("error");
  });
  it("a failed plan step: Try again plans again and shows the card, never 'Ready to play'", async () => {
    const { api, c, root } = await make();
    api.info.hasBuild = true;
    api.fixtures["build:plan"] = cancel.replace(/"code":"cancelled"/g, '"code":"build_failed"');
    await c.open();
    const r = c.rebuild();
    for (let i = 0; i < 5; i++) await new Promise((res) => setTimeout(res, 5));
    await r;
    expect(c.screen).toBe("error");
    api.fixtures["build:plan"] = planOnly;
    const again = c.tryAgain();
    for (let i = 0; i < 5; i++) await new Promise((res) => setTimeout(res, 5));
    await again;
    expect(api.starts.map((s) => [s.op, ...s.args])).toEqual([["build", "--plan-only"], ["build", "--plan-only"]]);
    expect(c.screen).toBe("plancard");
    expect(root.querySelector("h1")!.textContent).toBe("Rebuild the game?");
  });
  it("Install / rebuild's Parallel jobs carries into the build; busy() while a run goes on", async () => {
    const { api, c } = await make();
    api.info.hasBuild = true;
    api.fixtures["build:plan"] = planOnly;
    await c.open();
    expect(c.busy()).toBe(false);
    const r = c.rebuild(4);
    expect(c.busy()).toBe(true);
    for (let i = 0; i < 5; i++) await new Promise((res) => setTimeout(res, 5));
    await r;
    expect(c.busy()).toBe(false);
    const b = c.build();
    await new Promise((res) => setTimeout(res, 5));
    await b;
    expect(api.starts.map((s) => [s.op, ...s.args])).toEqual([["build", "--plan-only"], ["build", "--jobs", "4"]]);
  });
  it("after a rebuild, an update's card and finished screen are the update's again", async () => {
    const { api, c, root } = await make();
    api.fixtures["build:plan"] = planOnly;
    api.fixtures["update:install"] = updateInstall;
    await c.open();
    const r = c.rebuild();
    for (let i = 0; i < 5; i++) await new Promise((res) => setTimeout(res, 5));
    await r;
    const u = c.update();
    for (let i = 0; i < 5; i++) await new Promise((res) => setTimeout(res, 5));
    await u;
    expect(root.querySelector(".setup-plan")!.textContent).toBe("This update recompiles 3 files, about 2 minutes.");
    expect(root.querySelector(".setup-later")!.textContent).toBe("Later");
  });
});
