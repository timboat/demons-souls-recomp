//! The controller works the launcher's window on Linux (Game Mode, a Deck on the desktop): the
//! kernel's joystick devices (/dev/input/js*), read as linux/native/launcher.py's Gamepads does,
//! sent to the page as "pad" events (src/padnav.ts moves the focus). WebKitGTK's own Gamepad API
//! needs libmanette, which the AppImage does not have.
//!
//! Buttons and axes go by the kernel's own maps, so A is the south button on any pad it knows; a
//! device without one is not a pad. When Steam's virtual pad is there (Valve's vendor id) it is the
//! only one read: Steam mirrors the physical pads into it.

use std::collections::{BTreeMap, HashMap};
use std::fs::File;
use std::io::Read;
use std::os::fd::AsRawFd;
use std::os::unix::fs::OpenOptionsExt;
use std::time::{Duration, Instant};

const JSIOCGAXES: libc::c_ulong = 0x8001_6A11;
const JSIOCGBUTTONS: libc::c_ulong = 0x8001_6A12;
const JSIOCGAXMAP: libc::c_ulong = 0x8040_6A32; // u8[ABS_CNT]
const JSIOCGBTNMAP: libc::c_ulong = 0x8400_6A34; // u16[KEY_MAX - BTN_MISC + 1]
const BTN_SOUTH: u16 = 0x130;
const STICK: i16 = 20000;
const REPEAT_FIRST: Duration = Duration::from_millis(400);
const REPEAT_NEXT: Duration = Duration::from_millis(120);

fn button_name(code: u16) -> Option<&'static str> {
    Some(match code {
        BTN_SOUTH => "a",
        0x131 => "b",
        0x136 => "lb",
        0x137 => "rb",
        0x13B => "start",
        _ => return None,
    })
}

fn dpad_name(code: u16) -> Option<&'static str> {
    Some(match code {
        0x220 => "up",
        0x221 => "down",
        0x222 => "left",
        0x223 => "right",
        _ => return None,
    })
}

/// One pad's state, fed with the kernel's 8-byte js_event records.
#[derive(Default)]
struct State {
    buttons: Vec<u16>,
    axes: Vec<u8>,
    val: HashMap<u8, i16>,
    dpad: Vec<&'static str>,
}

impl State {
    /// An event: a button's action, when it is one.
    fn event(&mut self, ev: &[u8; 8]) -> Option<&'static str> {
        let value = i16::from_ne_bytes([ev[4], ev[5]]);
        let (kind, number) = (ev[6], ev[7] as usize);
        if kind & 2 != 0 {
            // an init event too: where the axis rests
            self.val.insert(*self.axes.get(number)?, value);
            return None;
        }
        if kind & 1 == 0 {
            return None;
        }
        let code = *self.buttons.get(number)?;
        if let Some(d) = dpad_name(code) {
            self.dpad.retain(|x| *x != d);
            if value != 0 {
                self.dpad.push(d);
            }
            return None;
        }
        button_name(code).filter(|_| value == 1 && kind & 0x80 == 0)
    }

    fn direction(&self) -> Option<&'static str> {
        if let Some(d) = self.dpad.last() {
            return Some(d);
        }
        let v = |c: u8| self.val.get(&c).copied().unwrap_or(0) as i32;
        // the hat, then the left stick
        for (x, y) in [(v(0x10), v(0x11)), (v(0), v(1))] {
            if y.abs() >= STICK as i32 && y.abs() >= x.abs() {
                return Some(if y < 0 { "up" } else { "down" });
            }
            if x.abs() >= STICK as i32 {
                return Some(if x < 0 { "left" } else { "right" });
            }
        }
        None
    }
}

struct Pad {
    file: File,
    steam: bool,
    state: State,
}

fn open(path: &str) -> Option<Pad> {
    let file = std::fs::OpenOptions::new().read(true).custom_flags(libc::O_NONBLOCK).open(path).ok()?;
    let fd = file.as_raw_fd();
    let (mut nb, mut na) = (0u8, 0u8);
    let mut bm = [0u16; 512];
    let mut am = [0u8; 64];
    // SAFETY: each buffer is as large as the size the request's number says (1, 1, 1024, 64 bytes)
    let ok = unsafe {
        libc::ioctl(fd, JSIOCGBUTTONS as _, &mut nb) >= 0
            && libc::ioctl(fd, JSIOCGAXES as _, &mut na) >= 0
            && libc::ioctl(fd, JSIOCGBTNMAP as _, bm.as_mut_ptr()) >= 0
            && libc::ioctl(fd, JSIOCGAXMAP as _, am.as_mut_ptr()) >= 0
    };
    let buttons = bm[..nb as usize].to_vec();
    if !ok || !buttons.contains(&BTN_SOUTH) {
        return None;
    }
    let name = path.rsplit('/').next()?;
    let vendor = std::fs::read_to_string(format!("/sys/class/input/{name}/device/id/vendor")).unwrap_or_default();
    let axes = am[..(na as usize).min(am.len())].to_vec();
    Some(Pad { file, steam: vendor.trim() == "28de", state: State { buttons, axes, ..State::default() } })
}

