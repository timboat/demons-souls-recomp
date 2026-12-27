"""Extract files from a PS3 disc image of Demon's Souls (USA BLUS-30443 or Europe BLES-00932).

The image can be a plain .iso or a .zip holding one (a Redump set, read straight out of the zip
without unpacking it). Redump images keep the disc's encryption: the sectors outside the plain
regions listed in sector 0 are AES-128-CBC encrypted with the disc key (IV = sector number, big
endian). Give that key with --key <32 hex digits> (or a .dkey file); a decrypted image needs none.

usage: python tools/iso_extract.py <image.iso|image.zip> <out_dir> [--key HEX] (--all | /PATH ...)
"""
import hashlib, os, struct, sys, zipfile

SECT = 2048
HEAD = 17632            # plain region 0 of the US disc (both filesystems' metadata); each image's own comes
                        # from its sector 0 (head()): the EU disc's is 17856


def open_image(path):
    """A sequential binary stream of the disc image (.iso, or the .iso inside a .zip)."""
    if os.environ.get('DS_IMAGE_FORBIDDEN') == '1':   # setup/disc_cleanup.py: proves that nothing reads the image any more
        raise RuntimeError(f'the disc image was opened ({path}) while DS_IMAGE_FORBIDDEN=1')
    if zipfile.is_zipfile(path):
        z = zipfile.ZipFile(path)
        isos = [i for i in z.infolist() if i.filename.lower().endswith('.iso')]
        if not isos:
            sys.exit(f'{path}: no .iso inside the zip')
        return z.open(max(isos, key=lambda i: i.file_size))
    f = open(path, 'rb')
    if f.read(4) == b'PK\3\4':   # a .zip whose end, with its list of files, is not there
        f.close()
        sys.exit(f'{os.path.basename(path)} is incomplete or damaged: it is a .zip without its end. The copy or the '
                 'download stopped early. Copy the file again and run this again.')
    f.seek(0)
    return f


class HashingReader:
    """Wraps an image stream and hashes every byte read through it (sha256), at no extra IO: the extraction reads the
    image strictly in order. .hexdigest() / .count: what was read so far (not the whole image: the extraction stops
    after the last file it wants)."""
    def __init__(self, f):
        self.f, self.h, self.count = f, hashlib.sha256(), 0

    def read(self, n=-1):
        b = self.f.read(n)
        self.h.update(b)
        self.count += len(b)
        return b

    def hexdigest(self):
        return self.h.hexdigest()

    def close(self):
        self.f.close()


def zip_info(path):
    """For a .zip image: (member name, member size, number of other members); None for a plain file."""
    if not zipfile.is_zipfile(path):
        return None
    with zipfile.ZipFile(path) as z:
        isos = [i for i in z.infolist() if i.filename.lower().endswith('.iso')]
        if not isos:
            return None
        m = max(isos, key=lambda i: i.file_size)
        return m.filename, m.file_size, len(z.infolist()) - 1


def listing(path):
    """{iso9660 name: (lba, size)} of the files the extraction takes (everything but /PS3_UPDATE/), from the plain
    metadata at the start of the image; nothing is extracted."""
    meta, _ = read_meta(open_image(path))
    return {k: v for k, v in iso9660_files(meta).items() if not k.startswith('/PS3_UPDATE/')}


def parse_key(text):
    """32 hex digits, a raw 16-byte .dkey file, or a text file holding the hex key."""
    if text and os.path.isfile(text):
        b = open(text, 'rb').read()
        if len(b) == 16:
            return b
        text = b.decode('latin-1')
    h = ''.join(c for c in (text or '') if c in '0123456789abcdefABCDEF')
    if len(h) != 32:
        raise ValueError('a disc key is 32 hex digits')
    return bytes.fromhex(h)


def regions(s0):
    n = struct.unpack('>I', s0[0:4])[0]
    return [struct.unpack('>II', s0[8 + i * 8:16 + i * 8]) for i in range(n)]


def dec_sector(key, buf, lba):
    iv = b'\0' * 12 + struct.pack('>I', lba)
    try:
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    except ImportError:   # Termux: python-pycryptodomex (cryptography there also needs cffi from PyPI)
        from Cryptodome.Cipher import AES
        return AES.new(key, AES.MODE_CBC, iv).decrypt(buf)
    d = Cipher(algorithms.AES(key), modes.CBC(iv)).decryptor()
    return d.update(buf) + d.finalize()


