//! `menu_settings.ini` in the port folder: what the player changed in the game's own Settings menu (NOTES 497,
//! project/ds_settings_model.h sections 3 and 5). The game writes `VARIABLE=value;was[;mark;prev][;direct]`, `was` being
//! what this launcher had given it then; `direct` = that run was started by hand, so `was` says nothing here and the
//! value is taken whatever it is. While no game runs, a line whose `was` is still the launcher's own choice
//! goes into the settings, and the line goes; when the player has changed the setting here since, the line goes too.
//! A line with a mark (a value on trial), one this launcher has no setting for, and one the extra variables
//! decide stay in the file: the game applies them itself at its next start.
//!
//! The values are compared in the model's one spelling (`canon`), which must give the same texts as its canon().

use crate::launcher_ini::{self, PICS};
use crate::platform::Os;
use crate::Settings;
use std::collections::BTreeMap;

pub const FILE: &str = "menu_settings.ini";

/// The gameplay options (variable, setting as the page names it). One that is on only because the player turned it on
/// in the game's menu is in Settings::menu_play: the menu does not have them in boss rush and co-op, so Play leaves
/// them out there (`withheld`). Changed in the launcher, it is the launcher's own again (main.ts bindCheck).
const PLAY: [(&str, &str); 4] = [("DES_GOD", "godMode"), ("DES_EASY", "easyMode"), ("DES_OMNIROLL", "omniroll"), ("DES_MANA_REGEN", "manaRegen")];

/// The variables Play must not give this start (`env`: boss rush or co-op, by the model's play_locked()).
pub fn withheld(s: &Settings, env: &[(String, String)]) -> Vec<&'static str> {
    let first = |k: &str| env.iter().rev().find(|(x, _)| x == k).and_then(|(_, v)| v.chars().next());
    if first("DES_BOSS_RUSH").is_none_or(|c| c == '0') && !first("DES_COOP").is_some_and(|c| "hHgGjJ".contains(c)) {
        return Vec::new();
    }
    let extra = crate::parse_env_lines(&s.extra_env);
    PLAY.iter().filter(|(var, name)| s.menu_play.iter().any(|m| m == name) && !extra.iter().any(|(k, _)| k.eq_ignore_ascii_case(var))).map(|p| p.0).collect()
}

/// The variable of a menu row that can be this launcher's setting, by system.
fn known(os: Os, var: &str) -> bool {
    match var {
        "DES_FPS" | "DES_RES_SCALE" | "AUDIO_MUTE" | "DES_GOD" | "DES_EASY" | "DES_OMNIROLL" | "DES_MANA_REGEN" | "PS3_AA" | "PS3_SHARPEN"
        | "PS3_ANISO" | "PS3_LUT_PRESET" | "PS3_VIBRANCE" | "PS3_CONTRAST" | "PS3_VIGNETTE" | "PS3_GRAIN" => true,
        "PS3_WINDOW_MODE" => os == Os::Mac,
        "DES_FULLSCREEN" | "DES_ASPECT" => os != Os::Mac,
        "DES_HDR" => os == Os::Windows,
        // the Windows page has no mouse speed
        "PS3_MOUSE_SENS" => os != Os::Windows,
        _ => false,
    }
}

fn number(s: &str) -> Option<f64> {
    s.parse::<f64>().ok().filter(|v| v.is_finite())
}

/// C's "%.4g" for 0.05 to 10.
fn g4(v: f64) -> String {
    let t = format!("{:.*}", if v < 0.1 { 5 } else if v < 1.0 { 4 } else if v < 10.0 { 3 } else { 2 }, v);
    t.trim_end_matches('0').trim_end_matches('.').to_string()
}

/// The internal resolution in twelfths of 1280 x 720 (the model's res_twelfths).
fn twelfths(s: &str) -> i64 {
    if s.is_empty() {
        return 12;
    }
    let end = s.find(|c: char| !(c.is_ascii_digit() || c == '.')).unwrap_or(s.len());
    let Some(mut v) = number(&s[..end]) else { return 12 };
    let mut rest = &s[end..];
    if let Some(r) = rest.strip_prefix('p') {
        v /= 720.0;
        rest = r;
    } else if rest.is_empty() && v >= 100.0 {
        v /= 720.0;
    } else if let Some(r) = rest.strip_prefix('/') {
        let e = r.find(|c: char| !(c.is_ascii_digit() || c == '.')).unwrap_or(r.len());
        match number(&r[..e]) {
            Some(d) if d != 0.0 => v /= d,
            _ => return 12,
        }
        rest = &r[e..];
    }
    if !rest.strip_prefix('x').unwrap_or(rest).is_empty() || v <= 0.0 {
        return 12;
    }
    ((v.min(4.0) * 12.0 + 0.5) as i64).clamp(6, 48)
}

