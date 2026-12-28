#!/usr/bin/env python3
"""Demon's Souls launcher for the native Linux build (linux/native/build.sh, linux/native/play.sh).

One window for the play options, as DemonsSoulsLauncher.exe is on Windows and the launcher app on the Mac:
it keeps the choices in ~/.config/demons-souls-recomp/linux-launcher.json, sets the environment variables
linux/native/play.sh reads (DES_FPS, DES_GAME, DES_FULLSCREEN, ...) and runs it, so the window and play.sh
on its own always start the game the same way. It also rebuilds the game (linux/native/build.sh, its
"==> step" lines drive the progress bar), updates the checkout (git pull, then the build), and adds itself to
the applications menu (where Steam's "Add a Non-Steam Game" finds it). The first install, from your disc
image, is the installer's job (linux/native/install.sh); before it, Play opens the installer.

    python3 linux/native/launcher.py           the window
    python3 linux/native/launcher.py --steam   the window, for Steam's shortcut: Play has the focus, and the
                                               window closes when the game ends (back to the Steam library)
    python3 linux/native/launcher.py --play    starts the game with the saved settings, no window

A controller works the window (Steam's game mode has no mouse): up / down (D-pad or left stick) moves between
the items, left / right changes the one selected, A presses it, B backs out of a menu or a question, Start
plays. It is read from /dev/input/js* (Steam's virtual pad, or any pad the kernel knows), not at all while
the game runs. The arrow keys and Enter do the same from a keyboard -- and from the Deck's controls in
desktop mode, which type them.

Python 3.8+ with Tk (tkinter), nothing else: SteamOS has it; Debian / Ubuntu: sudo apt install python3-tk;
Fedora: sudo dnf install python3-tkinter; Arch: sudo pacman -S tk.
"""
import errno
import glob
import json
import os
import re
import shlex
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import launcher_data as D     # saves / updates / mods logic, no Tk
try:
    import fcntl
except ImportError:     # not Linux: no controller, the window still works
    fcntl = None

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PLAY = os.path.join(HERE, 'play.sh')
BUILD = os.path.join(HERE, 'build.sh')
EXE = os.path.join(ROOT, 'port', 'build_linux', 'DemonsSoulsRecomp')
ELF = os.path.join(ROOT, 'game', 'PS3_GAME', 'USRDIR', 'EBOOT.elf')
CONF_DIR = os.path.join(os.environ.get('XDG_CONFIG_HOME') or os.path.expanduser('~/.config'), 'demons-souls-recomp')
CONF = os.path.join(CONF_DIR, 'linux-launcher.json')
LOGS = os.path.join(ROOT, 'logs')
TRANSLATIONS = os.path.join(ROOT, 'translations', 'translations.py')
BUILD_LOG = os.path.join(LOGS, 'native_build.txt')


def is_deck():
    try:
        v = open('/sys/class/dmi/id/board_vendor').read().strip()
        p = open('/sys/class/dmi/id/product_name').read().strip()
        return v == 'Valve' and p in ('Jupiter', 'Galileo')
    except OSError:
        return False


DECK = is_deck()
DEFAULTS = {
    'fps': '60',               # 60 | 30 | unlimited
    'game': 'game',            # game | game_remaster | bossrush | random | random_enemies | random_both
    'br_souls': '2',
    'random_hp': 'match',      # DES_RANDOM_HP: match = a randomised enemy has the HP of the one it replaced; own
    'name': 'Slayer',
    'fullscreen': DECK,
    'movies': True,
    'async_shaders': True,     # new shaders built in the background: brief pop-in instead of a stutter
    'skip_intro': False,
    'omniroll': False,         # DES_OMNIROLL: locked-on rolls follow the stick (the OmniRoll mod, NOTES fix 165)
    'mana': False,             # DES_MANA_REGEN: the player gets MP back over time (QoL Fixes)
    'god': False,
    'easy': False,             # DES_EASY: attacks that hit the player take half the HP (NOTES fix 164)
    'menu_play': (),           # those of the four above that the game's own menu turned on: not for boss rush and co-op
    'gpu_clock': '800',        # Steam Deck: MHz or auto
    'lto': False,
    'coop': 'off',             # off | host | join (docs/COOP.md; not with boss rush)
    'coop_join': '',           # Join: the host's join code or address (DES_COOP_JOIN, passed as typed)
    'language': 'en',          # an id from translations/translations.py list (en, fr, ar, ...)
}
# The picture options (libs/video/rsx_post_fx.h): the same variables and values as the Windows launcher's
# "Picture filters" and the Mac launcher's Graphics page. (setting, label, variable, ((shown, value), ...), default
# value); 'off' = unset (off, or the game's own). A colour LUT file (PS3_LUT=/path/lut.png) or a gamma override
# (PS3_DISPLAY_GAMMA) can be set in the environment play.sh is started with.
PICS = (
    ('pic_aa', 'Anti-aliasing', 'PS3_AA', (('Off', 'off'), ('FXAA', 'fxaa'), ('SMAA', 'smaa')), 'off'),
    ('pic_sharpen', 'Sharpen', 'PS3_SHARPEN',
     (('Off', 'off'), ('Light', '0.25'), ('Medium', '0.50'), ('Strong', '0.75'), ('Maximum', '1.00')), 'off'),
    ('pic_vibrance', 'Vibrance', 'PS3_VIBRANCE',
     (('Much less', '-0.50'), ('Less', '-0.25'), ('Off', 'off'), ('More', '0.25'), ('Much more', '0.50')), 'off'),
    ('pic_contrast', 'Contrast', 'PS3_CONTRAST',
     (('Lower', '0.90'), ('Off', 'off'), ('Higher', '1.10'), ('Much higher', '1.20')), 'off'),
    ('pic_grade', 'Colour grade', 'PS3_LUT_PRESET',
     (('Off', 'off'), ('Warm', 'warm'), ('Cool', 'cool'), ('Film', 'film'), ('Vivid', 'vivid')), 'off'),
    ('pic_vignette', 'Vignette', 'PS3_VIGNETTE',
     (('Off', 'off'), ('Light', '0.25'), ('Medium', '0.50'), ('Strong', '0.75')), 'off'),
    ('pic_grain', 'Film grain', 'PS3_GRAIN', (('Off', 'off'), ('Light', '0.25'), ('Medium', '0.50'), ('Strong', '0.75')), 'off'),
    ('pic_aniso', 'Texture filtering', 'PS3_ANISO',
     (("The game's", 'off'), ('2x', '2'), ('4x', '4'), ('8x', '8'), ('16x', '16')), 'off'),
)
for _p in PICS:
    DEFAULTS[_p[0]] = _p[4]
# The video settings, written the same way: (setting, label, variable, ((shown, value), ...), default value); 'off' =
# unset (the game's own default; the setting then sets nothing, so the game stays as it was before the setting existed).
# Resolution: DES_RES_SCALE as NUMBERS (360p = 0.5, 480p = 0.6667; the game takes twelfths of 1280x720, libs/video/
# rsx_res_scale.h); the window size, the picture's shape in it and the upscale filter are libs/video/rsx_present_fit.h's
# DES_SIZE, DES_ASPECT and DES_UPSCALE (docs/LINUX_NATIVE.md).
VIDEO = (
    ('res_scale', 'Resolution', 'DES_RES_SCALE',
     (('360p', '0.5'), ('480p', '0.6667'), ('720p (1x)', 'off'), ('1.25x', '1.25'), ('1.5x', '1.5'), ('2x', '2'),
      ('3x', '3'), ('4x', '4')), 'off'),
    ('win_size', 'Window size', 'DES_SIZE',
     (('Default', 'off'), ('640x480', '640x480'), ('800x600', '800x600'), ('960x720', '960x720'),
      ('1024x768', '1024x768'), ('1280x960', '1280x960'), ('1440x1080', '1440x1080'), ('1280x800', '1280x800'),
      ('1600x900', '1600x900'), ('1920x1080', '1920x1080'), ('2560x1440', '2560x1440')), 'off'),
    ('aspect', 'Picture shape', 'DES_ASPECT',
     (('Default', 'off'), ('Letterbox', 'letterbox'), ('Stretch', 'stretch'), ('Crop', 'crop')), 'off'),
    ('upscale', 'Upscale filter', 'DES_UPSCALE', (('Smooth', 'off'), ('Nearest', 'nearest')), 'off'),
)
for _p in VIDEO:
    DEFAULTS[_p[0]] = _p[4]
STEPS = ['deps', 'venv', 'game', 'decrypt', 'toolkit', 'lift', 'build']


# The settings the game's own Settings menu can change too (NOTES 497): variable -> setting, beside PICS and VIDEO.
MENU_VARS = {'DES_FPS': 'fps', 'DES_FULLSCREEN': 'fullscreen', 'DES_GOD': 'god', 'DES_EASY': 'easy',
             'DES_MANA_REGEN': 'mana', 'DES_OMNIROLL': 'omniroll'}
PLAY_VARS = ('DES_OMNIROLL', 'DES_MANA_REGEN', 'DES_GOD', 'DES_EASY')      # the menu has these in the normal game only


# The Randomiser's runs, random/runs/<n>/ (tools/make_random.py): one world (seed) and its saves each.
RANDOM_GAMES = {'random': 'items', 'random_enemies': 'enemies', 'random_both': 'both'}   # game -> DES_RANDOM


def scan_runs(root=ROOT):
    """(the runs there are, the one played when none is picked: the last played, else 1). The single seed and saves
    of older versions are counted as the run make_random.py will move them to (the first free number)."""
    state = os.path.join(root, 'random')
    try:
        names = os.listdir(os.path.join(state, 'runs'))
    except OSError:
        names = []
    runs = {int(x) for x in names if x.isascii() and x.isdigit() and str(int(x)) == x and 0 < int(x) <= 9999
            and os.path.isdir(os.path.join(state, 'runs', x))}
    saves = os.path.join(state, 'gamedata')
    if (os.path.exists(os.path.join(state, 'seed.txt')) or os.path.isdir(os.path.join(state, 'runs', 'moving'))
            or (os.path.isdir(saves) and os.listdir(saves))):
        n = 1
        while n in runs:
            n += 1
        return sorted(runs | {n}), n
    try:
        with open(os.path.join(state, 'last.txt')) as f:
            last = int(f.read(16).strip())
    except (OSError, ValueError):
        last = 0
    return sorted(runs), last if last in runs else 1 if 1 in runs or not runs else min(runs)


def run_settings(n, root=ROOT):
    """The run's settings.txt: {'mode': ..., 'hp': ...}, empty when it has none."""
    try:
        with open(os.path.join(root, 'random', 'runs', str(n), 'settings.txt')) as f:
            return dict(line.strip().split('=', 1) for line in f if '=' in line)
    except (OSError, ValueError):
        return {}


def restore_run(c, n, root=ROOT):
    """Picking a run there is brings back the mode and enemy HP it was last played with."""
    s = run_settings(n, root)
    game = next((g for g, mode in RANDOM_GAMES.items() if mode == s.get('mode')), None)
    if game:
        c['game'] = game
        if game != 'random' and s.get('hp') in ('match', 'own'):
            c['random_hp'] = s['hp']


def load_conf():
    c = dict(DEFAULTS)
    try:
        with open(CONF) as f:
            c.update({k: v for k, v in json.load(f).items() if k in DEFAULTS})
    except (OSError, ValueError):
        pass
    if c['game'] in RANDOM_GAMES:   # the run that would be played says how it was last played (--play too)
        restore_run(c, scan_runs()[1])
    return c


def save_conf(c):
    os.makedirs(CONF_DIR, exist_ok=True)
    tmp = CONF + '.tmp'
    with open(tmp, 'w') as f:
        json.dump(c, f, indent=2)
    os.replace(tmp, CONF)


# Co-op join codes (project/ds_joincode.cpp, docs/COOP.md): the host's internet address as four words, one per
# byte. The same list, in the same order, as WORDS in ds_joincode.cpp -- never reorder or change it, or a code
# would mean another address to another version. Each word has its own first three letters.
JOIN_WORDS = (
    'acorn', 'actor', 'adult', 'album', 'alien', 'alley', 'amber', 'anchor', 'angel', 'ankle', 'apple', 'apron',
    'arena', 'armor', 'arrow', 'atlas', 'attic', 'autumn', 'bacon', 'badge', 'bagel', 'baker', 'bamboo', 'banjo',
    'barrel', 'basin', 'beach', 'berry', 'bison', 'blade', 'bloom', 'board', 'bonus', 'booth', 'bottle', 'bread',
    'brick', 'bronze', 'brush', 'bubble', 'bucket', 'bugle', 'butter', 'cabin', 'cactus', 'camel', 'candle',
    'carpet', 'castle', 'cedar', 'cello', 'chalk', 'cherry', 'chief', 'circle', 'clock', 'cobra', 'comet', 'copper',
    'coral', 'cotton', 'cougar', 'crayon', 'cricket', 'crown', 'crystal', 'cuckoo', 'cupcake', 'curtain', 'daisy',
    'dancer', 'delta', 'denim', 'desert', 'diamond', 'dinner', 'dolphin', 'donkey', 'dragon', 'dream', 'drum',
    'eagle', 'earth', 'echo', 'eclipse', 'elbow', 'ember', 'emerald', 'engine', 'falcon', 'feather', 'fern',
    'fiddle', 'finch', 'flame', 'flute', 'fog', 'forest', 'fossil', 'fox', 'frost', 'fudge', 'galaxy', 'garden',
    'gecko', 'ghost', 'giant', 'ginger', 'glacier', 'globe', 'goat', 'gold', 'gorilla', 'grape', 'guitar', 'hammer',
    'harbor', 'hawk', 'hazel', 'helmet', 'hero', 'hippo', 'hockey', 'honey', 'hornet', 'hotel', 'husky', 'iceberg',
    'igloo', 'indigo', 'island', 'ivory', 'jacket', 'jaguar', 'jelly', 'jewel', 'jigsaw', 'jungle', 'kayak',
    'kettle', 'kite', 'koala', 'ladder', 'lagoon', 'lake', 'lantern', 'lemon', 'leopard', 'lettuce', 'lily', 'lion',
    'lizard', 'lobster', 'lotus', 'magnet', 'mango', 'maple', 'marble', 'meadow', 'melon', 'mirror', 'mitten',
    'monkey', 'moon', 'motor', 'muffin', 'mushroom', 'nectar', 'needle', 'nest', 'noodle', 'nutmeg', 'oak', 'oasis',
    'ocean', 'olive', 'onion', 'orbit', 'orchid', 'otter', 'owl', 'oyster', 'paddle', 'panda', 'paper', 'parrot',
    'peach', 'pebble', 'pencil', 'pepper', 'piano', 'pickle', 'pigeon', 'pillow', 'pirate', 'planet', 'plum',
    'pocket', 'polar', 'pony', 'poppy', 'potato', 'prism', 'puffin', 'pumpkin', 'puzzle', 'quail', 'quilt', 'rabbit',
    'radar', 'rainbow', 'raven', 'rhino', 'ribbon', 'river', 'robin', 'rocket', 'rose', 'ruby', 'saddle', 'salmon',
    'sandal', 'saturn', 'scarf', 'seal', 'shark', 'shell', 'silver', 'sketch', 'sled', 'snail', 'spider', 'spoon',
    'squid', 'statue', 'stone', 'sugar', 'summer', 'sunset', 'swan', 'tablet', 'tango', 'temple', 'thunder', 'tiger',
    'tomato', 'topaz', 'torch', 'tulip', 'turtle', 'umbrella', 'unicorn', 'valley', 'velvet', 'violin', 'vulture',
)


