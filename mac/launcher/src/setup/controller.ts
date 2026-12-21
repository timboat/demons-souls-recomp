// The Setup view (gui_design.md 3.1-3.8, Phase 1): Welcome/folder -> disc -> Ready -> Progress ->
// Finished or Error, Resume, the lock, the update (update --install, then build --plan-only and the
// plan card, then build: always separate processes) and Play's stale check. Everything the window
// needs from Tauri comes through `Api`, so view.test.ts drives these screens in happy-dom.
import { Input, RunState, afterRun, failedStep, fromEvents, initial, reduce } from "./model";
import { size, st, stepTitle } from "./strings";
import { DiscImage, FolderCheck, button, cleanKey, cleanupSummary, el, errorPanel, folderIssues, minutesRange, overall, stepsList, discLine } from "./view";

export interface Api {
  invoke<T>(cmd: string, args?: Record<string, unknown>): Promise<T>;
  listen<T>(event: string, cb: (payload: T) => void): Promise<() => void>;
  pickFile(): Promise<string | null>;
  pickFolder(): Promise<string | null>;
  saveFile(defaultName: string): Promise<string | null>;
  confirm(text: string, ok: string, cancel: string): Promise<boolean>;
  copy(text: string): Promise<void>;
  setTitle(title: string): void;
  now(): number;
}

export interface DepInfo {
  id: string;
  name: string;
  sizeMb: number | null;
  host: string;
  present: boolean;
}

export interface SetupInfo {
  supported: boolean;
  kit: string | null;
  defaultFolder: string | null;
  needGb: number;
  needGbAfterGame: number;
  bootMissing: string[];
  deps: DepInfo[];
  state: Record<string, unknown> | null;
  hasBuild: boolean;
  extracted: boolean;
  cores: number;
  running: string | null;
  launcherVersion: string;
  /** The kit has setup\run.py (Rebuild runs here; an older kit uses BUILD.bat in Updates > Install / rebuild). */
  runPy?: boolean;
}

export interface StartRequest {
  op: string;
  args: string[];
  discKey?: string | null;
  lowPriority?: boolean;
}

interface QueryResult {
  events: Record<string, unknown>[];
  lines: string[];
  code: number;
  sawDone: boolean;
}

/** run.py image's `image` event when the disc image may be deleted (setup/disc_cleanup.py). */
export interface ImageOffer {
  token: string;
  path: string;
  name: string;
  size: number;
  kind: string;
  sidecar: { path: string } | null;
}

export type Screen = "welcome" | "disc" | "ready" | "progress" | "error" | "finished" | "resume" | "locked" | "plancard" | "stale" | "nokit";

const TITLE = "Demon's Souls recomp";
const sameFolder = (a: string | null, b: string | null) => !!a && !!b && a.replace(/[\\/]+$/, "").toLowerCase() === b.replace(/[\\/]+$/, "").toLowerCase();

export class SetupController {
  info: SetupInfo | null = null;
  screen: Screen = "welcome";
  run: RunState = initial();
  last: StartRequest | null = null;
  // the inputs
  folder = "";
  folderCheck: FolderCheck | null = null;
  image = "";
  key = "";
  keyFile = "";
  rememberKey = false;
  update104 = true;
  licence = false;
  jobs = 0;
  lowPrio = true;
  disc: DiscImage | null = null;
  check: Record<string, unknown> | null = null;
  checkError: Record<string, unknown> | null = null;
  checking = false;
  msg = "";
  /** The finished screen's offer to delete the disc image (only after an install), and what came of it. */
  imageOffer: ImageOffer | null = null;
  imageNote = "";
  private moveKey = false;
  /** Set while the bootstrap runs in the background (Welcome -> disc). */
  boot: Promise<RunState> | null = null;
  private waiters: ((s: RunState) => void)[] = [];
  private renderTimer = 0;
  private progressBox: { steps: HTMLElement; bar: HTMLElement; pct: HTMLElement; eta: HTMLElement; log: HTMLPreElement; extra: HTMLElement } | null = null;
  /** What the finished screen's Play does, and what happens after the plan card. */
  onPlay: () => void = () => undefined;
  onLeave: () => void = () => undefined;
  private afterPlan: "update" | "play" | "rebuild" | null = null;
  /** Updates' Rebuild started the runs on screen: the plan card and the finished screen say "rebuild". */
  private rebuilding = false;
  /** When the build after the plan card started, and how many files the plan said it compiles. */
  private buildStart = 0;
  private planned: number | null = null;
  /** Update now started the runs on screen (Home's bar: open() may never have run, so `info` can be null). */
  private updating = false;

  constructor(readonly api: Api, readonly root: HTMLElement) {}

