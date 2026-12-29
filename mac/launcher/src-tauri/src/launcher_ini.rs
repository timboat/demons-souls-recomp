//! `launcher.ini` next to PLAY.bat as the shared settings store on Windows (gui_design.md R3): the
//! older classic launcher, tools/kbm_icons.py and build.py read it, and update.py keeps it. (The classic,
//! project/launcher/launcher.cpp, is gone since NOTES fix 347; the names below are its, in git's history.)
//! This launcher
//! - turns **every** key into Play's environment exactly as launcher.cpp's `game_env` does
//!   (`game_env`; a variable the classic clears is cleared here too), so a choice made in the classic
//!   window plays the same from here;
//! - reads the keys its own UI has into its settings (`to_settings`), and writes back only the ones
//!   the player changed here (`sync_changes`), so a value it cannot show (50 fps, Unlimited, HDR...)
//!   is never overwritten by saving something else.
//!
//! The file is what WritePrivateProfileStringW writes: ANSI (or UTF-16 with a BOM), `[section]`,
//! `key=value`. Lines this module does not touch stay as they are (an ANSI file stays ANSI).
//!
//! The Controls page's key bindings (`[controls]`) follow launcher.cpp's load_keys, save_keys and
//! keys_poll (`load_keys`, `save_keys`, `bind_key`, `clear_key`, `default_keys`).

use crate::Settings;
use std::path::Path;

/// launcher.cpp's ACTIONS: the [controls] names and their defaults (PAD_KEYS has the ones that differ).
pub const ACTIONS: &[(&str, &str)] = &[
    ("move_forward", "W"), ("move_back", "S"), ("move_left", "A"), ("move_right", "D"),
    ("camera_up", "I"), ("camera_down", "K"), ("camera_left", "J"), ("camera_right", "L"),
    ("attack", "LMB"), ("strong_attack", "SHIFT"), ("block", "RMB"), ("parry", "CTRL"),
    ("roll", "SPACE"), ("interact", "E"), ("two_hand", "F"), ("use_item", "R"),
    ("lock_on", "TAB+MMB"), ("l3", "C"), ("dpad_up", "UP"), ("dpad_down", "DOWN"),
    ("dpad_left", "LEFT"), ("dpad_right", "RIGHT"), ("start", "ENTER"), ("select", "BACK"),
];

/// launcher.cpp's PICS: (ini key, variable, values with None = unset, default index).
pub const PICS: &[(&str, &str, &[Option<&str>], usize)] = &[
    ("pic_aa", "PS3_AA", &[None, Some("fxaa"), Some("smaa")], 0),
    ("pic_sharpen", "PS3_SHARPEN", &[None, Some("0.25"), Some("0.50"), Some("0.75"), Some("1.00")], 0),
    ("pic_vibrance", "PS3_VIBRANCE", &[Some("-0.50"), Some("-0.25"), None, Some("0.25"), Some("0.50")], 2),
    ("pic_contrast", "PS3_CONTRAST", &[Some("0.90"), None, Some("1.10"), Some("1.20")], 1),
    ("pic_grade", "PS3_LUT_PRESET", &[None, Some("warm"), Some("cool"), Some("film"), Some("vivid")], 0),
    ("pic_vignette", "PS3_VIGNETTE", &[None, Some("0.25"), Some("0.50"), Some("0.75")], 0),
    ("pic_grain", "PS3_GRAIN", &[None, Some("0.25"), Some("0.50"), Some("0.75")], 0),
    ("pic_aniso", "PS3_ANISO", &[None, Some("2"), Some("4"), Some("8"), Some("16")], 0),
    ("pic_hdr", "DES_HDR", &[None, Some("200"), Some("300"), Some("120")], 0),
    ("pic_size", "DES_SIZE", &[None, Some("640x480"), Some("800x600"), Some("960x720"), Some("1024x768"), Some("1280x960"), Some("1440x1080"), Some("1280x800"), Some("1600x900"), Some("1920x1080"), Some("2560x1440")], 0),
    ("pic_shape", "DES_ASPECT", &[None, Some("stretch"), Some("crop")], 0),
    ("pic_upscale", "DES_UPSCALE", &[None, Some("nearest")], 0),
    ("pic_screen", "DES_SCREEN", &[None, Some("4:3"), Some("5:4"), Some("16:10"), Some("21:9"), Some("window")], 0),
];

/// Every variable game_env sets or clears (a test fails on one missing here).
pub const ENV_NAMES: &[&str] = &[
    "LD_ASPECT", "LD_UPSCALE", "DES_SIZE", "DES_ASPECT", "DES_UPSCALE", "DES_SCREEN", "DES_FPS", "LD_RES_SCALE", "DES_RES_SCALE", "LD_RES_SCALE_SHADOW", "DES_GAME", "DES_BOSS_RUSH", "DES_BR_SOULS",
    "DES_RANDOM", "DES_RANDOM_HP", "DES_RANDOM_RUN", "DES_FULLSCREEN", "DES_MOVIES", "DES_GOD", "DES_EASY", "DES_RECORD", "LD_TEX_DUMP", "PAD_KEYS_BY_LETTER", "PAD_KEYS",
    "DES_AFFINITY", "PS3_AA", "PS3_SHARPEN", "PS3_VIBRANCE", "PS3_CONTRAST", "PS3_LUT_PRESET", "PS3_VIGNETTE", "PS3_GRAIN",
    "PS3_ANISO", "DES_HDR", "DES_NO_REBUILD", "DES_SKIP_INTRO", "DES_OMNIROLL", "DES_MANA_REGEN", "DES_MODMENU", "DES_POWER_SAVE", "DES_VRR",
    "LD_GPU_WARM", "DES_COOP", "DES_COOP_JOIN", "PS3_LANG", "DES_LAUNCHER",
];

const GAME_DIRS: &[&str] = &["game", "game_remaster", "game_mod", "game", "game", "game", "game"];
/// The launcher's game_copy for each launcher.ini `game` (launcher.cpp's enum: Boss rush, then the
/// Randomiser's items, enemies, both).
const GAME_IDS: &[&str] = &["game", "game_remaster", "game_mod", "bossrush", "random", "random_enemies", "random_both"];
const BOSS_RUSH: i64 = 3;
const RANDOM: i64 = 4;
const GAME_MAX: i64 = 6;
/// launcher_res.h's RES: (res_id, res_q in quarters, DES_RES_SCALE). The entries below 1x save res_q=4, so
/// that an older launcher reads them as 1x.
const RES: &[(&str, i64, Option<&str>)] = &[
    ("360p", 4, Some("0.5")),
    ("480p", 4, Some("0.6667")),
    ("1x", 4, None),
    ("1.25x", 5, Some("1.25")),
    ("1.5x", 6, Some("1.5")),
    ("2x", 8, Some("2")),
    ("3x", 12, Some("3")),
    ("4x", 16, Some("4")),
];
const RES_1X: usize = 2;

