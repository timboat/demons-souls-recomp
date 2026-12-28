//! The Windows setup and update in the window (gui_design.md Phase 1): the commands the Setup and
//! Update screens call, around setup/run.py (runner.rs, protocol v1 in proto.rs) and the launcher's
//! own Python + Git bootstrap (bootstrap.rs).
//!
//! The window gets:
//! - `setup-event` (a protocol v1 event, JSON), `setup-line` (a log line), in the child's order;
//! - `setup-exit` `{code, sawDone}` once per run (no `done` = a crash: the window shows `crashed`);
//! - `setup-close-requested` when the window is closed while a run works (it asks first).
//!
//! A run is: the bootstrap when Python or Git is missing (its own `plan` with `boot: true`,
//! `download` events, `step`s), then `run.py <op> ... --progress jsonl` in a job object. Op
//! `bootstrap` is the first half alone (the disc check needs Python; it starts as soon as the
//! folder is chosen). A typed disc key goes in the child's environment (DS_DISC_KEY), never on its
//! command line and never into a file.

use crate::proto::Item;
use crate::{bootstrap, paths, runner, AppState};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{mpsc, Arc, Mutex};
use std::time::Duration;
use tauri::{AppHandle, Emitter, Manager, State};

/// The ops the window may start (run.py's, plus the launcher's own bootstrap).
pub const OPS: &[&str] = &["bootstrap", "check", "install", "build", "update", "status", "cleanup", "image", "android"];

/// The run in progress.
#[derive(Default)]
pub struct SetupRun {
    pub op: String,
    /// The bootstrap's cancel flag (before there is a child).
    pub cancel: Arc<AtomicBool>,
    pub handle: Option<runner::Handle>,
    pub active: bool,
}

/// The kit this launcher works on: the port folder in use when it is a kit, else the folder the
/// launcher runs from (a release ZIP: next to PLAY.bat), else DES_ROOT.
pub fn kit_root(st: &crate::Settings) -> Option<PathBuf> {
    let set = st.port_dir.trim();
    if !set.is_empty() && paths::is_kit(Path::new(set)) {
        return Some(PathBuf::from(set));
    }
    if let Some(dir) = std::env::current_exe().ok().and_then(|e| e.parent().map(Path::to_path_buf)) {
        // a folder SETUP copied the kit to (MOVED_TO.txt): that one is the install
        if let Some(to) = crate::moved_to(&dir).filter(|p| paths::is_kit(p)) {
            return Some(to);
        }
        if paths::is_kit(&dir) {
            return Some(dir);
        }
    }
    std::env::var_os("DES_ROOT").map(PathBuf::from).filter(|p| paths::is_kit(p))
}

