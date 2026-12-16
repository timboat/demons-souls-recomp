"""Test fixtures shared by the one-click install tests: a tiny synthetic PS3 disc image (ISO 9660, no UDF), and a
helper that lays out a fake kit. Nothing here touches a real disc image or a real game/ folder."""
import os
import struct

SECT = 2048


def sfo(title_id):
    key, data = b'TITLE_ID\0', title_id.encode() + b'\0'
    kt = 20 + 16
    dt = kt + len(key)
    ent = struct.pack('<HHIII', 0, 0x204, len(data), len(data), 0)
    return b'\0PSF' + struct.pack('<IIII', 0x101, kt, dt, 1) + ent + key + data


def _rec(name, extent, size, is_dir):
    nb = name if isinstance(name, bytes) else name.encode()
    ln = 33 + len(nb)
    ln += ln % 2
    r = bytearray(ln)
    r[0] = ln
    r[2:6] = struct.pack('<I', extent); r[6:10] = struct.pack('>I', extent)
    r[10:14] = struct.pack('<I', size); r[14:18] = struct.pack('>I', size)
    r[25] = 2 if is_dir else 0
    r[32] = len(nb)
    r[33:33 + len(nb)] = nb
    return bytes(r)


def make_iso(path, title_id='BLUS30443', eboot=b'SCE\0' + b'E' * 5000, extra=None, update=True):
    """A decrypted ISO 9660 image: PS3_GAME/PARAM.SFO, PS3_GAME/USRDIR/EBOOT.BIN, extra {path: bytes}, and a
    PS3_UPDATE/PS3UPDAT.PUP that the extraction must leave out. Returns {iso path inside: size} of what is extracted."""
    files = {'/PS3_GAME/PARAM.SFO': sfo(title_id), '/PS3_GAME/USRDIR/EBOOT.BIN': eboot}
    files.update(extra or {})
    upd = {'/PS3_UPDATE/PS3UPDAT.PUP': b'U' * 3000} if update else {}
    dirs = {}
    for p in list(files) + list(upd):
        parts = p.strip('/').split('/')
        for i in range(len(parts)):
            dirs.setdefault('/' + '/'.join(parts[:i]), set())
            dirs['/' + '/'.join(parts[:i])].add(parts[i] if i == len(parts) - 1 and p.strip('/') == '/'.join(parts) else parts[i])
    # sector plan: 16 PVD, then one sector per directory, then the files
    order = sorted(dirs)
    dir_sector = {d: 17 + i for i, d in enumerate(order)}
    nxt = 17 + len(order)
    file_sector = {}
    allf = {**files, **upd}
    for p in sorted(allf):
        file_sector[p] = nxt
        nxt += (len(allf[p]) + SECT - 1) // SECT
    img = bytearray(nxt * SECT)
    pvd = 16 * SECT
    img[pvd] = 1; img[pvd + 1:pvd + 6] = b'CD001'
    img[pvd + 156:pvd + 190] = _rec(b'\0', dir_sector['/'], SECT, True)[:34].ljust(34, b'\0')
    for d in order:
        recs = b''
        for name in sorted(dirs[d]):
            full = (d.rstrip('/') + '/' + name)
            if full in dir_sector:
                recs += _rec(name, dir_sector[full], SECT, True)
            else:
                recs += _rec(name + ';1', file_sector[full], len(allf[full]), False)
        s = dir_sector[d] * SECT
        img[s:s + len(recs)] = recs
    for p, data in allf.items():
        s = file_sector[p] * SECT
        img[s:s + len(data)] = data
    with open(path, 'wb') as f:
        f.write(img)
    return {p: len(d) for p, d in files.items()}


def fake_kit(root, with_game=False):
    """A kit folder skeleton (no real files)."""
    for d in ('setup', 'tools', 'game', 'port'):
        os.makedirs(os.path.join(root, d), exist_ok=True)
    if with_game:
        usr = os.path.join(root, 'game', 'PS3_GAME', 'USRDIR')
        os.makedirs(usr, exist_ok=True)
        with open(os.path.join(usr, 'EBOOT.BIN'), 'wb') as f:
            f.write(b'SCE\0fake')
    return root