def joincode_encode(ip):
    """'a.b.c.d' -> 'word-word-word-word' (ds_joincode_encode); '' when ip is not an IPv4 address."""
    p = (ip or '').split('.')
    if len(p) != 4 or not all(x.isdigit() and x.isascii() and int(x) <= 255 for x in p):
        return ''
    return '-'.join(JOIN_WORDS[int(x)] for x in p)


def joincode_decode(text):
    """As ds_joincode_decode: (1, 'a.b.c.d') when text is a code (any case; words separated by '-', ' ', '_' or
    ','; a word may be its first three letters or more), (0, '') when it is not one (an address or a host name --
    anything with a '.', digit or ':', or four words of which fewer than three are code words: the game uses it as
    it is), (-1, '') when three of four words are code words and one is not (a typo)."""
    words, cur = [], ''
    for ch in list(text or '') + [None]:     # None: the end, which closes the last word
        if ch and ch.isascii() and ch.isalpha():
            if len(words) == 4 or len(cur) >= 15:      # five words or a long one: not a code
                return 0, ''
            cur += ch.lower()
            continue
        if ch and ch not in '- _,\t':           # a digit, '.', ':' or the like: an address or a host name
            return 0, ''
        if cur:
            words.append(cur)
            cur = ''
    if len(words) != 4:
        return 0, ''
    idx = [next((i for i, full in enumerate(JOIN_WORDS) if len(w) >= 3 and full.startswith(w)), -1) for w in words]
    known = sum(i >= 0 for i in idx)
    if known < 4:   # three code words and one that is not: a typo; fewer: a host name of four words
        return (-1, '') if known >= 3 else (0, '')
    return 1, '.'.join(str(i) for i in idx)


def coop_on(c):
    """Co-op is on unless Boss rush or the Randomiser is the game: they play copies of their own, and play.sh ignores
    DES_COOP with them."""
    return c['coop'] in ('host', 'join') and c['game'] not in ('bossrush', 'random', 'random_enemies', 'random_both')


def coop_problem(c):
    """Why Join cannot start with what is in the box (None: it can): a join code (spaces between its words are
    fine, the game reads it, ds_coop.cpp) or one address, as the Windows launcher checks (coop.rs join_problem): not
    empty, no commas or semicolons (a list), no spaces in an address, no code with words missing or too many."""
    if not coop_on(c) or c['coop'] != 'join':
        return None
    host = (c['coop_join'] or '').strip()
    if not host:
        return ("Co-op: Join needs the host's join code.\n\nType it in the box next to Co-op. The host's launcher "
                "shows it when Co-op is set to Host.")
    if ',' in host or ';' in host:
        return "Co-op: give one join code or address for the host, without commas or semicolons:\n\n" + host
    rc, _ = joincode_decode(host)
    if rc < 0:
        return ("Co-op: That join code has a word that isn't one of the code words: check the spelling.\n\n"
                + host)
    spaced = any(ch.isspace() for ch in host)
    if rc == 0 and re.fullmatch('[A-Za-z _-]+', host):
        # letters only and not a whole code. With spaces it is never an address; joined by hyphens it can be a PC's
        # name, unless it is code words only (shortened ones count from three words on, as "fox-den" is a name)
        words = [w.lower() for w in re.findall('[A-Za-z]+', host)]
        if spaced and len(words) == 4:
            return ("Co-op: That join code has words that aren't code words: check the spelling.\n\n" + host)
        if spaced or (len(words) > 1 and all(
                w in JOIN_WORDS or (len(words) > 2 and len(w) >= 3 and any(full.startswith(w) for full in JOIN_WORDS))
                for w in words)):
            return "Co-op: A join code has four words. Check it with the host:\n\n" + host
    if rc == 0 and spaced:
        return "Co-op: give one address for the host, without spaces:\n\n" + host
    return None


def local_ipv4():
    """This machine's IPv4 addresses, for the host to tell the other player: no loopback, and no 169.254 (a
    self-assigned address when there is no network, which nobody else can reach). From `ip -4 -o addr`; without
    it, the address a UDP socket would send from (connect() sends nothing) and what the host name resolves to."""
    out = []

    def add(ip):
        if ip and not ip.startswith('127.') and not ip.startswith('169.254.') and ip != '0.0.0.0' and ip not in out:
            out.append(ip)
    try:
        r = subprocess.run(['ip', '-4', '-o', 'addr', 'show', 'up'], stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL, text=True, timeout=2)
        for line in r.stdout.splitlines():
            f = line.split()
            if 'inet' in f[:-1]:
                add(f[f.index('inet') + 1].split('/')[0])
    except (OSError, subprocess.SubprocessError, ValueError, IndexError):
        pass
    if not out:
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u:
                u.connect(('8.8.8.8', 80))
                add(u.getsockname()[0])
        except OSError:
            pass
        try:
            for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
                add(info[4][0])
        except OSError:
            pass
    return out


def _xml_val(text, tag):
    """The text of the first <tag> (any namespace prefix) in a router's description or SOAP reply. Those never nest
    an element inside the few tags read here, so a search stands in for an XML parser, as in ds_upnp.cpp."""
    m = re.search(r'<(?:\w+:)?%s(?:\s[^>]*)?>([^<]*)</(?:\w+:)?%s>' % (tag, tag), text)
    return m.group(1).strip() if m else ''


def _router_ip_upnp(timeout):
    """The router's outside IPv4 by UPnP IGD, the same steps as project/ds_upnp.cpp: SSDP search, the description
    the router names, its WANIPConnection / WANPPPConnection service, GetExternalIPAddress. Only reads."""
    import urllib.parse
    import urllib.request
    # the router is on the LAN: never through an http_proxy from the environment
    _NO_PROXY = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    locs = []
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    try:
        s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 2)   # the router is one hop away
        for _ in range(2):   # UDP: say it twice in case one search is lost
            for st in ('urn:schemas-upnp-org:device:InternetGatewayDevice:1',
                       'urn:schemas-upnp-org:device:InternetGatewayDevice:2',
                       'urn:schemas-upnp-org:service:WANIPConnection:1',
                       'urn:schemas-upnp-org:service:WANPPPConnection:1'):
                s.sendto(('M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: "ssdp:discover"\r\n'
                          'MX: 1\r\nST: %s\r\n\r\n' % st).encode(), ('239.255.255.250', 1900))
            end = time.monotonic() + 0.7
            while time.monotonic() < end:
                s.settimeout(max(0.01, end - time.monotonic()))
                try:
                    data = s.recv(2048).decode('latin-1')
                except socket.timeout:
                    break
                m = re.search(r'^LOCATION:\s*(\S+)', data, re.I | re.M)
                if m and m.group(1) not in locs:
                    locs.append(m.group(1))
            if locs:
                break
    finally:
        s.close()
    for loc in locs:
        if not loc.startswith('http://'):
            continue
        try:
            with _NO_PROXY.open(loc, timeout=timeout) as r:
                desc = r.read(256 * 1024).decode('utf-8', 'replace')
        except (OSError, ValueError):
            continue
        base = _xml_val(desc, 'URLBase') or loc
        services = []
        for sv in re.findall(r'<service>(.*?)</service>', desc, re.S):
            kind, ctl = _xml_val(sv, 'serviceType'), _xml_val(sv, 'controlURL')
            rank = (0 if ':service:WANIPConnection:2' in kind else 1 if ':service:WANIPConnection:1' in kind else
                    2 if ':service:WANPPPConnection:1' in kind else -1)
            if rank >= 0 and ctl:
                services.append((rank, kind, urllib.parse.urljoin(base, ctl)))
        # A router with both an IP and a PPP service usually has one connected: the first that knows its address.
        for _, kind, url in sorted(services):
            body = ('<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" '
                    's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>'
                    '<u:GetExternalIPAddress xmlns:u="%s"></u:GetExternalIPAddress></s:Body></s:Envelope>' % kind)
            req = urllib.request.Request(url, data=body.encode(), headers={
                'Content-Type': 'text/xml; charset="utf-8"', 'SOAPAction': '"%s#GetExternalIPAddress"' % kind})
            try:
                with _NO_PROXY.open(req, timeout=timeout) as r:
                    ip = _xml_val(r.read(64 * 1024).decode('utf-8', 'replace'), 'NewExternalIPAddress')
            except (OSError, ValueError):
                continue
            if addr_class(ip) != 'invalid':
                return ip
    return ''


def _router_ip_natpmp(timeout):
    """The router's outside IPv4 by NAT-PMP (RFC 6886: opcode 0 to UDP 5351 on the default gateway), for routers
    without UPnP IGD, as ds_upnp.cpp falls back to. Only reads."""
    gw = ''
    try:
        with open('/proc/net/route') as f:
            for line in f.read().splitlines()[1:]:
                p = line.split()
                if len(p) > 3 and p[1] == '00000000' and int(p[3], 16) & 2:   # default route, via a gateway
                    gw = socket.inet_ntoa(struct.pack('<I', int(p[2], 16)))
                    break
    except (OSError, ValueError, IndexError):
        pass
    if not gw:
        return ''
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.settimeout(timeout)
        s.sendto(b'\x00\x00', (gw, 5351))
        data, src = s.recvfrom(64)
        if src[0] == gw and len(data) >= 12 and data[:2] == b'\x00\x80' and data[2:4] == b'\x00\x00':
            return socket.inet_ntoa(data[8:12])
    except OSError:
        pass
    finally:
        s.close()
    return ''


def addr_class(ip):
    """'public', 'private' (10/8, 172.16/12, 192.168/16, 127/8, 169.254/16, 0/8: the router is behind another
    one), 'shared' (100.64/10: the provider shares one address among customers, CGNAT) or 'invalid', as
    ds_upnp_classify in project/ds_upnp.cpp."""
    try:
        v = struct.unpack('!I', socket.inet_aton(ip))[0] if ip and ip.count('.') == 3 else 0
    except OSError:
        v = 0
    if v == 0:
        return 'invalid'
    if v >> 22 == (100 << 2 | 1):
        return 'shared'
    if (v >> 24 in (10, 127, 0) or v >> 20 == (172 << 4 | 1) or v >> 16 == (192 << 8 | 168) or
            v >> 16 == (169 << 8 | 254)):
        return 'private'
    return 'public'


def router_external_ip(timeout=3.0):
    """The router's outside (public) IPv4, which the join code spells for a friend over the internet: UPnP IGD, else
    NAT-PMP; '' when no router answers. Blocks for a few seconds at most: run it off Tk's thread."""
    try:
        return _router_ip_upnp(timeout) or _router_ip_natpmp(min(timeout, 1.0))
    except OSError:
        return ''


ROLE_SWAP = ("Your connection can't host over the internet. Ask your friend to host, then pick Join and type "
             "their code.")


def internet_text(ip):
    """The Co-op row's internet part for router_external_ip()'s answer: the join code for a public address, else
    the role swap -- no router answered (UPnP off, or none), the provider shares one address (CGNAT, 100.64/10)
    or the router is behind another one (a private outside address): a friend cannot reach this host, but this
    player can join theirs (only the host needs open ports)."""
    if addr_class(ip) == 'public':
        return 'Join code: ' + joincode_encode(ip)
    return ROLE_SWAP


def lang_game(c):
    """The game folder the language applies to: the one play.sh plays (boss rush is made from game/)."""
    return os.path.join(ROOT, 'game_remaster' if c['game'] == 'game_remaster' else 'game')


def lang_python():
    """The repo's venv Python runs translations.py (the installers need its packages); this one if there is none."""
    py = os.path.join(ROOT, '.venv', 'bin', 'python')
    return py if os.access(py, os.X_OK) else (sys.executable or 'python3')


