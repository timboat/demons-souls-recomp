//! The setup child (gui_design.md 4.1): `setup/run.py <op> ... --progress jsonl` with no window,
//! stdin null, the kit as cwd, inside a job object (KILL_ON_JOB_CLOSE + the priority class), its
//! output read as protocol v1 (proto.rs) and handed to a `Sink` in order, then its exit code and
//! whether a `done` event came. While it runs the PC does not go to sleep.
//!
//! Cancel = `logs/cancel.request` in the kit (the backend stops between and inside steps and ends
//! with `cancelled`, exit 2); if it is still running after the grace time the job is terminated.

use crate::proto::{Item, Kind, Reader};
use crate::win;
use std::io::Read;
use std::path::PathBuf;
use std::process::Stdio;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Duration;

/// How the child is started.
#[derive(Clone, Debug, Default)]
pub struct Spec {
    pub program: PathBuf,
    pub args: Vec<String>,
    pub cwd: PathBuf,
    /// Set on top of the launcher's own environment.
    pub env: Vec<(String, String)>,
    /// Removed from it.
    pub env_remove: Vec<String>,
    pub low_priority: bool,
    /// Where cancel.request goes (the kit's logs/).
    pub cancel_file: PathBuf,
}

/// Where the child's lines and its end go.
pub trait Sink: Send + Sync + 'static {
    fn item(&self, item: Item);
    /// `code`: the exit code (Windows: the full 32-bit status, e.g. 0xC0000409); `saw_done`: a
    /// `done` event came (none = a crash).
    fn exit(&self, code: i64, saw_done: bool);
}

/// A running child.
pub struct Handle {
    /// For logs and debugging (the job object, not the pid, is what stops it).
    #[allow(dead_code)]
    pub pid: u32,
    job: Arc<Mutex<Option<win::Job>>>,
    cancel_file: PathBuf,
    ended: Arc<AtomicBool>,
}

impl Handle {
    #[cfg_attr(not(test), allow(dead_code))]
    pub fn running(&self) -> bool {
        !self.ended.load(Ordering::SeqCst)
    }

    /// Ask the run to stop (cancel.request); after `grace` it is terminated.
    pub fn cancel(&self, grace: Duration) {
        if let Some(d) = self.cancel_file.parent() {
            let _ = std::fs::create_dir_all(d);
        }
        let _ = std::fs::write(&self.cancel_file, b"cancel\n");
        let (job, ended) = (self.job.clone(), self.ended.clone());
        thread::spawn(move || {
            let step = Duration::from_millis(100);
            let mut waited = Duration::ZERO;
            while waited < grace {
                if ended.load(Ordering::SeqCst) {
                    return;
                }
                thread::sleep(step);
                waited += step;
            }
            if !ended.load(Ordering::SeqCst) {
                if let Some(j) = job.lock().unwrap().as_ref() {
                    j.terminate();
                }
            }
        });
    }

    /// End it now (the window closes with "Stop and close").
    pub fn kill(&self) {
        if let Some(j) = self.job.lock().unwrap().as_ref() {
            j.terminate();
        }
    }
}

/// The grace time before a cancelled run is terminated: 15 s (DS_CANCEL_KILL_MS for tests).
pub fn cancel_grace() -> Duration {
    std::env::var("DS_CANCEL_KILL_MS").ok().and_then(|v| v.parse().ok()).map(Duration::from_millis).unwrap_or(Duration::from_secs(15))
}

fn pump(mut r: impl Read, sink: Arc<dyn Sink>, done: Arc<AtomicBool>, order: Arc<Mutex<()>>) {
    let mut reader = Reader::new();
    let mut buf = [0u8; 16 * 1024];
    let send = |items: Vec<Item>| {
        let _g = order.lock().unwrap();
        for it in items {
            if let Item::Event(e) = &it {
                if e.kind == Kind::Done {
                    done.store(true, Ordering::SeqCst);
                }
            }
            sink.item(it);
        }
    };
    loop {
        match r.read(&mut buf) {
            Ok(0) | Err(_) => break,
            Ok(n) => send(reader.push(&buf[..n])),
        }
    }
    send(reader.finish().into_iter().collect());
}

