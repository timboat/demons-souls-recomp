"""The Python half of mac/rebuild.sh: the steps that reuse the setup's own code (setup/setup.py).
Run with the repository's venv Python, from the repository folder. Nothing here asks a question:
whatever SETUP.bat would ask, this either decides the same way or stops with a message.

  python mac/setup_steps.py game <image.iso|image.zip|disc folder> [--key HEX|file.dkey]
      the game files -> game/ (tools/iso_extract.py --all, then tools/udf_rename.py's real names;
      a dumped disc folder is hard-linked or copied), game/.extracted last. Already there: nothing.
      Then, for the Asian and Japanese discs, their official update 1.04 (setup.step_update: downloaded from
      Sony's update server, or a .pkg found in updates/; tools/ps3_update.py installs it over game/).
      DES_UPDATE=0 keeps the disc's version 1.00 and is remembered (game/.no_update); DES_UPDATE=1 takes
      that back. DES_UPDATE_PKG: the update's .pkg, when you have it somewhere else.
  python mac/setup_steps.py items
      the mod menu's item list (gamedata/modmenu/items.tsv) from game/, tools/make_item_catalog.py; also run by `game`
  python mac/setup_steps.py check-elf [--any]
      game/PS3_GAME/USRDIR/EBOOT.elf against setup.py's EBOOT_ELF_SHA256 (--any: a warning only)
  python mac/setup_steps.py toolkit     setup.step_ps3recomp(): deps/ps3recomp + this port's patch
  python mac/setup_steps.py lift        setup.step_lift(): port/recompiled, port/spu + lifted-code.patch
  python mac/setup_steps.py sync        update existing patches before an incremental build
"""
import errno
import os
import subprocess
import sys
import zipfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# what setup.py's messages tell you to run again (SETUP.bat on Windows)
os.environ.setdefault('DS_SETUP_NAME', 'mac/install.sh' if sys.platform == 'darwin' else 'the install')
if os.environ.get('DES_KEYS'):   # mac/env.sh, linux/native/build.sh: the key file, for tools/fetch_keys.py too
    os.environ.setdefault('DES_SELF_KEYS', os.environ['DES_KEYS'])
sys.path.insert(0, os.path.join(ROOT, 'setup'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
os.chdir(ROOT)
import setup  # noqa: E402  (setup/setup.py; its main() is not run)
import patch_sync  # noqa: E402
import iso_extract  # noqa: E402
import repair  # noqa: E402


KEY_PATH = [None]   # the key file disc_key() matched (game/.install_manifest.json records it)


def fail(msg, code=1):
    print('ERROR: ' + msg, flush=True)
    sys.exit(code)


def disc_key(image, given, check):
    """The key that decrypts this image: the one given, else a .dkey / .key / .txt next to it."""
    cands = [given] if given else []
    stem = os.path.splitext(image)[0]
    cands += [stem + e for e in ('.dkey', '.key', '.txt') if os.path.isfile(stem + e)]
    d = os.path.dirname(image)
    cands += [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.lower().endswith('.dkey')]
    for c in cands:
        try:
            k = iso_extract.parse_key(c)
        except (ValueError, OSError):
            continue
        if check(k):
            print(f'  disc key OK ({os.path.basename(c) if os.path.isfile(c) else "the one given"})', flush=True)
            KEY_PATH[0] = os.path.abspath(c) if os.path.isfile(c) else None
            return k
    if given:
        fail('that disc key does not decrypt this image. Check it (32 hex digits, or the .dkey that came with '
             f'your dump) against Redump\'s page for the disc: {setup.REDUMP_PAGE}', 4)
    fail('this image is encrypted (as Redump images are) and needs its disc key: the 32 hex digits that came '
         'with your dump (a .dkey file next to the .iso), or the "Disc Key" on Redump\'s page for the disc: '
         f'{setup.REDUMP_PAGE} (Demon\'s Souls {setup.R["name"]}, {setup.R["serial"]}). Give it and run the install again.', 3)


def step_update(src):
    """The game update of the discs that have one (Asia, Japan), as SETUP.bat offers it but without a question:
    installed unless DES_UPDATE=0 says no (remembered in game/.no_update until DES_UPDATE=1)."""
    if not setup.R.get('update'):
        return
    no = os.path.join(setup.GAME, '.no_update')
    want = os.environ.get('DES_UPDATE', '').strip()
    if want == '0':
        with open(no, 'w') as f:
            f.write('DES_UPDATE=0: the disc\'s version 1.00, without its update\n')
    elif want == '1' and os.path.isfile(no):
        os.remove(no)
    args = {'update': os.environ.get('DES_UPDATE_PKG') or None}
    if os.path.isfile(no):
        args['no_update'] = True
        args['no_update_why'] = ('DES_UPDATE=0, or the installer\'s update box unticked' if want == '0'
                                 else 'chosen before, game/.no_update; DES_UPDATE=1 installs it')
    cfg = setup.load_config()
    if src:
        cfg['image'] = src
    setup.step_update(args, cfg, auto=True)


def step_game(src, key):
    usr = os.path.join(setup.USRDIR, 'EBOOT.BIN')
    mark = os.path.join(setup.GAME, '.extracted')
    if os.path.isfile(usr) and os.path.isfile(mark):
        print('  already extracted', flush=True)
        step_update(os.path.abspath(src) if src else None)
        setup.step_item_catalog()   # mod menu item list (docs/NOTES.md fix 254)
        return
    if not src:
        fail('no disc image given (DES_ISO): choose your Demon\'s Souls image (USA BLUS-30443, Europe BLES-00932, '
             'Asia BCAS-20071 or Japan BCJS-30022)')
    src = os.path.abspath(src)
    if not os.path.exists(src):
        fail(f'{src}: not there')
    os.makedirs(setup.GAME, exist_ok=True)
    repair.drop_record(ROOT)
    kind, expected, stream, zinfo = 'folder', None, None, None
    if os.path.isdir(src):
        sfo = os.path.join(src, 'PS3_GAME', 'PARAM.SFO')
        setup.use_release(setup.region.sfo_title_id(open(sfo, 'rb').read()) if os.path.isfile(sfo) else None)
        expected = setup.copy_folder_dump(src)
    else:
        try:
            setup.use_release(iso_extract.title_id(src))
            needs_key, check = iso_extract.probe(src)
        except SystemExit as e:   # iso_extract exits with a message for a non-PS3 image
            fail(str(e))
        k = disc_key(src, key, check) if needs_key else None
        if not needs_key:
            print('  the image is already decrypted, no disc key needed', flush=True)
        print('  extracting all game files (about 8 GB, a few minutes)...', flush=True)
        zinfo = iso_extract.zip_info(src)
        kind = 'zip' if zinfo else 'iso'
        try:
            stream = iso_extract.extract(src, setup.GAME, ['--all'], k,
                                         on_file=lambda done, total, name: setup.progress.progress('game', done, total, 'files'),
                                         hash_stream=os.environ.get('DS_NO_STREAM_HASH') != '1')
        except OSError as e:
            if e.errno == errno.ENOSPC:
                fail('the disk is full: the game files need about 8 GB, and the build more after that. Make room, then run the '
                     'install again (the extraction starts over).')
            fail(f'the game files could not be extracted: {e}')
        except (zipfile.BadZipFile, zlib.error, EOFError) as e:
            fail(f'{src} is damaged ({e}). Copy the image again from the original, then run the install again.')
        expected = stream['sizes']
        print('  restoring the real file names from the disc\'s UDF file system...', flush=True)
        r = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'udf_rename.py'), src, setup.GAME])
        if r.returncode:
            fail('tools/udf_rename.py failed')
    if not os.path.isfile(usr):
        fail('no PS3_GAME/USRDIR/EBOOT.BIN after extraction: is this Demon\'s Souls?')
    ok, why = setup.disc_cleanup.check_extracted(setup.GAME, expected)   # before the marker (see setup.step_game)
    if not ok:
        fail(f'the game files are incomplete: {why}. Check that the disc image (or the dumped folder) is complete, then run '
             'the install again (the extraction starts over).')
    try:
        setup.disc_cleanup.write_phase_a(ROOT, kind=kind, image=src, region_key=setup.REGION,
                                         title_id=setup.R['title_id'], expected_sizes=expected,
                                         key_path=KEY_PATH[0], stream=stream, zip_info=zinfo)
    except OSError as e:
        print(f'  (could not write the install record: {e})', flush=True)
    repair.record_install(ROOT, src, setup.R['title_id'], stream)
    with open(mark, 'w') as f:
        f.write(src + '\n')
    print(f'  game files in {setup.GAME}', flush=True)
    step_update(src)
    setup.step_item_catalog()   # mod menu item list (docs/NOTES.md fix 254)


