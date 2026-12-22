//! Co-op (docs/COOP.md): Host or Join, passed to the play script as DES_COOP / DES_COOP_JOIN (the
//! script makes game_coop and its saves). The host's join code is its address as four words. The
//! words and the question to the router are the game's own ds_joincode.cpp and ds_upnp.cpp, built in
//! by build.rs, so the game turns a code typed on the other PC back into the same address.

use std::ffi::{c_char, c_int, c_uint, CStr, CString};
use std::net::{Ipv4Addr, UdpSocket};

extern "C" {
    fn ds_joincode_encode(ipv4: *const c_char, out: *mut c_char, cap: c_uint) -> c_int;
    fn ds_joincode_decode(typed: *const c_char, ipv4_out: *mut c_char, cap: c_uint) -> c_int;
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
/// no list.
pub fn join_problem(typed: &str) -> Option<String> {
    let t = typed.trim();
    if t.is_empty() {
        return Some("co-op: Join needs the host's join code (the host's launcher shows it)".into());
    }
    if t.contains(',') || t.contains(';') {
        return Some(format!("co-op: give one join code or address, without commas or semicolons ({t})"));
    }
    if decode(t).0 == -1 {
        return Some(format!("co-op: a word in the join code is misspelt ({t}). Check it with the host"));
    }
    let is_code = t.chars().all(|c| c.is_ascii_alphabetic() || "- _".contains(c));
    if !is_code && t.chars().any(char::is_whitespace) {
        return Some(format!("co-op: give one address, without spaces ({t})"));
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn codes() {
        assert_eq!(encode(Ipv4Addr::new(0, 1, 2, 3)), "acorn-actor-adult-album");
        assert!(join_problem("").is_some());
        assert!(join_problem("a, b").is_some());
        assert!(join_problem("1.2.3.4").is_none());
        assert!(join_problem("acorn actor adult album").is_none());
        assert!(join_problem("1.2.3.4 5.6.7.8").is_some());
        assert!(join_problem("acorn-actor-adult-albun").is_some());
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