fn slider(s: &str, neutral: f64, lo: f64, hi: f64) -> String {
    match number(s).map(|v| v.clamp(lo, hi)) {
        Some(v) if (v - neutral).abs() >= 0.005 => format!("{v:.2}"),
        _ => String::new(),
    }
}

/// The model's canon(): one spelling per value; "" = not set. `raw` as the launcher or the file has it.
pub fn canon(os: Os, var: &str, raw: &str) -> String {
    let s = raw.trim().to_ascii_lowercase();
    let s = s.as_str();
    let one_of = |vals: &[&str]| if vals.contains(&s) { s.to_string() } else { String::new() };
    match var {
        "PS3_WINDOW_MODE" => if matches!(s, "fullscreen" | "borderless") { "fullscreen".into() } else { String::new() },
        "DES_FULLSCREEN" | "DES_EASY" | "DES_GOD" | "DES_MANA_REGEN" | "DES_OMNIROLL" => if s.starts_with('1') { "1".into() } else { "0".into() },
        "DES_RES_SCALE" => {
            let q = twelfths(s).max(if os == Os::Mac { 12 } else { 0 });
            match q {
                12 => String::new(),
                8 => "0.6667".into(),
                _ => g4(q as f64 / 12.0),
            }
        }
        "DES_ASPECT" => match s {
            "stretch" | "wide" | "squeeze" | "1" => "stretch",
            "crop" | "fill" | "full" | "cover" | "zoom" | "2" => "crop",
            "letterbox" | "fit" | "bars" | "pillarbox" | "0" => "letterbox",
            _ if os == Os::Linux => "stretch",
            _ => "letterbox",
        }
        .into(),
        "DES_FPS" => match number(s) {
            _ if s == "unlimited" => s.into(),
            Some(v) if v == v.floor() && (30.0..=240.0).contains(&v) => format!("{v:.0}"),
            _ if os == Os::Windows => "auto".into(),
            _ => "60".into(),
        },
        "PS3_AA" => one_of(&["fxaa", "smaa"]),
        "PS3_LUT_PRESET" => one_of(&["warm", "cool", "film", "vivid", "file"]),
        "PS3_SHARPEN" | "PS3_VIGNETTE" | "PS3_GRAIN" => slider(s, 0.0, 0.0, 1.0),
        "PS3_VIBRANCE" => slider(s, 0.0, -1.0, 1.0),
        "PS3_CONTRAST" => slider(s, 1.0, 0.5, 1.5),
        "PS3_ANISO" => {
            let n: i64 = s.chars().take_while(char::is_ascii_digit).collect::<String>().parse().unwrap_or(0);
            if n <= 1 { String::new() } else { n.min(16).to_string() }
        }
        "DES_HDR" => match number(s) {
            _ if s.is_empty() || s.starts_with('0') || s == "off" => String::new(),
            _ if s == "force" => s.into(),
            Some(v) if (80.0..=600.0).contains(&v) => format!("{v:.0}"),
            _ => "200".into(),
        },
        "AUDIO_MUTE" => if raw.is_empty() { String::new() } else { "1".into() },
        "PS3_MOUSE_SENS" => match number(s) {
            Some(v) if v > 0.0 => g4(v.clamp(0.05, 10.0)),
            _ => "1".into(),
        },
        _ => s.into(),
    }
}

