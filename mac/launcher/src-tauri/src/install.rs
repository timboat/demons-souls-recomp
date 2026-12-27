//! "Install the game": the player's own disc image in, a build Play can run out. The work is the
//! repository's `mac/install.sh` (deps, venv, game, decrypt, toolkit, lift, build); `install.zsh`
//! (bundled into the binary) clones the sources first when there is no checkout, and lib.rs's
//! `start_install` runs it. This module checks the inputs before it starts.
//!
//! The disc key, when the image needs one, is only handed on (DES_KEY) to
//! `tools/iso_extract.py`; the decryption keys for the EBOOT are fetched by the
//! port's own `tools/fetch_keys.py` into a file outside the repository.

use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

pub const SCRIPT: &str = include_str!("install.zsh");
/// The Linux install (the native build): the sources, then linux/native/build.sh with every step.
pub const SCRIPT_LINUX: &str = include_str!("install_linux.sh");

/// The install's command: macOS nice zsh -c install.zsh; Linux nice bash -c install_linux.sh; Windows
/// the folder's own SETUP.bat with the image, the key and the update choice (a Windows install is a
/// release folder or a checkout already: the launcher sits in it). The environment from
/// `Checked::env` comes on top.
pub fn command(target: &Path, c: &Checked) -> Result<std::process::Command, String> {
    use crate::platform::{Os, OS};
    match OS {
        Os::Mac => {
            let mut cmd = crate::platform::command("/usr/bin/nice");
            cmd.args(["-n", "10", "/bin/zsh", "-c", SCRIPT]);
            Ok(cmd)
        }
        Os::Linux => {
            let mut cmd = crate::platform::command("nice");
            cmd.args(["-n", "10", "/bin/bash", "-c", SCRIPT_LINUX]);
            Ok(cmd)
        }
        Os::Windows => {
            let setup = target.join("SETUP.bat");
            if !setup.is_file() {
                return Err(format!("{}: no SETUP.bat here. Unpack the release zip (or clone the repository) and start the launcher from that folder", target.display()));
            }
            // cmd /d /s /c ""SETUP.bat" ...": platform::command_of keeps a path with ( ) & whole
            let mut argv: Vec<String> = vec!["cmd".into(), "/d".into(), "/c".into(), setup.to_string_lossy().into_owned()];
            if let Some(iso) = &c.iso {
                argv.push(iso.to_string_lossy().into_owned());
            }
            if let Some(k) = &c.key {
                argv.extend(["--key".to_string(), k.to_string()]);
            }
            argv.push(if c.no_update { "--no-update" } else { "--with-update" }.to_string());
            let mut cmd = crate::platform::command_of(&argv);
            // no questions: the folder is the one chosen, the answers are the defaults
            cmd.env("DS_ASSUME_YES", "1").env("DS_INSTALL_HERE", "1");
            crate::no_console(&mut cmd);
            Ok(cmd)
        }
    }
}

/// The steps an install announces, in order (src/progress.ts has the same).
#[cfg(test)]
pub const STEPS: &[&str] = &["sources", "deps", "venv", "game", "decrypt", "toolkit", "lift", "build"];

/// The free space an install asks for (mac/install.sh's NEED_GB): the game files about 8 GB, the
/// lift and the build about 1.2 GB, the toolkit and the venv 0.3 GB, with room on the way.
pub const NEED_GB: u64 = 14;

/// Homebrew formulas the build needs (git and the compiler come with Apple's Command Line Tools),
/// and what shows each one is installed. FFmpeg is for the movies (loaded at run time); without it
/// the game runs and skips them, so it is optional. CMake and Ninja are not among them: they come
/// with the setup's own .venv (setup/requirements.txt; docs/NOTES.md fix 242).
pub const BREW_NEEDS: &[(&str, &[&str])] = &[
    ("sdl2", &["lib/libSDL2.dylib", "opt/sdl2", "opt/sdl2-compat"]),
    ("glslang", &["bin/glslangValidator", "opt/glslang"]),
    ("spirv-cross", &["bin/spirv-cross", "opt/spirv-cross"]),
    ("ffmpeg", &["lib/libavcodec.dylib", "opt/ffmpeg"]),
    // any Python 3.10+ will do; Apple's is 3.9
    ("python@3.12", &["bin/python3.12", "bin/python3.13", "bin/python3.14", "bin/python3.11", "bin/python3.10"]),
];