  async init() {
    await this.api.listen<Record<string, unknown>>("setup-event", (ev) => this.feed({ kind: "event", ev, now: this.api.now() }));
    await this.api.listen<string>("setup-line", (text) => this.feed({ kind: "line", text, now: this.api.now() }));
    await this.api.listen<{ code: number; sawDone: boolean }>("setup-exit", (x) => {
      this.feed({ kind: "exit", code: x.code, sawDone: x.sawDone, now: this.api.now() });
      this.api.setTitle(TITLE);
      const s = this.run;
      this.waiters.splice(0).forEach((f) => f(s));
    });
    await this.api.listen("setup-close-requested", async () => {
      if (await this.api.confirm(st("setup.closeAsk"), st("setup.closeStop"), st("setup.closeKeep"))) await this.api.invoke("setup_quit");
    });
  }

  feed(x: Input) {
    this.run = reduce(this.run, x);
    if (this.run.phase === "running" && this.run.op !== "bootstrap") {
      const { pct } = overall(this.run, this.api.now());
      this.api.setTitle(`${Math.floor(pct)}% · ${TITLE}`);
    }
    this.scheduleRender();
  }

  private scheduleRender() {
    if (this.renderTimer) return;
    this.renderTimer = window.setTimeout(() => {
      this.renderTimer = 0;
      if (this.screen === "progress") this.updateProgress();
      else if (this.screen === "disc" && this.run.op === "bootstrap") this.render();
    }, 100);
  }

  /** Start a run and wait for its end (setup-exit). */
  startRun(req: StartRequest): Promise<RunState> {
    this.last = req;
    this.run = initial(req.op, this.api.now());
    const p = new Promise<RunState>((res) => this.waiters.push(res));
    this.api.invoke("setup_start", { req }).catch((e) => {
      // the launcher refused before anything started (another run of its own, no kit)
      const err = String(e);
      this.feed({ kind: "event", ev: { v: 1, ev: "error", code: "internal", text: err }, now: this.api.now() });
      this.feed({ kind: "event", ev: { v: 1, ev: "done", ok: false, exit: 1 }, now: this.api.now() });
      this.feed({ kind: "exit", code: 1, sawDone: true, now: this.api.now() });
      this.waiters.splice(0).forEach((f) => f(this.run));
    });
    return p;
  }

  // ---- entry points ------------------------------------------------------------------------------

  /** Which screen to open on: a run going on, a lock, an unfinished setup, or Welcome. */
  async open(): Promise<Screen> {
    this.info = await this.api.invoke<SetupInfo>("setup_info");
    const i = this.info;
    if (!i.kit) return this.go("nokit");
    if (!this.folder) this.folder = i.defaultFolder ?? i.kit;
    if (!this.jobs) this.jobs = Math.max(1, Math.min(i.cores, 16));
    if (i.running) return this.go("progress");
    const status = await this.query("status", []).catch(() => null);
    const stEv = status?.events.find((e) => e.ev === "status") ?? null;
    const lock = stEv?.lock as { pid: number; op: string } | null | undefined;
    if (lock) {
      this.run = { ...initial("install"), error: { code: "locked", step: null, text: "", hint: null, extra: { pid: lock.pid, op: lock.op } } };
      return this.go("locked");
    }
    const s = i.state;
    if (s && s.op === "install" && s.ok !== true && !i.hasBuild) {
      const inp = (s.inputs ?? {}) as Record<string, unknown>;
      if (typeof inp.image === "string") this.image = inp.image;
      if (typeof inp.target === "string" && inp.target) this.folder = inp.target;
      if (typeof inp.key_file === "string") this.keyFile = inp.key_file;
      if (typeof inp.jobs === "number") this.jobs = inp.jobs;
      if (inp.update === "no") this.update104 = false;
      // the steps as the last run left them (setup_events.jsonl)
      const evs = await this.api.invoke<Record<string, unknown>[]>("setup_last_events").catch(() => []);
      if (evs.length) this.run = fromEvents(evs);
      return this.go("resume");
    }
    return this.go("welcome");
  }

  go(screen: Screen): Screen {
    this.screen = screen;
    this.render();
    return screen;
  }

  async query(op: string, args: string[], discKey?: string | null): Promise<QueryResult> {
    return this.api.invoke<QueryResult>("setup_query", { op, args, discKey: discKey ?? null });
  }

  /** The Python + Git bootstrap, in the background (starts when the folder is chosen). */
  ensureBoot(): Promise<RunState> | null {
    if (!this.info?.bootMissing.length) return null;
    if (!this.boot) {
      this.boot = this.startRun({ op: "bootstrap", args: [] }).then((s) => {
        if (s.phase === "done" && this.info) this.info.bootMissing = [];
        else this.boot = null;
        return s;
      });
    }
    return this.boot;
  }