/// launcher_res.h's res_load: res_id when res_q (else res_scale) agrees with it, since an older launcher
/// rewrites those two and never touches res_id; else the largest entry from 1x up that fits.
fn res_load(ini: &Ini) -> usize {
    let has = |k: &str| ini.get("launcher", k).is_some();
    let q = has("res_q").then(|| ini.int("res_q", -1)).filter(|q| *q >= 0);
    let scale = has("res_scale").then(|| ini.int("res_scale", -1)).filter(|s| *s >= 0);
    let of_q = |q: i64| RES.iter().rposition(|r| r.1 <= q).filter(|i| *i >= RES_1X).unwrap_or(RES_1X);
    let id = ini.get("launcher", "res_id").unwrap_or_default();
    if let Some(i) = RES.iter().position(|r| r.0.eq_ignore_ascii_case(&id)) {
        let agrees = match (q, scale) {
            (Some(q), _) => q == RES[i].1,
            (None, Some(s)) => s == RES[i].1 / 4,
            (None, None) => true,
        };
        if agrees {
            return i;
        }
    }
    q.map(of_q).unwrap_or_else(|| of_q(4 * scale.unwrap_or(1).clamp(1, 4)))
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Encoding {
    Utf8,
    Utf16,
    /// Not UTF-8: one char per byte (Latin-1), written back as the same bytes.
    Ansi,
}

/// The file's lines, kept as they are except the ones set.
#[derive(Clone, Debug)]
pub struct Ini {
    lines: Vec<String>,
    pub encoding: Encoding,
}

impl Default for Ini {
    fn default() -> Self {
        Ini { lines: Vec::new(), encoding: Encoding::Utf8 }
    }
}

fn decode(b: &[u8]) -> (String, Encoding) {
    if b.len() >= 2 && b[0] == 0xFF && b[1] == 0xFE {
        let w: Vec<u16> = b[2..].chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect();
        return (String::from_utf16_lossy(&w), Encoding::Utf16);
    }
    let b = b.strip_prefix(&[0xEF, 0xBB, 0xBF]).unwrap_or(b);
    match std::str::from_utf8(b) {
        Ok(s) => (s.to_string(), Encoding::Utf8),
        // ANSI (Windows-1252 for the Latin letters a join code or a path may have)
        Err(_) => (b.iter().map(|&c| c as char).collect(), Encoding::Ansi),
    }
}

impl Ini {
    pub fn parse(text: &str) -> Ini {
        Ini { lines: text.lines().map(String::from).collect(), encoding: Encoding::Utf8 }
    }

    /// For reading only: a file that cannot be read counts as empty.
    pub fn load(path: &Path) -> Ini {
        Ini::load_to_save(path).unwrap_or_default()
    }

    /// For a read that is saved back: only a missing file is empty. Any other error is returned, or
    /// the save would replace every setting with the few just set.
    pub fn load_to_save(path: &Path) -> Result<Ini, String> {
        match std::fs::read(path) {
            Ok(b) => {
                let (t, enc) = decode(&b);
                let mut i = Ini::parse(&t);
                i.encoding = enc;
                Ok(i)
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Ini::default()),
            Err(e) => Err(format!("{}: {e}", path.display())),
        }
    }

    pub fn text(&self) -> String {
        let mut s = self.lines.join("\r\n");
        s.push_str("\r\n");
        s
    }

    pub fn save(&self, path: &Path) -> Result<(), String> {
        let t = self.text();
        let bytes: Vec<u8> = match self.encoding {
            Encoding::Utf16 => {
                let mut v = vec![0xFF, 0xFE];
                for u in t.encode_utf16() {
                    v.extend_from_slice(&u.to_le_bytes());
                }
                v
            }
            Encoding::Utf8 => t.into_bytes(),
            Encoding::Ansi => t.chars().map(|c| u8::try_from(c as u32).unwrap_or(b'?')).collect(),
        };
        let tmp = path.with_extension("ini.tmp");
        std::fs::write(&tmp, bytes).map_err(|e| format!("{}: {e}", tmp.display()))?;
        std::fs::rename(&tmp, path).map_err(|e| format!("{}: {e}", path.display()))
    }

    fn section_of(line: &str) -> Option<String> {
        let t = line.trim();
        t.strip_prefix('[').and_then(|r| r.strip_suffix(']')).map(|s| s.trim().to_ascii_lowercase())
    }

    /// A value (GetPrivateProfileString: names case-insensitive, the first one wins).
    pub fn get(&self, section: &str, key: &str) -> Option<String> {
        let mut cur = String::new();
        for l in &self.lines {
            if let Some(s) = Self::section_of(l) {
                cur = s;
                continue;
            }
            if !cur.eq_ignore_ascii_case(section) {
                continue;
            }
            if let Some((k, v)) = l.split_once('=') {
                if k.trim().eq_ignore_ascii_case(key) {
                    return Some(v.trim().to_string());
                }
            }
        }
        None
    }

    /// GetPrivateProfileInt: the leading number, else `def`.
    pub fn int(&self, key: &str, def: i64) -> i64 {
        let Some(v) = self.get("launcher", key) else { return def };
        let v = v.trim();
        let digits: String = v.chars().enumerate().take_while(|(i, c)| c.is_ascii_digit() || (*i == 0 && *c == '-')).map(|x| x.1).collect();
        digits.parse().unwrap_or(def)
    }

    pub fn set(&mut self, section: &str, key: &str, value: &str) {
        let mut cur = String::new();
        let mut last_in_section: Option<usize> = None;
        for i in 0..self.lines.len() {
            if let Some(s) = Self::section_of(&self.lines[i]) {
                cur = s;
                if cur.eq_ignore_ascii_case(section) {
                    last_in_section = Some(i);
                }
                continue;
            }
            if !cur.eq_ignore_ascii_case(section) {
                continue;
            }
            if !self.lines[i].trim().is_empty() {
                last_in_section = Some(i);
            }
            if let Some((k, _)) = self.lines[i].split_once('=') {
                if k.trim().eq_ignore_ascii_case(key) {
                    self.lines[i] = format!("{key}={value}");
                    return;
                }
            }
        }
        match last_in_section {
            Some(i) => self.lines.insert(i + 1, format!("{key}={value}")),
            None => {
                self.lines.push(format!("[{section}]"));
                self.lines.push(format!("{key}={value}"));
            }
        }
    }
}

/// "NAME=value NAME=value" (launcher.cpp parse_extra): names are letters, digits and _. None = a
/// bad token (the classic refuses to play then; here the extra settings are left out).
pub fn parse_extra(text: &str) -> Option<Vec<(String, String)>> {
    let mut out = Vec::new();
    for tok in text.split_whitespace() {
        let (k, v) = tok.split_once('=')?;
        if k.is_empty() || !k.chars().all(|c| c.is_alphanumeric() || c == '_') {
            return None;
        }
        out.push((k.to_string(), v.to_string()));
    }
    Some(out)
}

/// launcher.cpp take_extra_gpu_warm: with no gpu_smoothing line yet, an `LD_GPU_WARM=2` token in the
/// extra settings ticks the box and leaves the extra settings.
fn gpu_warm_and_extra(ini: &Ini) -> (bool, String) {
    let extra = ini.get("launcher", "extra").unwrap_or_default();
    let warm = ini.int("gpu_smoothing", -1);
    if warm >= 0 {
        return (warm != 0, extra);
    }
    let toks: Vec<&str> = extra.split_whitespace().collect();
    if let Some(i) = toks.iter().position(|t| t.len() == 13 && t[..12].eq_ignore_ascii_case("LD_GPU_WARM=") && t.ends_with('2')) {
        let rest: Vec<&str> = toks.iter().enumerate().filter(|(j, _)| *j != i).map(|x| *x.1).collect();
        return (true, rest.join(" "));
    }
    (false, extra)
}

/// The extra settings without an `LD_GPU_WARM=2` token (launcher.cpp take_extra_gpu_warm).
fn gpu_warm_and_extra_tokens(extra: &str) -> String {
    extra.split_whitespace().filter(|t| !(t.len() == 13 && t[..12].eq_ignore_ascii_case("LD_GPU_WARM=") && t.ends_with('2'))).collect::<Vec<_>>().join(" ")
}

/// One action's two keys, by launcher.cpp's names; "" = none.
pub type Keys = [String; 2];

/// launcher.cpp's KEYDEFS names, plus the letters and digits: what an action can be set to. F7 is
/// Easy mode's key (keys_poll refuses it).
pub fn is_key_name(name: &str) -> bool {
    const NAMED: &str = "LMB RMB MMB MB4 MB5 SPACE SHIFT RSHIFT CTRL RCTRL ALT RALT TAB ENTER BACK CAPS UP DOWN \
        LEFT RIGHT INS DEL HOME END PGUP PGDN F2 F3 F4 F5 F6 F10 F13 F14 F15 F16 F17 F18 F19 F20 \
        F21 F22 F23 F24 BBACK BFWD NUM0 NUM1 NUM2 NUM3 NUM4 NUM5 NUM6 NUM7 NUM8 \
        NUM9 MINUS EQUALS LBRACKET RBRACKET BACKSLASH SEMICOLON QUOTE COMMA PERIOD SLASH GRAVE";
    let single = name.len() == 1 && name.chars().all(|c| c.is_ascii_uppercase() || c.is_ascii_digit());
    single || NAMED.split_whitespace().any(|k| k == name)
}

/// launcher.cpp split_keys: at the first '+'; a lone second key moves up.
fn split_keys(v: &str) -> Keys {
    let (a, b) = v.split_once('+').unwrap_or((v, ""));
    let mut k = [a.to_string(), b.to_string()];
    shift_up(&mut k);
    k
}

fn shift_up(k: &mut Keys) {
    if k[0].is_empty() {
        k.swap(0, 1);
    }
}

fn join_keys(k: &Keys) -> String {
    match (k[0].is_empty(), k[1].is_empty()) {
        (true, _) => k[1].clone(),
        (_, true) => k[0].clone(),
        _ => format!("{}+{}", k[0], k[1]),
    }
}

/// launcher.cpp's defaults (its Reset to defaults).
pub fn default_keys() -> Vec<Keys> {
    ACTIONS.iter().map(|(_, d)| split_keys(d)).collect()
}

/// launcher.cpp load_keys: no line = the default, an empty one = unbound, F7 is dropped. Values are
/// read as GetPrivateProfileStringW reads them (a pair of quotes around them goes).
pub fn load_keys(ini: &Ini) -> Vec<Keys> {
    ACTIONS
        .iter()
        .map(|(name, def)| {
            let v = ini.get("controls", name).unwrap_or_else(|| def.to_string());
            let quoted = v.len() >= 2 && (v.starts_with('"') && v.ends_with('"') || v.starts_with('\'') && v.ends_with('\''));
            let mut k = split_keys(if quoted { &v[1..v.len() - 1] } else { &v });
            k.iter_mut().filter(|k| *k == "F7").for_each(String::clear);
            shift_up(&mut k);
            k
        })
        .collect()
}

/// launcher.cpp save_keys: every action's line, the defaults too.
pub fn save_keys(ini: &mut Ini, keys: &[Keys]) {
    for ((name, _), k) in ACTIONS.iter().zip(keys) {
        ini.set("controls", name, &join_keys(k));
    }
}

/// launcher.cpp keys_poll: `name` goes to slot `k` of action `a` and comes off every other slot (a
/// key does one thing). Returns the last action it was taken from.
pub fn bind_key(keys: &mut [Keys], a: usize, k: usize, name: &str) -> Option<usize> {
    let mut moved = None;
    for b in 0..keys.len() {
        for j in 0..2 {
            if (b != a || j != k) && keys[b][j] == name {
                keys[b][j].clear();
                if j == 0 {
                    shift_up(&mut keys[b]);
                }
                moved = Some(b);
            }
        }
    }
    keys[a][k] = name.to_string();
    shift_up(&mut keys[a]);
    moved
}

/// launcher.cpp's right-click on a slot.
pub fn clear_key(keys: &mut [Keys], a: usize, k: usize) {
    keys[a][k].clear();
    shift_up(&mut keys[a]);
}

/// The [controls] bindings that differ from the defaults (launcher.cpp pad_keys_env).
pub fn pad_keys(ini: &Ini) -> Option<String> {
    let parts: Vec<String> = ACTIONS
        .iter()
        .zip(load_keys(ini))
        .filter_map(|((name, def), k)| {
            let v = join_keys(&k);
            (v != *def).then(|| format!("{name}={v}"))
        })
        .collect();
    (!parts.is_empty()).then(|| parts.join(";"))
}

/// The game folder the Game choice plays (for the language list).
pub fn game_dir(ini: &Ini) -> &'static str {
    GAME_DIRS[ini.int("game", 0).clamp(0, GAME_MAX) as usize]
}