def dec_run(key, buf, lba):
    """dec_sector() for consecutive sectors, in one cipher call: a call per 2 KB made the extraction take half an
    hour on a handheld. One CBC pass over the run differs from the sector-by-sector result only in each later
    sector's first block, which it chained to the sector before instead of to that sector's own IV."""
    out = bytearray(dec_sector(key, buf, lba))
    for i in range(1, len(buf) // SECT):
        o = i * SECT
        fix = int.from_bytes(buf[o - 16:o], 'big') ^ (lba + i)
        out[o:o + 16] = (int.from_bytes(out[o:o + 16], 'big') ^ fix).to_bytes(16, 'big')
    return out


RUN = 512   # sectors read, decrypted and written at once (1 MB)


def iso9660_files(meta):
    files = {}
    def walk(lba, size, path):
        d = meta[lba * SECT: lba * SECT + size]; i = 0
        while i < len(d):
            L = d[i]
            if L == 0: i = (i // SECT + 1) * SECT; continue
            r = d[i:i + L]; ext, sz = struct.unpack('<I', r[2:6])[0], struct.unpack('<I', r[10:14])[0]
            name = r[33:33 + r[32]]
            if name not in (b'\0', b'\1'):
                n = name.decode('latin1').split(';')[0]
                if r[25] & 2: walk(ext, sz, path + n + '/')
                else: files[path + n] = (ext, sz)
            i += L
    root = meta[16 * SECT + 156:16 * SECT + 190]
    walk(struct.unpack('<I', root[2:6])[0], struct.unpack('<I', root[10:14])[0], '/')
    return files


META_CAP = 32768        # sectors (64 MB): more than either disc's metadata (US 17632, EU 17856)


def head(s0):
    """Sectors to read as metadata: plain region 0 (both filesystems' metadata) from the image's sector 0. A
    decrypted image rebuilt from a folder dump may have no region table, or one plain region spanning the whole
    disc (makeps3iso): then META_CAP -- the rest of such an image is plain and is streamed like any other file,
    never read into memory at once."""
    n = struct.unpack('>I', s0[0:4])[0]
    return min(regions(s0)[0][1] + 1, META_CAP) if 0 < n < 256 else META_CAP


def read_meta(f):
    """Reads plain region 0 from the start of an image stream: (metadata bytes, its size in sectors)."""
    s0 = f.read(SECT)
    h = head(s0)
    return s0 + f.read((h - 1) * SECT), h


def complete_files(path, meta):
    """iso9660_files(meta), for an image that reaches as far as the files it lists; exits when the image is cut off (a
    copy or a dump that stopped early). Without this the extraction ran to its end and wrote thousands of empty files."""
    z = zip_info(path)
    have = z[1] if z else os.path.getsize(path)
    try:
        files = iso9660_files(meta)
    except (struct.error, IndexError):   # cut off inside the folder lists
        files = {}
    pvd = meta[16 * SECT:17 * SECT]
    if '/PS3_GAME/USRDIR/EBOOT.BIN' in files:
        need = max(lba * SECT + size for k, (lba, size) in files.items() if size and not k.startswith('/PS3_UPDATE/'))
    elif pvd[1:6] == b'CD001' and len(pvd) == SECT:   # the folder lists are not all there: the size the volume says
        need = struct.unpack('<I', pvd[80:84])[0] * SECT
    else:
        need = 0
    if have < need:
        gb = lambda n: f'{n / 1e9:.2f} GB'
        sys.exit(f'{os.path.basename(path)} is incomplete. The disc image is {gb(have)}, but its files need at least '
                 f'{gb(need)}: the copy or the dump stopped early. Copy the image again from the original (or dump the '
                 'disc again), then run this again.')
    return files


def title_id(path):
    """The disc's TITLE_ID (PS3_GAME/PARAM.SFO), read from the plain metadata region; None if not there. Exits when
    the image is cut off (complete_files)."""
    meta, h = read_meta(open_image(path))
    e = complete_files(path, meta).get('/PS3_GAME/PARAM.SFO')
    if not e or e[0] >= h:
        return None
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'setup'))
    import region
    return region.sfo_title_id(meta[e[0] * SECT:e[0] * SECT + e[1]])