  async checkFolder(path: string) {
    this.folder = path.trim();
    this.folderCheck = await this.api.invoke<FolderCheck>("setup_folder_check", { path: this.folder });
    this.folder = this.folderCheck.path || this.folder;
    if (this.screen === "welcome") this.render();
  }

  async checkDisc(path: string) {
    this.image = path;
    this.disc = null;
    this.check = null;
    this.checkError = null;
    this.checking = true;
    this.render();
    try {
      const b = this.ensureBoot();
      if (b) {
        const s = await b;
        if (s.phase !== "done") {
          this.checkError = (s.error as unknown as Record<string, unknown>) ?? { code: "internal" };
          return;
        }
      }
      const args = ["--image", path];
      if (this.folder && !sameFolder(this.folder, this.info?.kit ?? null)) args.push("--target", this.folder);
      const r = await this.query("check", args);
      const ev = r.events.find((e) => e.ev === "status") ?? null;
      this.check = ev;
      this.disc = (ev?.image as DiscImage | null) ?? null;
      const err = r.events.find((e) => e.ev === "error") ?? null;
      this.checkError = err;
      if (this.disc && !this.disc.update_104) this.update104 = false;
      if (this.disc?.update_104 && err === null) this.update104 = true;
    } catch (e) {
      this.checkError = { code: String(e) === "python_missing" ? "python_missing" : "internal", text: String(e) };
    } finally {
      this.checking = false;
      this.render();
    }
  }

  needsKey(): boolean {
    return !!this.disc && this.disc.encrypted && this.disc.key_found !== "beside";
  }

  keyOk(): boolean {
    if (!this.needsKey()) return true;
    return !!cleanKey(this.key) || !!this.keyFile;
  }

  discReady(): boolean {
    if (!this.disc || !this.disc.supported) return false;
    if (this.checkError && this.checkError.code !== "disc_key_missing") return false;
    return this.keyOk();
  }

  needsLicence(): boolean {
    const c = this.check?.compiler as { needs_licence?: boolean } | undefined;
    return c?.needs_licence !== false;
  }

  installArgs(): string[] {
    const a: string[] = [];
    const gameDone = (this.check?.state as Record<string, string> | undefined)?.game === "done" || this.info?.extracted;
    if (this.image && !(gameDone && !this.disc)) a.push("--image", this.image);
    if (this.folder && !sameFolder(this.folder, this.info?.kit ?? null)) a.push("--target", this.folder);
    if (this.keyFile && !cleanKey(this.key)) a.push("--key-file", this.keyFile);
    if (this.disc?.update_104) a.push("--update", this.update104 ? "yes" : "no");
    if (this.jobs > 0) a.push("--jobs", String(this.jobs));
    if (this.lowPrio) a.push("--low-priority");
    if (this.licence || !this.needsLicence()) a.push("--accept-microsoft-license");
    return a;
  }

  async install() {
    this.updating = false;
    this.rebuilding = false;
    // the background bootstrap first (one run at a time)
    if (this.boot) await this.boot;
    const key = cleanKey(this.key);
    if (key && this.rememberKey) await this.api.invoke("setup_remember_key", { key, folder: this.folder || null }).catch(() => undefined);
    this.imageOffer = null;
    this.imageNote = "";
    this.moveKey = false;
    const s = await this.runAndShow({ op: "install", args: this.installArgs(), discKey: key, lowPriority: this.lowPrio });
    if (afterRun(s) === "finished") await this.loadImageOffer();
  }

  /** Ask whether the disc image may be offered for deletion; any trouble just means no offer. */
  async loadImageOffer() {
    const r = await this.query("image", []).catch(() => null);
    const ev = r?.events.find((e) => e.ev === "image");
    if (ev?.eligible !== true) return;
    this.imageOffer = ev as unknown as ImageOffer;
    if (this.screen === "finished") this.render();
  }

  keepImage() {
    this.imageOffer = null;
    this.imageNote = st("image.kept");
    this.render();
  }

  /** Two questions at most: the Recycle Bin, and (only when the bin cannot take the file) for good. */
  async deleteImage() {
    const o = this.imageOffer;
    if (!o || !(await this.api.confirm(st("image.ask", { name: o.name }), st("image.delete"), st("image.keep")))) return;
    const args = ["--trash", "--token", o.token, ...(this.moveKey && o.sidecar ? ["--with-key"] : [])];
    const trash = async (more: string[]) => (await this.query("image", [...args, ...more]).catch(() => null))?.events.find((e) => e.ev === "trashed");
    let ev = await trash([]);
    if (ev?.code === "need_permanent") {
      if (!(await this.api.confirm(st("image.permanentAsk", { name: o.name }), st("image.permanent"), st("image.keep")))) return this.keepImage();
      ev = await trash(["--allow-permanent"]);
    }
    this.imageOffer = null;
    this.imageNote = ev?.ok === true ? st(ev.how === "recycle" ? "image.moved" : "image.deleted") : st("image.failed", { why: String(ev?.message ?? "") });
    this.render();
  }

