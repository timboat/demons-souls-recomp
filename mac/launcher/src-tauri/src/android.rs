//! The Android page (Windows): what the page needs to know before and between runs. Is the game's setup done, is
//! there a phone on the cable (adb), what the first install would download. The install itself is a run of
//! setup/run.py `android` through setup.rs (same job runner and protocol; its events come as android-event,
//! android-line and android-exit so the Setup view never sees them).

use serde::Serialize;
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::time::{Duration, Instant};

/// The tested NDK (android/env.sh's DES_NDK_V): where its presence says the tools are there.
const NDK_V: &str = "28.2.13676358";

#[derive(Serialize, Debug, Clone, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct Device {
    pub serial: String,
    /// device | unauthorized | offline | authorizing | ... (adb's word)
    pub state: String,
    /// The model name adb reports ("Pixel 10 Pro XL"), else the serial.
    pub model: String,
}

/// `adb devices -l`: one device per line after the header; daemon chatter and blank lines are skipped.
pub fn parse_devices(text: &str) -> Vec<Device> {
    let mut out = Vec::new();
    let mut seen_header = false;
    for line in text.lines() {
        let l = line.trim();
        if l.starts_with("List of devices") {
            seen_header = true;
            continue;
        }
        if !seen_header || l.is_empty() || l.starts_with('*') {
            continue;
        }
        let mut it = l.split_whitespace();
        let (Some(serial), Some(state)) = (it.next(), it.next()) else { continue };
        // "no permissions (user in plugdev group; ...)" is a state of several words
        let model = l
            .split_whitespace()
            .find_map(|w| w.strip_prefix("model:"))
            .map(|m| m.replace('_', " "))
            .unwrap_or_else(|| serial.to_string());
        out.push(Device { serial: serial.to_string(), state: state.to_string(), model });
    }
    out
}

/// adb.exe: a debug build's DS_FAKE_ADB, the kit's own SDK, Android Studio's, then PATH.
pub fn find_adb(root: &Path) -> Option<PathBuf> {
    #[cfg(debug_assertions)]
    if let Some(p) = std::env::var_os("DS_FAKE_ADB").map(PathBuf::from).filter(|p| p.is_file()) {
        return Some(p);
    }
    let mut c = vec![root.join("deps").join("android").join("sdk").join("platform-tools").join("adb.exe")];
    if let Some(l) = std::env::var_os("LOCALAPPDATA") {
        c.push(PathBuf::from(l).join("Android").join("Sdk").join("platform-tools").join("adb.exe"));
    }
    if let Some(p) = std::env::var_os("PATH") {
        c.extend(std::env::split_paths(&p).map(|d| d.join("adb.exe")));
    }
    c.into_iter().find(|p| p.is_file())
}

/// The kit has been through the normal setup: the lifted code and the game files (android/setup.sh's first check).
pub fn kit_ready(root: &Path) -> bool {
    root.join("port").join(".lifted").is_file() && root.join("game").join("PS3_GAME").join("USRDIR").join("EBOOT.elf").is_file()
}

fn ndk_there(sdk: &Path) -> bool {
    sdk.join("ndk").join(NDK_V).join("build").join("cmake").join("android.toolchain.cmake").is_file()
}

/// The first install downloads the tools: the folder's own SDK (or the older Android Studio one) has no NDK yet.
pub fn needs_tools(root: &Path) -> bool {
    if ndk_there(&root.join("deps").join("android").join("sdk")) {
        return false;
    }
    // an SDK an earlier setup made in Android Studio's place is used when the folder has none
    if !root.join("deps").join("android").join("sdk").is_dir() {
        if let Some(l) = std::env::var_os("LOCALAPPDATA") {
            if ndk_there(&PathBuf::from(l).join("Android").join("Sdk")) {
                return false;
            }
        }
    }
    true
}

pub fn apk_built(root: &Path) -> bool {
    root.join("android").join("app").join("build").join("outputs").join("apk").join("debug").join("app-debug.apk").is_file()
}

/// Run adb with a time limit (a stuck daemon must not hang the page): its stdout, or None.
fn adb_out(adb: &Path, args: &[&str], limit: Duration) -> Option<String> {
    let mut cmd = crate::platform::command(adb);
    cmd.args(args).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::null());
    crate::no_console(&mut cmd);
    let mut child = cmd.spawn().ok()?;
    let mut out = child.stdout.take()?;
    let reader = std::thread::spawn(move || {
        let mut s = String::new();
        let _ = std::io::Read::read_to_string(&mut out, &mut s);
        s
    });
    let start = Instant::now();
    loop {
        match child.try_wait() {
            Ok(Some(_)) => break,
            Ok(None) if start.elapsed() < limit => std::thread::sleep(Duration::from_millis(50)),
            _ => {
                let _ = child.kill();
                let _ = child.wait();
                break;
            }
        }
    }
    reader.join().ok()
}