def lang_list(game):
    """translations.py list for this game folder: (its JSON, None), or (None, why) when it cannot run."""
    try:
        r = subprocess.run([lang_python(), TRANSLATIONS, 'list', '--game', game], cwd=ROOT,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
    except (OSError, subprocess.SubprocessError) as e:
        return None, 'Language list unavailable (%s): English only.' % e
    out = r.stdout.decode('utf-8', 'replace').strip().splitlines()
    try:
        if r.returncode != 0:
            raise ValueError
        data = json.loads(out[-1])
        data['choices'][0]
        return data, None
    except (ValueError, IndexError, KeyError, TypeError):
        why = (r.stderr.decode('utf-8', 'replace').strip().splitlines() or ['exit code %d' % r.returncode])[-1]
        return None, 'Language list unavailable (%s): English only.' % why


ENGLISH = {'id': 'en', 'label': 'English', 'kind': 'original', 'env': {}, 'available': True, 'note': ''}


def lang_choice(data, lang):
    """The choice to play with: the saved one when this game folder has it, otherwise English (a French setting
    on the USA disc plays in English, and the setting stays for the disc it is for)."""
    for ch in (data or {}).get('choices', []):
        if ch['id'] == lang and ch.get('available'):
            return ch
    return ENGLISH


def lang_needs_apply(data, ch):
    """True when translations.py apply has to run before playing: the choice is a translation not installed yet,
    or a translation is installed and the choice is something else."""
    if not data:
        return False
    inst = data.get('installed')
    return (ch['kind'] == 'translation' and inst != ch['id']) or (inst is not None and inst != ch['id'])


def game_running():
    """A game runs, started here or not: it names its first thread 'ppu main', and pgrep -x goes by that."""
    try:
        return subprocess.call(['pgrep', '-x', 'ppu main'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) == 0
    except OSError:
        return False


def take_menu_changes(c, root=ROOT):
    """What the player changed in the game's Settings menu (menu_settings.ini) goes into the settings c, which are
    saved. Not while a game runs. Returns the names of the settings that changed."""
    path = os.path.join(root, D.MENU_FILE)
    try:
        with open(path, encoding='utf-8') as f:
            text = f.read()
    except (OSError, ValueError):
        return []
    env = play_env(dict(c, menu_play=()))     # the choices themselves, also those boss rush and co-op leave out
    new = dict(c)
    choices = {var: (key, [val for _s, val in vals]) for key, _label, var, vals, _d in PICS + VIDEO}
    forced = [v for v, other in (('DES_RES_SCALE', 'LD_RES_SCALE'), ('DES_ASPECT', 'LD_ASPECT')) if env.get(other)]

    def take(var, val):
        """val None: only whether there is a setting for this variable that reaches the game."""
        if var in forced or (var not in choices and var not in MENU_VARS):
            return False
        if val is None:
            return True
        if var in choices:
            key, vals = choices[var]
            if (val or 'off') not in vals or (var == 'PS3_LUT_PRESET' and not val and env.get('PS3_LUT')):
                return False
            new[key] = val or 'off'
        elif var == 'DES_FPS':
            if val not in ('30', '60', 'unlimited'):
                return False
            new['fps'] = val
        else:
            key, on = MENU_VARS[var], val == '1'
            if var in PLAY_VARS and on != bool(new[key]) and (on or key in new['menu_play']):
                new['menu_play'] = [k for k in new['menu_play'] if k != key] + [key] * on
            new[key] = on
        return True
    left = D.menu_absorb(text, env, take)
    if left is None or game_running():
        return []
    changed = [k for k in new if new[k] != c[k]]
    try:
        if changed:
            save_conf(new)
        if left:
            with open(path + '.tmp', 'w', encoding='utf-8') as f:
                f.write(left)
            os.replace(path + '.tmp', path)
        else:
            os.remove(path)
    except OSError as e:
        print('%s: %s' % (path, e), file=sys.stderr)
    c.update(new)
    return changed


def lang_apply_argv(ch, game):
    return [lang_python(), TRANSLATIONS, 'apply', ch['id'], '--game', game]


def play_env(c, lang_env=None):
    """The environment play.sh gets for these settings (the launcher's own process environment plus these)."""
    e = dict(os.environ)
    # The video settings (VIDEO) own their variables: DES_RES_SCALE / DES_SIZE / DES_ASPECT / DES_UPSCALE are removed
    # from the environment the launcher was started with and set only when the setting is not its default, as the
    # picture filters below are (play.sh forwards DES_* names into a distrobox; LD_RES_SCALE and the other LD_ aliases
    # still pass through and win in the game).
    # The language's variables (PS3_LANG=fr for the European disc's French; NOTES fix 162). One the player set in
    # the environment themselves keeps priority, as typed extra settings do in the other launchers.
    for k, val in (lang_env or {}).items():
        e.setdefault(k, val)
    e['DES_LAUNCHER'] = '1'     # the game's Settings menu: these settings are what its choices compare with (NOTES 497)
    e['DES_FPS'] = c['fps']
    e['DES_NAME'] = c['name'] or 'Slayer'
    e['DES_FULLSCREEN'] = '1' if c['fullscreen'] else '0'
    e['DES_MOVIES'] = '1' if c['movies'] else '0'
    e['DES_ASYNC_SHADERS'] = '1' if c['async_shaders'] else '0'
    for k in ('DES_GAME', 'DES_BOSS_RUSH', 'DES_BR_SOULS', 'DES_RANDOM', 'DES_RANDOM_HP', 'DES_RANDOM_RUN',
              'DES_SKIP_INTRO', 'DES_GOD', 'DES_EASY', 'DES_OMNIROLL', 'DES_MANA_REGEN',
              'DES_COOP', 'DES_COOP_JOIN'):
        e.pop(k, None)
    if c['game'] == 'bossrush':
        e['DES_BOSS_RUSH'] = '1'
        if c['br_souls'] != '1':
            e['DES_BR_SOULS'] = c['br_souls']
    elif c['game'] in RANDOM_GAMES:   # tools/make_random.py, NOTES fix 167 / 168 / 260
        e['DES_RANDOM'] = RANDOM_GAMES[c['game']]
        if c.get('random_run'):   # not a saved setting: unset = the last played
            e['DES_RANDOM_RUN'] = str(c['random_run'])
        if c['game'] != 'random' and c.get('random_hp') == 'own':
            e['DES_RANDOM_HP'] = 'own'
    elif c['game'] != 'game':
        e['DES_GAME'] = c['game']
    if c['skip_intro']:
        e['DES_SKIP_INTRO'] = '1'
    held = c.get('menu_play', ()) if c['game'] == 'bossrush' or coop_on(c) else ()
    for var in PLAY_VARS:
        if c[MENU_VARS[var]] and MENU_VARS[var] not in held:
            e[var] = '1'
    # Co-op: play.sh makes game_coop and its saves (coop/); Host runs the matchmaking server in this game, Join
    # connects to the host's address.
    if coop_on(c):
        e['DES_COOP'] = c['coop']
        if c['coop'] == 'join' and (c['coop_join'] or '').strip():
            e['DES_COOP_JOIN'] = c['coop_join'].strip()
    if DECK:
        e['DES_GPU_CLOCK'] = c['gpu_clock'] or '800'
    for key, _label, var, choices, _d in PICS + VIDEO:
        e.pop(var, None)
        if c.get(key, 'off') in [val for _s, val in choices if val != 'off']:
            e[var] = c[key]
    return e


def play_now(c):
    """--play: start the game with the saved settings, no window."""
    if not os.access(EXE, os.X_OK):
        print('The native build is not there yet: run linux/native/install.sh first.')
        return 1
    bad = coop_problem(c)
    if bad:
        print(bad)
        return 1
    # The language first (NOTES fix 162): install or remove a translation when the setting asks for it, and play
    # only when that worked. When translations.py cannot run, the game plays in English.
    game = lang_game(c)
    data, why = lang_list(game)
    if why:
        print(why, flush=True)
    ch = lang_choice(data, c['language'])
    if lang_needs_apply(data, ch):
        p = subprocess.Popen(lang_apply_argv(ch, game), cwd=ROOT, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace', bufsize=1)
        for line in p.stdout:
            print(line.rstrip(), flush=True)
        if p.wait() != 0:
            print('The language could not be set (the line above says why); the game was not started.')
            return 1
    return subprocess.call(['bash', PLAY], cwd=ROOT, env=play_env(c, ch['env']))


CREDITS = os.path.join(ROOT, 'docs', 'CREDITS.md')
REPO_URL = 'https://github.com/timboat/demons-souls-recomp'


def md_blocks(md):
    """docs/CREDITS.md as (kind, text) blocks, kind 'p' paragraph, 'li' bullet, 'h' section title. The same small
    Markdown as the Windows launcher reads: '# ' (the title) left out, '## ' a section, '- ' a bullet, other lines
    continue the block above (the file is wrapped at ~115 columns)."""
    blocks, open_ = [], False
    for ln in md.splitlines():
        t = ln.strip()
        if not t or (ln.startswith('# ')):
            open_ = False
        elif ln.startswith('## '):
            blocks.append(['h', t[3:]])
            open_ = False
        elif ln.startswith('- '):
            blocks.append(['li', t[2:]])
            open_ = True
        elif open_:
            blocks[-1][1] += ' ' + t
        else:
            blocks.append(['p', t])
            open_ = True
    return [tuple(b) for b in blocks]


def md_runs(text):
    """A block's text as (text, bold) runs: **bold** marked, [text](link) shown as its text."""
    text = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', text)
    return [(part, i % 2 == 1) for i, part in enumerate(text.split('**')) if part]


def open_page(win, root, first, scroll=None):
    """A window opened from the launcher takes the focus at once, on its item `first`, so a controller works it: up /
    down scroll `scroll` where the window is mainly text (left / right move between its buttons), B closes it."""
    win.transient(root)
    win.page_scroll = scroll
    win.bind('<Escape>', lambda e: win.destroy())
    first.focus_set()
    return win


def show_credits(root):
    """The Credits window (GitHub #67): docs/CREDITS.md, read when it opens, with buttons to the guides."""
    import tkinter as tk
    import webbrowser
    from tkinter import font as tkfont, ttk
    win = tk.Toplevel(root)
    win.title("Credits - Demon's Souls")
    win.geometry('680x600')
    base = tkfont.nametofont('TkDefaultFont')
    size = base.cget('size') or 10
    box = tk.Text(win, wrap='word', padx=14, pady=10, relief='flat', cursor='arrow', font=base)
    bar = ttk.Scrollbar(win, orient='vertical', command=box.yview)
    box.configure(yscrollcommand=bar.set)
    box.tag_configure('p', spacing3=8)
    box.tag_configure('li', lmargin1=14, lmargin2=30, spacing3=3)
    box.tag_configure('h', font=(base.cget('family'), abs(size) + 4, 'bold'), spacing1=14, spacing3=6)
    box.tag_configure('b', font=(base.cget('family'), size, 'bold'))
    box.tag_configure('url', foreground='#2a6db0', underline=True)
    try:
        with open(CREDITS, encoding='utf-8-sig') as f:
            md = f.read()
    except OSError:
        md = 'docs/CREDITS.md is missing from this folder. The credits are also on GitHub: %s/blob/main/docs/CREDITS.md' % REPO_URL
    for kind, text in md_blocks(md):
        if kind == 'li':
            box.insert('end', '\u2022  ', (kind,))
        for part, bold in md_runs(text):
            pos = 0
            for m in re.finditer(r'https?://\S+', part):
                box.insert('end', part[pos:m.start()], (kind, 'b') if bold else (kind,))
                tag = 'url%d' % len(box.tag_names())
                box.tag_bind(tag, '<Button-1>', lambda e, u=m.group(0): webbrowser.open(u))
                box.insert('end', m.group(0), (kind, 'url', tag))
                pos = m.end()
            box.insert('end', part[pos:], (kind, 'b') if bold else (kind,))
        box.insert('end', '\n', (kind,))
    box.configure(state='disabled')
    btns = ttk.Frame(win, padding=(12, 8))
    btns.pack(side='bottom', fill='x')
    bar.pack(side='right', fill='y')
    box.pack(side='left', fill='both', expand=True)
    for label, url in (('Project page', REPO_URL), ('README', REPO_URL + '#readme'), ('Guides', REPO_URL + '/tree/main/docs'),
                       ('Development log', REPO_URL + '/blob/main/docs/NOTES.md'), ('Issues', REPO_URL + '/issues')):
        ttk.Button(btns, text=label, command=lambda u=url: webbrowser.open(u)).pack(side='left', padx=(0, 6))
    b_close = ttk.Button(btns, text='Close', command=win.destroy)
    b_close.pack(side='right')
    return open_page(win, root, b_close, box)


def trophy_list(root=ROOT):
    """The game's trophies (NOTES fix 227) from this copy's disc files and save folder: (title, [dict(id, grade,
    name, detail, hidden, at, png)], note). at = unlock time (0 locked); png = the icon's PNG bytes."""
    tdir = os.path.join(root, 'game', 'PS3_GAME', 'TROPDIR')
    comm = next((d for d in sorted(os.listdir(tdir)) if os.path.isfile(os.path.join(tdir, d, 'TROPHY.TRP'))), None) \
        if os.path.isdir(tdir) else None
    if not comm:
        return 'Trophies', [], 'The trophy list comes from your copy of the game (game/PS3_GAME/TROPDIR): run the setup first.'
    with open(os.path.join(tdir, comm, 'TROPHY.TRP'), 'rb') as f:
        d = f.read()
    ents = {}
    if d[:4] == b'\xdc\xa2\x4d\x00':
        count, esz = struct.unpack_from('>II', d, 16)
        for i in range(min(count, 4096)):
            o = 0x40 + i * esz
            name = d[o:o + 32].split(b'\0')[0].decode('ascii', 'replace').upper()
            off, size = struct.unpack_from('>QQ', d, o + 32)
            if off + size <= len(d):
                ents[name] = d[off:off + size]
    xml = ents.get('TROP.SFM', b'').decode('utf-8', 'replace')
    un = lambda t: t.replace('&quot;', '"').replace('&apos;', "'").replace('&lt;', '<').replace('&gt;', '>').replace('&amp;', '&')
    tag = lambda body, n: un((re.search('<%s>(.*?)</%s>' % (n, n), body, re.S) or [None, ''])[1])
    title = tag(xml, 'title-name') or 'Trophies'
    out = []
    for m in re.finditer(r'<trophy ([^>]*)>(.*?)</trophy>', xml, re.S):
        head, body = m.group(1), m.group(2)
        a = lambda k: (re.search(k + r'="([^"]*)"', head) or [None, ''])[1]
        tid = int(a('id') or -1)
        out.append(dict(id=tid, grade=(a('ttype') or 'B')[:1], name=tag(body, 'name'), detail=tag(body, 'detail'),
                        hidden=a('hidden') == 'yes', at=0, png=ents.get('TROP%03d.PNG' % tid)))
    c2 = comm[:-3] if comm.endswith('_00') else comm
    try:
        with open(os.path.join(root, 'gamedata', 'trophies', c2 + '.json'), encoding='utf-8') as f:
            js = f.read()
        for mid, ts in re.findall(r'"id"\s*:\s*(\d+)\s*,\s*"timestamp"\s*:\s*(\d+)', js):
            for t in out:
                if t['id'] == int(mid) and not t['at']:
                    t['at'] = int(ts) or 1
    except OSError:
        pass
    out.sort(key=lambda t: (t['at'] == 0, -t['at']))
    return title + ' trophies', out, ''


def show_trophies(root_win):
    """The Trophies window: every trophy, unlocked first, with its icon, grade and date."""
    import base64
    import tkinter as tk
    from tkinter import font as tkfont, ttk
    title, rows, note = trophy_list()
    win = tk.Toplevel(root_win)
    win.title("Trophies - Demon's Souls")
    win.geometry('680x640')
    got = sum(1 for t in rows if t['at'])
    head = ttk.Frame(win, padding=(14, 10, 14, 4))
    head.pack(side='top', fill='x')
    base = tkfont.nametofont('TkDefaultFont')
    size = abs(base.cget('size') or 10)
    ttk.Label(head, text=title, font=(base.cget('family'), size + 4, 'bold')).pack(side='left')
    if rows:
        ttk.Label(head, text='%d of %d unlocked (%d%%)' % (got, len(rows), round(got * 100 / len(rows)))).pack(side='right')
        bar = ttk.Progressbar(win, maximum=len(rows), value=got)
        bar.pack(side='top', fill='x', padx=14, pady=(0, 8))
    btns = ttk.Frame(win, padding=(12, 8))
    btns.pack(side='bottom', fill='x')
    b_close = ttk.Button(btns, text='Close', command=win.destroy)
    b_close.pack(side='right')
    if note:
        ttk.Label(win, text=note, wraplength=620, padding=14).pack(side='top', fill='x')
        return open_page(win, root_win, b_close)
    box = tk.Text(win, wrap='word', padx=10, pady=6, relief='flat', cursor='arrow', font=base)
    bar2 = ttk.Scrollbar(win, orient='vertical', command=box.yview)
    box.configure(yscrollcommand=bar2.set)
    bar2.pack(side='right', fill='y')
    box.pack(side='left', fill='both', expand=True)
    box.tag_configure('name', font=(base.cget('family'), size + 2, 'bold'))
    box.tag_configure('muted', foreground='#777')
    box.tag_configure('row', spacing1=6, spacing3=6, lmargin2=70)
    box.tag_configure('desc', lmargin1=70, lmargin2=70, spacing3=10)
    colours = {'P': '#4a8cc0', 'G': '#b8860b', 'S': '#808890', 'B': '#a0522d'}
    grades = {'P': 'Platinum', 'G': 'Gold', 'S': 'Silver', 'B': 'Bronze'}
    for g, c in colours.items():
        box.tag_configure('g' + g, foreground=c)
    win._icons = []   # Tk forgets images nothing refers to
    for t in rows:
        secret = t['hidden'] and not t['at']
        img = None
        if t['png'] and not secret:
            try:
                img = tk.PhotoImage(data=base64.b64encode(t['png']).decode()).subsample(4)
                win._icons.append(img)
            except tk.TclError:
                img = None
        if img:
            box.image_create('end', image=img, padx=4)
        box.insert('end', '  ')
        box.insert('end', 'Hidden trophy' if secret else t['name'], ('name', 'row') if t['at'] else ('name', 'row', 'muted'))
        box.insert('end', '   ' + grades.get(t['grade'], 'Bronze'), ('g' + t['grade'],) if t['at'] else ('muted',))
        when = time.strftime('%d %b %Y', time.localtime(t['at'])) if t['at'] > 1 else ('Unlocked' if t['at'] else 'Locked')
        box.insert('end', '   ' + when + '\n', () if t['at'] else ('muted',))
        box.insert('end', ('Keep playing to find out.' if secret else t['detail']) + '\n', ('muted', 'desc'))
    box.configure(state='disabled')
    return open_page(win, root_win, b_close, box)


def show_saves(root_win, can_change, say):
    """The Saves window (NOTES fix 308): the save slots, the backups (tools/make_mods.py's mod_backups, newest 10),
    make a backup, restore one, export / import a .zip. The logic is launcher_data.py. can_change() is False while
    the game or a build runs (the saves are in use then); say(text) goes to the launcher's log."""
    import tkinter as tk
    from tkinter import ttk, filedialog, messagebox
    import launcher_data as D
    win = tk.Toplevel(root_win)
    win.title("Saves - Demon's Souls")
    win.geometry('720x560')
    ttk.Label(win, text='Saves in %s' % D.savedata(ROOT), wraplength=680, padding=(12, 10, 12, 0)).pack(anchor='w')
    slots = ttk.Treeview(win, columns=('files', 'size', 'when'), height=5, selectmode='extended')
    for c, t, w in (('#0', 'Save', 260), ('files', 'Files', 60), ('size', 'Size', 90), ('when', 'Changed', 160)):
        slots.heading(c, text=t)
        slots.column(c, width=w, stretch=c == '#0')
    slots.pack(fill='x', padx=12, pady=(6, 0))
    ttk.Label(win, text='Backups (the newest 10 are kept; one is made before a restore or an import)',
              padding=(12, 10, 12, 0)).pack(anchor='w')
    baks = ttk.Treeview(win, columns=('slots', 'why'), height=8, selectmode='browse')
    for c, t, w in (('#0', 'Made', 170), ('slots', 'Saves', 60), ('why', 'Why', 400)):
        baks.heading(c, text=t)
        baks.column(c, width=w, stretch=c == 'why')
    baks.pack(fill='both', expand=True, padx=12, pady=(6, 0))
    msg = tk.StringVar()
    ttk.Label(win, textvariable=msg, wraplength=680, padding=(12, 6)).pack(anchor='w')

    def when(t):
        return time.strftime('%Y-%m-%d %H:%M', time.localtime(t)) if t else ''

    def fill():
        slots.delete(*slots.get_children())
        baks.delete(*baks.get_children())
        for sl in D.list_slots(ROOT):
            slots.insert('', 'end', iid=sl['name'], text=sl['name'],
                         values=(sl['files'], '%d KB' % ((sl['size'] + 1023) // 1024), when(sl['modified'])))
        for b in D.list_backups(ROOT):
            baks.insert('', 'end', iid=b['id'], text=b['id'].replace('_', ' ', 1), values=(len(b['slots']), b['why']))
        if not slots.get_children():
            msg.set('No saves yet: they appear once the game has saved.')

    def guard():
        if not can_change():
            messagebox.showinfo("Demon's Souls", 'The game or a build is running: close it first, the saves are in use.',
                                parent=win)
            return False
        return True

    def attempt(fn, ok):
        try:
            res = fn()
        except (D.SaveError, OSError) as e:
            msg.set('Failed: %s' % e)
            say('saves: %s\n' % e)
            messagebox.showerror("Demon's Souls", str(e), parent=win)
            return
        msg.set(ok(res))
        say('saves: %s\n' % msg.get())
        fill()

    def backup():
        if guard():
            attempt(lambda: D.make_backup(ROOT, 'Backup made in the launcher'),
                    lambda b: 'Backup made: %s' % b if b else 'There are no saves to back up.')

    def restore():
        sel = baks.selection()
        if not sel:
            msg.set('Pick a backup first.')
        elif guard() and messagebox.askyesno("Demon's Souls", 'Put the saves of backup %s back? The saves now are '
                                             'backed up first.' % sel[0], parent=win):
            attempt(lambda: D.restore_backup(ROOT, sel[0]),
                    lambda r: 'Restored %d save(s)%s.' % (len(r[0]), '; the saves from before are in backup %s' % r[1] if r[1] else ''))

    def export():
        names = list(slots.selection()) or None
        dest = filedialog.asksaveasfilename(parent=win, defaultextension='.zip', initialfile='demons-souls-saves.zip',
                                            filetypes=[('Zip archive', '*.zip')])
        if dest:
            attempt(lambda: D.export_zip(ROOT, dest, names), lambda n: 'Exported %d save(s) to %s' % (n, dest))

    def import_():
        src = filedialog.askopenfilename(parent=win, filetypes=[('Zip archive', '*.zip')])
        if src and guard():
            attempt(lambda: D.import_zip(ROOT, src),
                    lambda r: 'Imported %s%s' % (', '.join(r[0]), '; the saves it replaced are in backup %s' % r[1]
                                                 if r[1] else ''))

    btns = ttk.Frame(win, padding=(12, 0, 12, 12))
    btns.pack(side='bottom', fill='x')
    b_backup = ttk.Button(btns, text='Make a backup', command=backup)
    b_backup.pack(side='left', padx=(0, 6))
    for text, cmd in (('Restore selected', restore), ('Export .zip...', export),
                      ('Import .zip...', import_)):
        ttk.Button(btns, text=text, command=cmd).pack(side='left', padx=(0, 6))
    ttk.Button(btns, text='Close', command=win.destroy).pack(side='right')
    fill()
    return open_page(win, root_win, b_backup)


def show_updates(root_win, start_install, can_change):
    """The Updates window: asks setup/run.py update --check (a git clone: how far behind its upstream; a release
    ZIP: the newest release) and installs it. start_install(kind) runs the install and the rebuild in the
    launcher (its log and progress bar)."""
    import tkinter as tk
    from tkinter import ttk, messagebox
    import launcher_data as D
    win = tk.Toplevel(root_win)
    win.title("Updates - Demon's Souls")
    win.geometry('620x420')
    info = tk.StringVar(value='Press Check to ask for the newest version.')
    ttk.Label(win, textvariable=info, wraplength=580, padding=(12, 12, 12, 6)).pack(anchor='w')
    notes = tk.Text(win, height=12, wrap='word', takefocus=0)
    notes.pack(fill='both', expand=True, padx=12)
    notes.configure(state='disabled')
    st = {'info': None}
    btns = ttk.Frame(win, padding=12)
    btns.pack(side='bottom', fill='x')
    b_check = ttk.Button(btns, text='Check')
    b_check.pack(side='left')
    b_install = ttk.Button(btns, text='Install and rebuild', state='disabled')
    b_install.pack(side='left', padx=6)
    b_close = ttk.Button(btns, text='Close', command=win.destroy)
    b_close.pack(side='right')
    if os.environ.get('APPIMAGE'):
        # the AppImage copies its own bundled scripts over the data folder at every start: an update installed here
        # would be undone, so a new version is a new AppImage download
        b_check.configure(state='disabled')
        info.set('This is the AppImage: to update, download the newest AppImage from the releases page '
                 '(github.com/timboat/demons-souls-recomp/releases). Your saves and the built game are kept.')
        return open_page(win, root_win, b_close)

    def show(text, body=''):
        info.set(text)
        notes.configure(state='normal')
        notes.delete('1.0', 'end')
        notes.insert('end', body)
        notes.configure(state='disabled')

    def check():
        b_check.configure(state='disabled')
        b_install.configure(state='disabled')
        b_close.focus_set()     # a disabled item cannot keep the focus
        show('Asking for the newest version...')

        def work():
            res = D.check_update(ROOT)
            try:
                win.after(0, got, res)
            except (RuntimeError, tk.TclError):
                pass    # the window was closed meanwhile
        threading.Thread(target=work, daemon=True).start()

    def got(res):
        i, err = res
        b_check.configure(state='normal')
        st['info'] = i
        if err or not i:
            show('Could not check: %s' % err)
            return
        what = 'This copy: %s. Newest: %s.' % (i['current'], i['latest'])
        if i['dirty']:
            what += ' It has changes of its own, so an update may stop at a conflict.'
        show(what + (' An update is available.' if i['available'] else ' It is up to date.'), i['notes'])
        b_install.configure(state='normal' if i['available'] else 'disabled')
        (b_install if i['available'] else b_close).focus_set()

    def install():
        i = st['info']
        if not i or not can_change():
            messagebox.showinfo("Demon's Souls", 'The game or a build is running: close it first.', parent=win)
        elif messagebox.askyesno("Demon's Souls", 'Update to %s, then rebuild what changed? The rebuild can take a '
                                 'long while. Saves and settings are not touched.' % i['latest'], parent=win):
            win.destroy()
            start_install(i['kind'])
    b_check.configure(command=check)
    b_install.configure(command=install)
    return open_page(win, root_win, b_check, notes)


def show_mods(root_win):
    """The Mods window: the archives in mods/ that tools/make_mods.py builds the modded game from."""
    import tkinter as tk
    from tkinter import ttk
    import launcher_data as D
    win = tk.Toplevel(root_win)
    win.title("Mods - Demon's Souls")
    win.geometry('560x360')
    mods = D.list_mods(ROOT)
    ttk.Label(win, wraplength=520, padding=12, text=(
        'Mod archives (.zip, .7z, .rar) in %s: %d. Play builds them into the game the next time it starts '
        '(see mods/README.txt). Texture packs of the Windows / Mac launcher (PNG folders) are not used here.'
        % (os.path.join(ROOT, 'mods'), len(mods)))).pack(anchor='w')
    box = tk.Listbox(win, activestyle='none')
    box.pack(fill='both', expand=True, padx=12)
    for m in mods:
        box.insert('end', '%s   (%.1f MB)' % (m['name'], m['size'] / 1048576.0))
    if not mods:
        box.insert('end', 'No mod archives in mods/ yet.')
    b_close = ttk.Button(win, text='Close', command=win.destroy)
    b_close.pack(side='bottom', anchor='e', padx=12, pady=12)
    return open_page(win, root_win, b_close, box)


class Gamepads:
    """The kernel's joystick devices (/dev/input/js*), read without blocking: poll() returns the actions
    since the last call -- 'up' 'down' 'left' 'right' (D-pad or left stick, repeating while held), 'a', 'b',
    'start'. Buttons and axes go by the kernel's own maps (JSIOCGBTNMAP / JSIOCGAXMAP), so A is the south
    face button and Start is Start on any pad the kernel knows; a device without a south button (a wheel,
    a flight stick, a keyboard receiver's "Multi Axis") is not a pad. When Steam's virtual pad is there
    (Valve's vendor id), it is the only one read: Steam mirrors the physical pads into it, and reading both
    would count every press twice. New pads are picked up every 2 s."""
    EV_BUTTON, EV_AXIS, EV_INIT = 0x01, 0x02, 0x80
    JSIOCGAXES, JSIOCGBUTTONS = 0x80016A11, 0x80016A12
    JSIOCGAXMAP, JSIOCGBTNMAP = 0x80406A32, 0x84006A34          # u8[ABS_CNT], u16[KEY_MAX - BTN_MISC + 1]
    BTN_SOUTH, BTN_EAST, BTN_START = 0x130, 0x131, 0x13B
    BTN_DPAD = {0x220: 'up', 0x221: 'down', 0x222: 'left', 0x223: 'right'}
    ABS_X, ABS_Y, ABS_HAT0X, ABS_HAT0Y = 0x00, 0x01, 0x10, 0x11
    REPEAT_FIRST, REPEAT_NEXT = 0.40, 0.12
    STICK, HAT = 20000, 16000

    def __init__(self):
        self.pads = {}          # path -> {'fd', 'buttons': {number: code}, 'axes': {number: code}, 'val', 'dpad', 'steam'}
        self.rescan_at = 0.0
        self.held = None        # the direction being held, and when it repeats next
        self.repeat_at = 0.0

    def _open(self, path):
        try:
            fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
        except OSError:
            return None
        try:
            b = bytearray(1)
            fcntl.ioctl(fd, self.JSIOCGBUTTONS, b)
            nb = b[0]
            fcntl.ioctl(fd, self.JSIOCGAXES, b)
            na = b[0]
            bm = bytearray(1024)
            fcntl.ioctl(fd, self.JSIOCGBTNMAP, bm)
            am = bytearray(64)
            fcntl.ioctl(fd, self.JSIOCGAXMAP, am)
        except OSError:
            os.close(fd)
            return None
        buttons = dict(enumerate(struct.unpack('<512H', bm)[:nb]))
        if self.BTN_SOUTH not in buttons.values():
            os.close(fd)
            return None
        try:
            with open('/sys/class/input/%s/device/id/vendor' % os.path.basename(path)) as f:
                vendor = f.read().strip()
        except OSError:
            vendor = ''
        return {'fd': fd, 'buttons': buttons, 'axes': dict(enumerate(am[:na])), 'val': {}, 'dpad': set(),
                'steam': vendor == '28de'}

    def _rescan(self):
        for path in sorted(glob.glob('/dev/input/js*')):
            if path not in self.pads:
                p = self._open(path)
                if p:
                    self.pads[path] = p
        if any(p['steam'] for p in self.pads.values()):
            for path in [k for k, p in self.pads.items() if not p['steam']]:
                os.close(self.pads.pop(path)['fd'])

    def close(self):
        for p in self.pads.values():
            os.close(p['fd'])
        self.pads.clear()

    def _direction(self):
        for p in self.pads.values():
            if p['dpad']:
                return next(iter(p['dpad']))
            v = p['val']
            for x, y, t in ((v.get(self.ABS_HAT0X, 0), v.get(self.ABS_HAT0Y, 0), self.HAT),
                            (v.get(self.ABS_X, 0), v.get(self.ABS_Y, 0), self.STICK)):
                if abs(y) >= t and abs(y) >= abs(x):
                    return 'up' if y < 0 else 'down'
                if abs(x) >= t:
                    return 'left' if x < 0 else 'right'
        return None

    def poll(self):
        if fcntl is None:
            return []
        now = time.monotonic()
        if now >= self.rescan_at:
            self._rescan()
            self.rescan_at = now + 2.0
        out = []
        for path, p in list(self.pads.items()):
            while True:
                try:
                    data = os.read(p['fd'], 8 * 64)
                except OSError as e:
                    if e.errno not in (errno.EAGAIN, errno.EWOULDBLOCK):   # unplugged
                        os.close(p['fd'])
                        del self.pads[path]
                    break
                if not data:
                    break
                for off in range(0, len(data) - 7, 8):
                    _, value, kind, number = struct.unpack_from('<IhBB', data, off)
                    if kind & self.EV_AXIS:
                        code = p['axes'].get(number)
                        if code is not None:
                            p['val'][code] = value      # an init event: where the axis rests
                    elif kind & self.EV_BUTTON:
                        code = p['buttons'].get(number)
                        if code in self.BTN_DPAD:
                            (p['dpad'].add if value else p['dpad'].discard)(self.BTN_DPAD[code])
                        elif value == 1 and not kind & self.EV_INIT:
                            if code == self.BTN_SOUTH:
                                out.append('a')
                            elif code == self.BTN_EAST:
                                out.append('b')
                            elif code == self.BTN_START:
                                out.append('start')
        d = self._direction()
        if d != self.held:
            self.held = d
            if d:
                out.append(d)
                self.repeat_at = now + self.REPEAT_FIRST
        elif d and now >= self.repeat_at:
            out.append(d)
            self.repeat_at = now + self.REPEAT_NEXT
        return out

    def reset(self):
        """Forget what is held (after the game ran: the presses made in it are not the window's)."""
        self.held = None
        for p in self.pads.values():
            p['val'].clear()
            p['dpad'].clear()


def main_window(steam=False):
    try:
        import tkinter as tk
        from tkinter import ttk, filedialog, messagebox
        os.environ.pop('DES_TK_PYTHON', None)
    except ImportError:
        # Steam's shortcut and the menu entry may run the system's Python; the installer fetched one with Tk then
        py = os.path.join(ROOT, 'deps', 'python', 'bin', 'python3')
        if os.access(py, os.X_OK) and os.path.realpath(py) != os.path.realpath(sys.executable or '') and \
                not os.environ.get('DES_TK_PYTHON'):
            os.environ['DES_TK_PYTHON'] = '1'       # once: that one may have no Tk either
            sys.stdout.flush()
            os.execv(py, [py, os.path.abspath(__file__)] + sys.argv[1:])
        print('The launcher needs Tk for Python (tkinter). Debian / Ubuntu: sudo apt install python3-tk; '
              'Fedora: sudo dnf install python3-tkinter; Arch: sudo pacman -S tk.\n'
              'Without it, linux/native/play.sh starts the game and linux/native/build.sh builds it.')
        return 1

    conf = load_conf()
    take_menu_changes(conf)
    root = tk.Tk()
    root.title("Demon's Souls - native Linux launcher")
    root.minsize(560, 0)
    style = ttk.Style(root)
    if 'clam' in style.theme_names():
        style.theme_use('clam')
    style.configure('Horizontal.TProgressbar', background='#3584e4')   # clam's own fill is light grey
    # The item a controller (or Tab) is on, plain to see from arm's length: clam's dotted focus ring is not.
    focus_bg = '#bcd4f6'
    for st, opt in (('TButton', 'background'), ('TMenubutton', 'background'), ('TCheckbutton', 'background'),
                    ('TRadiobutton', 'background'), ('TCombobox', 'fieldbackground'), ('TEntry', 'fieldbackground')):
        # 'user1': the item the controller is on, which may not have the keyboard focus (below)
        style.map(st, **{opt: [('focus', focus_bg), ('user1', focus_bg)] + [tuple(x) for x in (style.map(st, opt) or [])]})
    # clam draws a focused read-only combobox's value white (on its dark blue): dark on the light blue here
    style.map('TCombobox', foreground=[('focus', 'black'), ('user1', 'black')] +
              [tuple(x) for x in (style.map('TCombobox', 'foreground') or [])])

    state = {'proc': None, 'kind': None}

    # --- banner: the game's own ICON0.PNG, when the game files are there ------------------------------
    top = ttk.Frame(root, padding=(12, 12, 12, 0))
    top.pack(fill='x')
    icon_path = os.path.join(ROOT, 'game', 'PS3_GAME', 'ICON0.PNG')
    banner = None
    if os.path.isfile(icon_path):
        try:
            banner = tk.PhotoImage(file=icon_path)
            root.iconphoto(True, banner)
            if root.winfo_screenheight() < 1000:   # a Steam Deck: room for the log and the progress
                banner = banner.subsample(2)
            ttk.Label(top, image=banner).pack(side='left')
        except tk.TclError:
            banner = None
    title = ttk.Frame(top, padding=(12 if banner else 0, 0, 0, 0))
    title.pack(side='left', fill='x', expand=True)
    ttk.Label(title, text="Demon's Souls", font=('TkDefaultFont', 16, 'bold')).pack(anchor='w')
    ttk.Label(title, text='Native Linux build (Vulkan)' + (' - Steam Deck' if DECK else '')).pack(anchor='w')
    status = tk.StringVar()
    ttk.Label(title, textvariable=status, foreground='#555').pack(anchor='w', pady=(4, 0))

    # --- settings ----------------------------------------------------------------------------------------
    body = ttk.Frame(root, padding=12)
    body.pack(fill='both', expand=True)
    # Everything above the log sits in a canvas that scrolls when the screen is too low for it (a Steam Deck is
    # 800 px tall); on a taller screen it is as high as its content and the bar is hidden. The item the controller
    # or the keyboard is on is always scrolled into view (mark, below).
    view = ttk.Frame(body)
    canvas = tk.Canvas(view, highlightthickness=0, takefocus=0, yscrollincrement=1,
                       background=style.lookup('TFrame', 'background'))
    vbar = ttk.Scrollbar(view, orient='vertical', command=canvas.yview, takefocus=0)
    page = ttk.Frame(canvas)
    page_id = canvas.create_window(0, 0, anchor='nw', window=page)
    canvas.pack(side='left', fill='both', expand=True)

    def fit(_e=None):
        canvas.configure(scrollregion=(0, 0, 1, page.winfo_reqheight()))
        canvas.itemconfigure(page_id, width=canvas.winfo_width())
        if page.winfo_reqheight() > canvas.winfo_height():
            vbar.pack(side='right', fill='y', padx=(6, 0), before=canvas)
        else:
            vbar.pack_forget()
            canvas.yview_moveto(0)
    canvas.configure(yscrollcommand=vbar.set)
    canvas.bind('<Configure>', fit)
    page.bind('<Configure>', fit)

    def see(path):
        """Scroll the settings so that the item at this path is in view, with a little room around it."""
        if not path.startswith(str(page) + '.') or page.winfo_reqheight() <= canvas.winfo_height():
            return
        w = root.nametowidget(path)
        top_y, room = w.winfo_rooty() - page.winfo_rooty(), 40
        first, height = canvas.canvasy(0), canvas.winfo_height()
        if top_y - room < first:
            canvas.yview_moveto(max(0, top_y - room) / page.winfo_reqheight())
        elif top_y + w.winfo_height() + room > first + height:
            canvas.yview_moveto((top_y + w.winfo_height() + room - height) / page.winfo_reqheight())

    def wheel(e):
        """The mouse wheel scrolls the settings, over a dropdown too (it would change the choice there)."""
        if str(e.widget).startswith(str(canvas)) and page.winfo_reqheight() > canvas.winfo_height():
            canvas.yview_scroll(-60 if e.num == 4 else 60, 'units')
            return 'break'
    low = root.winfo_screenheight() < 1000
    for button in ('<Button-4>', '<Button-5>') if low else ():
        root.bind_all(button, wheel, add='+')
        root.bind_class('TCombobox', button, wheel)

    opts = ttk.LabelFrame(page, text='Settings', padding=10)
    opts.pack(fill='x')
    boxes = {}      # setting -> (the label its dropdown shows, value -> label)
    v = {
        'fps': tk.StringVar(value=conf['fps']),
        'game': tk.StringVar(value=conf['game']),
        'br_souls': tk.StringVar(value=conf['br_souls']),
        'random_hp': tk.StringVar(value=conf['random_hp']),
        'name': tk.StringVar(value=conf['name']),
        'fullscreen': tk.BooleanVar(value=conf['fullscreen']),
        'movies': tk.BooleanVar(value=conf['movies']),
        'async_shaders': tk.BooleanVar(value=conf['async_shaders']),
        'skip_intro': tk.BooleanVar(value=conf['skip_intro']),
        'omniroll': tk.BooleanVar(value=conf['omniroll']),
        'mana': tk.BooleanVar(value=conf['mana']),
        'god': tk.BooleanVar(value=conf['god']),
        'easy': tk.BooleanVar(value=conf['easy']),
        'gpu_clock': tk.StringVar(value=conf['gpu_clock']),
        'lto': tk.BooleanVar(value=conf['lto']),
        'coop': tk.StringVar(value=conf['coop'] if conf['coop'] in ('off', 'host', 'join') else 'off'),
        'coop_join': tk.StringVar(value=conf['coop_join']),
        'language': tk.StringVar(value=conf['language']),
    }
    row = 0
    ttk.Label(opts, text='Frame rate').grid(row=row, column=0, sticky='w', pady=2)
    fr = ttk.Frame(opts)
    fr.grid(row=row, column=1, sticky='w')
    for val, txt in (('60', '60 fps'), ('30', '30 fps (the console\'s)'), ('unlimited', 'Unlimited')):
        ttk.Radiobutton(fr, text=txt, value=val, variable=v['fps']).pack(side='left', padx=(0, 10))
    row += 1
    ttk.Label(opts, text='Game').grid(row=row, column=0, sticky='w', pady=2)
    gr = ttk.Frame(opts)
    gr.grid(row=row, column=1, sticky='w')
    for val, txt in (('game', 'Normal'), ('game_remaster', 'PC Remaster'), ('bossrush', 'Boss rush'),
                     ('random', 'Random items'), ('random_enemies', 'Random enemies'), ('random_both', 'Random both')):
        ttk.Radiobutton(gr, text=txt, value=val, variable=v['game']).pack(side='left', padx=(0, 10))
    row += 1
    # Language (NOTES fix 162): the choices translations.py lists for the game folder Play uses. The setting keeps
    # the id; the box shows the labels. Choices this disc does not have are left out and named on the right.
    ttk.Label(opts, text='Language').grid(row=row, column=0, sticky='w', pady=2)
    lr = ttk.Frame(opts)
    lr.grid(row=row, column=1, sticky='w')
    lang_label = tk.StringVar()
    lang_box = ttk.Combobox(lr, textvariable=lang_label, width=22, state='readonly')
    lang_box.pack(side='left')
    lang_hint = ttk.Label(lr, foreground='#555')
    lang_hint.pack(side='left', padx=(8, 0))
    lang = {'game': None, 'data': None, 'why': None}

    def lang_show():
        data = lang['data']
        shown = [ch for ch in (data or {'choices': [ENGLISH]})['choices'] if ch.get('available')]
        lang_box.configure(values=[ch['label'] for ch in shown])
        ch = lang_choice(data, v['language'].get())
        lang_label.set(ch['label'])
        hint = [ch['note']] if ch['note'] else []
        hint += ['%s: %s' % (x['label'], x['note']) for x in (data or {}).get('choices', []) if not x.get('available')]
        lang_hint.configure(text='; '.join(hint))

    def lang_picked(_e=None):
        data = lang['data']
        for ch in (data or {'choices': [ENGLISH]})['choices']:
            if ch['label'] == lang_label.get() and ch.get('available'):
                v['language'].set(ch['id'])
        lang_show()
    lang_box.bind('<<ComboboxSelected>>', lang_picked)

    def lang_load(*_):
        """Lists the choices for the game folder Play uses, off the Tk thread (it runs a Python)."""
        game = lang_game({'game': v['game'].get()})

        def work():
            data, why = lang_list(game)
            root.after(0, got, data, why)

        def got(data, why):
            if game != lang_game({'game': v['game'].get()}):
                return      # the Game choice changed meanwhile: its own listing follows
            changed = why != lang['why']
            lang.update(game=game, data=data, why=why)
            lang_show()
            if changed and not busy():
                refresh()   # only for the reason in the status line: a failed apply's message stays there
        threading.Thread(target=work, daemon=True).start()
    v['game'].trace_add('write', lang_load)
    row += 1
    # Randomiser: its run (world + saves), shown with the Randomiser only. Not a saved setting: the box starts on the
    # last played one.
    run_label = tk.StringVar()
    run_name = ttk.Label(opts, text='Randomiser run')
    run_name.grid(row=row, column=0, sticky='w', pady=2)
    run_box = ttk.Combobox(opts, textvariable=run_label, width=28, state='readonly')
    run_box.grid(row=row, column=1, sticky='w')
    run_numbers = {}   # shown text -> number

    def runs_fill():   # keeps the run chosen in the box; the first time, the last played one
        runs, last = scan_runs()
        chosen = run_numbers.get(run_label.get())
        run_numbers.clear()
        for n in runs:
            mode = {'items': 'items', 'enemies': 'enemies', 'both': 'items + enemies'}.get(run_settings(n).get('mode'))
            run_numbers['Run %d%s' % (n, '  (%s)' % mode if mode else '')] = n
        new = max(runs, default=0) + 1
        if new <= 9999:
            run_numbers['New run (%d)' % new] = new
        run_box.configure(values=list(run_numbers))
        # a run that failed to build is not last.txt's: going back to that one would give it the new run's choices
        sel = chosen if chosen in run_numbers.values() else last
        run_label.set(next((t for t, n in run_numbers.items() if n == sel), list(run_numbers)[-1]))

    def run_picked(_e=None):
        c = {'game': v['game'].get(), 'random_hp': v['random_hp'].get()}
        restore_run(c, run_numbers[run_label.get()])   # a new run has no settings: the choices stay
        v['random_hp'].set(c['random_hp'])
        v['game'].set(c['game'])
    run_box.bind('<<ComboboxSelected>>', run_picked)

    game_before = [v['game'].get()]

    def run_show(*_):
        game = v['game'].get()
        if game in RANDOM_GAMES and game_before[0] not in RANDOM_GAMES:   # Game stands, the run's enemy HP comes back
            c = {'game': game, 'random_hp': v['random_hp'].get()}
            restore_run(c, run_numbers[run_label.get()])
            v['random_hp'].set(c['random_hp'])
        game_before[0] = game
        for w in (run_name, run_box):
            if v['game'].get() in RANDOM_GAMES:
                w.grid()
            else:
                w.grid_remove()
    runs_fill()
    run_show()
    v['game'].trace_add('write', run_show)
    row += 1
    ttk.Label(opts, text='Boss rush souls').grid(row=row, column=0, sticky='w', pady=2)
    ttk.Combobox(opts, textvariable=v['br_souls'], values=('1', '2', '3', '5', '10'), width=5,
                 state='readonly').grid(row=row, column=1, sticky='w')
    row += 1
    # Random enemies: their HP (match = the HP of the enemy each one replaced, own = their own)
    ttk.Label(opts, text='Random enemies HP').grid(row=row, column=0, sticky='w', pady=2)
    ttk.Combobox(opts, textvariable=v['random_hp'], values=('match', 'own'), width=7,
                 state='readonly').grid(row=row, column=1, sticky='w')
    row += 1
    ttk.Label(opts, text='Character name').grid(row=row, column=0, sticky='w', pady=2)
    ttk.Entry(opts, textvariable=v['name'], width=24).grid(row=row, column=1, sticky='w')
    row += 1
    # Co-op (docs/COOP.md): Host shows the join code and this machine's addresses where Join has the box for the
    # host's join code (or address: the game turns a code back into the address, ds_coop.cpp).
    ttk.Label(opts, text='Co-op').grid(row=row, column=0, sticky='w', pady=2)
    cr = ttk.Frame(opts)
    cr.grid(row=row, column=1, sticky='we')
    coop_radios = [ttk.Radiobutton(cr, text=txt, value=val, variable=v['coop'])
                   for val, txt in (('off', 'Off'), ('host', 'Host'), ('join', 'Join'))]
    for rb in coop_radios:
        rb.pack(side='left', padx=(0, 10))
    coop_join = ttk.Entry(cr, textvariable=v['coop_join'], width=34)    # the host's join code, or address[:port]
    coop_info = ttk.Label(cr, text='')      # Host: this machine's addresses (selectable text would need an Entry)
    row += 1
    coop_net = ttk.Label(opts, text='', wraplength=440, justify='left')   # Host: the join code, or the role swap
    coop_net.grid(row=row, column=1, sticky='w')
    row += 1
    coop_hint = ttk.Label(opts, text='', foreground='#555')
    coop_hint.grid(row=row, column=1, sticky='w')
    row += 1

    # The router's answer takes a second or two (SSDP, then HTTP), so it is asked on a thread and shown when it
    # comes; it is kept for a minute so flipping Host on and off does not ask the router every time.
    net = {'text': '', 'at': -1e9, 'asking': False}

    def show_internet(text):
        net.update(text=text, at=time.monotonic(), asking=False)
        coop_net.configure(text=text)

    def ask_internet():
        if net['asking']:
            return
        if time.monotonic() - net['at'] < 60:
            coop_net.configure(text=net['text'])
            return
        net['asking'] = True
        coop_net.configure(text='Join code: asking the router...')

        def worker():
            text = internet_text(router_external_ip())
            try:
                root.after(0, show_internet, text)
            except RuntimeError:     # the window closed while the router was being asked
                pass
        threading.Thread(target=worker, daemon=True).start()

    def update_coop(*_):
        """The Co-op row: the address box for Join, this machine's addresses for Host, and a line under them.
        Boss rush and the Randomiser grey it out, as play.sh ignores co-op then."""
        c = v['coop'].get()
        rush = v['game'].get() in ('bossrush', 'random', 'random_enemies', 'random_both')
        for rb in coop_radios:
            rb.state(['disabled'] if rush else ['!disabled'])
        coop_join.state(['disabled'] if rush else ['!disabled'])
        if c == 'join':
            coop_join.pack(side='left', padx=(6, 0))
        else:
            coop_join.pack_forget()
        if c == 'host' and not rush:
            ips = local_ipv4()
            coop_info.configure(text='Same Wi-Fi: ' + ', '.join(ips) if ips else 'This computer is not on a network')
            coop_info.pack(side='left', padx=(6, 0))
            ask_internet()
            coop_net.grid()
        else:
            coop_info.pack_forget()
            coop_net.grid_remove()
        coop_hint.configure(text='Not with %s: pick another game to play co-op.' % (
                                'Boss rush' if v['game'].get() == 'bossrush' else 'the Randomiser') if rush else
                            ('Over the internet: forward TCP+UDP 36100 and UDP 3658, or use Tailscale'
                             if os.environ.get('DES_COOP_UPNP', '').startswith('0') else
                             'The game opens its ports on your router by itself (UPnP)') if c == 'host' else
                            'Join code or address (e.g. amber-tiger-lake-moon)' if c == 'join' else
                            'Play together: one of you hosts, the other joins with the host\'s join code.')
    update_coop()
    v['coop'].trace_add('write', update_coop)
    v['game'].trace_add('write', update_coop)
    for key, txt in (('fullscreen', 'Start in fullscreen (F11 or Alt+Enter switches in the game)'),
                     ('movies', 'Play movies'),
                     ('async_shaders', 'Compile new shaders in the background (brief pop-in instead of a stutter)'),
                     ('skip_intro', 'Skip the intro (straight to PRESS START)'),
                     ('god', 'God mode at start')):
        ttk.Checkbutton(opts, text=txt, variable=v[key]).grid(row=row, column=0, columnspan=2, sticky='w')
        row += 1
    if DECK:
        ttk.Label(opts, text='GPU clock (MHz)').grid(row=row, column=0, sticky='w', pady=2)
        ttk.Combobox(opts, textvariable=v['gpu_clock'], values=('800', '1100', '1600', 'auto'), width=6,
                     state='readonly').grid(row=row, column=1, sticky='w')
        row += 1
    # Resolution, window size, picture shape, upscale filter (VIDEO): a dropdown each; the setting keeps the value
    # ('off' = unset), the box the label.
    for key, label, _var, choices, d in VIDEO:
        shown = dict((val, s) for s, val in choices)
        lv = tk.StringVar(value=shown.get(conf.get(key, d), shown[d]))
        v[key] = tk.StringVar(value=conf.get(key, d) if conf.get(key, d) in shown else d)
        boxes[key] = (lv, shown)
        ttk.Label(opts, text=label).grid(row=row, column=0, sticky='w', pady=2)
        box = ttk.Combobox(opts, textvariable=lv, values=[s for s, _val in choices], width=12, state='readonly')
        box.grid(row=row, column=1, sticky='w')
        box.bind('<<ComboboxSelected>>',
                 lambda _e, lv=lv, key=key, back=dict(choices): v[key].set(back.get(lv.get(), 'off')))
        row += 1
    opts.columnconfigure(0, pad=12)     # the longest label does not touch its box
    opts.columnconfigure(1, weight=1)

    # --- QoL fixes: options that change how the original game plays (off by default) ------------------------
    qol = ttk.LabelFrame(page, text='QoL Fixes (these change the original game)', padding=10)
    qol.pack(fill='x', pady=(10, 0))
    for key, txt in (('easy', 'Easy mode at start: attacks that hit you take half as much HP'),
                     ('omniroll', 'Locked-on rolls follow the stick (the OmniRoll mod by hamzafallahi)'),
                     ('mana', 'Mana regen: MP comes back over time (3 a second)')):
        ttk.Checkbutton(qol, text=txt, variable=v[key]).pack(anchor='w')

    # --- picture filters (PICS): two columns of label + dropdown; the setting keeps the value, the box the label --
    pic = ttk.LabelFrame(page, text='Picture filters', padding=10)
    pic.pack(fill='x', pady=(10, 0))
    for i, (key, label, _var, choices, d) in enumerate(PICS):
        shown = dict((val, s) for s, val in choices)
        lv = tk.StringVar(value=shown.get(conf.get(key, d), shown[d]))
        v[key] = tk.StringVar(value=conf.get(key, d) if conf.get(key, d) in shown else d)
        boxes[key] = (lv, shown)
        ttk.Label(pic, text=label).grid(row=i // 2, column=(i % 2) * 2, sticky='w', pady=2, padx=(0 if i % 2 == 0 else 16, 6))
        box = ttk.Combobox(pic, textvariable=lv, values=[s for s, _val in choices], width=12, state='readonly')
        box.grid(row=i // 2, column=(i % 2) * 2 + 1, sticky='w')
        box.bind('<<ComboboxSelected>>',
                 lambda _e, lv=lv, key=key, back=dict(choices): v[key].set(back.get(lv.get(), 'off')))

    def current():
        c = dict(conf)
        for k, var in v.items():
            c[k] = var.get()
        c['random_run'] = run_numbers.get(run_label.get(), 0)
        return c

    def remember(*_):
        c = current()
        # changed here: the launcher's own choice, for boss rush and co-op too
        c['menu_play'] = [k for k in conf['menu_play'] if c[k] == conf[k]]
        conf.update(c)
        conf.pop('random_run')
        save_conf(conf)
    for var in v.values():
        var.trace_add('write', remember)

    def menu_changes():
        """What the game's Settings menu changed, into the settings and what the window shows."""
        c = dict(conf)
        changed = take_menu_changes(c)
        for k in changed:
            if k in boxes:
                boxes[k][0].set(boxes[k][1][c[k]])
            if k in v:
                v[k].set(c[k])
        if 'menu_play' in changed:
            conf['menu_play'] = c['menu_play']
            save_conf(conf)

    # --- rebuild / update (the first install is linux/native/installer.py) ----------------------------------
    inst = ttk.LabelFrame(page, text='Rebuild and update', padding=10)
    inst.pack(fill='x', pady=(10, 0))
    ttk.Checkbutton(inst, text='Whole-program optimization (ThinLTO: a few % faster, a longer build)',
                    variable=v['lto']).grid(row=3, column=0, columnspan=4, sticky='w')
    inst.columnconfigure(1, weight=1)

    prog = tk.StringVar(value='')
    bar = ttk.Progressbar(inst, maximum=len(STEPS) + 1, mode='determinate')
    bar.grid(row=4, column=0, columnspan=4, sticky='we', pady=(8, 0))
    ttk.Label(inst, textvariable=prog).grid(row=5, column=0, columnspan=4, sticky='w')

    logbox = tk.Text(body, height=3 if low else 5, wrap='none', font=('TkFixedFont', 9), takefocus=0)
    logbox.pack(side='bottom', fill='x' if low else 'both', expand=not low, pady=(10, 0))
    view.pack(fill='both', expand=low)
    logbox.configure(state='disabled')

    def log(text):
        if text.startswith('@@DS '):        # setup/progress.py's events, for programs: only what they say
            e = D.parse_event(text) or {}
            if e.get('ev') not in ('msg', 'error') or not e.get('text'):
                return
            text = '%s\n' % e['text']
        logbox.configure(state='normal')
        logbox.insert('end', text)
        logbox.see('end')
        if int(logbox.index('end-1c').split('.')[0]) > 4000:
            logbox.delete('1.0', '1000.0')
        logbox.configure(state='disabled')

    # --- buttons -----------------------------------------------------------------------------------------
    btns = ttk.Frame(root, padding=(12, 0, 12, 12))
    btns.pack(side='bottom', fill='x', before=body)
    b_play = ttk.Button(btns, text='Play')
    b_play.pack(side='left')
    b_build = ttk.Button(btns, text='Rebuild')
    b_build.pack(side='left', padx=6)
    b_update = ttk.Button(btns, text='Update')
    b_update.pack(side='left')
    b_stop = ttk.Button(btns, text='Stop')
    b_stop.pack(side='left', padx=6)
    b_quit = ttk.Button(btns, text='Quit')
    b_quit.pack(side='right')
    more = ttk.Menubutton(btns, text='More')
    more.pack(side='right', padx=6)
    ttk.Button(btns, text='Credits', command=lambda: show_credits(root)).pack(side='right')
    ttk.Button(btns, text='Trophies', command=lambda: show_trophies(root)).pack(side='right', padx=(0, 6))
    menu = tk.Menu(more, tearoff=0)
    more['menu'] = menu

    def busy():
        return state['proc'] is not None and state['proc'].poll() is None

    def refresh():
        built = os.access(EXE, os.X_OK) and os.path.isfile(ELF)
        running = busy()
        b_play.configure(state='disabled' if running else 'normal', text='Play' if built else 'Install...')
        b_build.configure(state='disabled' if running or not os.path.isfile(ELF) else 'normal')
        b_update.configure(state='disabled' if running else 'normal')
        b_stop.configure(state='normal' if running else 'disabled')
        if not running:
            if built and D.update_pending(ROOT):
                status.set('An update is downloaded but not built yet: press Rebuild to finish it.')
            elif built:
                status.set('Ready to play.')
            elif os.path.isfile(ELF):
                status.set('The game files are there, the compile is not: Rebuild finishes it.')
            else:
                status.set('Not installed yet: Install... opens the installer.')
            if lang['why']:
                status.set(status.get() + ' ' + lang['why'])

    def run(kind, argv, env, on_line=None, on_done=None):
        os.makedirs(LOGS, exist_ok=True)
        log('\n$ ' + ' '.join(shlex.quote(a) for a in argv) + '\n')
        p = subprocess.Popen(argv, cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, encoding='utf-8', errors='replace',   # language labels are not ASCII
                             bufsize=1, start_new_session=True)
        state['proc'], state['kind'] = p, kind
        refresh()
        if kind == 'build':
            canvas.yview_moveto(1)      # the progress bar is the last thing in the settings

        def reader():
            sink = open(BUILD_LOG, 'a') if kind == 'build' else None
            for line in p.stdout:
                if sink:
                    sink.write(line)
                    sink.flush()
                root.after(0, log, line)
                if on_line:
                    root.after(0, on_line, line)
            code = p.wait()
            if sink:
                sink.close()
            root.after(0, finished, code)

        def finished(code):
            state['proc'] = None
            refresh()
            if on_done:
                on_done(code)
        threading.Thread(target=reader, daemon=True).start()

    def open_installer():
        subprocess.Popen([sys.executable or 'python3', os.path.join(HERE, 'installer.py')], cwd=ROOT,
                         start_new_session=True)
        root.destroy()

    def do_play():
        remember()
        if busy():
            return
        menu_changes()
        if not os.access(EXE, os.X_OK):
            return open_installer()
        bad = coop_problem(current())
        if bad:
            messagebox.showerror('Demon\'s Souls', bad)
            return
        c = current()
        game = lang_game(c)
        if lang['game'] != game:    # not listed yet for this folder (rare: the listing runs at start)
            data, why = lang_list(game)
            lang.update(game=game, data=data, why=why)
            lang_show()
        ch = lang_choice(lang['data'], c['language'])
        if lang_needs_apply(lang['data'], ch):
            # Install (or remove) the translation first, in the log, and play only when it worked (NOTES fix 162).
            status.set('Setting the language to %s...' % ch['label'])
            last = {'line': ''}

            def lang_line(line):
                if line.strip():
                    last['line'] = line.strip()
                    status.set(last['line'])

            def lang_done(code):
                lang_load()     # what is installed now
                if code == 0:
                    start(c, ch)
                else:
                    if not last['line']:
                        last['line'] = 'stopped (exit code %d)' % code   # Stop, or no reason printed
                    status.set('The language could not be set: ' + last['line'])
                    messagebox.showerror('Demon\'s Souls', 'The language could not be set, so the game was not '
                                         'started:\n\n%s\n\n(The log below has the details.)' % last['line'])
            run('lang', lang_apply_argv(ch, game), dict(os.environ), on_line=lang_line, on_done=lang_done)
            return
        start(c, ch)

    def start(c, ch):
        status.set('Playing. The logos and the first load take about a minute. F2, or Select held, opens Settings in the game.')
        last = {'line': ''}

        def play_line(line):
            if line.strip():
                last['line'] = line.strip()

        def done(code):
            pads.reset()
            menu_changes()
            runs_fill()             # a new run is one of them now
            if code not in (0, -signal.SIGTERM, 130, 143):
                if messagebox.askyesno('Demon\'s Souls',
                                       'Demon\'s Souls stopped with an error (exit code %d).\n\n%s'
                                       'Open the logs folder?' % (code, last['line'][:400] + '\n\n' if last['line'] else '')):
                    open_path(LOGS)
            elif steam:
                root.destroy()      # from Steam: the game ended, so does the "game" Steam started
        run('play', ['bash', PLAY], play_env(c, ch['env']), on_line=play_line, on_done=done)

    def build_line(line):
        if line.startswith('==> '):
            step = line[4:].split(' ', 1)[0].strip()
            if step in STEPS:
                bar['value'] = STEPS.index(step) + 1
                prog.set(line[4:].strip())
            elif step == 'done':
                bar['value'] = len(STEPS) + 1
                prog.set('Done.')
        elif line.startswith('ERROR: '):
            prog.set(line.strip())

    def do_build(steps=None, after=None):
        remember()
        if busy():
            return
        if not os.path.isfile(ELF):
            return open_installer()
        env = dict(os.environ)
        env['DES_LTO'] = '1' if v['lto'].get() else '0'
        bar['value'] = 0
        prog.set('Starting...')
        status.set('Building. The first build takes a long while (an hour or more on a Steam Deck).')
        with open(BUILD_LOG, 'w'):
            pass

        def done(code):
            if code == 0:
                prog.set('Done.')
                if after:
                    after()
            else:
                messagebox.showerror('Demon\'s Souls', 'The build stopped (exit code %d). The last lines of the log '
                                     'say why; the whole log is %s.' % (code, BUILD_LOG))
        run('build', ['bash', BUILD] + (steps or []), env, on_line=build_line, on_done=done)

    def do_update():
        if not busy():
            show_updates(root, install_update, lambda: not busy())

    def install_update(kind):
        """A git clone: git pull --ff-only (no Python environment needed). A release ZIP: setup/run.py update
        --install (it makes the .venv the setup's tools use, and downloads the release). Then the rebuild."""
        git = kind == 'git' or os.path.exists(os.path.join(ROOT, '.git'))
        fresh = D.mark_update(ROOT)     # until build.sh has built it, the launcher says that the program is the old one
        failed = {'why': ''}

        def update_line(line):
            e = D.parse_event(line) or {}
            if e.get('ev') == 'error' and e.get('text'):
                failed['why'] = str(e['text']).strip()
            elif e.get('ev') == 'progress' and e.get('total'):
                prog.set('Downloading the update: %d%%' % (100 * e.get('done', 0) // e['total']))

        def rebuild(code):
            if code == 0:
                return do_build(['toolkit', 'lift', 'build'])
            if git and fresh:
                D.unmark_update(ROOT)       # a pull that fails changes nothing
            refresh()
            prog.set('The update failed.')
            messagebox.showerror('Demon\'s Souls', 'The update failed: %s' % failed['why'] if failed['why'] else
                                 'The update failed (see the log above).')
        prog.set('Updating...')
        if git:
            run('build', ['git', 'pull', '--ff-only'], dict(os.environ), on_done=rebuild)
        else:
            run('build', D.update_argv('install', ROOT), dict(os.environ), on_line=update_line, on_done=rebuild)

    def do_stop():
        p = state['proc']
        if p and p.poll() is None:
            try:
                os.killpg(p.pid, signal.SIGTERM)
            except OSError:
                pass
            if state['kind'] == 'play':
                # the game itself may run inside a distrobox container, outside this process group
                subprocess.call(['pkill', '-TERM', '-f', '^' + EXE + ' '])

    def open_path(p):
        if not os.path.isfile(p):       # input.toml is a file; a folder may not be there yet
            os.makedirs(p, exist_ok=True)
        subprocess.Popen(['xdg-open', p], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def add_menu_entry():
        apps = os.path.join(os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'applications')
        os.makedirs(apps, exist_ok=True)
        art_icon = os.path.join(ROOT, 'port', 'steam_art', 'icon.png')
        icon = art_icon if os.path.isfile(art_icon) else icon_path if os.path.isfile(icon_path) else 'applications-games'
        py = sys.executable or 'python3'
        entries = {
            'demons-souls-native.desktop': ("Demon's Souls (native)", '%s %s' % (shlex.quote(py), shlex.quote(__file__))),
            'demons-souls-native-play.desktop': ("Demon's Souls (native) - play", '%s %s --play' % (
                shlex.quote(py), shlex.quote(__file__))),
        }
        for fname, (name, cmd) in entries.items():
            with open(os.path.join(apps, fname), 'w') as f:
                f.write('[Desktop Entry]\nType=Application\nName=%s\nExec=%s\nIcon=%s\nTerminal=false\n'
                        'Categories=Game;\nPath=%s\n' % (name, cmd, icon, ROOT))
        messagebox.showinfo('Demon\'s Souls', 'Added "Demon\'s Souls (native)" (this window) and "... - play" (straight '
                            'into the game) to your applications menu.')

    def add_to_steam():
        if busy():
            return
        if subprocess.run(['pgrep', '-x', 'steam'], stdout=subprocess.DEVNULL).returncode == 0 and \
                not messagebox.askyesno('Demon\'s Souls', 'Steam has to close for a moment to add the game (it '
                                        'rewrites its list of games when it exits), then it opens again. Go on?'):
            return
        status.set('Adding Demon\'s Souls to Steam, with its artwork...')

        def done(code):
            if code == 0:
                status.set('In your Steam library as "Demon\'s Souls", with artwork from your disc.')
            else:
                messagebox.showerror('Demon\'s Souls', 'Adding it to Steam failed (exit code %d; the log below '
                                     'says why).' % code)
        run('steam', [sys.executable or 'python3', os.path.join(HERE, 'steam.py'), 'add', '--restart-steam'],
            dict(os.environ), on_done=done)

    menu.add_command(label='Saves (backups, restore, .zip)...',
                     command=lambda: show_saves(root, lambda: not busy(), log))
    menu.add_command(label='Saves folder', command=lambda: open_path(os.path.join(ROOT, 'gamedata')))
    menu.add_command(label='Installed mods...', command=lambda: show_mods(root))
    menu.add_command(label='Logs folder', command=lambda: open_path(LOGS))
    menu.add_command(label='Mods folder (put mod archives here)',
                     command=lambda: open_path(os.path.join(ROOT, 'mods')))
    menu.add_command(label='Keyboard and mouse keys (input.toml)',
                     command=lambda: open_path(os.path.join(HERE, 'input.toml')))
    menu.add_separator()
    menu.add_command(label='Add to Steam (with artwork from your disc)', command=add_to_steam)
    menu.add_command(label='Add to the applications menu', command=add_menu_entry)

    b_play.configure(command=do_play)
    b_build.configure(command=do_build)
    b_update.configure(command=do_update)
    b_stop.configure(command=do_stop)

    def on_close():
        if busy() and state['kind'] in ('build', 'lang'):
            what = 'A build is running' if state['kind'] == 'build' else 'The language is being installed'
            if not messagebox.askyesno('Demon\'s Souls', what + '. Stop it and quit?'):
                return
            do_stop()
        root.destroy()
    root.protocol('WM_DELETE_WINDOW', on_close)
    b_quit.configure(command=on_close)

    # --- controller and arrow keys ---------------------------------------------------------------------
    pads = Gamepads()
    menu_open = {'on': False}

    def steam_running():
        return subprocess.run(['pgrep', '-x', 'steam'], stdout=subprocess.DEVNULL).returncode == 0

    T = root.tk.call     # by Tcl path: a question's buttons (tk_messageBox) have no Python widget

    def enabled(path):
        try:
            if T('winfo', 'class', path).startswith('T'):
                return not root.tk.getboolean(T(path, 'instate', 'disabled'))
            return str(T(path, 'cget', '-state')) != 'disabled'
        except tk.TclError:
            return True

    def move_focus(path, forward):
        n = str(T('tk_focusNext' if forward else 'tk_focusPrev', path))
        if n:
            T('focus', n)

    def change(path, step):
        """Left / right: the next or previous choice of the item selected."""
        cls = str(T('winfo', 'class', path))
        if cls in ('TRadiobutton', 'Radiobutton'):
            sibs = [str(c) for c in T('winfo', 'children', T('winfo', 'parent', path))
                    if str(T('winfo', 'class', c)) == cls and enabled(c)]
            if path in sibs and len(sibs) > 1:
                n = sibs[(sibs.index(path) + step) % len(sibs)]
                T('focus', n)
                T(n, 'invoke')
        elif cls == 'TCombobox':
            vals = [str(x) for x in root.tk.splitlist(T(path, 'cget', '-values'))]
            if vals:
                cur = str(T(path, 'get'))
                i = vals.index(cur) if cur in vals else -step
                T(path, 'set', vals[(i + step) % len(vals)])
                T('event', 'generate', path, '<<ComboboxSelected>>')
        else:
            move_focus(path, step > 0)      # buttons in a row, and the yes / no of a question

    def list_move(path, step):
        """Up / down in a list of saves or backups: the next row; False past its first or last one."""
        tree = root.nametowidget(path)
        rows, sel = tree.get_children(), tree.selection()
        i = rows.index(sel[0]) + step if sel and sel[0] in rows else (0 if step > 0 else len(rows) - 1)
        if not 0 <= i < len(rows):
            return False
        tree.selection_set(rows[i])
        tree.focus(rows[i])
        tree.see(rows[i])
        return True

    def open_more():
        more.update_idletasks()
        # as a ttk menubutton posts it: with Tk's grab, so Escape and a click elsewhere close it too
        T('tk_popup', str(menu), more.winfo_rootx(), more.winfo_rooty() + more.winfo_height())
        menu.activate(0)
        menu_open['on'] = True
    menu.bind('<Unmap>', lambda _e: menu_open.update(on=False))   # closed by the mouse, or by Escape

    def menu_action(act):
        last = menu.index('end')
        cur = menu.index('active')
        if act in ('up', 'down'):
            step = 1 if act == 'down' else -1
            i = cur if cur is not None else (-1 if step > 0 else last + 1)
            for _ in range(last + 1):
                i = (i + step) % (last + 1)
                if menu.type(i) != 'separator':
                    break
            menu.activate(i)
        elif act in ('a', 'b', 'start'):
            T('tk::MenuUnpost', str(menu))      # releases tk_popup's grab and gives the focus back
            menu_open['on'] = False
            if act == 'a' and cur is not None:  # nothing highlighted (the mouse left it): nothing to run
                menu.invoke(cur)

    # Started by Steam, the window often does not get the keyboard focus (the desktop keeps it with Steam's
    # window), and in desktop mode Steam turns the Deck's controls from mouse into the game's pad while the
    # launcher runs. So from Steam the pad works the item Tk remembers as focused in the window (or in the
    # question on top: it holds a grab), keyboard focus or not, and 'user1' shows which one it is.
    padlog = None
    if steam or os.environ.get('DES_LAUNCHER_DEBUG') == '1':
        try:
            os.makedirs(LOGS, exist_ok=True)
            padlog = open(os.path.join(LOGS, 'launcher.txt'), 'w')
        except OSError:
            padlog = None

    def note(msg):
        if padlog:
            padlog.write('%.3f %s\n' % (time.monotonic(), msg))
            padlog.flush()
    note('env: ' + ' '.join('%s=%s' % (k, os.environ.get(k, '-')) for k in
                            ('SteamGameId', 'SteamAppId', 'SteamOverlayGameId', 'SDL_VIDEODRIVER',
                             'SDL_GAMECONTROLLER_IGNORE_DEVICES', 'XDG_SESSION_TYPE', 'SDL_AUDIODRIVER',
                             'PULSE_SERVER', 'PULSE_LATENCY_MSEC', 'PIPEWIRE_LATENCY', 'LD_PRELOAD',
                             'DES_RES_SCALE', 'LD_RES_SCALE', 'DES_SIZE', 'DES_ASPECT', 'LD_ASPECT',
                             'DES_UPSCALE', 'LD_UPSCALE')))
    cursor = {'path': ''}

    def mark(path):
        """The 'user1' highlight on path, off the item it was on."""
        old = cursor['path']
        if old and old != path:
            try:
                if T('winfo', 'exists', old) and str(T('winfo', 'class', old)).startswith('T'):
                    T(old, 'state', '!user1')
            except tk.TclError:
                pass
        cursor['path'] = path
        try:
            see(path)
            if path and str(T('winfo', 'class', path)).startswith('T'):
                T(path, 'state', 'user1')
        except (tk.TclError, KeyError):     # KeyError: a widget Tk made itself, unknown to tkinter
            pass
    root.bind_all('<FocusIn>', lambda e: mark(str(e.widget)), add='+')

    def target():
        """The item an action is for: the keyboard focus, or (from Steam) the one Tk keeps for the window."""
        path = str(T('focus'))
        if not steam:
            return path     # nothing focused outside Steam: another program has the keyboard, and the pad
        grab = str(T('grab', 'current'))
        if path and grab:
            return path
        pages = [w for w in root.winfo_children() if w.winfo_class() == 'Toplevel' and w.winfo_viewable()]
        top = grab if grab and grab != '.' else str(pages[-1]) if pages else '.'     # the page opened last is on top
        if path and str(T('winfo', 'toplevel', path)) == top:
            return path
        return str(T('focus', '-lastfor', top))

    def nav(act, src='pad'):
        """One controller (or arrow key) action on the item that has the focus."""
        if menu_open['on']:
            note('%s %s in the More menu' % (src, act))
            return menu_action(act)
        path = target()
        note('%s %s on %s' % (src, act, path or '(no focus: ignored)'))
        if not path or path == '.':
            if not steam:
                return
            path = str(b_play)
            T('focus', path)
        cls = str(T('winfo', 'class', path))
        dialog = str(T('winfo', 'toplevel', path)) != '.'
        if act == 'start':
            if not dialog:
                do_play()
        elif act in ('up', 'down'):
            step = 1 if act == 'down' else -1
            page_win = root.nametowidget(str(T('winfo', 'toplevel', path))) if dialog and not T('grab', 'current') else None
            text = getattr(page_win, 'page_scroll', None)
            if text is not None:
                text.yview_scroll(3 * step, 'units')
            elif cls != 'Treeview' or not list_move(path, step):
                move_focus(path, step > 0)
        elif act in ('left', 'right'):
            change(path, 1 if act == 'right' else -1)
        elif act == 'b':
            if dialog and not T('grab', 'current'):
                root.nametowidget(str(T('winfo', 'toplevel', path))).destroy()      # a page (open_page)
            elif dialog:
                T('focus', '-force', path)      # Tk drops a key for a window without the keyboard focus
                T('event', 'generate', path, '<Escape>')
        elif act == 'a':
            if path == str(more):
                open_more()
            elif cls in ('TButton', 'Button', 'TCheckbutton', 'Checkbutton', 'TRadiobutton', 'Radiobutton'):
                if enabled(path):
                    T(path, 'invoke')
            elif cls == 'TCombobox':
                change(path, 1)
            elif cls in ('TEntry', 'Entry') and steam_running():
                # the character name: Steam's on-screen keyboard types into the window that has the focus
                subprocess.Popen(['xdg-open', 'steam://open/keyboard'], stdout=subprocess.DEVNULL,
                                 stderr=subprocess.DEVNULL)
        mark(target())      # where the action left the focus (a question it opened has been answered by now)

    def safe_nav(a):
        try:
            nav(a)
        except tk.TclError:
            pass    # a widget went away between the press and the action

    seen = {'pads': None}

    def pad_tick():
        # The next poll is queued first and each action runs as its own event: an action that opens a question
        # (tk_messageBox waits in a nested event loop) must not stop the polling the question is answered with.
        root.after(16, pad_tick)
        acts = pads.poll()
        if sorted(pads.pads) != seen['pads']:
            seen['pads'] = sorted(pads.pads)
            note('pads: %s' % (', '.join('%s%s' % (k, ' (Steam)' if v['steam'] else '') for k, v in
                                          sorted(pads.pads.items())) or 'none'))
        # Read all the while, act only when the game is not running: what is pressed in the game is the game's.
        if acts and not (busy() and state['kind'] == 'play'):
            for a in acts:
                root.after_idle(safe_nav, a)

    def key(act):
        def handler(_e):
            nav(act, 'key')
            return 'break'
        return handler
    # Up / Down move between items everywhere (a read-only combobox would open its list on Down); Left / Right
    # change the choice where there is one, and stay the cursor keys in the name field; Return presses.
    for cls in ('TButton', 'TCheckbutton', 'TRadiobutton', 'TCombobox', 'TMenubutton', 'TEntry', 'Treeview', 'Button'):
        root.bind_class(cls, '<Up>', key('up'))
        root.bind_class(cls, '<Down>', key('down'))
    for cls in ('TButton', 'TCheckbutton', 'TRadiobutton', 'TCombobox', 'TMenubutton', 'Button'):
        root.bind_class(cls, '<Left>', key('left'))
        root.bind_class(cls, '<Right>', key('right'))
        root.bind_class(cls, '<Return>', key('a'))
        root.bind_class(cls, '<KP_Enter>', key('a'))

    refresh()
    lang_show()
    lang_load()
    # Fit the screen (a Steam Deck is 800 px tall): the settings scroll then.
    root.update_idletasks()
    canvas.configure(width=page.winfo_reqwidth(), height=page.winfo_reqheight())
    root.update_idletasks()
    h = min(root.winfo_reqheight(), root.winfo_screenheight() - 60)
    root.geometry('%dx%d' % (max(root.winfo_reqwidth(), 560), h))
    b_play.focus_set()
    mark(str(b_play))
    if steam:
        root.after(200, b_play.focus_force)    # the window's X focus, and Play keeps Tk's
    root.after(100, pad_tick)
    try:
        root.mainloop()
    finally:
        pads.close()
    return 0


def new_launcher(args, app=None):
    """Open the launcher the Windows and Mac versions have (mac/launcher), DemonsSoulsLauncher.AppImage in the port
    folder, and wait for it. None = this window is to open instead: there is none, --classic or
    DES_CLASSIC_LAUNCHER=1 asks for this one, or it could not start (it ended with an error within 10 s)."""
    app = app or os.path.join(ROOT, 'DemonsSoulsLauncher.AppImage')
    if '--classic' in args or os.environ.get('DES_CLASSIC_LAUNCHER') == '1' or not os.access(app, os.X_OK):
        return None
    env = dict(os.environ, DES_ROOT=ROOT)
    if not os.path.exists('/dev/fuse'):
        env['APPIMAGE_EXTRACT_AND_RUN'] = '1'       # it cannot be mounted here: unpacked for the run
    start = time.monotonic()
    try:
        rc = subprocess.call([app] + args, env=env, cwd=ROOT)
    except OSError as e:
        print('%s: %s; opening the classic window' % (app, e), file=sys.stderr)
        return None
    if rc and time.monotonic() - start < 10:
        print('%s ended with code %d; opening the classic window' % (app, rc), file=sys.stderr)
        return None
    return rc


def main():
    if '--play' in sys.argv[1:]:
        c = load_conf()
        take_menu_changes(c)
        return play_now(c)
    rc = new_launcher(sys.argv[1:])
    if rc is not None:
        return rc
    return main_window(steam='--steam' in sys.argv[1:])


if __name__ == '__main__':
    sys.exit(main())