def probe(path):
    """(needs_key, check) -- check(key) is True when that key decrypts EBOOT.BIN to a SELF. Exits when the image is cut
    off (complete_files)."""
    f = open_image(path)
    meta, HEAD = read_meta(f)
    files = complete_files(path, meta)
    if '/PS3_GAME/USRDIR/EBOOT.BIN' not in files:
        sys.exit(f'{path}: no PS3_GAME/USRDIR/EBOOT.BIN -- not a PS3 game disc image?')
    lba = files['/PS3_GAME/USRDIR/EBOOT.BIN'][0]
    if lba < HEAD:   # an image rebuilt from a folder dump: the file is in the part already read
        first = meta[lba * SECT:(lba + 1) * SECT]
    else:
        pos = HEAD
        while pos < lba:
            step = min(lba - pos, 8192); f.read(step * SECT); pos += step
        first = f.read(SECT)
    if first[:4] == b'SCE\0':
        return False, lambda key: True
    return True, lambda key: dec_sector(key, first, lba)[:4] == b'SCE\0'


def safe_name(name):
    """A disc path that stays inside the folder it is extracted to."""
    parts = name.lstrip('/').split('/')
    return all(x not in ('', '.', '..') and '\\' not in x and ':' not in x and '\0' not in x for x in parts)


class _Sink:
    """extract(out_dir=None): the files are only hashed, nothing is written."""
    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False

    def write(self, b):
        pass


def extract(path, out_dir, wanted, key=None, on_file=None, hash_stream=False):
    """Extracts the wanted files. on_file(done, total, name) after each file (the setup's progress events and
    Cancel); hash_stream: sha256 of the image bytes read. Returns {'files': n, 'bytes': total,
    'sizes': [file sizes], 'sha256': hex or None, 'hashed_bytes': n, 'file_sha256': {name: hex}}; the per-file hashes only
    with hash_stream. out_dir None: nothing is written."""
    f = open_image(path)
    hasher = HashingReader(f) if hash_stream else None
    if hasher:
        f = hasher
    meta, HEAD = read_meta(f)
    plain = regions(meta)
    is_plain = lambda l: key is None or any(a <= l <= b for a, b in plain)
    files = iso9660_files(meta)
    if wanted == ['--all']:   # everything but the system update
        wanted = [k for k in files if not k.startswith('/PS3_UPDATE/')]
    targets = sorted(((files[w][0], files[w][1], w) for w in wanted), key=lambda t: t[0])
    done = 0
    pos = HEAD
    total_bytes = sum(t[1] for t in targets)
    bad = [t[2] for t in targets if not safe_name(t[2])]
    if bad:
        sys.exit(f'{path}: unsafe file name in the disc image: {bad[0]!r}')
    file_sha = {}
    for lba, size, name in targets:
        if out_dir is not None:
            out = os.path.join(out_dir, name.lstrip('/')); os.makedirs(os.path.dirname(out), exist_ok=True)
        fh = hashlib.sha256() if hash_stream else None
        nsec = (size + SECT - 1) // SECT
        with (open(out, 'wb') if out_dir is not None else _Sink()) as o:
            left = size
            k = 0
            while k < nsec:
                l = lba + k
                if l < HEAD:   # a file that starts in the metadata part (an image rebuilt from a folder dump)
                    n = 1
                    buf = meta[l * SECT:(l + 1) * SECT]
                else:
                    # the stream is sequential (a zip member can't seek): skip forward
                    while pos < l:
                        step = min(l - pos, 8192); f.read(step * SECT); pos += step
                    n = min(nsec - k, RUN)
                    buf = f.read(n * SECT); pos += n
                i = 0
                while i < n:   # runs of plain and of encrypted sectors
                    enc = not is_plain(l + i); j = i + 1
                    while j < n and enc == (not is_plain(l + j)):
                        j += 1
                    part = buf[i * SECT:j * SECT]
                    if enc:
                        part = dec_run(key, part, l + i)
                    piece = part[:left]
                    o.write(piece); left -= len(piece)
                    if fh:
                        fh.update(piece)
                    i = j
                k += n
        if fh:
            file_sha[name] = fh.hexdigest()
        done += 1
        if on_file:
            on_file(done, len(targets), name)
        if len(targets) < 20 or done % 500 == 0 or done == len(targets):
            print(f'  [{done}/{len(targets)}] {name}', flush=True)
    f.close()
    return {'files': len(targets), 'bytes': total_bytes, 'sizes': [t[1] for t in targets],
            'sha256': hasher.hexdigest() if hasher else None, 'hashed_bytes': hasher.count if hasher else 0,
            'file_sha256': file_sha}


if __name__ == '__main__':
    args = sys.argv[1:]
    key = None
    if '--key' in args:
        i = args.index('--key'); key = parse_key(args[i + 1]); del args[i:i + 2]
    extract(args[0], args[1], args[2:], key)