#[derive(Serialize, Default)]
#[serde(rename_all = "camelCase")]
pub struct AndroidStatus {
    /// The page works here (Windows; a debug build with the fake backend).
    pub supported: bool,
    pub kit: bool,
    /// The normal setup is done in the kit.
    pub kit_ready: bool,
    pub adb: Option<String>,
    pub devices: Vec<Device>,
    /// The app is built already (a second install only copies).
    pub apk_built: bool,
    /// The first install downloads the Android tools (about 1.5 GB).
    pub needs_tools: bool,
}

#[tauri::command]
pub async fn android_status() -> AndroidStatus {
    tauri::async_runtime::spawn_blocking(|| {
        let st = crate::load_settings_file();
        let supported = cfg!(windows) || (cfg!(debug_assertions) && std::env::var_os("DS_BACKEND_CMD").is_some());
        let Some(root) = crate::setup::kit_root(&st) else { return AndroidStatus { supported, ..Default::default() } };
        let adb = find_adb(&root);
        let devices = adb
            .as_deref()
            .and_then(|a| adb_out(a, &["devices", "-l"], Duration::from_secs(8)))
            .map(|t| parse_devices(&t))
            .unwrap_or_default();
        AndroidStatus {
            supported,
            kit: true,
            kit_ready: kit_ready(&root),
            adb: adb.map(|p| crate::s(&p)),
            devices,
            apk_built: apk_built(&root),
            needs_tools: needs_tools(&root),
        }
    })
    .await
    .unwrap_or_default()
}

/// A serial as adb prints it: letters, digits and . _ : - only (it goes into ANDROID_SERIAL and the command line).
pub fn serial_ok(s: &str) -> bool {
    !s.is_empty() && s.len() <= 80 && s.chars().all(|c| c.is_ascii_alphanumeric() || "._:-".contains(c))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn devices_with_models_and_states() {
        let t = "* daemon not running; starting now at tcp:5037\n* daemon started successfully\nList of devices attached\n\
a60cdc6f               device usb:1-2 product:thor model:AYN_Thor_Max device:thor transport_id:3\n\
R5CT123                unauthorized usb:1-3 transport_id:4\n\
emulator-5554          offline\n\n";
        let d = parse_devices(t);
        assert_eq!(d.len(), 3);
        assert_eq!((d[0].serial.as_str(), d[0].state.as_str(), d[0].model.as_str()), ("a60cdc6f", "device", "AYN Thor Max"));
        assert_eq!((d[1].state.as_str(), d[1].model.as_str()), ("unauthorized", "R5CT123"));
        assert_eq!(d[2].state, "offline");
    }

    #[test]
    fn no_devices_and_chatter_before_the_header() {
        assert!(parse_devices("List of devices attached\n\n").is_empty());
        assert!(parse_devices("adb: error: nothing\nabc device\n").is_empty());
        assert!(parse_devices("").is_empty());
    }

    #[test]
    fn serials() {
        assert!(serial_ok("a60cdc6f") && serial_ok("192.168.1.5:5555") && serial_ok("emulator-5554"));
        assert!(!serial_ok("") && !serial_ok("a b") && !serial_ok("x;rm") && !serial_ok("a\"b"));
    }

    #[test]
    fn tools_and_readiness_from_disk() {
        let d = std::env::temp_dir().join(format!("ds-android-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        assert!(!kit_ready(&d));
        std::fs::create_dir_all(d.join("port")).unwrap();
        std::fs::write(d.join("port/.lifted"), b"").unwrap();
        assert!(!kit_ready(&d));
        std::fs::create_dir_all(d.join("game/PS3_GAME/USRDIR")).unwrap();
        std::fs::write(d.join("game/PS3_GAME/USRDIR/EBOOT.elf"), b"").unwrap();
        assert!(kit_ready(&d));
        // the folder's own SDK exists without the NDK: tools are still needed (Android Studio's is not looked at)
        std::fs::create_dir_all(d.join("deps/android/sdk")).unwrap();
        assert!(needs_tools(&d));
        let tc = d.join("deps/android/sdk/ndk").join(NDK_V).join("build/cmake");
        std::fs::create_dir_all(&tc).unwrap();
        std::fs::write(tc.join("android.toolchain.cmake"), b"").unwrap();
        assert!(!needs_tools(&d));
        assert!(!apk_built(&d));
        let _ = std::fs::remove_dir_all(&d);
    }
}
