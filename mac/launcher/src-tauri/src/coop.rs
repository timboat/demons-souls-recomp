//! Co-op (docs/COOP.md): Host or Join, passed to the play script as DES_COOP / DES_COOP_JOIN (the
//! script makes game_coop and its saves). The host's join code is its address as four words, the
//! same words and order as the game's own ds_joincode.cpp, so the game turns a code typed on the
//! other PC back into the address.

use std::net::{Ipv4Addr, UdpSocket};

pub const JOIN_WORDS: [&str; 256] = [
    "acorn", "actor", "adult", "album", "alien", "alley", "amber", "anchor", "angel", "ankle", "apple",
    "apron", "arena", "armor", "arrow", "atlas", "attic", "autumn", "bacon", "badge", "bagel", "baker",
    "bamboo", "banjo", "barrel", "basin", "beach", "berry", "bison", "blade", "bloom", "board", "bonus",
    "booth", "bottle", "bread", "brick", "bronze", "brush", "bubble", "bucket", "bugle", "butter", "cabin",
    "cactus", "camel", "candle", "carpet", "castle", "cedar", "cello", "chalk", "cherry", "chief", "circle",
    "clock", "cobra", "comet", "copper", "coral", "cotton", "cougar", "crayon", "cricket", "crown", "crystal",
    "cuckoo", "cupcake", "curtain", "daisy", "dancer", "delta", "denim", "desert", "diamond", "dinner",
    "dolphin", "donkey", "dragon", "dream", "drum", "eagle", "earth", "echo", "eclipse", "elbow", "ember",
    "emerald", "engine", "falcon", "feather", "fern", "fiddle", "finch", "flame", "flute", "fog", "forest",
    "fossil", "fox", "frost", "fudge", "galaxy", "garden", "gecko", "ghost", "giant", "ginger", "glacier",
    "globe", "goat", "gold", "gorilla", "grape", "guitar", "hammer", "harbor", "hawk", "hazel", "helmet",
    "hero", "hippo", "hockey", "honey", "hornet", "hotel", "husky", "iceberg", "igloo", "indigo", "island",
    "ivory", "jacket", "jaguar", "jelly", "jewel", "jigsaw", "jungle", "kayak", "kettle", "kite", "koala",
    "ladder", "lagoon", "lake", "lantern", "lemon", "leopard", "lettuce", "lily", "lion", "lizard", "lobster",
    "lotus", "magnet", "mango", "maple", "marble", "meadow", "melon", "mirror", "mitten", "monkey", "moon",
    "motor", "muffin", "mushroom", "nectar", "needle", "nest", "noodle", "nutmeg", "oak", "oasis", "ocean",
    "olive", "onion", "orbit", "orchid", "otter", "owl", "oyster", "paddle", "panda", "paper", "parrot",
    "peach", "pebble", "pencil", "pepper", "piano", "pickle", "pigeon", "pillow", "pirate", "planet", "plum",
    "pocket", "polar", "pony", "poppy", "potato", "prism", "puffin", "pumpkin", "puzzle", "quail", "quilt",
    "rabbit", "radar", "rainbow", "raven", "rhino", "ribbon", "river", "robin", "rocket", "rose", "ruby",
    "saddle", "salmon", "sandal", "saturn", "scarf", "seal", "shark", "shell", "silver", "sketch", "sled",
    "snail", "spider", "spoon", "squid", "statue", "stone", "sugar", "summer", "sunset", "swan", "tablet",
    "tango", "temple", "thunder", "tiger", "tomato", "topaz", "torch", "tulip", "turtle", "umbrella",
    "unicorn", "valley", "velvet", "violin", "vulture",
];

/// "a.b.c.d" -> "word-word-word-word".
pub fn encode(ip: Ipv4Addr) -> String {
    ip.octets().iter().map(|o| JOIN_WORDS[*o as usize]).collect::<Vec<_>>().join("-")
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
        assert_eq!(JOIN_WORDS.len(), 256);
        assert_eq!(encode(Ipv4Addr::new(0, 1, 2, 3)), "acorn-actor-adult-album");
        assert!(join_problem("").is_some());
        assert!(join_problem("a, b").is_some());
        assert!(join_problem("1.2.3.4").is_none());
        assert!(join_problem("acorn actor adult album").is_none());
        assert!(join_problem("1.2.3.4 5.6.7.8").is_some());
    }
}