/// The language choice's id (translations.py), "en" by default.
pub fn language(ini: &Ini) -> String {
    ini.get("launcher", "language").filter(|v| !v.is_empty()).unwrap_or_else(|| "en".into())
}

/// launcher.cpp game_env: each variable set (Some) or cleared (None), in its order; the language's
/// variables (`lang`, from translations.py) before the extra settings, which win.
pub fn game_env(ini: &Ini, lang: &[(String, String)]) -> Vec<(String, Option<String>)> {
    let mut env: Vec<(String, Option<String>)> = Vec::new();
    let mut set = |k: &str, v: Option<String>| env.push((k.to_string(), v));
    let on = |k: &str| ini.int(k, 0) != 0;
    let fps = ini.int("fps", 0).clamp(0, 5);
    let custom = ini.int("custom_fps", 72);
    set("DES_FPS", match fps {
        1 => Some("30".into()),
        2 => Some("50".into()),
        3 => Some("60".into()),
        4 => Some("unlimited".into()),
        5 => Some(custom.to_string()),
        _ => None,
    });
    set("LD_RES_SCALE", None);
    set("LD_ASPECT", None); // the LD_ names win over DES_ASPECT / DES_UPSCALE in the game
    set("LD_UPSCALE", None);
    let res = res_load(ini);
    set("DES_RES_SCALE", RES[res].2.map(String::from));
    set("LD_RES_SCALE_SHADOW", (res > RES_1X && on("shadow_scale")).then(|| "1".into()));
    let game = ini.int("game", 0).clamp(0, GAME_MAX);
    // boss rush and the Randomiser play copies of their own, which PLAY.bat picks
    let own_copy = game >= BOSS_RUSH;
    set("DES_GAME", (!own_copy).then(|| GAME_DIRS[game as usize].into()));
    set("DES_BOSS_RUSH", (game == BOSS_RUSH).then(|| "1".into()));
    set("DES_RANDOM", (game >= RANDOM).then(|| ["items", "enemies", "both"][(game - RANDOM) as usize].into()));
    set("DES_RANDOM_HP", (game > RANDOM && ini.int("random_hp", 0) >= 1).then(|| "own".into()));
    set("DES_RANDOM_RUN", None); // the Run box is not kept in launcher.ini: Play adds it (lib.rs run_env)
    let souls = ini.int("boss_rush_souls", 2).clamp(1, 100);
    set("DES_BR_SOULS", (game == BOSS_RUSH && souls > 1).then(|| souls.to_string()));
    set("DES_FULLSCREEN", on("fullscreen").then(|| "1".into()));
    set("DES_MOVIES", (ini.int("movies", 1) == 0).then(|| "0".into()));
    set("DES_GOD", on("god_mode").then(|| "1".into()));
    set("DES_EASY", on("easy_mode").then(|| "1".into()));
    set("DES_RECORD", (ini.int("record", 1) == 0).then(|| "0".into()));
    set("LD_TEX_DUMP", on("dump_textures").then(|| "1".into()));
    set("PAD_KEYS_BY_LETTER", on("keys_by_letter").then(|| "1".into()));
    set("PAD_KEYS", pad_keys(ini));
    set("DES_AFFINITY", (ini.int("pin_cores", 1) == 0).then(|| "0".into()));
    for (key, var, vals, def) in PICS {
        let v = ini.get("launcher", key).unwrap_or_default();
        let k = if v.is_empty() { *def } else { vals.iter().position(|x| x.unwrap_or("off").eq_ignore_ascii_case(&v)).unwrap_or(*def) };
        set(var, vals[k].map(String::from));
    }
    set("DES_NO_REBUILD", on("no_rebuild").then(|| "1".into()));
    set("DES_SKIP_INTRO", on("skip_intro").then(|| "1".into()));
    set("DES_OMNIROLL", on("omniroll").then(|| "1".into()));
    set("DES_MANA_REGEN", on("mana_regen").then(|| "1".into()));
    set("DES_MODMENU", on("mod_menu").then(|| "1".into())); // the game itself keeps it off for another disc, boss rush and co-op
    set("DES_POWER_SAVE", on("power_save").then(|| "1".into()));
    set("DES_VRR", on("vrr").then(|| "1".into()));
    let (warm, extra) = gpu_warm_and_extra(ini);
    set("LD_GPU_WARM", warm.then(|| "2".into()));
    // co-op plays game_coop (made from game\), so never with boss rush or the Randomiser
    let coop = if own_copy { 0 } else { ini.int("coop", 0).clamp(0, 2) };
    set("DES_COOP", match coop {
        1 => Some("host".into()),
        2 => Some("join".into()),
        _ => None,
    });
    let join = ini.get("launcher", "coop_join").unwrap_or_default();
    set("DES_COOP_JOIN", (coop == 2 && !join.is_empty()).then_some(join));
    set("PS3_LANG", None);
    for (k, v) in lang {
        set(k, Some(v.clone()));
    }
    for (k, v) in parse_extra(&extra).unwrap_or_default() {
        set(&k, Some(v));
    }
    set("DES_LAUNCHER", Some("1".into()));
    env
}

