//! Updates of a copy that came as a release ZIP (Linux; a git checkout has update.rs, Windows its
//! Setup view). The work is setup/run.py's: `update --check` asks GitHub, `update --install`
//! downloads the release (checked against its checksum), puts its files over the folder (never the
//! game, saves or settings) and applies the patches. The window then starts the rebuild.
//!
//! `port/.update_pending` says that the program is older than the files; linux/native/build.sh
//! removes it after a good build, launcher.py's window reads it too.

use crate::proto::{classify, Item};
use crate::{platform, AppState};
use serde::Serialize;
use serde_json::Value;
use std::fs;
use std::io::{BufRead, BufReader, Read};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::{Arc, Mutex};
use std::time::SystemTime;
use tauri::{AppHandle, Emitter, Manager, State};

#[derive(Serialize, Default, Debug, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct Release {
    pub current: String,
    pub latest: String,
    pub available: bool,
    pub notes: String,
    pub error: Option<String>,
}

/// A copy this updates: Linux, with setup/run.py, not a git checkout of its own.
pub fn applies(root: &Path) -> bool {
    platform::OS == platform::Os::Linux && root.join("setup/run.py").is_file() && !root.join(".git").exists()
}

fn mark(root: &Path) -> PathBuf {
    root.join("port").join(".update_pending")
}

/// An update was put in and not built to its end.
pub fn pending(root: &Path) -> bool {
    platform::OS == platform::Os::Linux && mark(root).is_file()
}

fn run_py(root: &Path, op: &str) -> Command {
    let mut cmd = platform::command("python3");
    cmd.arg(root.join("setup/run.py"))
        .args(["update", op, "--progress", "jsonl"])
        .current_dir(root)
        .env("PATH", crate::tool_path())
        .env("PYTHONIOENCODING", "utf-8")
        .env_remove("DES_ROOT")
        .env_remove("DES_BUILD")
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    cmd
}

/// What `update --check` printed.
fn summary(out: &str) -> Option<Release> {
    let mut r: Option<Release> = None;
    let mut error = None;
    for line in out.lines() {
        let Item::Event(e) = classify(line.as_bytes()) else { continue };
        let text = |k: &str| e.json[k].as_str().unwrap_or("").to_string();
        match e.json["ev"].as_str() {
            Some("update") => {
                r = Some(Release { current: text("current"), latest: text("latest"), available: e.json["available"] == Value::Bool(true), notes: text("notes"), error: None })
            }
            Some("error") => error = Some(text("text")),
            _ => {}
        }
    }
    r.or_else(|| error.map(|e| Release { error: Some(e), ..Default::default() }))
}

/// Ask GitHub for the newest release (network).
pub fn check(root: &Path) -> Release {
    match run_py(root, "--check").output() {
        Ok(o) => summary(&String::from_utf8_lossy(&o.stdout)).unwrap_or_else(|| {
            let err = String::from_utf8_lossy(&o.stderr);
            Release { error: Some(err.trim().lines().last().unwrap_or("no answer").to_string()), ..Default::default() }
        }),
        Err(e) => Release { error: Some(format!("python3: {e}")), ..Default::default() },
    }
}

/// An output line as the log shows it; None = nothing to show. `last` = the percent shown last.
fn shown(line: &str, last: &mut u64) -> Option<String> {
    let e = match classify(line.as_bytes()) {
        Item::Text(t) => return Some(t),
        Item::Event(e) => e.json,
    };
    match e["ev"].as_str() {
        Some("error") => Some(format!("ERROR: {}", e["text"].as_str().or(e["code"].as_str()).unwrap_or("?"))),
        Some("download") => {
            let total = e["total"].as_f64().filter(|t| *t > 0.0)?;
            let pct = (100.0 * e["done"].as_f64()? / total) as u64;
            (pct >= *last + 10).then(|| {
                *last = pct;
                format!("  download: {pct}%")
            })
        }
        _ => None,
    }
}

/// After `update --install`: the mark stays when files may have changed (it succeeded, or run.py left
/// its own update_pending.txt, written before the first file); else the folder is as it was.
fn settle(root: &Path, ok: bool, fresh: bool, started: SystemTime) {
    let touched = fs::metadata(root.join("update_pending.txt")).and_then(|m| m.modified()).is_ok_and(|t| t >= started);
    if fresh && !ok && !touched {
        let _ = fs::remove_file(mark(root));
    }
}

