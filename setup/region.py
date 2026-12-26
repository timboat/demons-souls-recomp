"""Which Demon's Souls release this setup builds: the USA disc (BLUS-30443, what the port was made for) or the
European one (BLES-00932, the same build with regional edits, its addresses shifted).

Everything the setup needs that differs between them is here. The release is read from the game's own
PARAM.SFO (TITLE_ID) -- from the extracted game folder, or from the disc image before it is extracted -- so
nobody has to choose it. The EU edits to the recompiled code, patches/lifted-code-eu.patch, are
patches/lifted-code.patch carried over to the EU EBOOT's addresses: first by tools/port_patch_eu.py (a US->EU
address map built from both EBOOTs by tools/us2eu_map.py), later changes by tools/carry_patch.py, as on the Asian
and Japanese discs (patches/asia/README.md). After any change to lifted-code.patch the others need it too, and
`port_patch_eu.py --check patches/lifted-code.patch patches/lifted-code-<disc>.patch` says whether one is current.
The US values below are exactly the ones the setup always used, so a US setup sees no change.
"""
import os
import struct

REGIONS = {
    'US': {
        'title_id': 'BLUS30443', 'serial': 'BLUS-30443', 'name': 'USA',
        'eboot_bin_sha256': '77375fbf5c654b5a92b870831862a9a09bdc9e6052956d5b84503bda5704f3ac',
        'eboot_elf_sha256': '90eaa5e9e48b4874292badc311ccea253e6a622ff188bfbdbe76e6f6821269d8',
        # SPURS job binaries the game hands to SPU at run time; they sit inside the EBOOT (file offsets)
        'spurs_jobs': [(0x176B480, 384, 'B1463A6F2DF960AC'), (0x176B600, 2064, 'BD46853E5ADE5098')],
        'lift_args': ['--code-end', '0x16bb5e4', '--chunks', '128'],
        'redump_page': 'http://redump.org/disc/16199/',
        'lifted_patch': 'lifted-code.patch',
    },
    'EU': {
        'title_id': 'BLES00932', 'serial': 'BLES-00932', 'name': 'Europe',
        'eboot_bin_sha256': '0245165fd097c0135f8da1007ec0d2fcc0b1de1305946b619457d9dc06a80a2c',
        'eboot_elf_sha256': 'ad67e0b852faa2b459a2344f80dbae21ce3c92263ebea67c643231c653e30ed3',
        # the same job binaries, byte for byte, 0x2100 further into the EBOOT
        'spurs_jobs': [(0x176D580, 384, 'B1463A6F2DF960AC'), (0x176D700, 2064, 'BD46853E5ADE5098')],
        'lift_args': ['--code-end', '0x16bd05c', '--chunks', '128'],
        'redump_page': 'http://redump.org/disc/28776/',
        'lifted_patch': 'lifted-code-eu.patch',
    },
    'ASIA': {
        'title_id': 'BCAS20071', 'serial': 'BCAS-20071', 'name': 'Asia',
        'eboot_bin_sha256': '2c514fb72a0b3a5f9076e30622c0b011b7b65432cca144f77d09127db38f176a',
        'eboot_elf_sha256': '9307f0c5b8e2079bfd9ae49a7f67ad95bebcc489f0326e663cb37d0bde6e4b43',
        # an earlier build than the US one: the first job is the same image, the second a different version
        'spurs_jobs': [(0x17A5D00, 384, 'B1463A6F2DF960AC'), (0x17A5E80, 2064, 'DE217DB1989C21EA')],
        'lift_args': ['--code-end', '0x16f4534', '--chunks', '128'],
        'redump_page': 'http://redump.org/disc/63200/',
        'lifted_patch': 'lifted-code-asia.patch',
        'update': 'ASIA104',   # the official 1.04 update, when installed (below)
    },
    'JAPAN': {
        'title_id': 'BCJS30022', 'serial': 'BCJS-30022', 'name': 'Japan',
        'eboot_bin_sha256': '3ceb550bc33c1b705421c34754ffd87464233b6ceede938baa881489272d8120',
        'eboot_elf_sha256': '20ccff53aeb79d1ebc81e8cd9d42f6d23984619d4319702eb132437126ae2dc7',
        # a still earlier build (Dec 2008), close to the Asia one: both jobs are the Asia images
        'spurs_jobs': [(0x17A1A80, 384, 'B1463A6F2DF960AC'), (0x17A1C00, 2064, 'DE217DB1989C21EA')],
        'lift_args': ['--code-end', '0x16f0a8c', '--chunks', '128'],
        'redump_page': 'http://redump.org/disc/59863/',
        'lifted_patch': 'lifted-code-japan.patch',
        'update': 'JAPAN104',
    },
    # The official update 1.04 (June 2009) of the Asian and Japanese discs, installed over the disc's files by
    # setup step 1 (tools/ps3_update.py): its EBOOT is all but the USA build's code (the US edits carried over,
    # patches/asia104/README.md), one update for both discs. Same TITLE_ID as the disc; told apart by game/.update.
    'ASIA104': {
        'title_id': 'BCAS20071', 'serial': 'BCAS-20071', 'name': 'Asia (update 1.04)', 'update_of': 'ASIA',
        'eboot_bin_sha256': 'cfd4b8246015197affff5b07ab56af12c5083bedb6348475c8212bf03d61a22a',
        'eboot_elf_sha256': 'f230f7d806b7f429e99eba80f3a323382e6515fcaf5a996d4bd0e72c8717be41',
        # the USA job binaries, byte for byte
        'spurs_jobs': [(0x176CA00, 384, 'B1463A6F2DF960AC'), (0x176CB80, 2064, 'BD46853E5ADE5098')],
        'lift_args': ['--code-end', '0x16bca1c', '--chunks', '128'],
        'redump_page': 'http://redump.org/disc/63200/',
        'lifted_patch': 'lifted-code-asia104.patch',
    },
    'JAPAN104': {
        'title_id': 'BCJS30022', 'serial': 'BCJS-30022', 'name': 'Japan (update 1.04)', 'update_of': 'JAPAN',
        'eboot_bin_sha256': 'e8d203c2629517366b10f786ea271734dc38cc97baf217d89d08b53c0f269e11',
        'eboot_elf_sha256': 'bb0f6b39b7e40d52de7ba95c8fedf82d81c3808906fc87b8e774234918f22146',
        'spurs_jobs': [(0x176C980, 384, 'B1463A6F2DF960AC'), (0x176CB00, 2064, 'BD46853E5ADE5098')],
        'lift_args': ['--code-end', '0x16bc9a4', '--chunks', '128'],
        'redump_page': 'http://redump.org/disc/59863/',
        'lifted_patch': 'lifted-code-japan104.patch',
    },
}
BY_TITLE = {r['title_id']: k for k, r in REGIONS.items() if 'update_of' not in r}
DEFAULT = 'US'