/// The value into the launcher's setting. False: the launcher's window has no such choice.
fn take(os: Os, var: &str, v: &str, s: &mut Settings) -> bool {
    // the steps the pictures' lists have (launcher.ini keeps only those)
    let step = |neutral: f32| -> Option<f32> {
        let vals = PICS.iter().find(|p| p.1 == var)?.2;
        if v.is_empty() { Some(neutral) } else { vals.contains(&Some(v)).then(|| v.parse().ok()).flatten() }
    };
    if let Some((_, name)) = PLAY.iter().find(|p| p.0 == var) {
        let to = match var {
            "DES_GOD" => &mut s.god_mode,
            "DES_EASY" => &mut s.easy_mode,
            "DES_OMNIROLL" => &mut s.omniroll,
            _ => &mut s.mana_regen,
        };
        let on = v == "1";
        if on != *to {
            s.menu_play.retain(|m| m != name);
            if on {
                s.menu_play.push(name.to_string());
            }
        }
        *to = on;
        return true;
    }
    let f = |to: &mut f32, neutral: f32| step(neutral).map(|x| *to = x).is_some();
    match var {
        "PS3_SHARPEN" => return f(&mut s.sharpen, 0.0),
        "PS3_VIBRANCE" => return f(&mut s.vibrance, 0.0),
        "PS3_CONTRAST" => return f(&mut s.contrast, 1.0),
        "PS3_VIGNETTE" => return f(&mut s.vignette, 0.0),
        "PS3_GRAIN" => return f(&mut s.grain, 0.0),
        "PS3_ANISO" => match v.parse::<u32>() {
            Ok(n) if matches!(n, 2 | 4 | 8 | 16) => s.aniso = n,
            Err(_) => s.aniso = 0,
            _ => return false,
        },
        "PS3_AA" => s.aa = v.into(),
        // no preset would bring the player's own LUT file back, not "off"
        "PS3_LUT_PRESET" if v.is_empty() && !s.lut_path.trim().is_empty() => return false,
        "PS3_LUT_PRESET" if v != "file" => s.lut_preset = v.into(),
        "DES_HDR" if matches!(v, "" | "200" | "300" | "120") => s.hdr = v.into(),
        "AUDIO_MUTE" => s.audio_mute = !v.is_empty(),
        "PS3_MOUSE_SENS" => s.mouse_sens = v.parse().unwrap_or(1.0),
        "DES_FULLSCREEN" => s.window_mode = if v == "1" { "borderless" } else { "windowed" }.into(),
        "PS3_WINDOW_MODE" => s.window_mode = if v == "fullscreen" { "fullscreen" } else { "windowed" }.into(),
        "DES_ASPECT" => s.aspect = if v == "letterbox" { "" } else { v }.into(),
        "DES_RES_SCALE" => {
            let offered: &[&str] = if os == Os::Mac { &["", "1.5", "2", "3"] } else { &["", "0.5", "0.6667", "1.25", "1.5", "2", "3", "4"] };
            if !offered.contains(&v) {
                return false;
            }
            s.res_scale = v.into();
        }
        "DES_FPS" => match (os, v) {
            (_, "30" | "60") | (Os::Windows, "auto" | "50" | "unlimited") | (Os::Linux, "unlimited") => s.fps = v.into(),
            (Os::Windows, _) => match v.parse::<u32>() {
                Ok(n) if (31..=240).contains(&n) => {
                    s.fps = "custom".into();
                    s.custom_fps = n;
                }
                _ => return false,
            },
            _ => return false,
        },
        _ => return false,
    }
    true
}

/// What Play gives the game with these settings, as variables, and the names the player's extra variables set.
/// Windows: launcher.ini's choices (`ini`), as `windows_play_env` has them, without the language's.
pub struct Own {
    pub env: BTreeMap<String, String>,
    pub extra: Vec<String>,
}

impl Own {
    pub fn new(launch: Vec<(String, String)>, extra_env: &[(String, String)], ini: Option<&launcher_ini::Ini>) -> Own {
        let mut env: BTreeMap<String, String> = launch.into_iter().collect();
        for (k, v) in ini.map(|i| launcher_ini::game_env(i, &[])).unwrap_or_default() {
            match v {
                Some(v) => env.insert(k, v),
                None => env.remove(&k),
            };
        }
        Own { env, extra: extra_env.iter().map(|(k, _)| k.to_ascii_uppercase()).collect() }
    }

    /// The model's launcher_raw().
    fn raw(&self, os: Os, var: &str) -> String {
        let c = canon(os, var, self.env.get(var).map(String::as_str).unwrap_or(""));
        if var == "PS3_LUT_PRESET" && c.is_empty() && self.env.get("PS3_LUT").is_some_and(|v| !v.is_empty()) {
            return "file".into();
        }
        c
    }

