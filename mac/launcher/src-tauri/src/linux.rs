//! Native Linux only: what linux/native/launcher.py did and this launcher takes over. Its settings
//! (read once, when this one has none yet), the Steam entry (linux/native/steam.py makes it: it runs
//! launcher.py --steam, which opens this launcher), and what a Steam Deck needs.

use crate::Settings;
use serde_json::Value;
use std::path::{Path, PathBuf};

/// A Steam Deck (LCD or OLED), as linux/native/play.sh tells it.
pub fn is_deck() -> bool {
    let id = |f: &str| std::fs::read_to_string(format!("/sys/class/dmi/id/{f}")).unwrap_or_default().trim().to_string();
    id("board_vendor") == "Valve" && matches!(id("product_name").as_str(), "Jupiter" | "Galileo")
}

/// Game Mode: gamescope has one window and no other program beside it.
pub fn game_mode() -> bool {
    std::env::var("XDG_CURRENT_DESKTOP").is_ok_and(|d| d.eq_ignore_ascii_case("gamescope"))
}

fn py_settings_path() -> PathBuf {
    let conf = std::env::var_os("XDG_CONFIG_HOME").filter(|v| !v.is_empty()).map(PathBuf::from);
    conf.unwrap_or_else(|| crate::platform::home().join(".config")).join("demons-souls-recomp/linux-launcher.json")
}

/// The settings a start without a launcher.json begins with: launcher.py's when it has some.
pub fn first_settings() -> Settings {
    let mut s = Settings::default();
    if is_deck() {
        s.window_mode = "borderless".into();
    }
    if let Some(v) = std::fs::read_to_string(py_settings_path()).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok()) {
        take_over(&v, &mut s);
    }
    s
}

/// launcher.py's settings (linux-launcher.json) as this launcher's. A key that is missing or has
/// another type leaves the default.
pub fn take_over(v: &Value, s: &mut Settings) {
    let text = |k: &str| v[k].as_str().map(str::to_string);
    let flag = |k: &str, to: &mut bool| {
        if let Some(b) = v[k].as_bool() {
            *to = b;
        }
    };
    flag("movies", &mut s.movies);
    flag("async_shaders", &mut s.async_shaders);
    flag("skip_intro", &mut s.skip_intro);
    flag("omniroll", &mut s.omniroll);
    flag("mana", &mut s.mana_regen);
    flag("god", &mut s.god_mode);
    flag("easy", &mut s.easy_mode);
    let from_menu = |k: &str| v["menu_play"].as_array().is_some_and(|a| a.iter().any(|x| x == k));
    s.menu_play = [("god", "godMode"), ("easy", "easyMode"), ("omniroll", "omniroll"), ("mana", "manaRegen")].iter().filter(|p| from_menu(p.0)).map(|p| p.1.into()).collect();
    if let Some(full) = v["fullscreen"].as_bool() {
        s.window_mode = if full { "borderless" } else { "windowed" }.into();
    }
    // the same values in both, 'off' = not set
    let take = |k: &str, to: &mut String| {
        if let Some(t) = text(k) {
            *to = if t == "off" { String::new() } else { t };
        }
    };
    take("fps", &mut s.fps);
    take("game", &mut s.game_copy);
    take("br_souls", &mut s.br_souls);
    take("name", &mut s.char_name);
    take("gpu_clock", &mut s.gpu_clock);
    take("coop_join", &mut s.coop_join);
    take("language", &mut s.game_lang);
    take("res_scale", &mut s.res_scale);
    take("win_size", &mut s.window_size);
    take("upscale", &mut s.scale_filter);
    take("pic_aa", &mut s.aa);
    take("pic_grade", &mut s.lut_preset);
    if let Some(c) = text("coop") {
        s.coop = c;
    }
    if text("random_hp").as_deref() == Some("own") {
        s.random_hp = "own".into();
    }
    // its default is play.sh's (the picture fills the window), "" is a letterbox here
    if let Some(a) = text("aspect") {
        s.aspect = match a.as_str() {
            "letterbox" => String::new(),
            "crop" => "crop".into(),
            _ => "stretch".into(),
        };
    }
    let number = |k: &str| text(k).and_then(|t| t.parse::<f32>().ok());
    for (k, to) in [("pic_sharpen", &mut s.sharpen), ("pic_vibrance", &mut s.vibrance), ("pic_contrast", &mut s.contrast), ("pic_vignette", &mut s.vignette), ("pic_grain", &mut s.grain)] {
        if let Some(n) = number(k) {
            *to = n;
        }
    }
    if let Some(n) = number("pic_aniso") {
        s.aniso = n as u32;
    }
}

/// Steam's folder. ~/.steam/root is Steam's own link to it.
pub fn steam_root(home: &Path) -> PathBuf {
    let dirs = [".steam/root", ".local/share/Steam", ".steam/steam", ".var/app/com.valvesoftware.Steam/data/Steam"];
    dirs.iter().map(|d| home.join(d)).find(|d| d.join("userdata").is_dir()).unwrap_or_else(|| home.join(dirs[1]))
}

