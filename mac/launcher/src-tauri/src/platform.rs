//! What differs between the systems the launcher runs on: where the game is built, which script
//! plays it, installs it and rebuilds it, and how a script is started. Everything else in lib.rs is
//! the same on macOS (Metal), Linux (the native Vulkan build) and Windows (the D3D12 build).
//!
//! | | macOS | Linux | Windows |
//! |---|---|---|---|
//! | build | port/build_mac | port/build_linux | port/build_opt |
//! | game | DemonsSoulsRecomp (+ _window host) | DemonsSoulsRecomp | DemonsSoulsRecomp.exe |
//! | Play | mac/play.sh | linux/native/play.sh | PLAY.bat |
//! | install | mac/install.sh (via install.zsh) | linux/native/build.sh, all steps | SETUP.bat |
//! | rebuild | mac/rebuild.sh <steps> | linux/native/build.sh <steps> | BUILD.bat |
//! | controls file | mac/input.toml | linux/native/input.toml | (PAD_KEYS from PLAY.bat) |

use std::path::{Path, PathBuf};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Os {
    Mac,
    Linux,
    Windows,
}

pub const OS: Os = if cfg!(target_os = "macos") {
    Os::Mac
} else if cfg!(windows) {
    Os::Windows
} else {
    Os::Linux
};

/// The build folder, under the port folder.
pub fn build_dir() -> &'static str {
    match OS {
        Os::Mac => "port/build_mac",
        Os::Linux => "port/build_linux",
        Os::Windows => "port/build_opt",
    }
}

/// The game's executable file name in the build folder.
pub fn game_file() -> &'static str {
    match OS {
        Os::Windows => "DemonsSoulsRecomp.exe",
        _ => "DemonsSoulsRecomp",
    }
}

/// The process name to look for (pgrep -x / tasklist).
pub fn game_process() -> &'static str {
    game_file()
}

/// The window host that must be built next to the game (macOS only).
pub fn window_file() -> Option<&'static str> {
    match OS {
        Os::Mac => Some("DemonsSoulsRecomp_window"),
        _ => None,
    }
}

/// The script Play runs, under the port folder.
pub fn play_script() -> &'static str {
    match OS {
        Os::Mac => "mac/play.sh",
        Os::Linux => "linux/native/play.sh",
        Os::Windows => "PLAY.bat",
    }
}

/// The script a rebuild runs.
pub fn rebuild_script() -> &'static str {
    match OS {
        Os::Mac => "mac/rebuild.sh",
        Os::Linux => "linux/native/build.sh",
        Os::Windows => "BUILD.bat",
    }
}

/// The script that does a whole install in a checkout of the sources. Its presence marks a
/// checkout an install can work in.
pub fn install_script() -> &'static str {
    match OS {
        Os::Mac => "mac/install.sh",
        Os::Linux => "linux/native/build.sh",
        Os::Windows => "SETUP.bat",
    }
}

/// The port's own controls file (PS3_INPUT_MAP's base), when the system has one.
pub fn base_input_map() -> Option<&'static str> {
    match OS {
        Os::Mac => Some("mac/input.toml"),
        Os::Linux => Some("linux/native/input.toml"),
        Os::Windows => None,
    }
}

/// A checkout of this port: the setup is there and the play script starts the game.
pub fn is_port_checkout(p: &Path) -> bool {
    if !p.join("setup/setup.py").is_file() {
        return false;
    }
    match std::fs::read_to_string(p.join(play_script())) {
        Ok(t) => t.contains("DemonsSoulsRecomp"),
        Err(_) => false,
    }
}

/// The user's home folder.
pub fn home() -> PathBuf {
    let var = if OS == Os::Windows { "USERPROFILE" } else { "HOME" };
    std::env::var_os(var).map(PathBuf::from).unwrap_or_else(|| PathBuf::from("."))
}

/// The launcher's own folder (launcher.json, the controls file, backups, reports, cloned sources).
pub fn data_root() -> PathBuf {
    match OS {
        Os::Mac => home().join("Library/Application Support/demons-souls-recomp"),
        Os::Windows => std::env::var_os("APPDATA").map(PathBuf::from).unwrap_or_else(|| home().join("AppData/Roaming")).join("demons-souls-recomp"),
        Os::Linux => std::env::var_os("XDG_DATA_HOME").map(PathBuf::from).unwrap_or_else(|| home().join(".local/share")).join("demons-souls-recomp"),
    }
}

/// The program and arguments that run a script of the port (`rel` under the port folder) with `args`.
pub fn script_argv(root: &Path, rel: &str, args: &[&str]) -> Vec<String> {
    let p = root.join(rel).to_string_lossy().into_owned();
    let mut v = match OS {
        Os::Mac => vec!["/bin/zsh".to_string(), p],
        Os::Linux => vec!["/bin/bash".to_string(), p],
        // cmd /c "<bat>" ...: the .bat files cd to their own folder
        Os::Windows => vec!["cmd".to_string(), "/d".to_string(), "/c".to_string(), p],
    };
    v.extend(args.iter().map(|a| a.to_string()));
    v
}

/// The program that opens a URL or a file in its default application.
pub fn opener() -> &'static str {
    match OS {
        Os::Mac => "open",
        Os::Linux => "xdg-open",
        Os::Windows => "explorer",
    }
}

/// The Python of the port's own venv.
pub fn venv_python(root: &Path) -> PathBuf {
    match OS {
        Os::Windows => root.join(".venv/Scripts/python.exe"),
        _ => root.join(".venv/bin/python"),
    }
}

/// The name shown for the system ("macOS", "Linux", "Windows").
pub fn os_name() -> &'static str {
    match OS {
        Os::Mac => "macOS",
        Os::Linux => "Linux",
        Os::Windows => "Windows",
    }
}

/// Windows' setup.py announces its steps as "=== [n/6] <what>"; the window's progress follows
/// "==> <step>" lines (mac/install.sh, linux/native/build.sh). The six steps, in setup.py's order,
/// as the progress bar's steps.
pub fn windows_step(line: &str) -> Option<&'static str> {
    let rest = line.trim_start().strip_prefix("=== [")?;
    let n: u32 = rest.split('/').next()?.trim().parse().ok()?;
    Some(match n {
        1 => "game",
        2 => "decrypt",
        3 => "toolkit",
        4 => "lift",
        5 => "lift",
        _ => "build",
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn windows_steps() {
        assert_eq!(windows_step("=== [1/6] game files"), Some("game"));
        assert_eq!(windows_step("  === [6/6] build"), Some("build"));
        assert_eq!(windows_step("==> build"), None);
    }

    #[test]
    fn script_argv_shape() {
        let a = script_argv(Path::new("/p"), "x.sh", &["deps"]);
        assert_eq!(a.last().unwrap(), "deps");
        assert!(a.iter().any(|s| s.ends_with("x.sh")));
    }
}