pub fn brew_missing(prefix: &Path) -> Vec<&'static str> {
    brew_missing_in(prefix, Path::new("/usr/local"))
}

/// A Python 3.10+ from python.org counts too: its python3.x is in /usr/local/bin (`other`), where
/// mac/env.sh looks as well, so the install must not ask Homebrew for a second one.
pub fn brew_missing_in(prefix: &Path, other: &Path) -> Vec<&'static str> {
    BREW_NEEDS
        .iter()
        .filter(|(f, marks)| {
            !marks.iter().any(|m| prefix.join(m).exists() || (f.starts_with("python@") && other.join(m).exists()))
        })
        .map(|(f, _)| *f)
        .collect()
}

/// What the player chose, as the Home card sends it (and the settings keep it).
#[derive(Serialize, Deserialize, Clone, Debug, Default, PartialEq)]
#[serde(rename_all = "camelCase", default)]
pub struct Inputs {
    /// The disc image (.iso, or a Redump .zip holding one), or a dumped disc folder with PS3_GAME/.
    pub iso: String,
    /// The disc key of an encrypted (Redump) image: 32 hex digits or a .dkey file. Empty: a .dkey
    /// next to the image, or none for a decrypted image.
    pub key: String,
    /// The Asian and Japanese discs' official update 1.04 is NOT to be installed (DES_UPDATE=0 for
    /// mac/setup_steps.py). Off by default: those discs get their update, as on a PS3.
    pub no_update: bool,
    /// The folder the player chose to install into ("Install into"). Empty: the launcher's data
    /// folder. See `dest_root`.
    pub dest: String,
}

/// The folder an install makes inside the one the player chose.
pub const DEST_NAME: &str = "demons-souls-recomp";

/// Where an install into the folder `chosen` goes: `chosen` itself when it is a checkout of the sources
/// already, else `chosen/demons-souls-recomp`, so a drive or a folder with other things in it can be
/// picked (install.zsh never clones into, or removes, the chosen folder itself). None: none chosen.
pub fn dest_root(chosen: &str) -> Result<Option<PathBuf>, String> {
    if chosen.trim().is_empty() {
        return Ok(None);
    }
    let p = plain_absolute("the install folder", chosen)?;
    if p.join(crate::platform::install_script()).is_file() {
        return Ok(Some(p));
    }
    Ok(Some(p.join(DEST_NAME)))
}

fn plain_absolute(what: &str, p: &str) -> Result<PathBuf, String> {
    let path = PathBuf::from(p.trim());
    if p.trim().is_empty() {
        return Err(format!("choose {what} first"));
    }
    if !path.is_absolute() || path.components().any(|c| matches!(c, std::path::Component::ParentDir)) {
        return Err(format!("{what}: {} is not a plain absolute path", path.display()));
    }
    Ok(path)
}

/// A disc key as typed: 32 hex digits (spaces and dashes allowed), or a key file.
pub fn key_text_ok(k: &str) -> bool {
    let hex: String = k.chars().filter(|c| !c.is_whitespace() && *c != '-').collect();
    hex.len() == 32 && hex.chars().all(|c| c.is_ascii_hexdigit())
}

