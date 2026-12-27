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
    match OS {
        Os::Linux => "ppu main", // the game names its first thread so, and pgrep -x goes by that
        _ => game_file(),
    }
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
    // Linux: another folder for a second set of settings (a test copy)
    if let Some(d) = std::env::var_os("DES_LAUNCHER_DATA").filter(|d| OS == Os::Linux && !d.is_empty()) {
        return PathBuf::from(d);
    }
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

/// Command::new for a program outside the launcher: from an AppImage, without the AppImage's own
/// library, GTK and Python paths (linux.rs clean_env).
pub fn command(program: impl AsRef<std::ffi::OsStr>) -> std::process::Command {
    #[allow(unused_mut)]
    let mut cmd = std::process::Command::new(program);
    #[cfg(target_os = "linux")]
    if let Ok(appdir) = std::env::var("APPDIR") {
        let vars = std::env::vars_os().filter_map(|(k, v)| Some((k.into_string().ok()?, v.into_string().ok()?)));
        for (k, v) in crate::linux::clean_env(vars, &appdir) {
            match v {
                Some(v) => cmd.env(k, v),
                None => cmd.env_remove(k),
            };
        }
    }
    cmd
}

/// The Command for an argv from `script_argv` / `launch_argv`. On Windows `cmd /d /c <bat> args`
/// becomes `cmd /d /s /c ""<bat>" args"` (raw): with plain argument quoting, cmd strips the quotes
/// around a .bat path and then splits it at `(`, `)` or `&` (a folder such as
/// `Downloads\DemonsSouls(1)` would not start at all). Elsewhere it is argv as it is.
pub fn command_of(argv: &[String]) -> std::process::Command {
    #[cfg(windows)]
    if argv.len() >= 4 && argv[0] == "cmd" && argv[1] == "/d" && argv[2] == "/c" {
        use std::os::windows::process::CommandExt;
        let mut cmd = std::process::Command::new("cmd");
        cmd.raw_arg(cmd_line(&argv[3], &argv[4..]));
        return cmd;
    }
    let mut cmd = command(&argv[0]);
    cmd.args(&argv[1..]);
    cmd
}

/// `/d /s /c ""<bat>" <args>"`: /s takes off exactly the outer quotes; the .bat path keeps its own,
/// and an argument with a space or a cmd special character is quoted too (a path can hold no `"`).
#[cfg_attr(not(windows), allow(dead_code))]
pub fn cmd_line(bat: &str, args: &[String]) -> String {
    let mut line = format!("\"{bat}\"");
    for a in args {
        line.push(' ');
        if a.is_empty() || a.chars().any(|c| " \t&()[]{}^=;!'+,`~|<>".contains(c)) {
            line.push('"');
            line.push_str(a);
            line.push('"');
        } else {
            line.push_str(a);
        }
    }
    format!("/d /s /c \"{line}\"")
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
    fn cmd_line_keeps_the_bat_path_whole() {
        let l = cmd_line(r"C:\Games\DemonsSouls(1)\PLAY.bat", &["--jobs".into(), "8".into(), r"D:\a b\x.iso".into()]);
        assert_eq!(l, r#"/d /s /c ""C:\Games\DemonsSouls(1)\PLAY.bat" --jobs 8 "D:\a b\x.iso"""#);
    }

    #[cfg(windows)]
    #[test]
    fn a_bat_in_a_folder_with_parentheses_starts() {
        let d = std::env::temp_dir().join(format!("ds_cmd_{}", std::process::id())).join("kit(1)&x");
        std::fs::create_dir_all(&d).unwrap();
        let bat = d.join("t.bat");
        std::fs::write(&bat, "@echo ran %1\r\n").unwrap();
        let argv = vec!["cmd".to_string(), "/d".into(), "/c".into(), bat.to_string_lossy().into_owned(), "ok".into()];
        let out = command_of(&argv).output().unwrap();
        let _ = std::fs::remove_dir_all(d.parent().unwrap());
        assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
        assert_eq!(String::from_utf8_lossy(&out.stdout).trim(), "ran ok");
    }

    #[test]
    fn script_argv_shape() {
        let a = script_argv(Path::new("/p"), "x.sh", &["deps"]);
        assert_eq!(a.last().unwrap(), "deps");
        assert!(a.iter().any(|s| s.ends_with("x.sh")));
    }
}