def step_check_elf(any_ok):
    elf = setup.find_eboot_elf()
    if not elf:
        fail('no game/PS3_GAME/USRDIR/EBOOT.elf')
    with open(elf, 'rb') as f:
        if f.read(4) != b'\x7fELF':
            fail(f'{elf} is not an ELF')
    h = setup.sha256(elf)
    if h == setup.EBOOT_ELF_SHA256:
        print('  EBOOT.elf OK (matches the tested build)', flush=True)
        return
    bin_ = os.path.join(setup.USRDIR, 'EBOOT.BIN')
    other = os.path.isfile(bin_) and setup.sha256(bin_) != setup.EBOOT_BIN_SHA256
    msg = (f'EBOOT.elf is not the tested one (sha256 {h}). This port is made for Demon\'s Souls '
           f'{setup.R["name"]} {setup.R["serial"]} '
           + ('with its update 1.04' if setup.R.get('update_of') else 'version 1.00 as on the disc') + ('; your EBOOT.BIN is a different one too (another region or an update)'
                                            if other else '') + '. The patches will most likely not apply.')
    if any_ok:
        print('WARNING: ' + msg, flush=True)
        return
    fail(msg + ' (DES_ANY_EBOOT=1 continues anyway.)')


def main(argv):
    if not argv:
        print(__doc__)
        return 2
    cmd, rest = argv[0], argv[1:]
    if cmd == 'game':
        key = None
        if '--key' in rest:
            i = rest.index('--key')
            key = rest[i + 1] if i + 1 < len(rest) else None
            del rest[i:i + 2]
        step_game(rest[0] if rest else None, key or None)
    elif cmd == 'items':
        setup.step_item_catalog()
    elif cmd == 'check-elf':
        step_check_elf('--any' in rest)
    elif cmd == 'toolkit':
        setup.step_ps3recomp()
    elif cmd == 'lift':
        if not setup.find_eboot_elf():
            fail('no game/PS3_GAME/USRDIR/EBOOT.elf: run the decrypt step first')
        setup.step_lift()
    elif cmd == 'sync':
        runtime = patch_sync.sync_runtime(setup.PS3RECOMP_COMMIT)
        lifted = patch_sync.sync_lifted(setup.lift_inputs())
        if runtime not in ('current', 'updated') or lifted not in ('current', 'updated'):
            fail('the toolkit or lifted code is incomplete or needs regenerating; '
                 'run mac/rebuild.sh toolkit lift build')
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