/// The program the Steam entry runs (steam.py's LAUNCHER).
pub fn steam_exe(port: &Path) -> PathBuf {
    port.join("linux/native/launcher.py")
}

/// steam.py add: the entry and its artwork, in every Steam account. Steam must be closed.
pub fn steam_add(port: &Path) -> Result<(), String> {
    let mut cmd = crate::platform::command("python3");
    cmd.arg(port.join("linux/native/steam.py")).arg("add").current_dir(port).stdin(std::process::Stdio::null());
    let out = cmd.output().map_err(|e| format!("python3: {e}"))?;
    if out.status.success() {
        return Ok(());
    }
    let err = String::from_utf8_lossy(&out.stderr).into_owned();
    Err(err.lines().rev().find(|l| !l.trim().is_empty()).unwrap_or("steam.py failed").to_string())
}

/// `v` without the parts that lie in the AppImage's mounted folder; None when nothing is left.
fn outside(v: &str, appdir: &str) -> Option<String> {
    let kept: Vec<&str> = v.split(':').filter(|p| !p.is_empty() && !p.starts_with(appdir)).collect();
    (!kept.is_empty()).then(|| kept.join(":"))
}

/// The AppImage's start script points the library, GTK and Python paths into itself. What this
/// launcher starts (the game, Python, git, xdg-open) must not get those: it would load the
/// AppImage's older libraries. (name, new value; None = removed)
pub fn clean_env(vars: impl Iterator<Item = (String, String)>, appdir: &str) -> Vec<(String, Option<String>)> {
    const OWN: [&str; 8] = ["APPDIR", "APPIMAGE", "ARGV0", "OWD", "APPIMAGE_GTK_THEME", "GTK_THEME", "GTK_IM_MODULE_FILE", "PYTHONDONTWRITEBYTECODE"];
    vars.filter_map(|(k, v)| {
        if OWN.contains(&k.as_str()) {
            return Some((k, None));
        }
        (!appdir.is_empty() && v.contains(appdir)).then(|| {
            let v = outside(&v, appdir);
            (k, v)
        })
    })
    .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_old_launchers_settings_are_taken_over() {
        let v: Value = serde_json::from_str(
            r#"{"fps":"unlimited","game":"bossrush","br_souls":"5","random_hp":"match","name":"Ann","fullscreen":true,"movies":false,
                "async_shaders":false,"god":true,"menu_play":["god"],"gpu_clock":"1100","coop":"join","coop_join":"amber-tiger-lake-moon","language":"fr",
                "pic_aa":"smaa","pic_sharpen":"0.50","pic_contrast":"off","pic_aniso":"8","res_scale":"1.5","win_size":"off","aspect":"off","upscale":"nearest"}"#,
        )
        .unwrap();
        let mut s = Settings::default();
        take_over(&v, &mut s);
        assert_eq!((s.fps.as_str(), s.game_copy.as_str(), s.br_souls.as_str(), s.char_name.as_str()), ("unlimited", "bossrush", "5", "Ann"));
        assert_eq!((s.window_mode.as_str(), s.movies, s.async_shaders, s.god_mode, s.easy_mode), ("borderless", false, false, true, false));
        assert_eq!(s.menu_play, ["godMode"]);
        assert_eq!((s.gpu_clock.as_str(), s.coop.as_str(), s.coop_join.as_str(), s.game_lang.as_str()), ("1100", "join", "amber-tiger-lake-moon", "fr"));
        assert_eq!((s.aa.as_str(), s.sharpen, s.contrast, s.aniso), ("smaa", 0.5, 1.0, 8));
        assert_eq!((s.res_scale.as_str(), s.window_size.as_str(), s.aspect.as_str(), s.scale_filter.as_str(), s.random_hp.as_str()), ("1.5", "", "stretch", "nearest", ""));
    }

    #[test]
    fn a_damaged_file_leaves_the_defaults() {
        let mut s = Settings::default();
        take_over(&serde_json::json!({"fps": 60, "movies": "yes", "pic_sharpen": "x"}), &mut s);
        assert_eq!((s.fps.as_str(), s.movies, s.sharpen), ("60", true, 0.0));
    }

    #[test]
    fn children_do_not_get_the_appimages_paths() {
        let vars = [("LD_LIBRARY_PATH", "/tmp/.mount_x/usr/lib:/opt/a"), ("PYTHONHOME", "/tmp/.mount_x/usr/"), ("HOME", "/home/u"), ("GTK_THEME", "Adwaita:light"), ("XDG_DATA_DIRS", "/tmp/.mount_x/usr/share:/usr/share:")];
        let got = clean_env(vars.iter().map(|(k, v)| (k.to_string(), v.to_string())), "/tmp/.mount_x");
        let want = [("LD_LIBRARY_PATH", Some("/opt/a")), ("PYTHONHOME", None), ("GTK_THEME", None), ("XDG_DATA_DIRS", Some("/usr/share"))];
        assert_eq!(got, want.map(|(k, v)| (k.to_string(), v.map(str::to_string))));
    }
}
