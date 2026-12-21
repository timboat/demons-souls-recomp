#!/usr/bin/env python3
"""Fetch the keys that decrypt the disc's executables, from RPCS3's public source.

    tools/fetch_keys.py                 # write the key file if it is not there yet
    tools/fetch_keys.py --force         # download and write it again
    tools/fetch_keys.py --source FILE   # use a key_vault.cpp you already have

A key_vault.cpp / key_vault.h downloaded by hand is also picked up by itself
from $DES_KEY_DIR, the Android shared folder (/sdcard/DemonsSoulsRecomp),
/sdcard/Download or ~/Downloads, if its SHA-256 is the expected one (fix 334).

No key is in this repository. The disc's EBOOT.BIN and game.self are SELFs
encrypted with the PS3's application keys ("appldr", program type APP), and
those keys are published in RPCS3's source code, rpcs3/Crypto/key_vault.cpp.
This downloads that one file from GitHub at a pinned commit, checks its
SHA-256 (so the file is exactly the one this was tested with, whatever the
network or TLS in between), takes the APP entries (key revision, erk, riv) out
of KeyVault::LoadSelfAPPKeys, and writes them in scetool's key-file format
for tools/decrypt_self.py.

The key file goes to a per-user folder outside the repository, readable only
by you (mode 600):

    macOS  ~/Library/Application Support/demons-souls-recomp/keys/self_keys.txt
    other  $XDG_DATA_HOME (~/.local/share)/demons-souls-recomp/keys/self_keys.txt

--out or DES_SELF_KEYS (RES_SELF_KEYS also works) put it elsewhere. The path is printed on stdout (and
nothing else); progress and errors go to stderr. No key is ever printed.

Only the Python standard library is used, so this runs before the toolkit's
Python packages are installed.
"""
import argparse
import contextlib
import glob
import gzip
import hashlib
import http.client
import itertools
import os
import re
import socket
import ssl
import sys
import time
import urllib.error
import urllib.request
import zlib

# The last RPCS3 commit that changed key_vault.cpp when this was written
# ("Use std::string_view in crypto code", 2026-06-16), and the SHA-256 of the
# file at that commit. A hash is not a key: it only says which file is right.
RPCS3_COMMIT = 'b8ca6d953f734900c23f2cfbe79a36e598171553'
KEY_VAULT_SHA256 = 'a2947ff6b681258c198552ec6344e16685e2df649018206daa3f41a0a1aadbd7'
KEY_VAULT_URL = ('https://raw.githubusercontent.com/RPCS3/rpcs3/%s/rpcs3/Crypto/key_vault.cpp'
                 % RPCS3_COMMIT)
# The game update (1.04 of the Asian and Japanese discs, tools/ps3_update.py) needs a few more: the PKG key, the
# SELF keys for program type NPDRM (the update's EBOOT.BIN is a free-licence NPDRM SELF) with NP_klic_free /
# NP_klic_key, and SDAT_KEY / EDAT_KEY_0 for its .sdat scripts. They are in the same file's header.
KEY_VAULT_H_SHA256 = 'd5d0cede74c7900bb23ca8d60066194648ed4b976eaee60315c0bcbed7dc2aaf'
KEY_VAULT_H_URL = ('https://raw.githubusercontent.com/RPCS3/rpcs3/%s/rpcs3/Crypto/key_vault.h'
                   % RPCS3_COMMIT)
HEADER_KEYS = ('PKG_AES_KEY', 'NP_KLIC_FREE', 'NP_KLIC_KEY', 'SDAT_KEY', 'EDAT_KEY_0')
UPDATE_KEY_NAMES = ('PKG_AES_KEY', 'SDAT_KEY', 'EDAT_KEY_0')   # plain name=hex lines in the key file

# The key revisions the game's executables use: 0x0001 for the disc's EBOOT.BIN
# and game.self (01.00), 0x0002 for the v1.7 update's game.self. Every APP
# entry is written; these must be among them.
NEEDED_REVISIONS = (0x0001, 0x0002)


# Downloads (docs/NOTES.md fix 334): a phone's connection can be very slow or stall.
READ_TIMEOUT = 20     # seconds: a connect or a read that gives nothing for this long is tried again
TRIES = 4             # per file
FILE_LIMIT = 300      # seconds: one try of one file, however slowly the bytes come
MAX_BYTES = 4 << 20   # both files are under 64 KB


