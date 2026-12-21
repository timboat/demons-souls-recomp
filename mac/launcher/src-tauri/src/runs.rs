//! The Randomiser's runs, `<port>/random/runs/<n>/` (tools/make_random.py, NOTES fix 260): one world
//! (seed) and its saves each. Read only: nothing under `random/` is ever written, moved or removed
//! here. The rules are the old classic launcher's (scan_runs, restore_run).

use serde::Serialize;
use std::collections::BTreeSet;
use std::fs;
use std::io::Read;
use std::path::Path;

#[derive(Serialize, Debug, Clone, PartialEq, Eq)]
pub struct Run {
    pub number: u32,
    /// "items", "enemies" or "both" as last built; "" when the run has no settings yet.
    pub mode: String,
    /// "own" or "match" as last built; "" when not known.
    pub hp: String,
}

#[derive(Serialize, Debug, Clone, PartialEq, Eq)]
pub struct Runs {
    pub runs: Vec<Run>,
    /// The one played when none is picked: the last played, else 1.
    pub last: u32,
}

/// 1..9999 written in digits (spaces around it allowed), else None: nothing else becomes a path.
pub fn run_number(t: &str) -> Option<u32> {
    let t = t.trim_matches([' ', '\t', '\r', '\n']);
    if t.is_empty() || t.len() > 4 || !t.bytes().all(|c| c.is_ascii_digit()) {
        return None;
    }
    t.parse().ok().filter(|n| *n > 0)
}

fn read_small(p: &Path) -> String {
    let mut b = Vec::new();
    if let Ok(f) = fs::File::open(p) {
        let _ = f.take(256).read_to_end(&mut b);
    }
    String::from_utf8_lossy(&b).into_owned()
}

fn run_setting(text: &str, key: &str, values: &[&str]) -> String {
    let v = text.lines().find_map(|l| l.strip_prefix(key)?.strip_prefix('=')).unwrap_or("");
    if values.contains(&v) { v.to_string() } else { String::new() }
}

/// The runs under `port`, and the one preselected. The single seed and saves of older versions are
/// counted as the run make_random.py will move them to (the first free number).
pub fn scan(port: &Path) -> Runs {
    let state = port.join("random");
    let mut numbers = BTreeSet::new();
    for e in fs::read_dir(state.join("runs")).into_iter().flatten().flatten() {
        let name = e.file_name().to_string_lossy().into_owned();
        if let Some(n) = run_number(&name) {
            if n.to_string() == name && e.path().is_dir() {
                numbers.insert(n);
            }
        }
    }
    let old = state.join("seed.txt").exists()
        || state.join("runs/moving").exists()
        || fs::read_dir(state.join("gamedata")).is_ok_and(|mut d| d.next().is_some());
    let last = if old {
        let n = (1..).find(|n| !numbers.contains(n)).unwrap_or(1);
        numbers.insert(n);
        n
    } else {
        match run_number(&read_small(&state.join("last.txt"))) {
            Some(n) if numbers.contains(&n) => n,
            _ if numbers.contains(&1) => 1,
            _ => numbers.first().copied().unwrap_or(1),
        }
    };
    let runs = numbers
        .into_iter()
        .map(|number| {
            let t = read_small(&state.join("runs").join(number.to_string()).join("settings.txt"));
            Run { number, mode: run_setting(&t, "mode", &["items", "enemies", "both"]), hp: run_setting(&t, "hp", &["match", "own"]) }
        })
        .collect();
    Runs { runs, last }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;
    use std::path::PathBuf;

    fn port(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("rl-runs-{name}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }

    fn put(d: &Path, rel: &str, text: &str) {
        let p = d.join(rel);
        fs::create_dir_all(p.parent().unwrap()).unwrap();
        fs::write(p, text).unwrap();
    }

    fn tree(d: &Path) -> BTreeMap<PathBuf, Vec<u8>> {
        let mut m = BTreeMap::new();
        for e in fs::read_dir(d).unwrap().flatten() {
            if e.path().is_dir() {
                m.insert(e.path(), Vec::new());
                m.extend(tree(&e.path()));
            } else {
                m.insert(e.path(), fs::read(e.path()).unwrap());
            }
        }
        m
    }

    #[test]
    fn numbers_are_digits_only() {
        assert_eq!(run_number(" 7\r\n"), Some(7));
        assert_eq!(run_number("9999"), Some(9999));
        for bad in ["", "0", "10000", "-1", "+1", "1a", "..", "1/2", "１"] {
            assert_eq!(run_number(bad), None, "{bad}");
        }
    }

    #[test]
    fn lists_runs_and_preselects_the_last_played() {
        let d = port("list");
        assert_eq!(scan(&d), Runs { runs: vec![], last: 1 });
        put(&d, "random/runs/3/settings.txt", "mode=both\nhp=own\n");
        put(&d, "random/runs/5/seed.txt", "1\n");
        fs::create_dir_all(d.join("random/runs/07")).unwrap();
        fs::create_dir_all(d.join("random/runs/abc")).unwrap();
        put(&d, "random/runs/8", "a file");
        fs::create_dir_all(d.join("random/gamedata")).unwrap(); // empty: no old playthrough
        let r = scan(&d);
        assert_eq!(r.runs.iter().map(|x| x.number).collect::<Vec<_>>(), [3, 5]);
        assert_eq!((r.runs[0].mode.as_str(), r.runs[0].hp.as_str(), r.runs[1].mode.as_str()), ("both", "own", ""));
        assert_eq!(r.last, 3, "no last.txt and no run 1: the lowest");
        put(&d, "random/last.txt", "5\n");
        assert_eq!(scan(&d).last, 5);
        put(&d, "random/last.txt", "4\n"); // gone
        fs::create_dir_all(d.join("random/runs/1")).unwrap();
        assert_eq!(scan(&d).last, 1);
        let _ = fs::remove_dir_all(&d);
    }

    #[test]
    fn old_saves_are_the_first_free_run_and_nothing_is_touched() {
        for old in ["random/seed.txt", "random/gamedata/x/SAVE", "random/runs/moving/seed.txt"] {
            let d = port("old");
            put(&d, old, "1234\n");
            put(&d, "random/runs/1/seed.txt", "9\n");
            put(&d, "random/last.txt", "1\n");
            let before = tree(&d);
            let r = scan(&d);
            assert_eq!(r.runs.iter().map(|x| x.number).collect::<Vec<_>>(), [1, 2], "{old}");
            assert_eq!(r.last, 2, "{old}");
            assert_eq!(tree(&d), before);
            let _ = fs::remove_dir_all(&d);
        }
    }
}