fn root_of(st: &crate::Settings) -> Result<PathBuf, String> {
    kit_root(st).ok_or_else(|| "no_kit".to_string())
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DepInfo {
    id: String,
    name: String,
    size_mb: Option<u64>,
    host: String,
    present: bool,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SetupInfo {
    /// The screens run here (Windows; or a debug build with DS_BACKEND_CMD).
    supported: bool,
    kit: Option<String>,
    default_folder: Option<String>,
    need_gb: u64,
    need_gb_after_game: u64,
    /// What the launcher still fetches itself (python, git).
    boot_missing: Vec<String>,
    /// The portable downloads, for the Ready list.
    deps: Vec<DepInfo>,
    /// logs/setup_state.json (the last run, for Continue?).
    state: Option<Value>,
    /// The game is built in the kit.
    has_build: bool,
    /// game/.extracted: the disc image is not needed any more.
    extracted: bool,
    cores: usize,
    running: Option<String>,
    launcher_version: String,
    /// The kit has setup\run.py (the launcher's backend; a kit from before it rebuilds through
    /// BUILD.bat in Updates > Install / rebuild instead). Always true with the fake backend.
    run_py: bool,
}

/// setup\run.py is in the kit: Rebuild goes through the setup screens (build --plan-only, the
/// plan card, build). An older kit has setup.py and BUILD.bat only.
pub fn has_run_py(root: &Path) -> bool {
    root.join("setup").join("run.py").is_file()
}

/// The launcher's own version: the release tag CI stamps, "dev" for a local build.
pub fn launcher_version() -> String {
    match option_env!("DS_LAUNCHER_VERSION") {
        Some(v) if !v.is_empty() => v.to_string(),
        _ => "dev".into(),
    }
}

fn supported() -> bool {
    cfg!(windows) || (cfg!(debug_assertions) && std::env::var_os("DS_BACKEND_CMD").is_some())
}

pub fn read_state(root: &Path) -> Option<Value> {
    let t = std::fs::read_to_string(root.join("logs").join("setup_state.json")).ok()?;
    serde_json::from_str(&t).ok()
}

#[tauri::command]
pub async fn setup_info(state: State<'_, AppState>) -> Result<SetupInfo, String> {
    let running = state.setup_run.lock().unwrap().active.then(|| state.setup_run.lock().unwrap().op.clone());
    tauri::async_runtime::spawn_blocking(move || {
        let st = crate::load_settings_file();
        let kit = kit_root(&st);
        let deps = kit.as_deref().map(bootstrap::read_deps).unwrap_or_else(|| serde_json::from_str(bootstrap::FALLBACK).map_err(|e| e.to_string()));
        let (need_gb, after) = deps.as_ref().map(|d| (d.need_gb, d.need_gb_after_game.unwrap_or(d.need_gb))).unwrap_or((14, 7));
        let order = ["python", "mingit", "llvm", "xwin"];
        let list = deps
            .as_ref()
            .map(|d| {
                order
                    .iter()
                    .filter_map(|k| d.deps.get(*k).map(|p| (k, p)))
                    .map(|(k, p)| DepInfo {
                        id: k.to_string(),
                        name: p.name.clone(),
                        size_mb: p.size_mb,
                        host: bootstrap::host_of(&p.url),
                        present: kit.as_deref().is_some_and(|r| bootstrap::present(r, p)),
                    })
                    .collect()
            })
            .unwrap_or_default();
        SetupInfo {
            supported: supported(),
            default_folder: paths::default_folder(kit.as_deref()).map(|p| crate::s(&p)),
            need_gb,
            need_gb_after_game: after,
            boot_missing: kit.as_deref().map(bootstrap::missing).unwrap_or_default().into_iter().map(String::from).collect(),
            deps: list,
            state: kit.as_deref().and_then(read_state),
            has_build: kit.as_deref().is_some_and(|r| crate::resolve_builds(r).ok),
            extracted: kit.as_deref().is_some_and(|r| r.join("game").join(".extracted").is_file()),
            cores: std::thread::available_parallelism().map(|n| n.get()).unwrap_or(4),
            running,
            launcher_version: launcher_version(),
            run_py: kit.as_deref().is_some_and(has_run_py) || (cfg!(debug_assertions) && std::env::var_os("DS_BACKEND_CMD").is_some()),
            kit: kit.map(|p| crate::s(&p)),
        }
    })
    .await
    .map_err(|e| e.to_string())
}

/// The Welcome screen's live folder check.
#[tauri::command]
pub async fn setup_folder_check(path: String) -> paths::FolderCheck {
    tauri::async_runtime::spawn_blocking(move || {
        let st = crate::load_settings_file();
        let deps = kit_root(&st).map(|r| bootstrap::read_deps(&r)).unwrap_or_else(|| serde_json::from_str(bootstrap::FALLBACK).map_err(|e| e.to_string()));
        let p = Path::new(path.trim());
        let (gb, after) = deps.map(|d| (d.need_gb, d.need_gb_after_game.unwrap_or(d.need_gb))).unwrap_or((14, 7));
        let need = if p.join("game").join(".extracted").is_file() { after } else { gb };
        paths::check(&path, need << 30)
    })
    .await
    .unwrap_or_else(|e| paths::FolderCheck { path: String::new(), problems: vec![paths::Issue { code: "internal".into(), detail: Some(e.to_string()) }], warnings: vec![], free: None, need: 0, exists: false, is_kit: false })
}

#[derive(Deserialize, Debug, Clone)]
#[serde(rename_all = "camelCase")]
pub struct StartRequest {
    pub op: String,
    #[serde(default)]
    pub args: Vec<String>,
    /// The key the player typed (32 hex digits): DS_DISC_KEY only.
    #[serde(default)]
    pub disc_key: Option<String>,
    #[serde(default)]
    pub low_priority: bool,
}

/// Arguments the window may pass: options run.py knows, and their values. A typed key never
/// travels here (`--key`/`--key-file` with a value is refused).
pub fn check_args(op: &str, args: &[String]) -> Result<(), String> {
    if !OPS.contains(&op) {
        return Err(format!("{op}: not an op"));
    }
    for a in args {
        if a == "--key" {
            return Err("a disc key goes in discKey, never on the command line".into());
        }
        if a == "--progress" || a.starts_with("--progress=") {
            return Err("--progress is the launcher's".into());
        }
        if a.contains(['\n', '\r', '\0']) {
            return Err("bad argument".into());
        }
    }
    if op == "android" {
        // only what the Android page sends; a serial goes into an environment variable and a command line
        let mut it = args.iter();
        while let Some(a) = it.next() {
            match a.as_str() {
                "--accept-android-licence" | "--replace-app" => {}
                "--serial" if it.next().is_some_and(|s| crate::android::serial_ok(s)) => {}
                _ => return Err(format!("{a}: not an argument of the Android install")),
            }
        }
    }
    Ok(())
}

/// The child's environment (gui_design.md 4.1).
pub fn child_env(disc_key: Option<&str>) -> Vec<(String, String)> {
    let mut env = vec![
        ("DS_GUI".to_string(), "1".to_string()),
        ("DS_PROGRESS".to_string(), "jsonl".to_string()),
        ("DS_PARENT_PID".to_string(), std::process::id().to_string()),
        ("PYTHONIOENCODING".to_string(), "utf-8".to_string()),
    ];
    if let Some(k) = disc_key.map(str::trim).filter(|k| !k.is_empty()) {
        env.push(("DS_DISC_KEY".to_string(), k.to_string()));
    }
    env
}

/// The emitted events also feed what the Rust side needs: a `moved` event makes the new folder
/// the kit (settings.port_dir).
struct WindowSink {
    app: AppHandle,
    ch: &'static str,
    on_exit: Mutex<Option<Box<dyn FnOnce(i64, bool) + Send>>>,
}

impl runner::Sink for WindowSink {
    fn item(&self, item: Item) {
        match item {
            Item::Event(e) => {
                if e.kind == crate::proto::Kind::Moved {
                    if let Some(to) = e.str("to").filter(|t| paths::is_kit(Path::new(t))) {
                        let _writer = crate::settings_lock();
                        let mut st = crate::load_settings_file();
                        st.port_dir = to.to_string();
                        let _ = crate::write_settings(&st);
                    }
                }
                let _ = self.app.emit(&format!("{}-event", self.ch), e.json);
            }
            Item::Text(t) => {
                let _ = self.app.emit(&format!("{}-line", self.ch), t);
            }
        }
    }
    fn exit(&self, code: i64, saw_done: bool) {
        if let Some(f) = self.on_exit.lock().unwrap().take() {
            f(code, saw_done);
        }
    }
}

/// The event names of the run in progress: the Setup view's `setup-*`, the Android page's `android-*`.
fn chan(app: &AppHandle) -> &'static str {
    if app.state::<AppState>().setup_run.lock().unwrap().op == "android" {
        "android"
    } else {
        "setup"
    }
}

fn emit_ev(app: &AppHandle, mut v: Value) {
    if let Some(o) = v.as_object_mut() {
        o.entry("v").or_insert(json!(1));
        o.entry("t").or_insert(json!(crate::now_ms() as f64 / 1000.0));
    }
    let _ = app.emit(&format!("{}-event", chan(app)), v);
}

fn finish(app: &AppHandle, code: i64, saw_done: bool) {
    let ch = chan(app);
    {
        let st = app.state::<AppState>();
        let mut r = st.setup_run.lock().unwrap();
        r.active = false;
        r.handle = None;
    }
    let _ = app.emit(&format!("{ch}-exit"), json!({"code": code, "sawDone": saw_done}));
}

/// The bootstrap half: Python and Git into the kit. Err = it ended the run (events sent).
fn run_bootstrap(app: &AppHandle, root: &Path, cancel: &Arc<AtomicBool>, standalone: bool) -> Result<(), ()> {
    let need = bootstrap::missing(root);
    if need.is_empty() && !standalone {
        return Ok(());
    }
    let deps = match bootstrap::read_deps(root) {
        Ok(d) => d,
        Err(e) => {
            emit_ev(app, json!({"ev":"error","step":"python","code":"internal","text":e}));
            emit_ev(app, json!({"ev":"done","ok":false,"exit":1}));
            finish(app, 1, true);
            return Err(());
        }
    };
    let titles = [("python", "Python"), ("git", "Git")];
    let steps: Vec<Value> = titles
        .iter()
        .map(|(id, title)| json!({"id": id, "title": title, "weight": 1, "state": if need.contains(id) { "todo" } else { "done" }, "boot": true}))
        .collect();
    if standalone {
        emit_ev(app, json!({"ev":"hello","op":"bootstrap","kit":null,"pid":std::process::id(),"python":null,"root":crate::s(root)}));
    }
    emit_ev(app, json!({"ev":"plan","op":"bootstrap","boot":true,"steps":steps}));
    let proxy = bootstrap::system_proxy();
    let app2 = app.clone();
    let emit = move |v: Value| emit_ev(&app2, v);
    let c2 = cancel.clone();
    let cancelled = move || c2.load(Ordering::SeqCst);
    let ctx = bootstrap::Ctx { emit: &emit, cancelled: &cancelled, proxy, retry_wait: Duration::from_secs(3) };
    for (id, key) in bootstrap::BOOT {
        if !need.contains(id) {
            continue;
        }
        let Some(pin) = deps.deps.get(*key) else { continue };
        emit_ev(app, json!({"ev":"step","id":id,"state":"start"}));
        match bootstrap::ensure(root, id, pin, &ctx) {
            Ok(_) => emit_ev(app, json!({"ev":"step","id":id,"state":"done"})),
            Err(e) => {
                emit_ev(app, json!({"ev":"step","id":id,"state":"fail"}));
                let exit = if e.code == "cancelled" { 2 } else { 1 };
                emit_ev(app, e.event(id));
                emit_ev(app, json!({"ev":"done","ok":false,"exit":exit}));
                finish(app, exit, true);
                return Err(());
            }
        }
    }
    if standalone {
        emit_ev(app, json!({"ev":"done","ok":true,"exit":0}));
        finish(app, 0, true);
    }
    Ok(())
}

fn spawn_backend(app: &AppHandle, root: &Path, req: &StartRequest) -> Result<runner::Handle, String> {
    let mut args = vec![req.op.clone()];
    args.extend(req.args.iter().cloned());
    if req.disc_key.as_deref().is_some_and(|k| !k.trim().is_empty()) && !args.iter().any(|a| a == "--key-env") {
        args.push("--key-env".into());
    }
    args.extend(["--progress".to_string(), "jsonl".to_string()]);
    let (program, argv) = runner::backend_argv(root, &args);
    let spec = runner::Spec {
        program,
        args: argv,
        cwd: root.to_path_buf(),
        env: child_env(req.disc_key.as_deref()),
        env_remove: ["DES_ROOT", "DES_BUILD", "DES_VENV", "PY", "DS_DISC_KEY", "PYTHONHOME", "PYTHONPATH"].map(String::from).to_vec(),
        low_priority: req.low_priority,
        cancel_file: root.join("logs").join("cancel.request"),
    };
    let app2 = app.clone();
    let sink = Arc::new(WindowSink { app: app.clone(), ch: chan(app), on_exit: Mutex::new(Some(Box::new(move |code, done| finish(&app2, code, done)))) });
    runner::start(&spec, sink).map_err(|e| format!("{}: {e}", spec.program.display()))
}

/// Start a run (one at a time). Its events come as setup-event / setup-line / setup-exit.
#[tauri::command]
pub fn setup_start(app: AppHandle, state: State<'_, AppState>, req: StartRequest) -> Result<(), String> {
    check_args(&req.op, &req.args)?;
    if !supported() {
        return Err("unsupported".into());
    }
    let root = root_of(&crate::load_settings_file())?;
    {
        let mut r = state.setup_run.lock().unwrap();
        if r.active {
            return Err(format!("busy:{}", r.op));
        }
        if state.rebuild.lock().unwrap().is_some() {
            return Err("busy:rebuild".into());
        }
        *r = SetupRun { op: req.op.clone(), cancel: Arc::new(AtomicBool::new(false)), handle: None, active: true };
    }
    let cancel = state.setup_run.lock().unwrap().cancel.clone();
    let app2 = app.clone();
    std::thread::spawn(move || {
        let standalone = req.op == "bootstrap";
        // the fake backend (debug builds) needs no Python
        let fake = cfg!(debug_assertions) && std::env::var_os("DS_BACKEND_CMD").is_some();
        // the Android install needs the finished setup: Python is there already
        if !fake && req.op != "android" && run_bootstrap(&app2, &root, &cancel, standalone).is_err() {
            return;
        }
        if standalone {
            if fake {
                emit_ev(&app2, json!({"ev":"done","ok":true,"exit":0}));
                finish(&app2, 0, true);
            }
            return;
        }
        if cancel.load(Ordering::SeqCst) {
            emit_ev(&app2, json!({"ev":"error","step":null,"code":"cancelled","text":"cancelled"}));
            emit_ev(&app2, json!({"ev":"done","ok":false,"exit":2}));
            finish(&app2, 2, true);
            return;
        }
        match spawn_backend(&app2, &root, &req) {
            Ok(h) => {
                let st = app2.state::<AppState>();
                let mut r = st.setup_run.lock().unwrap();
                // a cancel pressed while it was starting
                if cancel.load(Ordering::SeqCst) {
                    h.cancel(runner::cancel_grace());
                }
                if r.active {
                    r.handle = Some(h);
                }
            }
            Err(e) => {
                emit_ev(&app2, json!({"ev":"error","step":null,"code":"internal","text":e}));
                emit_ev(&app2, json!({"ev":"done","ok":false,"exit":1}));
                finish(&app2, 1, true);
            }
        }
    });
    Ok(())
}

/// Stop the run: the bootstrap at once; run.py through cancel.request, terminated after 15 s.
#[tauri::command]
pub fn setup_cancel(state: State<'_, AppState>) {
    let r = state.setup_run.lock().unwrap();
    r.cancel.store(true, Ordering::SeqCst);
    if let Some(h) = &r.handle {
        h.cancel(runner::cancel_grace());
    }
}

/// Is a run working (the window's close question)?
pub fn active(app: &AppHandle) -> bool {
    app.state::<AppState>().setup_run.lock().unwrap().active
}

/// "Stop and close": end the run now (the next start offers Continue) and quit.
#[tauri::command]
pub fn setup_quit(app: AppHandle, state: State<'_, AppState>) {
    {
        let r = state.setup_run.lock().unwrap();
        r.cancel.store(true, Ordering::SeqCst);
        if let Some(h) = &r.handle {
            h.kill();
        }
    }
    app.exit(0);
}

/// What a quick op said: its events and text lines, and its exit.
#[derive(Serialize, Default)]
#[serde(rename_all = "camelCase")]
pub struct QueryResult {
    events: Vec<Value>,
    lines: Vec<String>,
    code: i64,
    saw_done: bool,
}

struct Collect {
    out: Mutex<QueryResult>,
    tx: Mutex<Option<mpsc::Sender<()>>>,
}

impl runner::Sink for Collect {
    fn item(&self, item: Item) {
        let mut o = self.out.lock().unwrap();
        match item {
            Item::Event(e) => o.events.push(e.json),
            Item::Text(t) => {
                if o.lines.len() < 2000 {
                    o.lines.push(t)
                }
            }
        }
    }
    fn exit(&self, code: i64, saw_done: bool) {
        {
            let mut o = self.out.lock().unwrap();
            o.code = code;
            o.saw_done = saw_done;
        }
        if let Some(tx) = self.tx.lock().unwrap().take() {
            let _ = tx.send(());
        }
    }
}

/// A quick op run to its end (check, status, update --check: read-only; image: the offer to delete the
/// disc image, and `--trash` doing it); its events are returned instead of streamed. Needs Python (`python_missing` until the bootstrap ran).
#[tauri::command]
pub async fn setup_query(app: AppHandle, op: String, args: Vec<String>, disc_key: Option<String>) -> Result<QueryResult, String> {
    if !matches!(op.as_str(), "check" | "status" | "update" | "image") || (op == "update" && !args.iter().any(|a| a == "--check")) {
        return Err(format!("{op}: not a query"));
    }
    check_args(&op, &args)?;
    // Play skips PLAY.bat's own stale test only after a status that really answered
    let is_status = op == "status";
    if is_status {
        app.state::<AppState>().status_seen.store(false, Ordering::SeqCst);
    }
    let out = tauri::async_runtime::spawn_blocking(move || {
        let st = crate::load_settings_file();
        let root = root_of(&st)?;
        let fake = cfg!(debug_assertions) && std::env::var_os("DS_BACKEND_CMD").is_some();
        // a query needs Python only (run.py status / check / update --check are standard library;
        // Git may be the PC's own)
        if !fake && runner::backend_python(&root).is_none() {
            return Err("python_missing".to_string());
        }
        let mut a = vec![op.clone()];
        a.extend(args);
        a.extend(["--progress".to_string(), "jsonl".to_string()]);
        let (program, argv) = runner::backend_argv(&root, &a);
        let mut env = child_env(disc_key.as_deref());
        // "Keep my build after updates": run.py status reports it from this variable
        if st.no_rebuild {
            env.push(("DES_NO_REBUILD".to_string(), "1".to_string()));
        }
        let spec = runner::Spec {
            program,
            args: argv,
            cwd: root.clone(),
            env,
            env_remove: vec!["DS_DISC_KEY".into(), "PYTHONHOME".into(), "PYTHONPATH".into()],
            low_priority: false,
            // a query never cancels a run: its own file, never logs/cancel.request
            cancel_file: root.join("logs").join("query.cancel"),
        };
        let (tx, rx) = mpsc::channel();
        let sink = Arc::new(Collect { out: Mutex::new(QueryResult::default()), tx: Mutex::new(Some(tx)) });
        let h = runner::start(&spec, sink.clone()).map_err(|e| format!("{}: {e}", spec.program.display()))?;
        if rx.recv_timeout(Duration::from_secs(180)).is_err() {
            h.kill();
            let _ = rx.recv_timeout(Duration::from_secs(10));
        }
        let out: QueryResult = std::mem::take(&mut *sink.out.lock().unwrap());
        Ok(out)
    })
    .await
    .map_err(|e| e.to_string())??;
    if is_status && out.events.iter().any(|e| e["ev"] == "status") {
        app.state::<AppState>().status_seen.store(true, Ordering::SeqCst);
    }
    Ok(out)
}

/// The last run's events from logs/setup_events.jsonl (from its `hello` on): the Resume screen
/// rebuilds the state the live run had.
#[tauri::command]
pub async fn setup_last_events() -> Result<Vec<Value>, String> {
    tauri::async_runtime::spawn_blocking(|| {
        let root = root_of(&crate::load_settings_file())?;
        Ok(last_run_events(&std::fs::read_to_string(root.join("logs").join("setup_events.jsonl")).unwrap_or_default()))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// The events of the last run in a setup_events.jsonl (from its last `hello`; status/check runs
/// are skipped so a later query does not hide the install it followed).
pub fn last_run_events(text: &str) -> Vec<Value> {
    let evs: Vec<Value> = text.lines().filter_map(|l| serde_json::from_str::<Value>(l.trim()).ok()).collect();
    let starts: Vec<usize> = evs
        .iter()
        .enumerate()
        .filter(|(_, e)| e["ev"] == "hello" && !matches!(e["op"].as_str(), Some("status") | Some("check") | Some("image") | Some("android")))
        .map(|(i, _)| i)
        .collect();
    let Some(&from) = starts.last() else { return Vec::new() };
    let mut out = Vec::new();
    let mut in_query = false;
    for e in &evs[from..] {
        if e["ev"] == "hello" && !out.is_empty() {
            in_query = matches!(e["op"].as_str(), Some("status") | Some("check") | Some("image") | Some("android"));
            if !in_query {
                break;
            }
            continue;
        }
        if !in_query {
            out.push(e.clone());
        } else if e["ev"] == "done" {
            in_query = false;
        }
    }
    out
}

fn report_parts(inp: &crate::setup_report::ReportInput) -> (Option<PathBuf>, crate::setup_report::Redactor, Option<u64>) {
    let root = kit_root(&crate::load_settings_file());
    let image = Some(inp.image.trim()).filter(|s| !s.is_empty()).map(PathBuf::from);
    let red = crate::setup_report::redactor(root.as_deref(), image.as_deref());
    let free = root.as_deref().and_then(crate::win::free_bytes);
    (root, red, free)
}

/// "Copy report": the Markdown block, redacted (setup_report.rs).
#[tauri::command]
pub async fn setup_report(input: crate::setup_report::ReportInput) -> Result<String, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let (_, red, free) = report_parts(&input);
        crate::setup_report::markdown(&input, &crate::setup_report::os_line(), &launcher_version(), free, &red)
    })
    .await
    .map_err(|e| e.to_string())
}

/// "Save report…": a .zip with the block, the op's log and setup_events.jsonl, all redacted.
#[tauri::command]
pub async fn setup_report_save(input: crate::setup_report::ReportInput, dest: String) -> Result<String, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let (root, red, free) = report_parts(&input);
        let root = root.ok_or("no_kit")?;
        let md = crate::setup_report::markdown(&input, &crate::setup_report::os_line(), &launcher_version(), free, &red);
        let mut dest = PathBuf::from(dest.trim());
        if !dest.extension().is_some_and(|e| e.eq_ignore_ascii_case("zip")) {
            dest.as_mut_os_string().push(".zip");
        }
        crate::setup_report::save_zip(&dest, &md, &root, &input.op, &red).map(|p| crate::s(&p))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// "Remember the key": the typed key as `game.dkey` in the game folder (cleanup keeps it), so a
/// later run finds it. Only when the player ticks the box.
#[tauri::command]
pub fn setup_remember_key(key: String, folder: Option<String>) -> Result<String, String> {
    let k: String = key.chars().filter(|c| !c.is_whitespace() && *c != '-').collect();
    if k.len() != 32 || !k.chars().all(|c| c.is_ascii_hexdigit()) {
        return Err("a disc key is 32 hex digits".into());
    }
    let dir = match folder.map(|f| f.trim().to_string()).filter(|f| !f.is_empty()) {
        Some(f) => PathBuf::from(f),
        None => root_of(&crate::load_settings_file())?,
    };
    std::fs::create_dir_all(&dir).map_err(|e| format!("{}: {e}", dir.display()))?;
    let p = dir.join("game.dkey");
    std::fs::write(&p, format!("{}\n", k.to_ascii_uppercase())).map_err(|e| format!("{}: {e}", p.display()))?;
    Ok(crate::s(&p))
}

/// At start: a launcher renamed aside by an update (update.py put(): `.old`) is deleted.
pub fn remove_old_exe() {
    if let Some(exe) = std::env::current_exe().ok() {
        let mut old = exe.into_os_string();
        old.push(".old");
        let _ = std::fs::remove_file(PathBuf::from(old));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_kit_from_before_run_py_rebuilds_through_build_bat() {
        let d = std::env::temp_dir().join(format!("ds_runpy_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(d.join("setup")).unwrap();
        std::fs::write(d.join("setup").join("setup.py"), "").unwrap();
        assert!(!has_run_py(&d));
        std::fs::write(d.join("setup").join("run.py"), "").unwrap();
        assert!(has_run_py(&d));
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn the_android_run_takes_its_three_arguments_only() {
        let a = |v: &[&str]| v.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        assert!(check_args("android", &a(&["--accept-android-licence", "--serial", "a60cdc6f", "--replace-app"])).is_ok());
        assert!(check_args("android", &[]).is_ok());
        assert!(check_args("android", &a(&["--serial"])).is_err());
        assert!(check_args("android", &a(&["--serial", "x y"])).is_err());
        assert!(check_args("android", &a(&["--image", "C:\\x.iso"])).is_err());
        assert!(check_args("install", &a(&["--serial", "x"])).is_ok(), "other ops are checked by run.py");
    }

    #[test]
    fn an_android_run_does_not_hide_the_installs_events() {
        let t = "{\"ev\":\"hello\",\"op\":\"install\"}\n{\"ev\":\"step\",\"id\":\"game\"}\n{\"ev\":\"hello\",\"op\":\"android\"}\n{\"ev\":\"done\",\"ok\":true}\n";
        let e = last_run_events(t);
        assert_eq!(e.len(), 2);
        assert_eq!(e[0]["op"], "install");
    }

    #[test]
    fn args_never_carry_a_key() {
        assert!(check_args("install", &["--image".into(), "C:\\x.iso".into(), "--key-env".into()]).is_ok());
        assert!(check_args("install", &["--key".into(), "00112233445566778899aabbccddeeff".into()]).is_err());
        assert!(check_args("install", &["--progress".into(), "text".into()]).is_err());
        assert!(check_args("format", &[]).is_err());
        assert!(check_args("install", &["a\nb".into()]).is_err());
    }

    #[test]
    fn the_key_goes_in_the_environment_only() {
        let env = child_env(Some(" 00112233445566778899aabbccddeeff "));
        let m: std::collections::BTreeMap<_, _> = env.into_iter().collect();
        assert_eq!(m["DS_GUI"], "1");
        assert_eq!(m["DS_PROGRESS"], "jsonl");
        assert_eq!(m["DS_PARENT_PID"], std::process::id().to_string());
        assert_eq!(m["DS_DISC_KEY"], "00112233445566778899aabbccddeeff");
        assert!(!child_env(Some("  ")).iter().any(|(k, _)| k == "DS_DISC_KEY"));
        assert!(!child_env(None).iter().any(|(k, _)| k == "DS_DISC_KEY"));
    }

    #[test]
    fn last_run_events_skip_queries() {
        let text = [
            r#"{"ev":"hello","op":"install"}"#,
            r#"{"ev":"done","ok":false,"exit":1}"#,
            r#"{"ev":"hello","op":"install"}"#,
            r#"{"ev":"plan","steps":[]}"#,
            r#"{"ev":"step","id":"game","state":"start"}"#,
            r#"{"ev":"hello","op":"status"}"#,
            r#"{"ev":"status","kit":"1"}"#,
            r#"{"ev":"done","ok":true,"exit":0}"#,
            "not json",
            r#"{"ev":"error","code":"lift_failed"}"#,
            r#"{"ev":"done","ok":false,"exit":1}"#,
        ]
        .join("\n");
        let evs = last_run_events(&text);
        let names: Vec<&str> = evs.iter().map(|e| e["ev"].as_str().unwrap()).collect();
        assert_eq!(names, ["hello", "plan", "step", "error", "done"]);
        assert!(last_run_events("").is_empty());
    }
}