/// Start the child; its output goes to `sink` from reader threads, then `sink.exit`.
pub fn start(spec: &Spec, sink: Arc<dyn Sink>) -> std::io::Result<Handle> {
    // a request left by an earlier run must not stop this one (the backend deletes it too)
    let _ = std::fs::remove_file(&spec.cancel_file);
    let mut cmd = crate::platform::command(&spec.program);
    cmd.args(&spec.args).current_dir(&spec.cwd).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    for k in &spec.env_remove {
        cmd.env_remove(k);
    }
    for (k, v) in &spec.env {
        cmd.env(k, v);
    }
    crate::no_console(&mut cmd);
    let job = win::Job::new(spec.low_priority)?;
    let mut child = cmd.spawn()?;
    if let Err(e) = job.add(&child) {
        // without the job the child would outlive a crashed launcher: do not run it like that
        let _ = child.kill();
        let _ = child.wait();
        return Err(e);
    }
    let pid = child.id();
    let job = Arc::new(Mutex::new(Some(job)));
    let ended = Arc::new(AtomicBool::new(false));
    let done = Arc::new(AtomicBool::new(false));
    let order = Arc::new(Mutex::new(()));
    let (out, err) = (child.stdout.take().unwrap(), child.stderr.take().unwrap());
    let t1 = {
        let (s, d, o) = (sink.clone(), done.clone(), order.clone());
        thread::spawn(move || pump(out, s, d, o))
    };
    let t2 = {
        let (s, d, o) = (sink.clone(), done.clone(), order.clone());
        thread::spawn(move || pump(err, s, d, o))
    };
    {
        let (job, ended, done) = (job.clone(), ended.clone(), done.clone());
        thread::spawn(move || {
            let _awake = win::KeepAwake::new();
            let status = child.wait();
            // a process it left behind may still hold the pipes: 5 s for the last lines, then the
            // job ends it
            for _ in 0..50 {
                if t1.is_finished() && t2.is_finished() {
                    break;
                }
                thread::sleep(Duration::from_millis(100));
            }
            if !(t1.is_finished() && t2.is_finished()) {
                if let Some(j) = job.lock().unwrap().as_ref() {
                    j.terminate();
                }
            }
            let _ = (t1.join(), t2.join());
            let code: i64 = match status {
                #[cfg(windows)]
                Ok(s) => s.code().map(|c| c as u32 as i64).unwrap_or(-1),
                #[cfg(not(windows))]
                Ok(s) => s.code().map(i64::from).unwrap_or(-1),
                Err(_) => -1,
            };
            // what the run left running (it should be nothing) ends with the job
            job.lock().unwrap().take();
            ended.store(true, Ordering::SeqCst);
            sink.exit(code, done.load(Ordering::SeqCst));
        });
    }
    Ok(Handle { pid, job, cancel_file: spec.cancel_file.clone(), ended })
}

/// The kit's backend command: `deps\python\tools\python.exe -I -X utf8 -u setup\run.py <args>`
/// (gui_design.md R5: always the portable Python; -I ignores PYTHON* so UTF-8 and unbuffered go on
/// the command line). Debug builds take DS_BACKEND_CMD instead (the fake backend: a JSON array, or
/// words split on spaces), with `args` after it.
fn portable_python(root: &std::path::Path) -> PathBuf {
    root.join("deps").join("python").join("tools").join("python.exe")
}

/// The Python that can run setup\run.py in this kit now: the portable one, else .venv's (a kit set
/// up before deps\python, or with a Python of the PC's: SETUP.bat up to v2026.12.05).
pub fn backend_python(root: &std::path::Path) -> Option<PathBuf> {
    [portable_python(root), root.join(".venv").join("Scripts").join("python.exe")].into_iter().find(|p| p.is_file())
}