  private renderImageOffer(o: ImageOffer): HTMLElement {
    const box = el("div", "card setup-image-offer");
    const at = Math.max(o.path.lastIndexOf("\\"), o.path.lastIndexOf("/"));
    box.append(el("h3", "card-title", st("image.title", { size: size(o.size) })));
    box.append(el("p", "small", st("image.body", { name: o.name, size: size(o.size), folder: o.path.slice(0, at) })));
    if (o.kind === "zip") box.append(el("p", "small", st("image.zip")));
    if (o.sidecar) {
      const lab = el("label", "row small");
      const cb = el("input", "setup-image-key");
      cb.type = "checkbox";
      cb.checked = this.moveKey;
      cb.addEventListener("change", () => (this.moveKey = cb.checked));
      lab.append(cb, el("span", "", st("image.key", { name: o.sidecar.path.split(/[\\/]/).pop() })));
      box.append(lab);
    }
    const acts = el("div", "row actions");
    acts.append(
      button(st("image.keep"), "primary setup-image-keep", () => this.keepImage()),
      button(st("image.delete"), "setup-image-delete", () => void this.deleteImage()),
    );
    box.append(acts);
    return box;
  }

  /** Run with the Progress screen, then Finished or Error. */
  async runAndShow(req: StartRequest): Promise<RunState> {
    this.progressBox = null;
    // startRun sets this.run to the new op first, so the Progress heading is this run's, not the last one's
    const started = this.startRun(req);
    this.go("progress");
    const s = await started;
    const next = afterRun(s);
    if (next === "finished") this.go("finished");
    else if (next === "error" || next === "cancelled") this.go("error");
    return s;
  }

  async tryAgain() {
    if (!this.last) return this.go("welcome");
    if (this.last.op === "install") return this.install();
    // a failed build --plan-only: plan again and go on to the card (or Play's stale card), never
    // straight to Finished, which would say "Ready to play" with nothing built
    if (this.last.op === "build" && this.last.args.includes("--plan-only") && this.afterPlan) return this.planThenCard(this.afterPlan);
    await this.runAndShow(this.last);
  }

  async cancel() {
    if (!(await this.api.confirm(st("setup.cancelAsk"), st("setup.stop"), st("setup.closeKeep")))) return;
    this.msg = st("setup.cancelling");
    this.updateProgress();
    await this.api.invoke("setup_cancel");
  }

  /** Update now: update --install, then (rebuild) build --plan-only and the card, then build. */
  async update() {
    this.updating = true;
    this.rebuilding = false;
    const s = await this.runAndShow({ op: "update", args: ["--install"] });
    if (afterRun(s) !== "plan-card") return;
    await this.planThenCard("update");
  }

  /** build --plan-only, then the plan card (a new process each time). */
  async planThenCard(why: "update" | "play" | "rebuild") {
    this.afterPlan = why;
    this.rebuilding = why === "rebuild";
    const p = await this.runAndShow({ op: "build", args: ["--plan-only"] });
    this.planned = p.buildplan?.compiles ?? null;
    if (p.phase === "done") this.go(why === "play" ? "stale" : "plancard");
  }

  /** A run of this view is going on (install, update, build, cleanup). */
  busy(): boolean {
    return this.run.phase === "running";
  }

  /** Updates > Install / rebuild's Rebuild: build --plan-only and the plan card (Build now / Cancel), then build.
   *  `jobs` is Install / rebuild's "Parallel jobs" (0 = this view's own choice). */
  async rebuild(jobs = 0) {
    if (jobs > 0) this.jobs = jobs;
    this.updating = false;
    await this.planThenCard("rebuild");
  }

  async build() {
    const after = this.afterPlan;
    this.afterPlan = null;
    this.buildStart = this.api.now();
    const s = await this.runAndShow({ op: "build", args: this.jobs > 0 ? ["--jobs", String(this.jobs)] : [], lowPriority: this.lowPrio });
    if (s.phase === "done" && after === "play") this.onPlay();
  }

  async copyReport() {
    const md = await this.api.invoke<string>("setup_report", { input: this.reportInput() });
    await this.api.copy(md);
    this.msg = st("setup.copied");
    this.render();
  }