/// The inputs, checked as far as can be without reading the image: an .iso or .zip file, or a
/// folder holding PS3_GAME/USRDIR/EBOOT.BIN; a key that is 32 hex digits or an existing file.
/// `extracted`: game/ is already there, and the image is not needed any more.
pub fn check(i: &Inputs, extracted: bool) -> Result<Checked, String> {
    let iso = if i.iso.trim().is_empty() && extracted {
        None
    } else {
        let p = plain_absolute("the disc image", &i.iso)?;
        if p.is_dir() {
            if !p.join("PS3_GAME/USRDIR/EBOOT.BIN").is_file() {
                return Err(format!("{}: a dumped disc folder has PS3_GAME/USRDIR/EBOOT.BIN inside", p.display()));
            }
        } else if !p.is_file() {
            return Err(format!("the disc image: {} is not there", p.display()));
        } else if !p.extension().is_some_and(|e| e.eq_ignore_ascii_case("iso") || e.eq_ignore_ascii_case("zip")) {
            return Err(format!("{}: not an .iso or a .zip", p.display()));
        }
        Some(p)
    };
    let k = i.key.trim();
    let key = if k.is_empty() {
        None
    } else if key_text_ok(k) {
        Some(k.to_string())
    } else {
        let p = plain_absolute("the disc key", k)?;
        if !p.is_file() {
            return Err(format!("the disc key: give its 32 hex digits or a .dkey file ({k} is neither)"));
        }
        Some(p.to_string_lossy().into_owned())
    };
    Ok(Checked { iso, key, no_update: i.no_update })
}

#[derive(Debug)]
pub struct Checked {
    pub iso: Option<PathBuf>,
    pub key: Option<String>,
    pub no_update: bool,
}