/// "Install the new version": streamed as rebuild-line / rebuild-exit, as the other work on this page.
#[tauri::command]
pub fn install_release(app: AppHandle, state: State<'_, AppState>) -> Result<(), String> {
    if state.game.lock().unwrap().is_some() || crate::process_running(platform::game_process()) {
        return Err("the game is running: close it first".into());
    }
    let mut slot = state.rebuild.lock().unwrap();
    if slot.is_some() {
        return Err("a rebuild is running".into());
    }
    let root = crate::port_root(&crate::load_settings_file()).ok_or("no port folder")?;
    if !applies(&root) {
        return Err(format!("{}: not a copy from a release ZIP", root.display()));
    }
    let fresh = !pending(&root);
    let started = SystemTime::now() - std::time::Duration::from_secs(2);
    fs::create_dir_all(root.join("port")).and_then(|_| fs::write(mark(&root), "update started, not built yet\n")).map_err(|e| format!("{}: {e}", mark(&root).display()))?;
    let mut cmd = run_py(&root, "--install");
    crate::own_process_group(&mut cmd);
    let mut child = cmd.spawn().map_err(|e| {
        settle(&root, false, fresh, started);
        format!("python3: {e}")
    })?;
    *slot = Some(child.id());
    drop(slot);
    let last = Arc::new(Mutex::new(0u64));
    let read = |from: Box<dyn Read + Send>| {
        let (app, last) = (app.clone(), last.clone());
        std::thread::spawn(move || {
            for line in BufReader::new(from).lines().map_while(Result::ok) {
                if let Some(t) = shown(&line, &mut last.lock().unwrap()) {
                    let _ = app.emit("rebuild-line", t);
                }
            }
        })
    };
    let (out, err) = (read(Box::new(child.stdout.take().unwrap())), read(Box::new(child.stderr.take().unwrap())));
    std::thread::spawn(move || {
        let code = child.wait().map(|s| s.code().unwrap_or(-1)).unwrap_or(-1);
        let _ = (out.join(), err.join());
        settle(&root, code == 0, fresh, started);
        *app.state::<AppState>().rebuild.lock().unwrap() = None;
        let _ = app.emit("rebuild-exit", code);
    });
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn what_the_check_says() {
        let r = summary("latest=v2\n@@DS {\"v\":1,\"ev\":\"update\",\"kind\":\"zip\",\"current\":\"v1\",\"latest\":\"v2\",\"notes\":\"- a\\n- b\",\"available\":true}\n@@DS {\"ev\":\"done\",\"ok\":true}").unwrap();
        assert_eq!(r, Release { current: "v1".into(), latest: "v2".into(), available: true, notes: "- a\n- b".into(), error: None });
        assert_eq!(summary("@@DS {\"ev\":\"error\",\"code\":\"network\",\"text\":\"offline\"}").unwrap().error.as_deref(), Some("offline"));
        assert_eq!(summary("nothing"), None);
    }

    #[test]
    fn the_log_of_an_update() {
        let mut last = 0;
        assert_eq!(shown("plain", &mut last).as_deref(), Some("plain"));
        assert_eq!(shown("@@DS {\"ev\":\"download\",\"id\":\"download\",\"done\":5,\"total\":100}", &mut last), None);
        assert_eq!(shown("@@DS {\"ev\":\"download\",\"id\":\"download\",\"done\":50,\"total\":100}", &mut last).as_deref(), Some("  download: 50%"));
        assert_eq!(shown("@@DS {\"ev\":\"error\",\"text\":\"no space\"}", &mut last).as_deref(), Some("ERROR: no space"));
        assert_eq!(shown("@@DS {\"ev\":\"step\",\"id\":\"apply\"}", &mut last), None);
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_failed_download_leaves_no_mark() {
        let d = std::env::temp_dir().join(format!("des-release-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(d.join("port")).unwrap();
        fs::create_dir_all(d.join("setup")).unwrap();
        fs::write(d.join("setup/run.py"), "").unwrap();
        assert!(applies(&d));
        let before = SystemTime::now() - std::time::Duration::from_secs(2);
        for (ok, fresh, touched, left) in [(false, true, false, false), (false, false, false, true), (false, true, true, true), (true, true, false, true)] {
            let _ = fs::remove_file(d.join("update_pending.txt"));
            fs::write(mark(&d), "").unwrap();
            if touched {
                fs::write(d.join("update_pending.txt"), "").unwrap();
            }
            settle(&d, ok, fresh, before);
            assert_eq!(pending(&d), left, "{ok} {fresh} {touched}");
        }
        fs::create_dir_all(d.join(".git")).unwrap();
        assert!(!applies(&d));
        fs::remove_dir_all(&d).unwrap();
    }
}