  async saveReport() {
    const dest = await this.api.saveFile("ds-setup-report.zip");
    if (!dest) return;
    const p = await this.api.invoke<string>("setup_report_save", { input: this.reportInput(), dest });
    this.msg = st("setup.reportSaved", { path: p });
    this.render();
  }

  reportInput() {
    const e = this.run.error;
    const region = (this.disc?.region ?? (this.run.status?.region as string | undefined)) || "";
    return {
      op: this.run.op ?? "",
      kit: String(this.run.hello?.kit ?? ""),
      region,
      step: e?.step ?? "",
      code: e?.code ?? "",
      text: e?.text ?? "",
      image: this.image,
      lines: this.run.log.tail(60),
    };
  }

  // ---- rendering ---------------------------------------------------------------------------------

  /** The page's title: what is being done (an update and a clean-up are not an install). */
  private heading() {
    if (!["progress", "finished", "error"].includes(this.screen)) return "setup.title" as const;
    if (this.run.op === "cleanup") return "adv.cleanHeading" as const;
    return this.updating || this.run.op === "update" ? ("upd.heading" as const) : ("setup.title" as const);
  }

  render() {
    const r = this.root;
    r.replaceChildren();
    const head = el("div", "page-head");
    const h = el("div");
    h.append(el("h1", "", this.screen === "plancard" ? st("upd.planTitle") : this.screen === "stale" ? st("play.staleTitle") : this.rebuilding && ["progress", "finished", "error"].includes(this.screen) ? st("rb.title") : st(this.heading())));
    if (["welcome", "disc", "ready"].includes(this.screen)) h.append(el("p", "lead", st("setup.lead")));
    head.append(h);
    r.append(head);
    if (this.run.newer) r.append(el("p", "small warn-text", st("setup.newer")));
    const body = el("div", "card setup-card");
    body.dataset.screen = this.screen;
    r.append(body);
    switch (this.screen) {
      case "nokit":
        body.append(el("strong", "", st("err.no_kit")), el("p", "hint", st("err.no_kit.do")));
        break;
      case "welcome":
        this.renderWelcome(body);
        break;
      case "disc":
        this.renderDisc(body);
        break;
      case "ready":
        this.renderReady(body);
        break;
      case "progress":
        this.progressBox = null;
        this.renderProgress(body);
        break;
      case "error":
        this.renderError(body);
        break;
      case "finished":
        this.renderFinished(body);
        break;
      case "resume":
        this.renderResume(body);
        break;
      case "locked":
        this.renderLocked(body);
        break;
      case "plancard":
      case "stale":
        this.renderPlanCard(body);
        break;
    }
    if (this.msg && this.screen !== "progress") r.append(el("p", "small muted setup-msg", this.msg));
  }

  private renderWelcome(b: HTMLElement) {
    const i = this.info!;
    b.append(el("h2", "", st("setup.folder")), el("p", "hint", st("setup.folderHint", { need: `${i.needGb} GB` })));
    const row = el("div", "row");
    const input = el("input", "grow setup-folder");
    input.type = "text";
    input.spellcheck = false;
    input.value = this.folder;
    input.addEventListener("change", () => void this.checkFolder(input.value));
    row.append(input, button(st("setup.change"), "", async () => {
      const p = await this.api.pickFolder();
      if (p) await this.checkFolder(p);
    }));
    if (i.kit && !sameFolder(i.kit, this.folder)) row.append(button(st("setup.useKit"), "link", () => void this.checkFolder(i.kit!)));
    b.append(row);
    if (sameFolder(i.kit, this.folder)) b.append(el("p", "small muted", st("setup.folderKit")));
    else b.append(el("p", "small muted", st("setup.copyNote")));
    if (this.folderCheck && sameFolder(this.folderCheck.path, this.folder)) b.append(folderIssues(this.folderCheck));
    else void this.checkFolder(this.folder);
    const ok = !!this.folderCheck && sameFolder(this.folderCheck.path, this.folder) && !this.folderCheck.problems.length;
    const next = button(st("setup.next"), "primary big setup-next", () => {
      void this.ensureBoot();
      this.go("disc");
    });
    next.disabled = !ok;
    const nav = el("div", "row actions");
    nav.append(next);
    b.append(nav);
  }

