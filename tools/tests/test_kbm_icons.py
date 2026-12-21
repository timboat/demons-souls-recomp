"""Tests for the button icons of a mod's menu art (tools/kbm_icons.py mod_icons, NOTES fix 340): a made-up mod of
menu.tpf against a real USA game tree (read only), no game run. Needs Pillow.
python -B tools/tests/test_kbm_icons.py <usa game dir> <work dir>"""
import glob, os, shutil, sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(REPO, 'tools'))
import kbm_icons as k  # noqa: E402
import make_mods as m  # noqa: E402

GAME, WORK = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
USR = os.path.join(GAME, 'PS3_GAME', 'USRDIR')
MENU = os.path.join('MENU', 'menu.tpf')
fails = []


def check(name, cond, info=''):
    print(('PASS ' if cond else 'FAIL ') + name + ('' if cond else '  ' + str(info)[-800:]))
    if not cond:
        fails.append(name)


def names(root):
    return sorted(os.path.basename(p) for p in glob.glob(os.path.join(root, '*', '*_mod_*.png')))


def clear(e, box):
    """Empty every 4x4 block of a 1024 x 512 / 512 x 512 DXT5 entry that touches the box (alpha 0, black)."""
    w = int.from_bytes(e['head'][4:6], 'big')
    d = bytearray(e['data'])
    x0, y0, x1, y1 = box
    for by in range(y0 // 4, (y1 + 3) // 4):
        for bx in range(x0 // 4, (x1 + 3) // 4):
            o = (by * (w // 4) + bx) * 16
            d[o:o + 16] = bytes(16)
    e['data'] = bytes(d)


def mod(name, edits):
    """<work>/<name>: a mod tree with only menu.tpf, the game's with these boxes of these textures emptied."""
    root = os.path.join(WORK, name)
    os.makedirs(os.path.join(root, 'usr', 'MENU'))
    raw = open(os.path.join(USR, MENU), 'rb').read()
    ents = m.tpf_read(raw)
    for tex, box in edits:
        clear(next(e for e in ents if e['name'] == tex.encode()), box)
    with open(os.path.join(root, 'usr', MENU), 'wb') as f:
        f.write(m.tpf_write(raw, ents))
    return os.path.join(root, 'usr'), os.path.join(root, 'textures')


if os.path.isdir(WORK) and os.listdir(WORK):
    sys.exit('the work dir must be empty or new')

# 1. the KEY worked out from the file is the KEY the runtime looked those textures up by
for tpf, name, key, _ in k.JOBS:
    t = next(x for x in k.sf.Tpf(open(os.path.join(USR, *tpf.split('\\')), 'rb').read()).textures if x['name'] == name)
    check('key of ' + name, '%016X' % k.texture_key(t) == key, '%016X' % k.texture_key(t))

# 2. the game's own buttons are told apart
k.U = USR
menu00 = k.tex(MENU, 'Menu00')
cl = k.cells()['Menu00']
near = [k.cell_diff(menu00.crop(a), menu00.crop(b)) for i, (a, _) in enumerate(cl) for b, _ in cl[i + 1:]]
check('buttons differ from each other by more than SAME_CELL', min(near) > k.SAME_CELL, min(near))

# 3. a mod that changes other art of Menu00 and takes the HUD's button badges out of Menu08 (what Royal HUD does)
keys = {a: list(v) for a, v in k.DEFAULT_KEYS.items()}
usr, tx = mod('royal', [('Menu00', (264, 312, 432, 352)), ('Menu08', (76, 400, 128, 448))])
check('two files', k.mod_icons(USR, usr, tx, keys, hud=False) == 2, names(tx))
got = names(tx)
check('Menu00 only, both sets', len(got) == 2 and all(n.endswith('_mod_Menu00.png') for n in got), got)
check('under the mod atlas\'s own KEY', not any(n.startswith('073A392EE5388F44') for n in got), got)
im = k.Image.open(glob.glob(os.path.join(tx, 'kbm', '*Menu00.png'))[0])
check('the mod\'s change is kept', im.crop((264, 312, 432, 352)).getchannel('A').getextrema()[1] == 0)
check('the buttons are drawn', k.cell_diff(im.crop((192, 32, 224, 64)), menu00.crop((192, 32, 224, 64))) > k.SAME_CELL)
check('up to date the second time', k.mod_icons(USR, usr, tx, keys, hud=False) is None)
os.remove(glob.glob(os.path.join(tx, 'xbox', '*_mod_*.png'))[0])
check('a deleted file is made again', k.mod_icons(USR, usr, tx, keys, hud=False) == 2 and len(names(tx)) == 2, names(tx))
save, k.Image.Image.save = k.Image.Image.save, None   # a run that fails halfway, with other settings
try:
    k.mod_icons(USR, usr, tx, keys, hud=True)
    check('the failing run fails', False)
except TypeError:
    pass
finally:
    k.Image.Image.save = save
check('done again after a run that failed', k.mod_icons(USR, usr, tx, keys, hud=False) == 2, names(tx))
check('the badges too when asked', k.mod_icons(USR, usr, tx, keys, hud=True) == 4, names(tx))
keys['attack'] = ['X']
check('again after a key change', k.mod_icons(USR, usr, tx, keys, hud=False) == 2, names(tx))
check('and the badges are gone again', len(names(tx)) == 2, names(tx))

# 4. a mod that draws one button its own way keeps it
usr2, tx2 = mod('own', [('Menu00', (160, 0, 192, 32))])
k.mod_icons(USR, usr2, tx2, keys, hud=False)
im = k.Image.open(glob.glob(os.path.join(tx2, 'kbm', '*Menu00.png'))[0])
check('a button the mod changed stays the mod\'s', im.crop((160, 0, 192, 32)).getchannel('A').getextrema()[1] == 0)

# 5. another set of mods without menu art: the old files go
check('unchanged menu art: nothing made', k.mod_icons(USR, USR, tx, keys, hud=False) == 0)
check('... and up to date after that', k.mod_icons(USR, USR, tx, keys, hud=False) is None)
check('... and the old files are gone', names(tx) == [], names(tx))
check('nothing changed in a fresh folder: no folder made',
      k.mod_icons(USR, USR, os.path.join(WORK, 'none'), keys, hud=False) is None and not os.path.exists(os.path.join(WORK, 'none')))

shutil.rmtree(os.path.join(WORK, 'royal')); shutil.rmtree(os.path.join(WORK, 'own'))
print('%d failed' % len(fails))
sys.exit(1 if fails else 0)