/// A held direction, repeated.
#[derive(Default)]
struct Repeat {
    held: Option<&'static str>,
    next: Option<Instant>,
}

impl Repeat {
    fn step(&mut self, d: Option<&'static str>, now: Instant) -> Option<&'static str> {
        if d != self.held {
            self.held = d;
            self.next = d.map(|_| now + REPEAT_FIRST);
            return d;
        }
        if self.next.is_some_and(|t| now >= t) {
            self.next = Some(now + REPEAT_NEXT);
            return d;
        }
        None
    }
}

/// Reads the pads for as long as the program runs. `active`: whether a press is the window's now
/// (not while the game runs, or another program has the keyboard).
pub fn watch(active: impl Fn() -> bool + Send + 'static, act: impl Fn(&'static str) + Send + 'static) {
    std::thread::spawn(move || {
        let mut pads: BTreeMap<String, Pad> = BTreeMap::new();
        let mut rescan = Instant::now();
        let mut repeat = Repeat::default();
        loop {
            let now = Instant::now();
            if now >= rescan {
                rescan = now + Duration::from_secs(2);
                for e in std::fs::read_dir("/dev/input").into_iter().flatten().flatten() {
                    let p = e.path().to_string_lossy().into_owned();
                    if p.starts_with("/dev/input/js") && !pads.contains_key(&p) {
                        if let Some(pad) = open(&p) {
                            pads.insert(p, pad);
                        }
                    }
                }
                if pads.values().any(|p| p.steam) {
                    pads.retain(|_, p| p.steam);
                }
            }
            let mut out = Vec::new();
            pads.retain(|_, p| loop {
                let mut ev = [0u8; 8];
                match p.file.read(&mut ev) {
                    Ok(8) => out.extend(p.state.event(&ev)),
                    Ok(_) => break true,
                    Err(e) => break e.kind() == std::io::ErrorKind::WouldBlock, // else: unplugged
                }
            });
            out.extend(repeat.step(pads.values().find_map(|p| p.state.direction()), now));
            if !out.is_empty() && active() {
                out.into_iter().for_each(&act);
            }
            std::thread::sleep(Duration::from_millis(if pads.is_empty() { 500 } else { 16 }));
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ev(kind: u8, number: u8, value: i16) -> [u8; 8] {
        let v = value.to_ne_bytes();
        [0, 0, 0, 0, v[0], v[1], kind, number]
    }

    #[test]
    fn presses_and_directions() {
        let mut s = State { buttons: vec![0x130, 0x131, 0x13B, 0x220], axes: vec![0, 1, 0x10, 0x11], ..State::default() };
        assert_eq!(s.event(&ev(1, 0, 1)), Some("a"));
        assert_eq!(s.event(&ev(1, 0, 0)), None, "a release is no press");
        assert_eq!(s.event(&ev(0x81, 0, 1)), None, "what is held when it is opened is no press");
        assert_eq!(s.event(&ev(1, 9, 1)), None, "a button the map does not have");
        s.event(&ev(2, 1, 32767));
        assert_eq!(s.direction(), Some("down"));
        s.event(&ev(2, 1, 9000));
        assert_eq!(s.direction(), None);
        s.event(&ev(2, 2, -32767));
        assert_eq!(s.direction(), Some("left"));
        s.event(&ev(1, 3, 1));
        assert_eq!(s.direction(), Some("up"), "the D-pad first");
    }

    #[test]
    fn a_held_direction_repeats() {
        let (mut r, t) = (Repeat::default(), Instant::now());
        assert_eq!(r.step(Some("up"), t), Some("up"));
        assert_eq!(r.step(Some("up"), t + Duration::from_millis(100)), None);
        assert_eq!(r.step(Some("up"), t + Duration::from_millis(401)), Some("up"));
        assert_eq!(r.step(None, t + Duration::from_millis(402)), None);
        assert_eq!(r.step(None, t + Duration::from_secs(9)), None);
    }
}
