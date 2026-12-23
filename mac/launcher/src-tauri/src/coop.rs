//! Co-op (docs/COOP.md): Host or Join, passed to the play script as DES_COOP / DES_COOP_JOIN (the
//! script makes game_coop and its saves). The host's join code is its address as four words. The
//! words and the question to the router are the game's own ds_joincode.cpp and ds_upnp.cpp, built in
//! by build.rs, so the game turns a code typed on the other PC back into the same address.

use std::ffi::{c_char, c_int, c_uint, CStr, CString};
use std::net::{Ipv4Addr, UdpSocket};

extern "C" {
    fn ds_joincode_encode(ipv4: *const c_char, out: *mut c_char, cap: c_uint) -> c_int;
    fn ds_joincode_decode(typed: *const c_char, ipv4_out: *mut c_char, cap: c_uint) -> c_int;
    fn ds_joincode_word(n: c_uint) -> *const c_char;
    fn ds_upnp_external_ip(out: *mut c_char, cap: c_uint, timeout_ms: c_uint) -> c_int;
    fn ds_upnp_classify(ip: *const c_char) -> c_int;
}
const ADDR_PUBLIC: c_int = 1; // DS_UPNP_ADDR_* in ds_upnp.h
const ADDR_SHARED: c_int = 3;

fn text(buf: &[c_char]) -> String {
    // SAFETY: every caller's buffer starts zeroed and the C side always ends what it writes with a 0
    unsafe { CStr::from_ptr(buf.as_ptr()) }.to_string_lossy().into_owned()
}

/// "a.b.c.d" -> "word-word-word-word".
pub fn encode(ip: Ipv4Addr) -> String {
    let ip = CString::new(ip.to_string()).unwrap_or_default();
    let mut out = [0 as c_char; 96];
    unsafe { ds_joincode_encode(ip.as_ptr(), out.as_mut_ptr(), out.len() as c_uint) };
    text(&out)
}

/// (1, address): a join code. 0: not one (an address or a host name). -1: a code with a misspelt word.
fn decode(typed: &str) -> (i32, String) {
    let Ok(typed) = CString::new(typed) else { return (0, String::new()) };
    let mut out = [0 as c_char; 64];
    let rc = unsafe { ds_joincode_decode(typed.as_ptr(), out.as_mut_ptr(), out.len() as c_uint) };
    (rc, text(&out))
}

/// One of the 256 code words, written out or (`short`) as its first three letters or more, as the game takes it.
fn is_code_word(w: &str, short: bool) -> bool {
    // SAFETY: ds_joincode_word gives a constant string for every number
    (0..256).any(|n| {
        let Ok(c) = unsafe { CStr::from_ptr(ds_joincode_word(n)) }.to_str() else { return false };
        let start = if short && w.len() >= 3 { c.get(..w.len()).unwrap_or(c) } else { c };
        start.eq_ignore_ascii_case(w)
    })
}

/// Host over the internet: the join code, or why this connection can't host ("router": none
/// answered, "shared": the provider shares the address, "private": a router behind another one).
#[derive(serde::Serialize, Debug, PartialEq, Default)]
pub struct Internet {
    pub code: Option<String>,
    pub why: Option<&'static str>,
}

fn internet_for(ip: Option<&str>) -> Internet {
    let no = |why| Internet { code: None, why: Some(why) };
    let Some(ip) = ip else { return no("router") };
    let c = CString::new(ip).unwrap_or_default();
    match (unsafe { ds_upnp_classify(c.as_ptr()) }, ip.parse()) {
        (ADDR_PUBLIC, Ok(v4)) => Internet { code: Some(encode(v4)), why: None },
        (ADDR_SHARED, _) => no("shared"),
        (_, Ok(_)) => no("private"),
        _ => no("router"),
    }
}

/// Asks the router for its outside address (only reads; the game opens the ports while it hosts).
/// Blocks for a few seconds at most.
pub fn internet() -> Internet {
    let mut out = [0 as c_char; 64];
    let found = unsafe { ds_upnp_external_ip(out.as_mut_ptr(), out.len() as c_uint, 0) } == 1;
    let ip = text(&out);
    internet_for(found.then_some(ip.as_str()))
}

/// The address this PC reaches its network from (a UDP connect sends nothing).
pub fn lan_ip() -> Option<Ipv4Addr> {
    let s = UdpSocket::bind("0.0.0.0:0").ok()?;
    s.connect("192.168.0.1:9").ok()?;
    match s.local_addr().ok()?.ip() {
        std::net::IpAddr::V4(v) if !v.is_unspecified() && !v.is_loopback() => Some(v),
        _ => None,
    }
}