  private renderDisc(b: HTMLElement) {
    b.append(el("h2", "", st("setup.disc")), el("p", "hint", st("setup.discHint")));
    const row = el("div", "row");
    row.append(el("code", "path grow setup-image", this.image || "—"));
    row.append(button(st("setup.pickFile"), "", async () => {
      const p = await this.api.pickFile();
      if (p) await this.checkDisc(p);
    }));
    row.append(button(st("setup.pickFolder"), "", async () => {
      const p = await this.api.pickFolder();
      if (p) await this.checkDisc(p);
    }));
    b.append(row);
    const card = el("div", "setup-disc");
    if (this.boot && this.run.op === "bootstrap" && this.run.phase === "running") card.append(el("p", "small muted", st("setup.preparing")));
    if (this.checking) card.append(el("p", "small muted setup-checking", st("setup.checking")));
    const line = discLine(this.disc);
    if (line.text) card.append(el("p", line.ok ? "setup-disc-ok" : "bad setup-disc-bad", line.text));
    if (this.checkError && this.checkError.code !== "disc_key_missing") {
      const code = String(this.checkError.code ?? "internal");
      const { v: _v, t: _t, ev: _e, code: _c, step, text, hint, ...extra } = this.checkError;
      card.append(errorPanel({ code, step: (step as string) ?? null, text: String(text ?? ""), hint: (hint as string) ?? null, extra }, null));
    }
    if (this.disc?.supported) {
      if (this.disc.encrypted && this.disc.key_found === "beside") card.append(el("p", "small ok", st("setup.keyFound")));
      if (this.needsKey()) {
        const kr = el("div", "setup-key");
        kr.append(el("label", "small", st("setup.keyNeeded")));
        const r2 = el("div", "row");
        const inp = el("input", "grow setup-key-input");
        inp.type = "text";
        inp.spellcheck = false;
        inp.autocomplete = "off";
        inp.value = this.key;
        inp.addEventListener("input", () => {
          this.key = inp.value;
          next.disabled = !this.discReady();
          bad.classList.toggle("hidden", !this.key || !!cleanKey(this.key));
        });
        r2.append(inp, button(".dkey…", "", async () => {
          const p = await this.api.pickFile();
          if (p) {
            this.keyFile = p;
            this.render();
          }
        }));
        if (this.disc.redump_page) r2.append(button(st("setup.redump"), "link", () => void this.api.invoke("open_url", { url: this.disc!.redump_page })));
        kr.append(r2);
        if (this.keyFile) kr.append(el("code", "path small", this.keyFile));
        const bad = el("p", "small bad hidden", st("setup.keyBad"));
        kr.append(bad);
        const rem = el("label", "row small");
        const cb = el("input");
        cb.type = "checkbox";
        cb.checked = this.rememberKey;
        cb.addEventListener("change", () => (this.rememberKey = cb.checked));
        rem.append(cb, el("span", "", st("setup.keyRemember")));
        kr.append(rem);
        card.append(kr);
      }
      if (this.disc.update_104) {
        const u = el("label", "row setup-update104");
        const cb = el("input");
        cb.type = "checkbox";
        cb.checked = this.update104;
        cb.addEventListener("change", () => (this.update104 = cb.checked));
        u.append(cb, el("span", "", st("setup.update104")));
        card.append(u);
      }
      const sp = this.check?.space as { need: number; free: number; drive: string } | undefined;
      if (sp) card.append(el("p", `small ${sp.free < sp.need ? "bad" : "muted"} setup-space`, st("setup.space", { free: size(sp.free), drive: sp.drive, need: size(sp.need) })));
    }
    b.append(card);
    const acts = el("div", "row actions");
    acts.append(button(st("setup.back"), "", () => this.go("welcome")));
    const next = button(st("setup.next"), "primary big setup-next", () => this.go("ready"));
    next.disabled = !this.discReady();
    acts.append(next);
    b.append(acts);
  }