/// `v` when it is one of the dropdown `key`'s values.
fn pic_value(key: &str, v: &str) -> Option<String> {
    PICS.iter().find(|p| p.0 == key)?.2.iter().flatten().find(|x| x.eq_ignore_ascii_case(v)).map(|x| x.to_string())
}

/// The ini's keys this launcher's own UI has, into its settings (Windows: the ini wins).
pub fn to_settings(ini: &Ini, s: &mut Settings) {
    let has = |k: &str| ini.get("launcher", k).is_some();
    // no line = the classic's default, which is also what Play passes (game_env): shown as that
    s.fps = FPS[ini.int("fps", 0).clamp(0, 5) as usize].to_string();
    s.br_souls = ini.int("boss_rush_souls", 2).clamp(1, 100).to_string();
    s.game_lang = language(ini);
    if has("custom_fps") {
        s.custom_fps = ini.int("custom_fps", 72).clamp(31, 240) as u32;
    }
    if has("movies") {
        s.movies = ini.int("movies", 1) != 0;
    }
    if has("skip_intro") {
        s.skip_intro = ini.int("skip_intro", 0) != 0;
    }
    if has("fullscreen") {
        let fs = ini.int("fullscreen", 0) != 0;
        if fs != matches!(s.window_mode.as_str(), "fullscreen" | "borderless") {
            s.window_mode = if fs { "borderless".into() } else { "windowed".into() };
        }
    }
    if has("res_id") || has("res_q") || has("res_scale") {
        s.res_scale = RES[res_load(ini)].2.unwrap_or("").to_string();
    }
    let flag = |k: &str, cur: bool| if has(k) { ini.int(k, 0) != 0 } else { cur };
    s.god_mode = flag("god_mode", s.god_mode);
    s.easy_mode = flag("easy_mode", s.easy_mode);
    s.omniroll = flag("omniroll", s.omniroll);
    s.mana_regen = flag("mana_regen", s.mana_regen);
    s.mod_menu = flag("mod_menu", s.mod_menu);
    if has("game") {
        s.game_copy = GAME_IDS[ini.int("game", 0).clamp(0, GAME_MAX) as usize].into();
    }
    if has("random_hp") {
        s.random_hp = if ini.int("random_hp", 0) >= 1 { "own".into() } else { String::new() };
    }
    if has("coop") {
        s.coop = ["off", "host", "join"][ini.int("coop", 0).clamp(0, 2) as usize].into();
    }
    if let Some(j) = ini.get("launcher", "coop_join") {
        s.coop_join = j;
    }
    let pic = |k: &str| ini.get("launcher", k).map(|v| if v.eq_ignore_ascii_case("off") { String::new() } else { v });
    if let Some(v) = pic("pic_size") {
        s.window_size = pic_value("pic_size", &v).unwrap_or_default();
    }
    if let Some(v) = pic("pic_shape") {
        s.aspect = pic_value("pic_shape", &v).unwrap_or_default();
    }
    if let Some(v) = pic("pic_upscale") {
        s.scale_filter = pic_value("pic_upscale", &v).unwrap_or_default();
    }
    if let Some(v) = pic("pic_screen") {
        s.screen_shape = pic_value("pic_screen", &v).unwrap_or_default();
    }
    if let Some(v) = pic("pic_aa") {
        s.aa = v;
    }
    if let Some(v) = pic("pic_sharpen") {
        s.sharpen = v.parse().unwrap_or(0.0);
    }
    if let Some(v) = pic("pic_aniso") {
        s.aniso = v.parse().unwrap_or(0);
    }
    if let Some(v) = pic("pic_vibrance") {
        s.vibrance = v.parse().unwrap_or(0.0);
    }
    if let Some(v) = pic("pic_contrast") {
        s.contrast = v.parse().unwrap_or(1.0);
    }
    if let Some(v) = pic("pic_vignette") {
        s.vignette = v.parse().unwrap_or(0.0);
    }
    if let Some(v) = pic("pic_grain") {
        s.grain = v.parse().unwrap_or(0.0);
    }
    if let Some(v) = pic("pic_grade") {
        s.lut_preset = v;
    }
    // the classic's own choices (Windows: shown on the Play page, written back when changed)
    s.vrr = flag("vrr", s.vrr);
    s.power_save = flag("power_save", s.power_save);
    s.shadow_scale = flag("shadow_scale", s.shadow_scale);
    s.keys_by_letter = flag("keys_by_letter", s.keys_by_letter);
    s.no_rebuild = flag("no_rebuild", s.no_rebuild);
    s.tex_dump = flag("dump_textures", s.tex_dump);
    if has("pin_cores") {
        s.pin_cores = ini.int("pin_cores", 1) != 0;
    }
    if has("record") {
        s.record = ini.int("record", 1) != 0;
    }
    if let Some(v) = pic("pic_hdr") {
        s.hdr = if PICS.iter().find(|p| p.0 == "pic_hdr").unwrap().2.contains(&Some(v.as_str())) { v } else { String::new() };
    }
    let (warm, extra) = gpu_warm_and_extra(ini);
    s.gpu_warm = warm;
    if ini.get("launcher", "extra").is_some() {
        s.extra_env = extra.split_whitespace().collect::<Vec<_>>().join("\n");
    }
}

/// The classic's Frame rate list, in launcher.ini's order (fps=0..5).
const FPS: &[&str] = &["auto", "30", "50", "60", "unlimited", "custom"];

/// The nearest of a PICS option's values (the classic has steps, the Tauri UI sliders).
fn snap(vals: &[Option<&str>], v: f32, off: f32) -> String {
    let mut best = ("off".to_string(), (v - off).abs());
    for x in vals.iter().flatten() {
        if let Ok(f) = x.parse::<f32>() {
            let d = (v - f).abs();
            if d < best.1 {
                best = (x.to_string(), d);
            }
        }
    }
    best.0
}