/// Why Join can't start with what was typed (None: it can): one join code or address, not empty,
/// no list. The page has the words (i18n.ts settings.coopBad.*).
pub fn join_problem(typed: &str) -> Option<&'static str> {
    let t = typed.trim();
    if t.is_empty() {
        return Some("empty");
    }
    if t.contains(',') || t.contains(';') {
        return Some("list");
    }
    if decode(t).0 == -1 {
        return Some("misspelt");
    }
    let is_code = t.chars().all(|c| c.is_ascii_alphabetic() || "- _".contains(c));
    let spaced = t.chars().any(char::is_whitespace);
    if !is_code && spaced {
        return Some("spaces");
    }
    if is_code && decode(t).0 == 0 {
        // not a whole code. Letters with spaces are never an address; joined by hyphens they can be a PC's
        // name, unless they are code words only ("tiger" alone still is a name). Shortened words ("aco-act-adu",
        // docs/COOP.md) count from three words on: two short ones are too often a name ("fox-den").
        // The same rule as linux/native/launcher.py coop_problem
        let words: Vec<&str> = t.split(|c: char| !c.is_ascii_alphabetic()).filter(|w| !w.is_empty()).collect();
        if spaced && words.len() == 4 {
            return Some("misspelt"); // two words or more of the four
        }
        if spaced || (words.len() > 1 && words.iter().all(|w| is_code_word(w, words.len() > 2))) {
            return Some("words");
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn codes() {
        assert_eq!(encode(Ipv4Addr::new(0, 1, 2, 3)), "acorn-actor-adult-album");
        assert_eq!(join_problem(" "), Some("empty"));
        assert_eq!(join_problem("a, b"), Some("list"));
        assert!(join_problem("1.2.3.4").is_none());
        assert!(join_problem("acorn actor adult album").is_none());
        assert_eq!(join_problem("1.2.3.4 5.6.7.8"), Some("spaces"));
        assert_eq!(join_problem("acorn-actor-adult-albun"), Some("misspelt"));
        // a code with words missing or too many
        for t in ["acorn-actor-adult", "Acorn_Actor", "acorn actor", "acorn-actor-adult-album-acorn", "aco-ACT-adul", "aco-act-adu-alb-ali"] {
            assert_eq!(join_problem(t), Some("words"), "{t}");
        }
        assert_eq!(join_problem("acorn zzz adult qqq"), Some("misspelt"));
        assert!(join_problem("acorn").is_none());
        assert!(join_problem("acorn-pc").is_none());
        assert!(join_problem("aco-act-adu-alb").is_none());
        for t in ["fox-den", "acorn-actor-pc", "ac-act-adu", "acorns-actor-adult"] {
            assert!(join_problem(t).is_none(), "{t}");
        }
        assert!(join_problem("big-red-gaming-pc").is_none());
        assert!(join_problem("my-pc.example.com").is_none());
        for n in 0..=255u8 {
            let ip = Ipv4Addr::new(n, 255 - n, n.wrapping_mul(7), n.wrapping_mul(13));
            assert_eq!(decode(&encode(ip)), (1, ip.to_string()));
        }
        assert_eq!(decode("AMB tig_lak,moo"), decode("amber-tiger-lake-moon"));
    }

    #[test]
    fn hosting_over_the_internet() {
        let why = |ip| internet_for(ip).why;
        assert_eq!(internet_for(Some("6.244.144.163")), Internet { code: Some("amber-tiger-lake-moon".into()), why: None });
        assert_eq!(why(None), Some("router"));
        assert_eq!(why(Some("")), Some("router"));
        assert_eq!(why(Some("0.0.0.0")), Some("private"));
        assert_eq!(why(Some("100.64.1.2")), Some("shared"));
        assert_eq!(why(Some("192.168.1.1")), Some("private"));
        assert_eq!(why(Some("10.0.0.1")), Some("private"));
    }

    /// Asks the real router; prints no address. `cargo test real_router -- --ignored --nocapture`
    #[test]
    #[ignore]
    fn real_router() {
        let t = std::time::Instant::now();
        let r = internet();
        println!("code: {}, why: {:?}, {} ms", r.code.is_some(), r.why, t.elapsed().as_millis());
    }
}