def default_path():
    for var in ('DES_SELF_KEYS', 'RES_SELF_KEYS'):   # RES_: the name in the author's earlier ports
        if os.environ.get(var):
            return os.environ[var]
    home = os.path.expanduser('~')
    if os.name == 'nt':   # Windows: %LOCALAPPDATA%\demons-souls-recomp\keys
        base = os.environ.get('LOCALAPPDATA') or os.path.join(home, 'AppData', 'Local')
    elif sys.platform == 'darwin':
        base = os.path.join(home, 'Library', 'Application Support')
    else:
        base = os.environ.get('XDG_DATA_HOME') or os.path.join(home, '.local', 'share')
    return os.path.join(base, 'demons-souls-recomp', 'keys', 'self_keys.txt')


def log(msg):
    print(msg, file=sys.stderr)


class FetchError(Exception):
    pass


@contextlib.contextmanager
def alternate_families():
    """Try the server's addresses IPv4, IPv6, IPv4, ... GitHub has four of each, and Python waits the whole
    timeout on every address in turn: on a network whose IPv6 goes nowhere, the four IPv6 ones (often first)
    would take minutes before the first IPv4 one is tried."""
    real = socket.getaddrinfo

    def mixed(*a, **k):
        found = real(*a, **k)
        v4 = [i for i in found if i[0] == socket.AF_INET]
        other = [i for i in found if i[0] != socket.AF_INET]
        return [i for pair in itertools.zip_longest(v4, other) for i in pair if i is not None]
    socket.getaddrinfo = mixed
    try:
        yield
    finally:
        socket.getaddrinfo = real


def download_once(url, name, timeout):
    req = urllib.request.Request(url, headers={'User-Agent': 'demons-souls-recomp fetch_keys.py',
                                               'Accept-Encoding': 'gzip'})
    end = time.monotonic() + FILE_LIMIT

    def get(ctx):
        with urllib.request.urlopen(req, timeout=timeout, context=ctx) as r:
            total = int(r.headers.get('Content-Length') or 0)
            data, shown = bytearray(), time.monotonic()
            while True:
                b = r.read1(4096)   # returns what has arrived, so progress shows on a slow link
                if not b:
                    break
                data += b
                if len(data) > MAX_BYTES:
                    raise OSError('the answer is far too large')
                now = time.monotonic()
                if now > end:
                    raise OSError('still not complete after %d seconds' % FILE_LIMIT)
                if now - shown >= 2:
                    shown = now
                    log('  %s: %.1f%s KB' % (name, len(data) / 1024,
                                           ' of %.1f' % (total / 1024) if total else ''))
            if total and len(data) < total:
                raise OSError('the connection closed early')
            if r.headers.get('Content-Encoding') == 'gzip':
                return gzip.decompress(bytes(data))
            return bytes(data)
    try:
        return get(ssl.create_default_context())
    except urllib.error.URLError as e:
        if not isinstance(e.reason, ssl.SSLCertVerificationError):
            raise
        # A python.org Python on macOS has no CA certificates until its
        # "Install Certificates.command" is run. The file is checked
        # against its pinned SHA-256 below, so a connection that cannot
        # be verified still cannot hand us a different file.
        log('  (this Python cannot verify GitHub\'s certificate; the file is checked by its SHA-256 instead)')
        return get(ssl._create_unverified_context())


def download(url, timeout, tries=TRIES):
    name = url.rsplit('/', 1)[-1]
    reason = None
    for n in range(1, tries + 1):
        log('  downloading %s from GitHub (try %d of %d)...' % (name, n, tries))
        try:
            with alternate_families():
                return download_once(url, name, timeout)
        except urllib.error.HTTPError as e:
            reason = e
            if e.code < 500 and e.code != 429:
                break
        except (OSError, EOFError, http.client.HTTPException, zlib.error) as e:   # URLError is an OSError
            reason = getattr(e, 'reason', e)
        log('  %s: %s' % (name, reason))
        if n < tries:
            time.sleep(min(2 * n, 5))
    raise FetchError('could not download %s from GitHub (%s). Check the internet connection and try again.'
                     % (name, reason))


def local_dirs():
    """Where a key_vault.cpp / .h downloaded by hand is looked for."""
    dirs = [os.environ.get('DES_KEY_DIR'), os.environ.get('DES_SHARED'), '/sdcard/DemonsSoulsRecomp',
            '/sdcard/Download', os.path.join(os.path.expanduser('~'), 'Downloads')]
    return [d for d in dirs if d and os.path.isdir(d)]