/// Write the settings the player changed here (`old` -> `new`) into the ini; nothing else.
pub fn sync_changes(old: &Settings, new: &Settings, ini: &mut Ini) {
    // Smooth GPU power: gpu_smoothing, and an old LD_GPU_WARM=2 token in the extra settings (which
    // ticked the box before there was a gpu_smoothing line) goes, so it cannot turn it on again
    let mut extra_written = false;
    let no_line = ini.int("gpu_smoothing", -1) < 0;
    if old.gpu_warm != new.gpu_warm || (no_line && old.extra_env != new.extra_env) {
        let had_token = no_line && gpu_warm_and_extra(ini).0;
        ini.set("launcher", "gpu_smoothing", if new.gpu_warm { "1" } else { "0" });
        if had_token && old.extra_env == new.extra_env {
            let rest = gpu_warm_and_extra_tokens(&ini.get("launcher", "extra").unwrap_or_default());
            ini.set("launcher", "extra", &rest);
            extra_written = true;
        }
    }
    let mut put = |k: &str, v: String| ini.set("launcher", k, &v);
    let b = |x: bool| if x { "1".to_string() } else { "0".to_string() };
    if old.game_lang != new.game_lang {
        // a translations.py choice id, as the classic launcher writes it
        let id = new.game_lang.trim();
        let ok = !id.is_empty() && id.len() <= 16 && id.chars().all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_');
        put("language", if ok { id.to_string() } else { "en".to_string() });
    }
    if old.fps != new.fps {
        put("fps", FPS.iter().position(|f| *f == new.fps).unwrap_or(3).to_string());
    }
    if old.custom_fps != new.custom_fps {
        put("custom_fps", new.custom_fps.clamp(31, 240).to_string());
    }
    for (k, o, n) in [
        ("vrr", old.vrr, new.vrr),
        ("power_save", old.power_save, new.power_save),
        ("shadow_scale", old.shadow_scale, new.shadow_scale),
        ("keys_by_letter", old.keys_by_letter, new.keys_by_letter),
        ("no_rebuild", old.no_rebuild, new.no_rebuild),
        ("dump_textures", old.tex_dump, new.tex_dump),
        ("pin_cores", old.pin_cores, new.pin_cores),
        ("record", old.record, new.record),
    ] {
        if o != n {
            put(k, b(n));
        }
    }
    if old.hdr != new.hdr {
        put("pic_hdr", if new.hdr.is_empty() { "off".into() } else { new.hdr.clone() });
    }
    for (key, o, n) in [("pic_size", &old.window_size, &new.window_size), ("pic_shape", &old.aspect, &new.aspect), ("pic_upscale", &old.scale_filter, &new.scale_filter), ("pic_screen", &old.screen_shape, &new.screen_shape)] {
        if o != n {
            put(key, pic_value(key, n).unwrap_or_else(|| "off".into()));
        }
    }
    if old.movies != new.movies {
        put("movies", b(new.movies));
    }
    if old.skip_intro != new.skip_intro {
        put("skip_intro", b(new.skip_intro));
    }
    if old.window_mode != new.window_mode {
        put("fullscreen", b(matches!(new.window_mode.as_str(), "fullscreen" | "borderless")));
    }
    if old.res_scale != new.res_scale {
        let i = RES.iter().position(|r| r.2.unwrap_or("") == new.res_scale).unwrap_or(RES_1X);
        put("res_id", RES[i].0.to_string());
        put("res_q", RES[i].1.to_string());
        put("res_scale", (RES[i].1 / 4).to_string());
    }
    for (k, o, n) in [("god_mode", old.god_mode, new.god_mode), ("easy_mode", old.easy_mode, new.easy_mode), ("omniroll", old.omniroll, new.omniroll), ("mana_regen", old.mana_regen, new.mana_regen), ("mod_menu", old.mod_menu, new.mod_menu)] {
        if o != n {
            put(k, b(n));
        }
    }
    if old.game_copy != new.game_copy {
        let i = GAME_IDS.iter().position(|g| *g == new.game_copy).unwrap_or(0);
        put("game", i.to_string());
    }
    if old.random_hp != new.random_hp {
        put("random_hp", if new.random_hp == "own" { "1".into() } else { "0".into() });
    }
    if old.br_souls != new.br_souls {
        if let Ok(n) = new.br_souls.trim().parse::<i64>() {
            put("boss_rush_souls", n.clamp(1, 100).to_string());
        }
    }
    if old.coop != new.coop {
        put("coop", match new.coop.as_str() {
            "host" => "1",
            "join" => "2",
            _ => "0",
        }
        .into());
    }
    if old.coop_join != new.coop_join {
        put("coop_join", new.coop_join.trim().to_string());
    }
    let pics = |k: &str| PICS.iter().find(|p| p.0 == k).unwrap().2;
    if old.aa != new.aa {
        put("pic_aa", if new.aa.is_empty() { "off".into() } else { new.aa.clone() });
    }
    if old.sharpen != new.sharpen {
        put("pic_sharpen", snap(pics("pic_sharpen"), new.sharpen, 0.0));
    }
    if old.aniso != new.aniso {
        put("pic_aniso", if new.aniso > 1 { new.aniso.min(16).to_string() } else { "off".into() });
    }
    if old.vibrance != new.vibrance {
        put("pic_vibrance", snap(pics("pic_vibrance"), new.vibrance, 0.0));
    }
    if old.contrast != new.contrast {
        put("pic_contrast", snap(pics("pic_contrast"), new.contrast, 1.0));
    }
    if old.vignette != new.vignette {
        put("pic_vignette", snap(pics("pic_vignette"), new.vignette, 0.0));
    }
    if old.grain != new.grain {
        put("pic_grain", snap(pics("pic_grain"), new.grain, 0.0));
    }
    if old.lut_preset != new.lut_preset {
        put("pic_grade", if new.lut_preset.is_empty() { "off".into() } else { new.lut_preset.clone() });
    }
    if old.extra_env != new.extra_env && !extra_written {
        // the classic's one line of NAME=value tokens; a value with a space cannot be written there
        let toks: Vec<String> = crate::parse_env_lines(&new.extra_env).into_iter().filter(|(_, v)| !v.contains(char::is_whitespace)).map(|(k, v)| format!("{k}={v}")).collect();
        put("extra", toks.join(" "));
    }
}