  private renderReady(b: HTMLElement) {
    const i = this.info!;
    b.append(el("h2", "", st("setup.ready")), el("h3", "card-title", st("setup.downloads")));
    const ul = el("ul", "setup-downloads");
    const dep = (id: string) => i.deps.find((d) => d.id === id);
    const mb = (d: DepInfo) => (d.sizeMb ? `${d.sizeMb} MB` : "?");
    for (const id of ["python", "mingit"]) {
      const d = dep(id);
      if (d && !d.present && i.bootMissing.length) ul.append(el("li", "", st("setup.dl.python", { name: d.name, size: mb(d), host: d.host })));
    }
    const state = (this.check?.state ?? {}) as Record<string, string>;
    if (state.decrypt !== "done") ul.append(el("li", "", st("setup.dl.keys")));
    const comp = this.check?.compiler as { have?: string } | undefined;
    if (comp?.have !== "portable" && comp?.have !== "vs") {
      const l = dep("llvm");
      const x = dep("xwin");
      if (l) ul.append(el("li", "", st("setup.dl.llvm", { name: l.name, size: mb(l), host: l.host })));
      if (x) ul.append(el("li", "", st("setup.dl.xwin", { name: x.name, size: mb(x), host: x.host })));
    }
    if (this.disc?.update_104 && this.update104) ul.append(el("li", "", st("setup.dl.update")));
    b.append(ul);
    let tick: HTMLInputElement | null = null;
    if (this.needsLicence()) {
      const lab = el("label", "row setup-licence");
      tick = el("input");
      tick.type = "checkbox";
      tick.checked = this.licence;
      tick.addEventListener("change", () => {
        this.licence = tick!.checked;
        go.disabled = !this.licence;
      });
      lab.append(tick, el("span", "", st("setup.licence")), button(st("setup.licenceLink"), "link", () => void this.api.invoke("open_url", { url: "https://go.microsoft.com/fwlink/?LinkId=2086102" })));
      b.append(lab);
    }
    const [lo, hi] = minutesRange(i.cores);
    b.append(el("p", "small muted", st("setup.time", { min: lo, max: hi, cores: i.cores })), el("p", "small muted", st("setup.untouched")));
    const jobs = el("label", "row small");
    const sel = el("select");
    for (let n = 1; n <= Math.max(1, i.cores); n++) {
      const o = el("option", "", String(n));
      o.value = String(n);
      sel.append(o);
    }
    sel.value = String(this.jobs);
    sel.addEventListener("change", () => (this.jobs = Number(sel.value)));
    jobs.append(el("span", "", st("setup.jobs")), sel);
    const prio = el("label", "row small");
    const pc = el("input");
    pc.type = "checkbox";
    pc.checked = this.lowPrio;
    pc.addEventListener("change", () => (this.lowPrio = pc.checked));
    prio.append(pc, el("span", "", st("setup.lowPrio")));
    b.append(jobs, prio);
    const acts = el("div", "row actions");
    acts.append(button(st("setup.back"), "", () => this.go("disc")));
    const go = button(st("setup.install"), "primary big setup-install", () => void this.install());
    go.disabled = this.needsLicence() && !this.licence;
    acts.append(go);
    b.append(acts);
  }

  private renderProgress(b: HTMLElement) {
    const top = el("div", "row");
    top.append(el("h2", "grow", this.run.op === "update" ? st("upd.heading") : this.run.op === "build" ? st("setup.workingBuild") : this.run.op === "cleanup" ? st("setup.workingCleanup") : st("setup.working")));
    const pct = el("span", "setup-pct");
    const eta = el("span", "small muted setup-eta");
    top.append(eta, pct);
    const bar = el("div", "progress setup-bar");
    const fill = el("div");
    bar.append(fill);
    const steps = el("div");
    const extra = el("div");
    const det = el("details", "setup-log");
    det.append(el("summary", "", st("setup.log")));
    const tools = el("div", "row small");
    tools.append(
      button(st("setup.copy"), "link", () => void this.api.copy(this.run.log.lines.join("\n"))),
      button(st("setup.openLog"), "link", () => void this.api.invoke("reveal", { path: `${this.info?.kit ?? ""}\\logs\\setup_${this.run.op ?? "install"}.log` }).catch(() => undefined)),
      button(st("setup.openFolder"), "link", () => void this.api.invoke("reveal", { path: this.info?.kit ?? "" }).catch(() => undefined)),
    );
    const log = el("pre", "setup-log-text");
    det.append(tools, log);
    const acts = el("div", "row actions");
    acts.append(button(st("setup.cancel"), "danger setup-cancel", () => void this.cancel()));
    b.append(top, bar, steps, extra, det, acts);
    this.progressBox = { steps, bar: fill, pct, eta, log, extra };
    this.updateProgress();
  }

  updateProgress() {
    const p = this.progressBox;
    if (!p) return;
    const now = this.api.now();
    const { pct, eta } = overall(this.run, now);
    p.bar.style.width = `${pct}%`;
    p.pct.textContent = `${Math.floor(pct)}%`;
    p.eta.textContent = this.msg || eta;
    p.steps.replaceChildren(stepsList(this.run, now));
    p.extra.replaceChildren(...this.run.msgs.filter((m) => m.level === "warn").slice(-3).map((m) => el("p", "small warn-text", m.text)));
    const follow = p.log.scrollTop + p.log.clientHeight >= p.log.scrollHeight - 30;
    p.log.textContent = this.run.log.tail(400).join("\n");
    if (follow) p.log.scrollTop = p.log.scrollHeight;
  }