def find_local(sha256):
    """(path, bytes) of a key_vault* file in local_dirs() with this SHA-256, else None. A browser may save it
    as key_vault.cpp.txt or key_vault (1).cpp: any name starting key_vault counts, the hash decides."""
    for d in local_dirs():
        for p in sorted(glob.glob(os.path.join(glob.escape(d), 'key_vault*'))):
            try:
                if os.path.getsize(p) > MAX_BYTES:
                    continue
                with open(p, 'rb') as f:
                    raw = f.read()
            except OSError:
                continue
            for data in (raw, raw.replace(b'\r\n', b'\n')):
                if hashlib.sha256(data).hexdigest() == sha256:
                    return p, data
    return None


def get_file(given, url, sha256, timeout):
    """(bytes, where they came from), checked against the pinned SHA-256."""
    name = url.rsplit('/', 1)[-1]
    found = None
    if given:
        with open(given, 'rb') as f:
            raw, source = f.read(), os.path.abspath(given)
    else:
        found = find_local(sha256)
        if found:
            source, raw = found
            log('  using %s' % source)
        else:
            for d in local_dirs():   # say so: a page saved by a browser is not the file itself
                for p in sorted(glob.glob(os.path.join(glob.escape(d), name.replace('.', '*.') + '*'))):
                    log('  %s is not the expected file; not used' % p)
            raw, source = download(url, timeout), url
    got = hashlib.sha256(raw).hexdigest()
    if got != sha256:
        raise FetchError('%s is not the expected file (SHA-256 %s, expected %s); nothing was written'
                         % (name, got, sha256))
    return raw, source


def parse_app_keys(text):
    """[(revision, erk hex, riv hex)] from KeyVault::LoadSelfAPPKeys, in file
    order (RPCS3 takes the first entry of a revision; so does decrypt_self.py)."""
    m = re.search(r'void\s+KeyVault::LoadSelfAPPKeys\s*\(\s*\)\s*\{(.*?)\n\}', text, re.S)
    if not m:
        raise FetchError('key_vault.cpp has no KeyVault::LoadSelfAPPKeys')
    entry = re.compile(
        r'sk_APP_arr\.emplace_back\(\s*0x[0-9A-Fa-f]+\s*,\s*0x[0-9A-Fa-f]+\s*,\s*0x([0-9A-Fa-f]+)\s*,'
        r'\s*KEY_APP\s*,\s*"([0-9A-Fa-f]*)"\s*,\s*"([0-9A-Fa-f]*)"')
    keys, seen = [], set()
    for rev, erk, riv in entry.findall(m.group(1)):
        rev = int(rev, 16)
        if len(erk) != 64 or len(riv) != 32 or rev in seen:
            continue
        seen.add(rev)
        keys.append((rev, erk.upper(), riv.upper()))
    missing = [r for r in NEEDED_REVISIONS if r not in seen]
    if missing:
        raise FetchError('key_vault.cpp has no APP key for revision %s'
                         % ', '.join('0x%04X' % r for r in missing))
    return keys


def parse_npdrm_keys(text):
    """[(revision, erk hex, riv hex)] from KeyVault::LoadSelfNPDRMKeys, first entry per revision."""
    m = re.search(r'void\s+KeyVault::LoadSelfNPDRMKeys\s*\(\s*\)\s*\{(.*?)\n\}', text, re.S)
    if not m:
        raise FetchError('key_vault.cpp has no KeyVault::LoadSelfNPDRMKeys')
    entry = re.compile(
        r'sk_NPDRM_arr\.emplace_back\(\s*0x[0-9A-Fa-f]+\s*,\s*0x[0-9A-Fa-f]+\s*,\s*0x([0-9A-Fa-f]+)\s*,'
        r'\s*KEY_NPDRM\s*,\s*"([0-9A-Fa-f]*)"\s*,\s*"([0-9A-Fa-f]*)"')
    keys, seen = [], set()
    for rev, erk, riv in entry.findall(m.group(1)):
        rev = int(rev, 16)
        if len(erk) != 64 or len(riv) != 32 or rev in seen:
            continue
        seen.add(rev)
        keys.append((rev, erk.upper(), riv.upper()))
    if 0x0001 not in seen:
        raise FetchError('key_vault.cpp has no NPDRM key for revision 0x0001')
    return keys