impl Checked {
    /// The environment `install.zsh` (and so mac/install.sh) reads.
    pub fn env(&self, src: &Path, url: &str, branch: &str) -> Vec<(String, String)> {
        vec![
            ("DES_SRC".into(), src.to_string_lossy().into_owned()),
            ("DES_SOURCES_URL".into(), url.into()),
            ("DES_SOURCES_BRANCH".into(), branch.into()),
            ("DES_ISO".into(), self.iso.as_deref().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default()),
            ("DES_KEY".into(), self.key.clone().unwrap_or_default()),
            ("DES_UPDATE".into(), if self.no_update { "0" } else { "1" }.into()),
        ]
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    fn tmp(tag: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("des-install-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn inputs_are_checked() {
        let d = tmp("inputs");
        let iso = d.join("Demon's Souls (USA).iso");
        fs::write(&iso, "iso").unwrap();
        let ok = Inputs { iso: iso.to_string_lossy().into(), key: String::new(), ..Default::default() };
        let c = check(&ok, false).unwrap();
        assert_eq!(c.iso.as_deref(), Some(iso.as_path()));
        assert!(c.key.is_none());

        // a Redump zip, a dumped folder
        let zip = d.join("Demon's Souls (USA).zip");
        fs::write(&zip, "zip").unwrap();
        assert!(check(&Inputs { iso: zip.to_string_lossy().into(), ..Default::default() }, false).is_ok());
        let dump = d.join("dump");
        fs::create_dir_all(dump.join("PS3_GAME/USRDIR")).unwrap();
        let i = Inputs { iso: dump.to_string_lossy().into(), ..Default::default() };
        assert!(check(&i, false).unwrap_err().contains("PS3_GAME/USRDIR/EBOOT.BIN"));
        fs::write(dump.join("PS3_GAME/USRDIR/EBOOT.BIN"), "self").unwrap();
        assert!(check(&i, false).is_ok());

        // refused: another kind of file, a relative path, nothing before extraction
        let img = d.join("x.img");
        fs::write(&img, "").unwrap();
        assert!(check(&Inputs { iso: img.to_string_lossy().into(), ..Default::default() }, false).unwrap_err().contains("not an .iso"));
        assert!(check(&Inputs { iso: "game.iso".into(), ..Default::default() }, false).unwrap_err().contains("plain absolute"));
        assert!(check(&Inputs::default(), false).is_err());
        assert!(check(&Inputs::default(), true).unwrap().iso.is_none(), "no image needed once game/ is extracted");

        // the key: hex digits as typed, or a file
        let mut i = ok.clone();
        i.key = "0123456789ABCDEF 0123456789abcdef".into();
        assert!(check(&i, false).unwrap().key.is_some());
        i.key = "not a key".into();
        assert!(check(&i, false).is_err());
        let dkey = d.join("Demon's Souls (USA).dkey");
        fs::write(&dkey, [0u8; 16]).unwrap();
        i.key = dkey.to_string_lossy().into();
        assert_eq!(check(&i, false).unwrap().key.as_deref(), Some(dkey.to_string_lossy().as_ref()));
        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn environment_for_the_script() {
        let c = Checked { iso: Some(PathBuf::from("/x/a.iso")), key: None, no_update: false };
        let e: std::collections::BTreeMap<String, String> = c.env(Path::new("/data/src"), "https://example.invalid/r.git", "main").into_iter().collect();
        assert_eq!(e["DES_SRC"], "/data/src");
        assert_eq!(e["DES_ISO"], "/x/a.iso");
        assert_eq!(e["DES_KEY"], "");
        assert_eq!(e["DES_SOURCES_BRANCH"], "main");
        assert_eq!(e["DES_UPDATE"], "1");
        let n = Checked { no_update: true, ..c };
        assert_eq!(n.env(Path::new("/d"), "u", "b").into_iter().find(|(k, _)| k == "DES_UPDATE").unwrap().1, "0");
    }

    #[test]
    fn install_folder() {
        assert_eq!(dest_root("").unwrap(), None);
        assert_eq!(dest_root("  ").unwrap(), None);
        assert!(dest_root("games").unwrap_err().contains("plain absolute"));
        assert!(dest_root("/a/../b").unwrap_err().contains("plain absolute"));
        let d = tmp("dest");
        // a folder with other things in it, or a drive: a folder of its own inside
        assert_eq!(dest_root(&d.to_string_lossy()).unwrap(), Some(d.join(DEST_NAME)));
        // a checkout of the sources: that one
        let inst = d.join(crate::platform::install_script());
        fs::create_dir_all(inst.parent().unwrap()).unwrap();
        fs::write(&inst, "").unwrap();
        assert_eq!(dest_root(&d.to_string_lossy()).unwrap(), Some(d.clone()));
        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn script_runs_the_repository_install() {
        assert!(SCRIPT.contains("==> $*") && SCRIPT.contains("say \"sources"));
        assert!(SCRIPT.contains("exec /bin/zsh \"$DES_SRC/mac/install.sh\""));
        // the steps the repository's scripts announce
        let rebuild = include_str!("../../../rebuild.sh");
        for s in STEPS.iter().filter(|s| **s != "sources") {
            assert!(rebuild.contains(&format!("    {s})")), "{s}");
        }
    }

    #[test]
    fn brew_formulas() {
        let d = tmp("brew");
        let none = d.join("none");
        assert_eq!(brew_missing_in(&d, &none), vec!["sdl2", "glslang", "spirv-cross", "ffmpeg", "python@3.12"]);
        // python.org's Python, outside Homebrew: only the Python is found there
        let other = d.join("usr-local");
        fs::create_dir_all(other.join("bin")).unwrap();
        fs::create_dir_all(other.join("lib")).unwrap();
        fs::write(other.join("bin/python3.12"), "").unwrap();
        fs::write(other.join("lib/libSDL2.dylib"), "").unwrap();
        assert_eq!(brew_missing_in(&d, &other), vec!["sdl2", "glslang", "spirv-cross", "ffmpeg"]);
        fs::create_dir_all(d.join("bin")).unwrap();
        fs::write(d.join("bin/cmake"), "").unwrap();
        fs::write(d.join("bin/python3.14"), "").unwrap();
        fs::create_dir_all(d.join("opt/sdl2-compat")).unwrap();
        assert_eq!(brew_missing_in(&d, &none), vec!["glslang", "spirv-cross", "ffmpeg"]);
        fs::remove_dir_all(&d).unwrap();
    }
}