  private renderError(b: HTMLElement) {
    const e = this.run.error ?? { code: this.run.phase === "cancelled" ? "cancelled" : "internal", step: null, text: "", hint: null, extra: {} };
    const f = failedStep(this.run);
    b.append(errorPanel(e, f ? stepTitle(f.id, f.title) : null));
    if (this.run.steps.length) b.append(stepsList(this.run, this.api.now()));
    const acts = el("div", "row actions");
    const again = e.code === "cancelled" ? st("setup.continue") : e.code === "locked" ? st("setup.refresh") : st("setup.tryAgain");
    acts.append(button(again, "primary big setup-again", () => void (e.code === "locked" ? this.open() : this.tryAgain())));
    if (this.last?.op === "install" || this.run.op === "install") acts.append(button(st("setup.changeInputs"), "", () => this.go("welcome")));
    acts.append(button(st("setup.copyReport"), "link setup-copy-report", () => void this.copyReport()));
    acts.append(button(st("setup.saveReport"), "link", () => void this.saveReport()));
    b.append(acts);
  }

  private renderFinished(b: HTMLElement) {
    if (this.rebuilding && this.run.op === "build" && this.last?.args.includes("--plan-only") === false) {
      const n = this.run.buildplan?.compiles ?? this.planned;
      const secs = this.buildStart ? Math.max(0, Math.round((this.api.now() - this.buildStart) / 1000)) : 0;
      b.append(el("h2", "setup-ready", st("rb.done")), el("p", "setup-rebuilt", st("rb.took", { time: `${Math.floor(secs / 60)}:${String(secs % 60).padStart(2, "0")}` })));
      if (n === 0) b.append(el("p", "small muted setup-nothing", st("rb.nothing")));
      b.append(button(st("setup.play"), "play-btn setup-play", () => {
        this.onLeave();
        this.onPlay();
      }));
      return;
    }
    const upd = this.run.op === "update" || (this.run.op === "build" && this.last?.args.includes("--plan-only") === false && (this.info?.hasBuild || this.updating));
    b.append(el("h2", "setup-ready", upd ? st("upd.done") : st("setup.finished")));
    const play = button(st("setup.play"), "play-btn setup-play", () => {
      this.onLeave();
      this.onPlay();
    });
    b.append(play);
    if (this.run.cleanup) b.append(cleanupSummary(this.run.cleanup));
    if (this.run.op === "install" && this.imageOffer) b.append(this.renderImageOffer(this.imageOffer));
    if (this.run.op === "install" && this.imageNote) b.append(el("p", "small muted setup-image-note", this.imageNote));
  }

  private renderResume(b: HTMLElement) {
    const f = this.run.steps.find((r) => r.state === "fail" || r.state === "running") ?? null;
    const stepId = (this.info?.state?.step as string | undefined) ?? f?.id ?? "";
    b.append(el("p", "setup-resume", st("setup.resume", { step: stepId ? stepTitle(stepId) : "?" })));
    if (this.run.steps.length) b.append(stepsList(this.run, this.api.now()));
    const acts = el("div", "row actions");
    acts.append(button(st("setup.continue"), "primary big setup-continue", () => void this.install()));
    acts.append(button(st("setup.startOver"), "", () => this.go("welcome")));
    b.append(acts);
  }

  private renderLocked(b: HTMLElement) {
    const x = (this.run.error?.extra ?? {}) as { pid?: number };
    b.append(el("p", "setup-locked", st("setup.locked", { pid: x.pid ?? "?" })), el("p", "hint", st("err.locked.do", { pid: x.pid ?? "?", op: String((x as { op?: string }).op ?? "") })));
    b.append(button(st("setup.refresh"), "primary", () => void this.open()));
  }

  private renderPlanCard(b: HTMLElement) {
    const p = this.run.buildplan;
    const n = p?.compiles ?? "?";
    const min = p?.minutes ?? "?";
    const rb = this.screen === "plancard" && this.afterPlan === "rebuild";
    const text = p?.big ? st("upd.planBig", { n, min }) : rb ? (p?.compiles === 0 ? st("rb.planNone") : st("rb.planSmall", { n, min })) : st(this.screen === "stale" ? "play.planSmall" : "upd.planSmall", { n, min });
    if (this.screen === "stale") b.append(el("p", "", st("play.staleText")));
    b.append(el("p", `setup-plan ${p?.big ? "warn-text" : ""}`, text));
    const acts = el("div", "row actions");
    if (this.screen === "stale") {
      acts.append(
        button(st("play.rebuild"), "primary big setup-build", () => void this.build()),
        button(st("play.old"), "setup-play-old", () => {
          this.onLeave();
          this.onPlay();
        }),
        button(st("play.cancel"), "link", () => this.onLeave()),
      );
    } else {
      acts.append(button(st("upd.buildNow"), "primary big setup-build", () => void this.build()), button(rb ? st("play.cancel") : st("upd.later"), "setup-later", () => this.onLeave()));
    }
    b.append(acts);
  }
}