def sfo_title_id(data):
    """TITLE_ID from the bytes of a PARAM.SFO, or None."""
    if len(data) < 20 or data[:4] != b'\0PSF':
        return None
    kt, dt, n = struct.unpack_from('<III', data, 8)
    for i in range(n):
        ko, fmt, ln, _, do = struct.unpack_from('<HHIII', data, 20 + i * 16)
        end = data.find(b'\0', kt + ko)
        if data[kt + ko:end] == b'TITLE_ID':
            return data[dt + do:dt + do + ln].rstrip(b'\0').decode('ascii', 'replace')
    return None


def from_title_id(title_id):
    """'US' / 'EU' / 'ASIA' / 'JAPAN' for a known TITLE_ID (the disc release; with_update() tells an updated
    one), else None."""
    return BY_TITLE.get(title_id)


def with_update(key, game_dir):
    """key, or its update's key when that update is installed in game_dir (game/.update, tools/ps3_update.py)."""
    upd = REGIONS.get(key, {}).get('update')
    if upd:
        try:
            import json
            with open(os.path.join(game_dir, '.update'), encoding='utf-8') as f:
                u = json.load(f)
            if u.get('title_id') == REGIONS[upd]['title_id'] and u.get('version') == '01.04':
                return upd
        except (OSError, ValueError):
            pass
    return key


def detect(game_dir):
    """The release of an extracted game folder (its PARAM.SFO and installed update; failing that the EBOOT's
    hash), or None."""
    sfo = os.path.join(game_dir, 'PS3_GAME', 'PARAM.SFO')
    if os.path.isfile(sfo):
        with open(sfo, 'rb') as f:
            r = from_title_id(sfo_title_id(f.read()))
        if r:
            return with_update(r, game_dir)
    import hashlib
    for name, key in (('EBOOT.elf', 'eboot_elf_sha256'), ('EBOOT.BIN', 'eboot_bin_sha256')):
        p = os.path.join(game_dir, 'PS3_GAME', 'USRDIR', name)
        if os.path.isfile(p):
            h = hashlib.sha256()
            with open(p, 'rb') as f:
                for b in iter(lambda: f.read(1 << 20), b''):
                    h.update(b)
            for k, r in REGIONS.items():
                if r[key] == h.hexdigest():
                    return k
    return None


def current(root):
    """(key, settings) of the game folder in this checkout; the US release when there is no game yet."""
    k = detect(os.path.join(root, 'game')) or DEFAULT
    return k, REGIONS[k]