/// The settings the launcher shows (`shown`) that the ini has no line for go into it: launcher.json keeps them when the
/// game is installed into a new folder, but Play reads the ini only, so a resolution was shown and not played (issue 88).
/// A line that is there is never touched. True = something was added.
pub fn fill_missing(shown: &Settings, ini: &mut Ini) -> bool {
    // what Play makes of the ini as it is
    let mut played = Settings::default();
    to_settings(ini, &mut played);
    // the ini's one line cannot hold a value with a space; written without it, the player's text would be lost
    if crate::parse_env_lines(&shown.extra_env).iter().any(|(_, v)| v.contains(char::is_whitespace)) {
        played.extra_env = shown.extra_env.clone();
    }
    let mut all = ini.clone();
    sync_changes(&played, shown, &mut all);
    let keys = ["fps", "custom_fps", "vrr", "power_save", "shadow_scale", "keys_by_letter", "no_rebuild", "dump_textures", "pin_cores", "record",
        "movies", "skip_intro", "fullscreen", "god_mode", "easy_mode", "omniroll", "mana_regen", "mod_menu", "game", "random_hp",
        "boss_rush_souls", "coop", "coop_join", "gpu_smoothing", "extra", "language"];
    // the three lines of the resolution belong together
    let res: &[&str] = &["res_id", "res_q", "res_scale"];
    let res = if res.iter().any(|k| ini.get("launcher", k).is_some()) { &[] } else { res };
    let mut added = false;
    for k in keys.iter().chain(res).copied().chain(PICS.iter().map(|p| p.0)) {
        if ini.get("launcher", k).is_none() {
            if let Some(v) = all.get("launcher", k) {
                ini.set("launcher", k, &v);
                added = true;
            }
        }
    }
    added
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    fn env_map(ini: &Ini, lang: &[(String, String)]) -> BTreeMap<String, Option<String>> {
        // later entries win (the extra settings over the choices)
        game_env(ini, lang).into_iter().collect()
    }

    /// The fixture ini a player with the classic launcher has.
    const FIXTURE: &str = "[launcher]\r\nfps=5\r\ncustom_fps=90\r\nres_q=6\r\nres_scale=1\r\nshadow_scale=1\r\ngame=0\r\nfullscreen=1\r\nmovies=0\r\ngod_mode=1\r\neasy_mode=0\r\nrecord=0\r\ndump_textures=0\r\nkeys_by_letter=1\r\npin_cores=0\r\npic_aa=smaa\r\npic_sharpen=0.50\r\npic_vibrance=off\r\npic_contrast=1.10\r\npic_grade=film\r\npic_vignette=off\r\npic_grain=0.25\r\npic_aniso=16\r\npic_hdr=300\r\nno_rebuild=1\r\nskip_intro=1\r\nomniroll=1\r\nmana_regen=0\r\npower_save=1\r\nvrr=1\r\nboss_rush_souls=5\r\ngpu_smoothing=1\r\ncoop=2\r\ncoop_join=amber-castle-river-moon\r\nextra=PS3_LUT=C:\\luts\\a.png DES_FPS=144\r\nlanguage=fr\r\n[controls]\r\nmove_forward=Z\r\nattack=LMB\r\nroll=F7+SPACE\r\nlock_on=TAB+MMB\r\n";

    #[test]
    fn only_a_missing_ini_is_saved_over_as_empty() {
        let d = std::env::temp_dir().join(format!("des_ini_unreadable_{}", std::process::id()));
        std::fs::create_dir_all(d.join("launcher.ini")).unwrap(); // a folder: there, and not readable
        assert!(Ini::load_to_save(&d.join("launcher.ini")).is_err());
        assert!(Ini::load_to_save(&d.join("none.ini")).unwrap().get("launcher", "fps").is_none());
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn lower_resolutions_and_window_shape_round_trip() {
        let env = |ini: &str| env_map(&Ini::parse(ini), &[]);
        let get = |e: &std::collections::BTreeMap<String, Option<String>>, k: &str| e[k].clone();
        let e = env("[launcher]\nres_id=480p\nres_q=4\nshadow_scale=1\npic_size=640x480\npic_shape=crop\npic_upscale=nearest\n");
        assert_eq!(get(&e, "DES_RES_SCALE").as_deref(), Some("0.6667"));
        assert_eq!(get(&e, "LD_RES_SCALE_SHADOW"), None, "no sharper shadows below 1x");
        assert_eq!(get(&e, "DES_SIZE").as_deref(), Some("640x480"));
        assert_eq!(get(&e, "DES_ASPECT").as_deref(), Some("crop"));
        assert_eq!(get(&e, "DES_UPSCALE").as_deref(), Some("nearest"));
        // an older launcher rewrote res_q: the newer word
        assert_eq!(get(&env("[launcher]\nres_id=360p\nres_q=8\n"), "DES_RES_SCALE").as_deref(), Some("2"));
        // saving writes what both launchers read
        let mut ini = Ini::parse("[launcher]\n");
        let old = Settings::default();
        let new = Settings { res_scale: "0.5".into(), window_size: "800x600".into(), aspect: "stretch".into(), ..Default::default() };
        sync_changes(&old, &new, &mut ini);
        let mut back = Settings::default();
        to_settings(&ini, &mut back);
        assert_eq!((back.res_scale.as_str(), back.window_size.as_str(), back.aspect.as_str()), ("0.5", "800x600", "stretch"));
        assert_eq!(ini.get("launcher", "res_id").as_deref(), Some("360p"));
    }

    #[test]
    fn the_true_picture_shape_reaches_the_game_and_back() {
        let env = |ini: &str| env_map(&Ini::parse(ini), &[]);
        let e = env("[launcher]\npic_screen=4:3\npic_size=1280x960\n");
        assert_eq!(e.get("DES_SCREEN").cloned().flatten().as_deref(), Some("4:3"));
        assert_eq!(e.get("DES_SIZE").cloned().flatten().as_deref(), Some("1280x960"));
        assert_eq!(env("[launcher]\n").get("DES_SCREEN").cloned().flatten(), None);
        let mut s = Settings::default();
        to_settings(&Ini::parse("[launcher]\npic_screen=21:9\n"), &mut s);
        assert_eq!(s.screen_shape, "21:9");
    }

    #[test]
    fn the_mod_menu_reaches_the_game_and_back() {
        let env = |ini: &str| env_map(&Ini::parse(ini), &[]);
        assert_eq!(env("[launcher]\nmod_menu=1\n").get("DES_MODMENU").cloned().flatten().as_deref(), Some("1"));
        assert_eq!(env("[launcher]\nmod_menu=0\n").get("DES_MODMENU").cloned().flatten(), None);
        assert!(env("[launcher]\n").contains_key("DES_MODMENU"), "cleared when the box is off, like the other options");
        let mut s = Settings::default();
        to_settings(&Ini::parse("[launcher]\nmod_menu=1\n"), &mut s);
        assert!(s.mod_menu);
        let mut ini = Ini::parse("[launcher]\n");
        let new = Settings { mod_menu: true, ..Default::default() };
        sync_changes(&Settings::default(), &new, &mut ini);
        assert_eq!(ini.get("launcher", "mod_menu").as_deref(), Some("1"));
    }

    #[test]
    fn a_fixture_ini_gives_the_classic_s_environment() {
        let ini = Ini::parse(FIXTURE);
        let e = env_map(&ini, &[("PS3_LANG".into(), "fr".into())]);
        let want: &[(&str, Option<&str>)] = &[
            ("DES_FPS", Some("144")), // the extra settings win over the choice (90)
            ("LD_RES_SCALE", None),
            ("LD_ASPECT", None),
            ("LD_UPSCALE", None),
            ("DES_RES_SCALE", Some("1.5")),
            ("LD_RES_SCALE_SHADOW", Some("1")),
            ("DES_GAME", Some("game")),
            ("DES_BOSS_RUSH", None),
            ("DES_BR_SOULS", None),
            ("DES_RANDOM", None),
            ("DES_RANDOM_HP", None),
            ("DES_RANDOM_RUN", None),
            ("DES_FULLSCREEN", Some("1")),
            ("DES_MOVIES", Some("0")),
            ("DES_GOD", Some("1")),
            ("DES_EASY", None),
            ("DES_RECORD", Some("0")),
            ("LD_TEX_DUMP", None),
            ("PAD_KEYS_BY_LETTER", Some("1")),
            ("PAD_KEYS", Some("move_forward=Z")),
            ("DES_AFFINITY", Some("0")),
            ("DES_SIZE", None),
            ("DES_ASPECT", None),
            ("DES_UPSCALE", None),
            ("DES_SCREEN", None),
            ("PS3_AA", Some("smaa")),
            ("PS3_SHARPEN", Some("0.50")),
            ("PS3_VIBRANCE", None),
            ("PS3_CONTRAST", Some("1.10")),
            ("PS3_LUT_PRESET", Some("film")),
            ("PS3_VIGNETTE", None),
            ("PS3_GRAIN", Some("0.25")),
            ("PS3_ANISO", Some("16")),
            ("DES_HDR", Some("300")),
            ("DES_NO_REBUILD", Some("1")),
            ("DES_SKIP_INTRO", Some("1")),
            ("DES_OMNIROLL", Some("1")),
            ("DES_MANA_REGEN", None),
            ("DES_MODMENU", None),
            ("DES_POWER_SAVE", Some("1")),
            ("DES_VRR", Some("1")),
            ("LD_GPU_WARM", Some("2")),
            ("DES_COOP", Some("join")),
            ("DES_COOP_JOIN", Some("amber-castle-river-moon")),
            ("PS3_LANG", Some("fr")),
            ("PS3_LUT", Some("C:\\luts\\a.png")),
            ("DES_LAUNCHER", Some("1")),
        ];
        for (k, v) in want {
            assert_eq!(e.get(*k).cloned().flatten().as_deref(), *v, "{k}");
            assert!(e.contains_key(*k), "{k} is neither set nor cleared");
        }
        assert_eq!(e.len(), want.len());
        assert_eq!(language(&ini), "fr");
        assert_eq!(game_dir(&ini), "game");
    }

    #[test]
    fn an_empty_ini_is_the_classic_s_defaults() {
        let e = env_map(&Ini::default(), &[]);
        let set: Vec<(&str, &str)> = e.iter().filter_map(|(k, v)| v.as_deref().map(|v| (k.as_str(), v))).collect();
        // vibrance and contrast default to Off (unset); the game folder is game
        assert_eq!(set, [("DES_GAME", "game"), ("DES_LAUNCHER", "1")]);
    }

    #[test]
    fn boss_rush_turns_co_op_off_and_old_extra_warm_ticks_the_box() {
        let ini = Ini::parse("[launcher]\ngame=3\nboss_rush_souls=10\ncoop=1\nextra=LD_GPU_WARM=2 FOO=1\n");
        let e = env_map(&ini, &[]);
        assert_eq!(e["DES_GAME"], None);
        assert_eq!(e["DES_BOSS_RUSH"].as_deref(), Some("1"));
        assert_eq!(e["DES_BR_SOULS"].as_deref(), Some("10"));
        assert_eq!(e["DES_COOP"], None);
        assert_eq!(e["LD_GPU_WARM"].as_deref(), Some("2"));
        assert_eq!(e["FOO"].as_deref(), Some("1"));
        // older launchers wrote only res_scale (whole numbers)
        let e = env_map(&Ini::parse("[launcher]\nres_scale=2\n"), &[]);
        assert_eq!(e["DES_RES_SCALE"].as_deref(), Some("2"));
    }

    #[test]
    fn randomiser_choices_of_the_classic_are_kept_and_played() {
        for (n, id, mode, hp) in [(4, "random", "items", None), (5, "random_enemies", "enemies", Some("own")), (6, "random_both", "both", Some("own"))] {
            let mut ini = Ini::parse(&format!("[launcher]\ngame={n}\nrandom_hp=1\ncoop=1\n"));
            let e = env_map(&ini, &[]);
            assert_eq!(e["DES_RANDOM"].as_deref(), Some(mode));
            assert_eq!(e["DES_RANDOM_HP"].as_deref(), hp);
            assert_eq!((&e["DES_GAME"], &e["DES_BOSS_RUSH"], &e["DES_COOP"]), (&None, &None, &None));
            assert_eq!(game_dir(&ini), "game");
            let mut s = Settings::default();
            to_settings(&ini, &mut s);
            assert_eq!((s.game_copy.as_str(), s.random_hp.as_str()), (id, "own"));
            // saving something else keeps the choice; choosing it here writes the classic's number
            let mut other = s.clone();
            other.god_mode = true;
            sync_changes(&s, &other, &mut ini);
            assert_eq!(ini.get("launcher", "game"), Some(n.to_string()));
            let mut fresh = Ini::parse("[launcher]\n");
            sync_changes(&Settings::default(), &s, &mut fresh);
            assert_eq!(fresh.get("launcher", "game"), Some(n.to_string()));
            assert_eq!(fresh.get("launcher", "random_hp").as_deref(), Some("1"));
        }
    }

    #[test]
    fn what_is_shown_is_played_after_an_install_into_a_new_folder() {
        // launcher.json of the old install, a new folder's launcher.ini (issue 88)
        let shown = Settings {
            res_scale: "4".into(), aa: "smaa".into(), sharpen: 0.5, aniso: 16, window_mode: "borderless".into(), window_size: "2560x1440".into(),
            vrr: true, movies: false, record: false, pin_cores: false, god_mode: true, hdr: "300".into(), extra_env: "A=1\nB=2".into(), ..Default::default()
        };
        for text in ["", "[launcher]\nfps=5\ncustom_fps=116\n"] {
            let mut ini = Ini::parse(text);
            let mut s = shown.clone();
            to_settings(&ini, &mut s);
            assert!(fill_missing(&s, &mut ini));
            let e = env_map(&ini, &[]);
            for (k, v) in [("DES_RES_SCALE", "4"), ("PS3_AA", "smaa"), ("PS3_SHARPEN", "0.50"), ("PS3_ANISO", "16"), ("DES_FULLSCREEN", "1"), ("DES_SIZE", "2560x1440"),
                ("DES_VRR", "1"), ("DES_MOVIES", "0"), ("DES_RECORD", "0"), ("DES_AFFINITY", "0"), ("DES_GOD", "1"), ("DES_HDR", "300"), ("A", "1"), ("B", "2")] {
                assert_eq!(e[k].as_deref(), Some(v), "{k}");
            }
            assert_eq!(e["DES_FPS"].as_deref(), (!text.is_empty()).then_some("116"));
            let mut back = s.clone();
            to_settings(&ini, &mut back);
            assert_eq!(serde_json::to_value(&back).unwrap(), serde_json::to_value(&s).unwrap(), "shown as before");
            assert!(!fill_missing(&s, &mut ini), "once");
        }
        // lines that are there stay, whatever the settings say; nothing is written for the defaults
        let mut ini = Ini::parse("[launcher]\nres_q=8\npic_aa=off\ngod_mode=0\nmovies=1\n");
        fill_missing(&shown, &mut ini);
        let e = env_map(&ini, &[]);
        assert_eq!((e["DES_RES_SCALE"].as_deref(), &e["PS3_AA"], &e["DES_GOD"], &e["DES_MOVIES"]), (Some("2"), &None, &None, &None));
        let mut ini = Ini::parse("[controls]\nattack=LMB\n");
        let mut s = Settings::default();
        to_settings(&ini, &mut s);
        assert!(!fill_missing(&s, &mut ini));
        // text the ini cannot hold is not cut
        let spaced = Settings { extra_env: "PS3_LUT=C:\\my luts\\a.png\nA=1".into(), ..s };
        assert!(!fill_missing(&spaced, &mut ini));
    }

    #[test]
    fn every_variable_game_env_sets_is_named() {
        for (n, _) in game_env(&Ini::parse(""), &[]) {
            assert!(ENV_NAMES.contains(&n.as_str()), "{n}");
        }
    }

    #[test]
    fn settings_round_trip_and_only_changes_are_written() {
        let mut ini = Ini::parse(FIXTURE);
        let mut s = Settings::default();
        to_settings(&ini, &mut s);
        assert_eq!((s.fps.as_str(), s.custom_fps), ("custom", 90), "the classic's Custom... rate is shown as it is");
        assert!(s.vrr && s.power_save && s.shadow_scale && s.keys_by_letter && s.no_rebuild && s.gpu_warm);
        assert!(!s.pin_cores && !s.record && !s.tex_dump);
        assert_eq!(s.hdr, "300");
        assert_eq!(s.res_scale, "1.5");
        assert_eq!(s.window_mode, "borderless");
        assert!(!s.movies && s.skip_intro && s.god_mode && s.omniroll && !s.mana_regen);
        assert_eq!((s.coop.as_str(), s.coop_join.as_str()), ("join", "amber-castle-river-moon"));
        assert_eq!((s.aa.as_str(), s.sharpen, s.aniso, s.lut_preset.as_str()), ("smaa", 0.5, 16, "film"));
        assert_eq!(s.extra_env, "PS3_LUT=C:\\luts\\a.png\nDES_FPS=144");
        // saving an unrelated change keeps fps=5 (custom) in the ini
        let mut n = s.clone();
        n.god_mode = false;
        n.sharpen = 0.8;
        n.contrast = 1.0;
        sync_changes(&s, &n, &mut ini);
        assert_eq!(ini.get("launcher", "fps").as_deref(), Some("5"));
        assert_eq!(ini.get("launcher", "god_mode").as_deref(), Some("0"));
        assert_eq!(ini.get("launcher", "pic_sharpen").as_deref(), Some("0.75"));
        assert_eq!(ini.get("launcher", "pic_contrast").as_deref(), Some("off"));
        assert_eq!(ini.get("controls", "move_forward").as_deref(), Some("Z"));
        // a new key goes at the end of its section, before [controls]
        let mut n2 = n.clone();
        n2.fps = "30".into();
        let mut fresh = Ini::parse("[launcher]\nmovies=1\n[controls]\nattack=LMB\n");
        sync_changes(&n, &n2, &mut fresh);
        assert_eq!(fresh.text(), "[launcher]\r\nmovies=1\r\nfps=1\r\n[controls]\r\nattack=LMB\r\n");
    }

    #[test]
    fn encodings() {
        let d = std::env::temp_dir().join(format!("ds-ini-{}", std::process::id()));
        let _ = std::fs::create_dir_all(&d);
        let p = d.join("launcher.ini");
        let mut bytes = vec![0xFF, 0xFE];
        for u in "[launcher]\r\ncoop_join=café\r\n".encode_utf16() {
            bytes.extend_from_slice(&u.to_le_bytes());
        }
        std::fs::write(&p, &bytes).unwrap();
        let mut ini = Ini::load(&p);
        assert_eq!(ini.encoding, Encoding::Utf16);
        assert_eq!(ini.get("launcher", "coop_join").as_deref(), Some("café"));
        ini.set("launcher", "movies", "0");
        ini.save(&p).unwrap();
        let back = std::fs::read(&p).unwrap();
        assert_eq!(&back[..2], &[0xFF, 0xFE]);
        assert_eq!(Ini::load(&p).get("launcher", "movies").as_deref(), Some("0"));
        // ANSI (cp1252) from WritePrivateProfileStringA-style files
        std::fs::write(&p, b"[launcher]\r\ncoop_join=caf\xe9\r\n").unwrap();
        assert_eq!(Ini::load(&p).get("launcher", "coop_join").as_deref(), Some("café"));
    }

    #[test]
    fn extra_tokens() {
        assert_eq!(parse_extra("A=1  B_2=x=y"), Some(vec![("A".into(), "1".into()), ("B_2".into(), "x=y".into())]));
        assert_eq!(parse_extra("bad"), None);
        assert_eq!(parse_extra("=1"), None);
    }

    #[test]
    fn the_classic_only_choices_are_written_back_when_changed() {
        let mut ini = Ini::parse("[launcher]\r\nfps=2\r\nmovies=1\r\n");
        let mut s = Settings::default();
        to_settings(&ini, &mut s);
        assert_eq!(s.fps, "50");
        assert!(s.pin_cores && s.record && !s.vrr && s.hdr.is_empty(), "the classic's defaults with no line");
        let mut n = s.clone();
        n.fps = "custom".into();
        n.custom_fps = 500;
        n.vrr = true;
        n.pin_cores = false;
        n.hdr = "120".into();
        n.tex_dump = true;
        sync_changes(&s, &n, &mut ini);
        for (k, v) in [("fps", "5"), ("custom_fps", "240"), ("vrr", "1"), ("pin_cores", "0"), ("pic_hdr", "120"), ("dump_textures", "1")] {
            assert_eq!(ini.get("launcher", k).as_deref(), Some(v), "{k}");
        }
        for k in ["power_save", "record", "shadow_scale", "keys_by_letter", "no_rebuild", "gpu_smoothing"] {
            assert_eq!(ini.get("launcher", k), None, "{k} was not changed: not written");
        }
        let e = env_map(&ini, &[]);
        assert_eq!(e["DES_FPS"].as_deref(), Some("240"));
        assert_eq!(e["DES_VRR"].as_deref(), Some("1"));
        assert_eq!(e["DES_AFFINITY"].as_deref(), Some("0"));
        assert_eq!(e["DES_HDR"].as_deref(), Some("120"));
        assert_eq!(e["LD_TEX_DUMP"].as_deref(), Some("1"));
        // back to the list's own choices
        let mut a = n.clone();
        a.fps = "auto".into();
        sync_changes(&n, &a, &mut ini);
        assert_eq!(ini.get("launcher", "fps").as_deref(), Some("0"));
        assert_eq!(env_map(&ini, &[])["DES_FPS"], None);
    }

    #[test]
    fn an_old_gpu_warm_token_ticks_the_box_and_goes_when_it_is_unticked() {
        let mut ini = Ini::parse("[launcher]\r\nextra=LD_GPU_WARM=2 LD_PSO_ASYNC=0\r\n");
        let mut s = Settings::default();
        to_settings(&ini, &mut s);
        assert!(s.gpu_warm);
        assert_eq!(s.extra_env, "LD_PSO_ASYNC=0", "the token is the box, not an extra setting");
        // an unrelated change to the extra settings keeps the GPU warm
        let mut n = s.clone();
        n.extra_env = "LD_PSO_ASYNC=1".into();
        sync_changes(&s, &n, &mut ini);
        assert_eq!(ini.get("launcher", "gpu_smoothing").as_deref(), Some("1"));
        assert_eq!(env_map(&ini, &[])["LD_GPU_WARM"].as_deref(), Some("2"));
        // unticked: off, whatever the extra settings had
        let mut ini2 = Ini::parse("[launcher]\r\nextra=LD_GPU_WARM=2 LD_PSO_ASYNC=0\r\n");
        let mut off = s.clone();
        off.gpu_warm = false;
        sync_changes(&s, &off, &mut ini2);
        assert_eq!(ini2.get("launcher", "extra").as_deref(), Some("LD_PSO_ASYNC=0"));
        assert_eq!(env_map(&ini2, &[])["LD_GPU_WARM"], None);
    }
}

#[cfg(test)]
mod windows_defaults {
    use super::*;

    #[test]
    fn no_line_shows_what_play_passes_and_the_language_is_kept() {
        let mut s = Settings::default();
        to_settings(&Ini::default(), &mut s);
        assert_eq!((s.fps.as_str(), s.br_souls.as_str(), s.game_lang.as_str()), ("auto", "2", "en"));
        let mut new = s.clone();
        new.game_lang = "fr".into();
        new.fps = "60".into();
        let mut ini = Ini::default();
        sync_changes(&s, &new, &mut ini);
        assert_eq!(ini.get("launcher", "language").as_deref(), Some("fr"));
        assert_eq!(ini.get("launcher", "fps").as_deref(), Some("3"));
    }
}

#[cfg(test)]
mod controls {
    use super::*;

    fn at(name: &str) -> usize {
        ACTIONS.iter().position(|a| a.0 == name).unwrap()
    }
    fn k(a: &str, b: &str) -> Keys {
        [a.into(), b.into()]
    }

    #[test]
    fn default_keys_are_key_names() {
        for (name, def) in ACTIONS {
            assert!(def.split('+').all(is_key_name), "{name}={def}");
        }
        assert!(is_key_name("W") && is_key_name("7") && !is_key_name("w") && !is_key_name("F1") && !is_key_name("F7"));
    }

    #[test]
    fn missing_is_the_default_empty_is_unbound_and_f7_goes() {
        let ini = Ini::parse("[controls]\nroll=\nlock_on=+MMB\nattack=F7+Q\nparry=\"V\"\nMOVE_BACK = X\n");
        let keys = load_keys(&ini);
        assert_eq!(keys[at("roll")], k("", ""));
        assert_eq!(keys[at("lock_on")], k("MMB", ""));
        assert_eq!(keys[at("attack")], k("Q", ""));
        assert_eq!(keys[at("parry")], k("V", ""));
        assert_eq!(keys[at("move_back")], k("X", ""));
        assert_eq!(keys[at("move_forward")], k("W", ""));
    }

    #[test]
    fn a_key_does_one_thing() {
        let mut keys = default_keys();
        // taken off another action; its second key moves up
        assert_eq!(bind_key(&mut keys, at("roll"), 0, "TAB"), Some(at("lock_on")));
        assert_eq!((&keys[at("roll")], &keys[at("lock_on")]), (&k("TAB", ""), &k("MMB", "")));
        // a second slot on an empty action is the first
        clear_key(&mut keys, at("l3"), 0);
        assert_eq!(bind_key(&mut keys, at("l3"), 1, "Q"), None);
        assert_eq!(keys[at("l3")], k("Q", ""));
        // swapping within one action
        bind_key(&mut keys, at("l3"), 1, "Z");
        bind_key(&mut keys, at("l3"), 1, "Q");
        assert_eq!(keys[at("l3")], k("Z", "Q"));
        assert_eq!(bind_key(&mut keys, at("l3"), 0, "Q"), Some(at("l3")));
        assert_eq!(keys[at("l3")], k("Q", ""));
        // right-click on the first slot
        clear_key(&mut keys, at("interact"), 0);
        assert_eq!(keys[at("interact")], k("", ""));
    }

    #[test]
    fn the_round_trip_keeps_the_rest_of_the_file() {
        let dir = std::env::temp_dir().join(format!("ds-controls-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("launcher.ini");
        // ANSI bytes (0xE9) on lines this does not touch
        let before: &[u8] = b"; mine\r\n[launcher]\r\ngame=6\r\nextra=NAME=Jos\xE9\r\n\r\n[controls]\r\nroll=Q\r\nfuture=1\r\n\r\n[other]\r\nroll=keep\r\n";
        std::fs::write(&path, before).unwrap();
        let mut ini = Ini::load(&path);
        let mut keys = load_keys(&ini);
        bind_key(&mut keys, at("attack"), 1, "MB4");
        clear_key(&mut keys, at("select"), 0);
        save_keys(&mut ini, &keys);
        ini.save(&path).unwrap();
        let after = std::fs::read(&path).unwrap();
        let has = |n: &[u8]| after.windows(n.len()).any(|w| w == n);
        assert!(after.starts_with(b"; mine\r\n[launcher]\r\ngame=6\r\nextra=NAME=Jos\xE9\r\n\r\n[controls]\r\nroll=Q\r\nfuture=1\r\n"));
        assert!(has(b"\r\n[other]\r\nroll=keep\r\n") && has(b"\r\nattack=LMB+MB4\r\n") && has(b"\r\nselect=\r\n"));
        assert!(has(b"\r\nmove_forward=W\r\n") && has(b"\r\nlock_on=TAB+MMB\r\n"));
        let back = Ini::load(&path);
        assert_eq!(load_keys(&back), keys);
        assert_eq!(pad_keys(&back).as_deref(), Some("attack=LMB+MB4;roll=Q;select="));
        // the classic reads it with this very call
        #[cfg(windows)]
        for ((name, def), want) in ACTIONS.iter().zip(&keys) {
            #[link(name = "kernel32")]
            extern "system" {
                fn GetPrivateProfileStringW(s: *const u16, k: *const u16, d: *const u16, out: *mut u16, n: u32, f: *const u16) -> u32;
            }
            let w = |s: &str| s.encode_utf16().chain([0]).collect::<Vec<u16>>();
            let mut buf = [0u16; 64];
            let n = unsafe { GetPrivateProfileStringW(w("controls").as_ptr(), w(name).as_ptr(), w(def).as_ptr(), buf.as_mut_ptr(), 64, w(path.to_str().unwrap()).as_ptr()) };
            assert_eq!(String::from_utf16_lossy(&buf[..n as usize]), join_keys(want), "{name}");
        }
        // reset writes every default, as the classic does
        let mut ini = back;
        save_keys(&mut ini, &default_keys());
        assert_eq!(pad_keys(&ini), None);
        assert_eq!(ini.get("controls", "roll").as_deref(), Some("SPACE"));
        assert_eq!(ini.get("controls", "future").as_deref(), Some("1"));
        let _ = std::fs::remove_file(&path);
        let _ = std::fs::remove_dir(&dir);
    }
}