    /// An extra variable decides this one: the launcher's setting does not reach the game.
    fn forced(&self, var: &str) -> bool {
        let also: &[&str] = match var {
            "DES_RES_SCALE" => &["LD_RES_SCALE"],
            "DES_ASPECT" => &["LD_ASPECT", "PS3RECOMP_VK_LETTERBOX"],
            "PS3_ANISO" => &["LD_ANISO"],
            _ => &[],
        };
        self.extra.iter().any(|k| k == var || also.contains(&k.as_str()))
    }
}

/// (the variable, the rest) of a line that is a menu row's.
fn parts(line: &str) -> Option<(&str, Vec<&str>)> {
    let (var, rest) = line.trim_start_matches('\u{feff}').trim_end().split_once('=')?;
    if var.is_empty() || var == "pid" || !var.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') {
        return None;
    }
    let p: Vec<&str> = rest.split(';').collect();
    (p.len() >= 2).then_some((var, p))
}

/// Takes the file's lines into `s`. None: nothing to do. Some("") = no line is left: the file can go; else its new
/// text. Only while no game runs (the caller looks).
pub fn absorb(os: Os, text: &str, own: &Own, s: &mut Settings) -> Option<String> {
    // of a variable's lines the last one counts, as in the game
    let last: BTreeMap<&str, Vec<&str>> = text.lines().filter_map(parts).collect();
    let mut gone = Vec::new();
    for (var, p) in &last {
        let marked = p.len() > 2 && matches!(p[2], "new" | "started");
        if !known(os, var) || marked || own.forced(var) || p[1].trim() == "file" {
            continue;
        }
        let (value, was) = (canon(os, var, p[0]), canon(os, var, p[1]));
        // 100% against another speed in the controls file: at 1.0 Play may leave the variable out
        if *var == "PS3_MOUSE_SENS" && value == "1" && was == "1" {
            continue;
        }
        let direct = p.len() > 2 && p.last() == Some(&"direct");
        if (!direct && own.raw(os, var) != was) || take(os, var, &value, s) {
            gone.push(*var);
        }
    }
    if gone.is_empty() {
        return None;
    }
    let keep: Vec<&str> = text.lines().filter(|l| parts(l).is_none_or(|(v, _)| !gone.contains(&v))).collect();
    if !keep.iter().any(|l| parts(l).is_some()) {
        return Some(String::new());
    }
    Some(keep.join("\n") + "\n")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn own(vars: &[(&str, &str)]) -> Own {
        Own::new(vars.iter().map(|(k, v)| (k.to_string(), v.to_string())).collect(), &[], None)
    }

    #[test]
    fn a_line_is_taken_while_the_launchers_own_choice_stands() {
        let mut s = Settings { aa: "fxaa".into(), ..Default::default() };
        let text = "# c\npid=77\nPS3_AA=smaa;fxaa\nPS3_SHARPEN=0.50;\nDES_GOD=1;0\n";
        assert_eq!(absorb(Os::Windows, text, &own(&[("PS3_AA", "fxaa")]), &mut s).as_deref(), Some(""));
        assert_eq!((s.aa.as_str(), s.sharpen, s.god_mode), ("smaa", 0.5, true));
        // changed in the launcher since: its choice stands and the line goes
        let mut s = Settings { aa: String::new(), ..Default::default() };
        assert_eq!(absorb(Os::Mac, "PS3_AA=smaa;fxaa\r\n", &own(&[]), &mut s).as_deref(), Some(""));
        assert_eq!(s.aa, "");
        // an empty value: not set
        let mut s = Settings { aniso: 16, contrast: 1.2, vibrance: 0.25, ..Default::default() };
        let o = own(&[("PS3_ANISO", "16"), ("PS3_CONTRAST", "1.20"), ("PS3_VIBRANCE", "0.25")]);
        assert!(absorb(Os::Linux, "PS3_ANISO=;16\nPS3_CONTRAST=;1.20\nPS3_VIBRANCE=-0.50;0.25\n", &o, &mut s).is_some());
        assert_eq!((s.aniso, s.contrast, s.vibrance), (0, 1.0, -0.5));
    }

    #[test]
    fn trials_unknown_and_forced_lines_stay_as_they_are() {
        let mut s = Settings::default();
        let text = "# c\npid=0\nDES_RES_SCALE=2;;new;\nDES_HDR=200;;started;\nFUTURE=1;0\nPS3_LUT_PRESET=warm;file\nDES_FPS=30;auto\nPS3_AA=fxaa;\n";
        let mut o = own(&[]);
        o.extra.push("DES_FPS".into());
        let left = absorb(Os::Windows, text, &o, &mut s).unwrap();
        assert_eq!(left, text.replace("PS3_AA=fxaa;\n", ""));
        assert_eq!((s.res_scale.as_str(), s.hdr.as_str(), s.aa.as_str(), s.fps.as_str()), ("", "", "fxaa", "60"));
        // nothing left that can be taken: the file is not written again
        assert_eq!(absorb(Os::Windows, &left, &o, &mut s), None);
        // a trial stays even when the launcher's choice is another one now: the game judges it
        assert_eq!(absorb(Os::Windows, "DES_RES_SCALE=2;1.5;started;1.5\n", &own(&[]), &mut s), None);
        // a value no choice of the window shows, and a row the system's page does not have
        assert_eq!(absorb(Os::Mac, "DES_RES_SCALE=1.25;\nDES_FPS=72;60\nDES_FULLSCREEN=1;0\n", &own(&[]), &mut s), None);
        assert_eq!(absorb(Os::Windows, "PS3_MOUSE_SENS=2;1\n", &own(&[]), &mut s), None);
        assert_eq!(absorb(Os::Linux, "DES_ASPECT=crop;stretch\n", &Own { extra: vec!["LD_ASPECT".into()], ..own(&[]) }, &mut s), None);
    }

    #[test]
    fn a_line_of_a_start_by_hand_is_taken_whatever_was_is() {
        let mut s = Settings { aa: "fxaa".into(), ..Default::default() };
        let fxaa = own(&[("PS3_AA", "fxaa")]);
        assert_eq!(absorb(Os::Windows, "PS3_AA=smaa;;direct\r\nDES_FPS=auto;60;direct\n", &fxaa, &mut s).as_deref(), Some(""));
        assert_eq!((s.aa.as_str(), s.fps.as_str()), ("smaa", "auto"));
        // a trial, a choice the window does not have, a LUT file and an extra variable: as for any other line
        let text = "PS3_ANISO=16;;new;;direct\nDES_RES_SCALE=2;;started;1.5;direct\nPS3_VIBRANCE=0.37;;direct\nPS3_LUT_PRESET=warm;file;direct\nPS3_GRAIN=0.25;;direct\n";
        let o = Own { extra: vec!["PS3_GRAIN".into()], ..own(&[]) };
        assert_eq!(absorb(Os::Windows, text, &o, &mut s), None);
        // "off" cannot be said beside a LUT file of the launcher's
        let mut s = Settings { lut_path: "a.png".into(), ..Default::default() };
        assert_eq!(absorb(Os::Mac, "PS3_LUT_PRESET=;warm;direct\n", &own(&[("PS3_LUT", "a.png")]), &mut s), None);
        assert_eq!(absorb(Os::Mac, "PS3_LUT_PRESET=film;;direct\n", &own(&[("PS3_LUT", "a.png")]), &mut s).as_deref(), Some(""));
        assert_eq!(s.lut_preset, "film");
    }

    /// The table the game's start rule is tested with too (test_settings_model.cpp).
    #[test]
    fn the_shared_table_of_starts() {
        let mut n = 0;
        for row in include_str!("../../../tests/settings_start_cases.txt").lines().filter(|l| !l.is_empty() && !l.starts_with('#')) {
            let c: Vec<&str> = row.split('|').map(str::trim).collect();
            assert_eq!(c.len(), 10, "{row}");
            let off = |v: &str| if v == "off" { String::new() } else { v.to_string() };
            for os in [Os::Windows, Os::Linux, Os::Mac] {
                let mut s = Settings { aa: off(c[1]), ..Default::default() };
                let mut text = format!("PS3_AA={}\n", c[0]);
                for _ in 0..2 {
                    let now = s.aa.clone();
                    text = absorb(os, &text, &own(&[("PS3_AA", &now)]), &mut s).unwrap_or(text);
                    assert_eq!(s.aa, off(c[7]), "{row}");
                    assert_eq!(text, if c[8] == "=" { format!("PS3_AA={}\n", c[0]) } else { String::new() }, "{row}");
                }
            }
            n += 1;
        }
        assert!(n >= 20);
    }

    #[test]
    fn a_mouse_speed_of_100_percent_against_the_controls_file_stays() {
        let mut s = Settings { mouse_sens: 2.0, ..Default::default() };
        for text in ["PS3_MOUSE_SENS=1;1\n", "PS3_MOUSE_SENS=1;1;direct\n"] {
            assert_eq!(absorb(Os::Mac, text, &own(&[]), &mut s), None, "{text}");
            assert_eq!(absorb(Os::Linux, text, &own(&[("PS3_MOUSE_SENS", "2.00")]), &mut s), None, "{text}");
        }
        assert_eq!(absorb(Os::Mac, "PS3_MOUSE_SENS=1;2\n", &own(&[("PS3_MOUSE_SENS", "2.00")]), &mut s).as_deref(), Some(""));
        assert_eq!(s.mouse_sens, 1.0);
    }

    #[test]
    fn the_menus_gameplay_options_stay_out_of_boss_rush_and_co_op() {
        let pairs = |v: &[(&str, &str)]| v.iter().map(|(k, x)| (k.to_string(), x.to_string())).collect::<Vec<_>>();
        // easy mode was on here already: the launcher's own
        let mut s = Settings { easy_mode: true, ..Default::default() };
        absorb(Os::Mac, "DES_GOD=1;0\nDES_EASY=1;0;direct\nDES_OMNIROLL=1;0\n", &own(&[("DES_EASY", "1")]), &mut s).unwrap();
        assert_eq!((s.god_mode, s.easy_mode, s.omniroll), (true, true, true));
        assert_eq!(s.menu_play, ["godMode", "omniroll"]);
        for e in [("DES_BOSS_RUSH", "1"), ("DES_COOP", "host"), ("DES_COOP", "Join")] {
            assert_eq!(withheld(&s, &pairs(&[e])), ["DES_GOD", "DES_OMNIROLL"], "{e:?}");
        }
        for e in [("DES_BOSS_RUSH", "0"), ("DES_RANDOM", "items"), ("DES_COOP", "")] {
            assert!(withheld(&s, &pairs(&[e])).is_empty(), "{e:?}");
        }
        s.extra_env = "DES_GOD=1".into();
        assert_eq!(withheld(&s, &pairs(&[("DES_COOP", "host")])), ["DES_OMNIROLL"], "an extra variable is the player's own");
        // turned off in the menu again: no trace
        absorb(Os::Mac, "DES_GOD=0;1\n", &own(&[("DES_GOD", "1")]), &mut s).unwrap();
        assert_eq!((s.god_mode, s.menu_play.join(",")), (false, "omniroll".into()));
    }

    #[test]
    fn frame_rates_and_the_window_by_system() {
        let go = |os, text: &str, o: &[(&str, &str)]| {
            let mut s = Settings { fps: "auto".into(), ..Default::default() };
            let left = absorb(os, text, &own(o), &mut s);
            (left.is_some(), s.fps, s.custom_fps, s.window_mode, s.aspect)
        };
        let row = |a: bool, b: &str, c: u32, d: &str, e: &str| (a, b.to_string(), c, d.to_string(), e.to_string());
        assert_eq!(go(Os::Windows, "DES_FPS=30;auto\nDES_FULLSCREEN=1;0\nDES_ASPECT=stretch;letterbox\n", &[]), row(true, "30", 72, "borderless", "stretch"));
        assert_eq!(go(Os::Windows, "DES_FPS=90;60\n", &[("DES_FPS", "60")]), row(true, "custom", 90, "windowed", ""));
        assert_eq!(go(Os::Windows, "DES_FPS=auto;60\n", &[("DES_FPS", "60")]), row(true, "auto", 72, "windowed", ""));
        assert_eq!(go(Os::Linux, "DES_FPS=unlimited;60\nDES_ASPECT=letterbox;stretch\nDES_FULLSCREEN=0;1\n", &[("DES_FULLSCREEN", "1")]), row(true, "unlimited", 72, "windowed", ""));
        assert_eq!(go(Os::Mac, "PS3_WINDOW_MODE=fullscreen;\n", &[]), row(true, "auto", 72, "fullscreen", ""));
        assert_eq!(go(Os::Mac, "DES_FPS=30;60\nPS3_WINDOW_MODE=;fullscreen\n", &[("PS3_WINDOW_MODE", "borderless")]), row(true, "30", 72, "windowed", ""));
    }

    #[test]
    fn a_players_own_lut_is_the_grade_file() {
        // the player gave a LUT file here after the game's menu had chosen a preset
        let mut s = Settings { lut_path: "a.png".into(), ..Default::default() };
        assert_eq!(absorb(Os::Mac, "PS3_LUT_PRESET=film;\n", &own(&[("PS3_LUT", "a.png")]), &mut s).as_deref(), Some(""));
        assert_eq!(s.lut_preset, "");
    }

    /// The same texts as ds_settings_model.h canon().
    #[test]
    fn one_spelling_per_value() {
        for (os, var, raw, want) in [
            (Os::Windows, "DES_RES_SCALE", "360p", "0.5"), (Os::Windows, "DES_RES_SCALE", "480p", "0.6667"), (Os::Windows, "DES_RES_SCALE", "2/3", "0.6667"),
            (Os::Windows, "DES_RES_SCALE", "0.66", "0.6667"), (Os::Windows, "DES_RES_SCALE", "1080", "1.5"), (Os::Windows, "DES_RES_SCALE", "1.0", ""),
            (Os::Windows, "DES_RES_SCALE", "2x", "2"), (Os::Windows, "DES_RES_SCALE", "9", "4"), (Os::Windows, "DES_RES_SCALE", "junk", ""),
            (Os::Windows, "DES_RES_SCALE", "1.0833", "1.083"), (Os::Mac, "DES_RES_SCALE", "0.5", ""), (Os::Linux, "DES_RES_SCALE", "0.1", "0.5"),
            (Os::Windows, "DES_FPS", "", "auto"), (Os::Linux, "DES_FPS", "auto", "60"), (Os::Windows, "DES_FPS", "72", "72"), (Os::Windows, "DES_FPS", "300", "auto"),
            (Os::Windows, "DES_FULLSCREEN", "", "0"), (Os::Windows, "DES_ASPECT", "", "letterbox"), (Os::Linux, "DES_ASPECT", "", "stretch"),
            (Os::Mac, "PS3_WINDOW_MODE", "borderless", "fullscreen"), (Os::Mac, "PS3_WINDOW_MODE", "windowed", ""),
            (Os::Mac, "PS3_SHARPEN", "0.5", "0.50"), (Os::Mac, "PS3_SHARPEN", "0.004", ""), (Os::Mac, "PS3_VIBRANCE", "-0.25", "-0.25"),
            (Os::Mac, "PS3_CONTRAST", "1.1", "1.10"), (Os::Mac, "PS3_CONTRAST", "1", ""), (Os::Mac, "PS3_ANISO", "1", ""), (Os::Mac, "PS3_ANISO", "32", "16"),
            (Os::Windows, "DES_HDR", "off", ""), (Os::Windows, "DES_HDR", "1", "200"), (Os::Windows, "DES_HDR", "300", "300"),
            (Os::Mac, "PS3_MOUSE_SENS", "", "1"), (Os::Mac, "PS3_MOUSE_SENS", "1.50", "1.5"), (Os::Mac, "PS3_MOUSE_SENS", "0.05", "0.05"), (Os::Mac, "PS3_MOUSE_SENS", "10.00", "10"),
            (Os::Mac, "AUDIO_MUTE", "0", "1"),
        ] {
            assert_eq!(canon(os, var, raw), want, "{var}={raw}");
        }
    }

    /// Windows: the launcher's own choice is what launcher.ini gives the game, its extra settings too.
    #[test]
    fn windows_takes_the_ini_as_play_does() {
        let ini = launcher_ini::Ini::parse("[launcher]\nfps=0\npic_aa=fxaa\nres_id=2x\nres_q=8\nextra=PS3_GRAIN=0.4\n");
        let mut s = Settings::default();
        launcher_ini::to_settings(&ini, &mut s);
        let before = s.clone();
        let o = Own::new(vec![("DES_FPS".into(), "30".into())], &crate::parse_env_lines(&s.extra_env), Some(&ini));
        let left = absorb(Os::Windows, "DES_FPS=30;auto\nPS3_AA=;fxaa\nDES_RES_SCALE=;2\nPS3_GRAIN=0.25;0.40\n", &o, &mut s).unwrap();
        assert_eq!(left, "PS3_GRAIN=0.25;0.40\n", "an extra setting's variable stays the game's");
        let mut out = ini.clone();
        launcher_ini::sync_changes(&before, &s, &mut out);
        let get = |k: &str| out.get("launcher", k).unwrap();
        assert_eq!((get("fps").as_str(), get("pic_aa").as_str(), get("res_id").as_str(), get("extra").as_str()), ("1", "off", "1x", "PS3_GRAIN=0.4"));
    }
}