def parse_header_keys(text):
    """{name: hex} for HEADER_KEYS, the 16-byte constexpr arrays of key_vault.h."""
    out = {}
    for name in HEADER_KEYS:
        m = re.search(r'\b%s\s*\[\s*0x10\s*\]\s*=\s*\{([^}]*)\}' % name, text)
        b = bytes(int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{1,2})', m.group(1))) if m else b''
        if len(b) != 16:
            raise FetchError('key_vault.h has no 16-byte %s' % name)
        out[name] = b.hex().upper()
    return out


def key_file_text(keys, source, npdrm=(), header=None):
    source = str(source).encode('ascii', 'backslashreplace').decode()   # a hand-placed file's path; the key file is ASCII
    out = ['# SELF keys for program type APP (appldr), in scetool\'s key-file format,',
           '# for tools/decrypt_self.py. Written by tools/fetch_keys.py from',
           '# %s' % source,
           '# Do not share this file or put it in a repository.', '']
    for rev, erk, riv in keys:
        out += ['[appldr_%04X]' % rev, 'type=SELF', 'revision=%04X' % rev, 'self_type=APP',
                'erk=%s' % erk, 'riv=%s' % riv, '']
    if npdrm:
        out += ['# For the game update (tools/ps3_update.py): NPDRM SELF keys and the keys of key_vault.h', '']
    for rev, erk, riv in npdrm:
        out += ['[npdrm_%04X]' % rev, 'type=SELF', 'revision=%04X' % rev, 'self_type=NPDRM',
                'erk=%s' % erk, 'riv=%s' % riv, '']
    if header:
        out += ['[NP_klic_free]', 'key=%s' % header['NP_KLIC_FREE'], '',
                '[NP_klic_key]', 'key=%s' % header['NP_KLIC_KEY'], '']
        for n in UPDATE_KEY_NAMES:   # [NAME] key= blocks (bare name= lines only count before the first block)
            out += ['[%s]' % n, 'key=%s' % header[n], '']
    return '\n'.join(out)


def write_private(path, text):
    d = os.path.dirname(path)
    if d:
        os.makedirs(d, mode=0o700, exist_ok=True)
    tmp = path + '.tmp'
    try:
        os.unlink(tmp)
    except FileNotFoundError:
        pass
    # Created 600 from the start, so the keys are never readable by others,
    # not even for a moment.
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'w', encoding='ascii') as f:
        f.write(text)
    os.chmod(tmp, 0o600)
    os.replace(tmp, path)


def usable(path):
    """True when the key file is there and has the APP keys the game needs."""
    try:
        with open(path, encoding='ascii', errors='replace') as f:
            text = f.read()
    except OSError:
        return False
    revs = {int(r, 16) for r in re.findall(r'^revision=([0-9A-Fa-f]+)\s*$', text, re.M)}
    if not all(r in revs for r in NEEDED_REVISIONS):
        return False
    # the update keys (written since the 1.04 update support); a key file from before is fetched again
    return all(re.search(r'^\[%s\]\s*\nkey=[0-9A-Fa-f]{32}\s*$' % n, text, re.M) for n in UPDATE_KEY_NAMES) \
        and re.search(r'^self_type=NPDRM\s*$', text, re.M) is not None


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--out', default=default_path(), help='key file to write (default: %(default)s)')
    ap.add_argument('--force', action='store_true', help='download and write it even if it is there')
    ap.add_argument('--source', help='a key_vault.cpp already on disk (still checked by its SHA-256)')
    ap.add_argument('--source-h', help='a key_vault.h already on disk (still checked by its SHA-256)')
    ap.add_argument('--timeout', type=float, default=READ_TIMEOUT,
                    help='seconds without data before a download is tried again (default %(default)s)')
    a = ap.parse_args(argv)
    path = os.path.abspath(os.path.expanduser(a.out))

    if not a.force and usable(path):
        print(path)
        return 0
    try:
        raw, source = get_file(a.source, KEY_VAULT_URL, KEY_VAULT_SHA256, a.timeout)
        keys = parse_app_keys(raw.decode('utf-8', 'replace'))
        npdrm = parse_npdrm_keys(raw.decode('utf-8', 'replace'))
        raw_h = get_file(a.source_h, KEY_VAULT_H_URL, KEY_VAULT_H_SHA256, a.timeout)[0]
        header = parse_header_keys(raw_h.decode('utf-8', 'replace'))
        write_private(path, key_file_text(keys, source, npdrm, header))
    except (FetchError, OSError) as e:
        log('error: %s' % e)
        return 1
    log('  %d key sets written to %s' % (len(keys), path))
    print(path)
    return 0


if __name__ == '__main__':
    sys.exit(main())