pub fn backend_argv(root: &std::path::Path, args: &[String]) -> (PathBuf, Vec<String>) {
    #[cfg(debug_assertions)]
    if let Some(cmd) = std::env::var("DS_BACKEND_CMD").ok().filter(|v| !v.trim().is_empty()) {
        let words: Vec<String> = serde_json::from_str::<Vec<String>>(&cmd).unwrap_or_else(|_| cmd.split_whitespace().map(String::from).collect());
        if let Some((p, rest)) = words.split_first() {
            let mut a = rest.to_vec();
            a.extend(args.iter().cloned());
            return (PathBuf::from(p), a);
        }
    }
    let py = backend_python(root).unwrap_or_else(|| portable_python(root));
    let mut a: Vec<String> = ["-I", "-X", "utf8", "-u"].map(String::from).to_vec();
    a.push(root.join("setup").join("run.py").to_string_lossy().into_owned());
    a.extend(args.iter().cloned());
    (py, a)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::mpsc;

    struct Collect(Mutex<Vec<String>>, mpsc::Sender<(i64, bool)>);
    impl Sink for Collect {
        fn item(&self, item: Item) {
            self.0.lock().unwrap().push(match item {
                Item::Event(e) => format!("ev:{}", e.ev()),
                Item::Text(t) => t,
            });
        }
        fn exit(&self, code: i64, saw_done: bool) {
            let _ = self.1.send((code, saw_done));
        }
    }

    fn tmp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("ds-runner-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    #[cfg(windows)]
    fn script(dir: &std::path::Path, body: &str) -> Spec {
        let bat = dir.join("t.cmd");
        std::fs::write(&bat, body).unwrap();
        Spec {
            program: "cmd".into(),
            args: vec!["/d".into(), "/c".into(), bat.to_string_lossy().into_owned()],
            cwd: dir.to_path_buf(),
            cancel_file: dir.join("logs").join("cancel.request"),
            ..Default::default()
        }
    }

    #[cfg(windows)]
    #[test]
    fn mixed_lines_keep_their_order_and_done_is_seen() {
        let d = tmp("order");
        let spec = script(
            &d,
            "@echo off\r\necho first\r\necho @@DS {\"v\":1,\"ev\":\"step\",\"id\":\"game\",\"state\":\"start\"}\r\necho text\r\necho @@DS {\"v\":1,\"ev\":\"done\",\"ok\":true,\"exit\":0}\r\nexit /b 0\r\n",
        );
        let (tx, rx) = mpsc::channel();
        let sink = Arc::new(Collect(Mutex::new(Vec::new()), tx));
        let h = start(&spec, sink.clone()).unwrap();
        let (code, done) = rx.recv_timeout(Duration::from_secs(20)).unwrap();
        assert_eq!((code, done), (0, true));
        assert!(!h.running());
        assert_eq!(*sink.0.lock().unwrap(), ["first", "ev:step", "text", "ev:done"]);
    }

    #[cfg(windows)]
    #[test]
    fn no_done_and_the_exit_code() {
        let d = tmp("crash");
        let spec = script(&d, "@echo off\r\necho dying\r\nexit /b 5\r\n");
        let (tx, rx) = mpsc::channel();
        let sink = Arc::new(Collect(Mutex::new(Vec::new()), tx));
        start(&spec, sink).unwrap();
        assert_eq!(rx.recv_timeout(Duration::from_secs(20)).unwrap(), (5, false));
    }

    #[cfg(windows)]
    #[test]
    fn cancel_writes_the_request_then_terminates() {
        let d = tmp("cancel");
        // ignores the request: only the job's termination ends it
        let spec = script(&d, "@echo off\r\necho waiting\r\nping -n 60 127.0.0.1 >nul\r\n");
        let (tx, rx) = mpsc::channel();
        let sink = Arc::new(Collect(Mutex::new(Vec::new()), tx));
        let h = start(&spec, sink).unwrap();
        let t = std::time::Instant::now();
        h.cancel(Duration::from_millis(500));
        assert!(spec.cancel_file.is_file());
        let (code, done) = rx.recv_timeout(Duration::from_secs(20)).unwrap();
        assert!(!done);
        assert_ne!(code, 0);
        assert!(t.elapsed() < Duration::from_secs(10));
    }

    #[cfg(windows)]
    #[test]
    fn a_leftover_request_is_removed_before_the_start() {
        let d = tmp("leftover");
        let spec = script(&d, "@echo off\r\nif exist logs\\cancel.request (echo still there) else (echo gone)\r\n");
        std::fs::create_dir_all(spec.cancel_file.parent().unwrap()).unwrap();
        std::fs::write(&spec.cancel_file, "x").unwrap();
        let (tx, rx) = mpsc::channel();
        let sink = Arc::new(Collect(Mutex::new(Vec::new()), tx));
        start(&spec, sink.clone()).unwrap();
        rx.recv_timeout(Duration::from_secs(20)).unwrap();
        assert_eq!(*sink.0.lock().unwrap(), ["gone"]);
    }

    /// tests/fake_backend.py through the runner (when a python is on PATH).
    fn fake(dir: &std::path::Path, extra: &[&str]) -> Option<Spec> {
        let ok = std::process::Command::new("python").arg("--version").stdout(Stdio::null()).stderr(Stdio::null()).status().is_ok_and(|s| s.success());
        if !ok {
            eprintln!("no python: skipped");
            return None;
        }
        let script = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../tests/fake_backend.py");
        let mut args = vec![script.to_string_lossy().into_owned()];
        args.extend(extra.iter().map(|s| s.to_string()));
        Some(Spec { program: "python".into(), args, cwd: dir.to_path_buf(), cancel_file: dir.join("logs").join("cancel.request"), ..Default::default() })
    }

    #[test]
    fn the_fake_backend_stops_on_cancel_within_2s() {
        let d = tmp("fake-cancel");
        let Some(spec) = fake(&d, &["--delay", "200", "install", "--progress", "jsonl"]) else { return };
        let (tx, rx) = mpsc::channel();
        let sink = Arc::new(Collect(Mutex::new(Vec::new()), tx));
        let h = start(&spec, sink.clone()).unwrap();
        thread::sleep(Duration::from_millis(800));
        let t = std::time::Instant::now();
        h.cancel(Duration::from_secs(15));
        let (code, done) = rx.recv_timeout(Duration::from_secs(10)).unwrap();
        assert!(t.elapsed() < Duration::from_secs(2), "{:?}", t.elapsed());
        assert_eq!((code, done), (2, true));
        let got = sink.0.lock().unwrap();
        assert_eq!(got.last().map(String::as_str), Some("ev:done"));
    }

    // Windows only: the termination is the job object's, and win::Job does nothing elsewhere (the Mac and Linux
    // do not run the setup through this runner). With a `python` on the PATH it ran there, timed out and left
    // the fake backend running.
    #[test]
    #[cfg_attr(not(windows), ignore = "win::Job terminates only on Windows")]
    fn a_backend_that_ignores_cancel_is_terminated_after_the_grace() {
        let d = tmp("fake-ignore");
        let Some(spec) = fake(&d, &["--delay", "200", "--ignore-cancel", "install"]) else { return };
        let (tx, rx) = mpsc::channel();
        let sink = Arc::new(Collect(Mutex::new(Vec::new()), tx));
        let h = start(&spec, sink).unwrap();
        thread::sleep(Duration::from_millis(500));
        let t = std::time::Instant::now();
        h.cancel(Duration::from_millis(700));
        let (code, done) = rx.recv_timeout(Duration::from_secs(10)).unwrap();
        assert!(!done);
        assert_ne!(code, 0);
        assert!(t.elapsed() >= Duration::from_millis(600) && t.elapsed() < Duration::from_secs(5), "{:?}", t.elapsed());
    }

    #[test]
    fn backend_python_falls_back_to_the_venv() {
        let d = std::env::temp_dir().join(format!("ds-venvpy-{}", std::process::id()));
        let venv = d.join(".venv").join("Scripts");
        std::fs::create_dir_all(&venv).unwrap();
        assert_eq!(backend_python(&d), None);
        std::fs::write(venv.join("python.exe"), b"MZ").unwrap();
        assert_eq!(backend_python(&d), Some(venv.join("python.exe")));
        std::fs::create_dir_all(d.join("deps/python/tools")).unwrap();
        std::fs::write(d.join("deps/python/tools/python.exe"), b"MZ").unwrap();
        assert!(backend_python(&d).unwrap().ends_with("tools/python.exe"));
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn backend_argv_is_the_portable_python() {
        if std::env::var("DS_BACKEND_CMD").is_ok() {
            return;
        }
        let (p, a) = backend_argv(std::path::Path::new("K"), &["install".into(), "--progress".into(), "jsonl".into()]);
        assert!(p.ends_with("deps/python/tools/python.exe") || p.ends_with(r"deps\python\tools\python.exe"));
        assert_eq!(&a[..4], ["-I", "-X", "utf8", "-u"]);
        assert!(a[4].ends_with("run.py"));
        assert_eq!(&a[5..], ["install", "--progress", "jsonl"]);
    }
}
