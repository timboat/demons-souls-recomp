"""One-shot setup: your Demon's Souls disc image -> a native Windows build.

Run through SETUP.bat (which makes the Python environment). Every step is skipped when its
output is already there, so after a failure just fix the cause and run SETUP.bat again. After an
update of this repo, steps 3 and 5 re-apply the patches that changed (setup/patch_sync.py).

  1. extract the game files from the disc image          -> game/
     (Asian / Japanese disc: + its official update 1.04, tools/ps3_update.py; --no-update keeps 1.00 and is
      remembered, game/.no_update; --with-update installs it after all)
  2. decrypt EBOOT.BIN (SELF -> ELF), with the PS3 keys   -> game/PS3_GAME/USRDIR/EBOOT.elf
     from RPCS3's public source (RPCS3 itself if that fails and the PC has its Visual C++ runtime)
  3. fetch ps3recomp at the tested commit + our patches   -> deps/ps3recomp
  4. recompile the game's PPU and SPU code to C/C++       -> port/recompiled, port/spu
  5. apply this port's edits to the recompiled code       (patches/lifted-code.patch; Europe -eu, Asia -asia, Japan -japan,
                                                          update 1.04 -asia104 / -japan104)
  6. build DemonsSoulsRecomp.exe                          -> port/build_opt (setup/build.py)
  then setup/cleanup.py deletes what only the setup needed (RPCS3, xwin.exe, downloads, the key file); the compiler
  and what updates need stay (DS_KEEP_SETUP_TOOLS=1: nothing deleted). Nothing is ever installed on the PC.

usage: SETUP.bat [image.iso | image.zip | dumped disc folder] [--key HEX | --key file.dkey]
                 [--rpcs3 path\\to\\rpcs3.exe] [--jobs N] [--update UPDATE.pkg | --no-update | --with-update]

Windows, a fresh copy: it first asks where to install (another folder: the kit is copied there, choose_folder).

On Linux the same steps run from linux/setup.sh or the AppImage (docs/LINUX.md); step 2's fallback
is RPCS3's Linux AppImage and step 6 cross-compiles the Windows exe (setup/build.py).
"""
import glob, hashlib, json, os, shutil, subprocess, sys, threading, urllib.parse, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'setup'))
import build                                                    # noqa: E402
import patch_sync                                               # noqa: E402
import progress                                                 # noqa: E402
import region                                                   # noqa: E402
import runstate                                                 # noqa: E402
import disc_cleanup                                             # noqa: E402  (game/.install_manifest.json)

# Every Python tool this runs (the lifter, patch tools) reads and writes UTF-8, whatever the Windows code page:
# with cp932 (Japanese) or similar the lift died writing an em dash (UnicodeEncodeError).
os.environ.setdefault('PYTHONUTF8', '1')

GAME = os.path.join(ROOT, 'game')
USRDIR = os.path.join(GAME, 'PS3_GAME', 'USRDIR')
PORT = os.path.join(ROOT, 'port')
PS3RECOMP = os.path.join(ROOT, 'deps', 'ps3recomp')
CONFIG = os.path.join(ROOT, 'setup', 'local_config.json')       # remembered paths (git-ignored)

PS3RECOMP_URL = 'https://github.com/sp00nznet/ps3recomp.git'
PS3RECOMP_COMMIT = '4e8f3ca87a3e1d87bb83b8b7e9348fe2685cd514'   # v0.18.0, what the patches are made against
# What to tell you to run: the Linux launchers (linux/setup.sh, the AppImage) set these
SETUP_NAME = os.environ.get('DS_SETUP_NAME') or 'SETUP.bat'
PLAY_HINT = os.environ.get('DS_PLAY_HINT') or 'Double-click DemonsSoulsLauncher.exe to play.'
NO_LAUNCHER_HINT = ('The launcher could not be downloaded. Double-click PLAY.bat to play; BUILD.bat tries the download '
                    'again.')
RPCS3_LINUX_RELEASES = 'https://api.github.com/repos/RPCS3/rpcs3-binaries-linux/releases/latest'
RPCS3_WIN_RELEASES = 'https://api.github.com/repos/RPCS3/rpcs3-binaries-win/releases/latest'
# 7-Zip's own standalone 7zr.exe: unpacks RPCS3's .7z where Windows' tar.exe cannot (Windows 10 and Windows
# 11 before 23H2 ship a tar without LZMA; RPCS3's archive also uses BCJ2, which no pip package reads)
SEVENZR_URL = 'https://github.com/ip7z/7zip/releases/download/26.05/7zr.exe'
SEVENZR_SHA256 = '9bf582b894dfa665f852d7e9112b02290a1c303c2d95a21fcdc41ffcb03143b7'
VCRT_MIN = (14, 40)   # RPCS3's Windows builds are made with Visual C++ 14.5x; its runtime must not be older

# The release (USA BLUS-30443, Europe BLES-00932, Asia BCAS-20071 or Japan BCJS-30022, setup/region.py) decides the EBOOT hashes, the lift settings,
# the SPURS job offsets, Redump's page for the disc (its "Disc Key" line is the key an encrypted Redump image
# needs; opened for the player when there is no .dkey, the key itself is never part of this kit) and which
# patch carries the port's edits to the recompiled code. Read from the game's PARAM.SFO; the US one until
# there is a game folder.
REGION = R = EBOOT_BIN_SHA256 = EBOOT_ELF_SHA256 = SPURS_JOBS = LIFT_ARGS = REDUMP_PAGE = LIFTED_PATCH = None


def set_region(key):
    global REGION, R, EBOOT_BIN_SHA256, EBOOT_ELF_SHA256, SPURS_JOBS, LIFT_ARGS, REDUMP_PAGE, LIFTED_PATCH
    REGION, R = key, region.REGIONS[key]
    EBOOT_BIN_SHA256, EBOOT_ELF_SHA256 = R['eboot_bin_sha256'], R['eboot_elf_sha256']
    SPURS_JOBS, LIFT_ARGS, REDUMP_PAGE = R['spurs_jobs'], R['lift_args'], R['redump_page']
    LIFTED_PATCH = R['lifted_patch']
    patch_sync.LIFTED_PATCH = os.path.join(ROOT, 'patches', LIFTED_PATCH)


set_region(region.current(ROOT)[0])


def say(msg=''):
    print(msg, flush=True)


LIFT_ONLY = False   # android/termux_build.sh numbers its own steps: these go unnumbered under it


def step(n, msg):
    say(f'\n--- {msg}' if LIFT_ONLY else f'\n=== [{n}/6] {msg}')


def fail(msg, code='internal', **extra):
    """ERROR: msg, exit 1 (as always); with the launcher also the protocol's error event with its code."""
    progress.fail(code, msg, **extra)


def ask(prompt, code='internal', **extra):
    """A question in the console. Under the launcher (DS_GUI=1) nothing may wait for an answer: every question
    has an option (run.py) or fails with its code instead (setup/tests/test_no_prompts.py)."""
    if progress.gui():
        fail(f'the setup needed an answer it cannot ask under the launcher: {prompt.strip()}', code, **extra)
    if os.environ.get('DS_ASSUME_YES') == '1' and '[Y/n]' in prompt:   # tests: take the default
        say(prompt + '(yes: DS_ASSUME_YES)')
        return ''
    try:
        t = input(prompt).strip().strip('"')
    except EOFError:
        fail(f'no answer (input closed) -- run {SETUP_NAME} in a console window')
    if os.name != 'nt':   # what Linux terminals paste for a dropped file: 'quoted', file://, a\ b
        t = t.strip("'")
        if t.startswith('file://'):
            t = urllib.parse.unquote(t[7:])
        if not os.path.exists(t) and '\\' in t and os.path.exists(t.replace('\\', '')):
            t = t.replace('\\', '')
    return t


def pick_file(title, filters):
    """A file dialog on a Linux desktop (zenity or kdialog, whichever is there; a Steam Deck in desktop
    mode has kdialog). None when there is none or it was cancelled -- then the path is typed."""
    if os.name == 'nt' or not (os.environ.get('DISPLAY') or os.environ.get('WAYLAND_DISPLAY')):
        return None
    pats = ' '.join(f'*.{e} *.{e.upper()}' for e in filters)
    for cmd in (['zenity', '--file-selection', f'--title={title}', f'--file-filter={title} | {pats}',
                 '--file-filter=All files | *'],
                ['kdialog', '--title', title, '--getopenfilename', os.path.expanduser('~'), f'{title} ({pats})']):
        if shutil.which(cmd[0]):
            try:
                r = subprocess.run(cmd, capture_output=True, text=True, timeout=1800)
            except (OSError, subprocess.TimeoutExpired):
                continue
            p = r.stdout.strip()
            return p if r.returncode == 0 and os.path.isfile(p) else None
    return None


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def load_config():
    try:
        return json.load(open(CONFIG))
    except (OSError, ValueError):
        return {}


def save_config(cfg):
    json.dump(cfg, open(CONFIG, 'w'), indent=2)


def run(cmd, cwd=None, log=None, code='internal', watch=None):
    """Run a tool; its failure is fail(code). The launcher's Cancel stops it (and what it started); watch() is
    called twice a second meanwhile (progress events)."""
    say('  > ' + ' '.join(os.path.basename(c) if i == 0 else c for i, c in enumerate(cmd)))
    build.cpu_ramp()   # the lift's workers start on a few cores, all of them a few seconds later
    f = open(log, 'w') if log else None
    try:
        try:
            p = subprocess.Popen(cmd, cwd=cwd, stdout=f, stderr=subprocess.STDOUT if f else None,
                                 stdin=subprocess.DEVNULL if progress.gui() else None)
        except OSError as e:
            if build.blocked(e, cmd[0]):
                sys.exit(1)
            fail(f'could not run {cmd[0]}: {e}', code)
        rc = build.wait_cancellable(p, watch)
    finally:
        if f:
            f.close()
    if rc:
        if log:
            tail = ''
            try:
                with open(log, encoding='utf-8', errors='replace') as lf:
                    tail = lf.read()[-4000:]
            except OSError:
                pass
            c = progress.classify_text(tail) if progress.classify_text(tail) == 'disk_space' else code
            fail(f'{os.path.basename(cmd[1] if cmd[0] == sys.executable else cmd[0])} failed -- see {log}', c, log=log)
        fail('command failed: ' + ' '.join(cmd), code)


def find_eboot_elf():
    for n in ('EBOOT.elf', 'EBOOT.ELF'):
        p = os.path.join(USRDIR, n)
        if os.path.isfile(p):
            return p
    return None


# --- 1. game files -----------------------------------------------------------------------------

def get_image(args, cfg):
    if os.environ.get('DS_IMAGE_FORBIDDEN') == '1':   # disc_cleanup.verify: nothing may need the image any more
        raise RuntimeError('get_image() called while DS_IMAGE_FORBIDDEN=1')
    src = args.get('image') or cfg.get('image')
    if progress.gui() and (not src or not os.path.exists(src)):
        fail(f'the disc image is not there: {src}' if src else 'no disc image was given', 'image_missing',
             image=src or None)
    if not src or not os.path.exists(src):
        say('  Pick your Demon\'s Souls disc image (USA BLUS-30443, Europe BLES-00932, Asia BCAS-20071 or Japan BCJS-30022; .iso or Redump .zip)...')
        src = pick_file("Demon's Souls disc image", ('iso', 'zip')) or src
    while not src or not os.path.exists(src):
        if src:
            say(f'  not found: {src}')
        say('  Drag your Demon\'s Souls (USA BLUS-30443, Europe BLES-00932, Asia BCAS-20071 or Japan BCJS-30022) disc image -- .iso, a Redump .zip,')
        say('  or a dumped disc folder that has PS3_GAME in it -- into this window and press Enter:')
        src = ask('  > ', 'image_missing')
    return os.path.abspath(src)


def copy_folder_dump(src):
    if os.path.isdir(os.path.join(src, 'PS3_GAME')):
        base = src
    else:
        fail(f'{src} has no PS3_GAME folder', 'image_unreadable')
    say(f'  copying the game files from {base} (hard links where possible)')
    total = sum(len(fs) for d, _, fs in os.walk(base)
                if os.path.relpath(d, base).split(os.sep)[0] != 'PS3_UPDATE')
    n = seen = 0
    sizes = []
    for d, _, fs in os.walk(base):
        rel = os.path.relpath(d, base)
        if rel.split(os.sep)[0] == 'PS3_UPDATE':
            continue
        os.makedirs(os.path.join(GAME, rel), exist_ok=True)
        for f in fs:
            seen += 1
            progress.progress('game', seen, total, 'files')
            progress.check_cancel()
            s, t = os.path.join(d, f), os.path.join(GAME, rel, f)
            sizes.append(os.path.getsize(s))
            if os.path.exists(t) and os.path.getsize(t) == sizes[-1]:   # (a copy cut short by a crash is made again)
                continue
            if os.path.exists(t):
                os.remove(t)
            try:
                os.link(s, t)
            except OSError:
                shutil.copy2(s, t)
            n += 1
    say(f'  {n} files')
    return sizes


def disc_key(args, image, needs_key, check):
    return disc_key_ex(args, image, needs_key, check)[0]


def disc_key_ex(args, image, needs_key, check):
    """disc_key() and where the key came from: (key, the key file that matched or None). The install manifest records
    that file (and only that one) so that the offer to delete it never names another .dkey in the folder."""
    if not needs_key:
        say('  image is already decrypted, no disc key needed')
        return None, None
    import iso_extract
    cands = []
    if args.get('key'):
        cands.append(args['key'])
    stem = os.path.splitext(image)[0]
    for ext in ('.dkey', '.key', '.txt'):
        if os.path.isfile(stem + ext):
            cands.append(stem + ext)
    d = os.path.dirname(image)
    cands += [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.lower().endswith('.dkey')]
    # the launcher's "Remember the key" (setup_remember_key): game.dkey in this folder
    if os.path.isfile(os.path.join(ROOT, 'game.dkey')):
        cands.append(os.path.join(ROOT, 'game.dkey'))
    for c in cands:
        try:
            k = iso_extract.parse_key(c)
        except (ValueError, OSError):
            continue
        if check(k):
            say(f'  disc key OK ({os.path.basename(c) if os.path.isfile(c) else "from --key"})')
            return k, (os.path.abspath(c) if os.path.isfile(c) else None)
    if progress.gui():   # the launcher asks for the key on its own screen (DS_DISC_KEY), never here
        if args.get('key'):
            fail('that disc key does not decrypt this disc image', 'disc_key_wrong', page=REDUMP_PAGE,
                 serial=R['serial'])
        fail(f'this image is encrypted and needs its disc key (a .dkey file next to it, or the "Disc Key" on '
             f'{REDUMP_PAGE})', 'disc_key_missing', page=REDUMP_PAGE, serial=R['serial'])
    say('  This image is encrypted (as Redump images are) and needs its disc key: the 32 hex digits')
    say('  that came with your dump (a .dkey file next to the .iso), or the "Disc Key" on the Redump')
    say(f'  page for your disc: {REDUMP_PAGE} (Demon\'s Souls {R["name"]}, {R["serial"]}, version 01.00).')
    if os.environ.get('DS_NO_BROWSER') != '1':
        try:
            import webbrowser
            if webbrowser.open(REDUMP_PAGE):
                say('  That page is now open in your browser: copy the long code on its "Disc Key" line and')
                say('  paste it here with Ctrl+V.')
        except Exception:
            pass
    while True:
        t = ask('  Disc key (or drag the .dkey file here): ', 'disc_key_missing')
        try:
            k = iso_extract.parse_key(t)
        except (ValueError, OSError) as e:
            say(f'  {e}'); continue
        if check(k):
            return k, (os.path.abspath(t) if os.path.isfile(t) else None)
        say('  That key does not decrypt this disc. Check it and try again.')


def use_release(title_id):
    key = region.from_title_id(title_id)
    if key:
        set_region(key)
        say(f'  Demon\'s Souls {R["name"]} ({R["serial"]})')
    elif progress.gui():
        fail(f'this is not a Demon\'s Souls disc this port supports: {title_id or "not recognised"}',
             'not_demons_souls', title_id=title_id)
    else:
        set_region(region.DEFAULT)
        say(f'  WARNING: this disc is {title_id or "not recognised"}; this port supports Demon\'s Souls USA'
            ' (BLUS-30443), Europe (BLES-00932), Asia (BCAS-20071) and Japan (BCJS-30022). Going on as for the USA disc.')


def update_dirs(cfg):
    """Where a downloaded update .pkg may be: next to the disc image, this folder, updates/, Downloads (and their
    sub-folders named after the disc, as rusty-psn makes them)."""
    tid = R['title_id']
    dirs = [os.path.dirname(cfg['image']) if cfg.get('image') else None, ROOT, os.path.join(ROOT, 'updates'),
            os.path.join(os.path.expanduser('~'), 'Downloads')]
    out = []
    for d in dirs:
        if d and os.path.isdir(d):
            out.append(d)
            try:
                out += [os.path.join(d, s) for s in sorted(os.listdir(d))
                        if tid in s.upper() and os.path.isdir(os.path.join(d, s))]
            except OSError:
                pass
    return out


def step_update(args, cfg, auto=False):
    """1b. The Asian and Japanese discs: their official update 1.04 over the disc files (tools/ps3_update.py).
    It is what those players have on a PS3 (and need for its fixes); its code is the USA build's, so it gets the
    USA edits. --no-update (or DS_NO_UPDATE=1) keeps the disc's 1.00, as before. auto: asks nothing and downloads
    the update when it is not found (mac/setup_steps.py: the Mac and native Linux installs ask no questions)."""
    upd = R.get('update')
    if not upd:
        return
    # the launcher's switch, on by default: never a question. Not in a dry run (setup/disc_cleanup.py sets
    # DS_NO_UPDATE=1), which must not delete the player's game/.no_update ("keep 1.00")
    if progress.gui() and not args.get('no_update') and os.environ.get('DS_NO_UPDATE') != '1':
        args = dict(args, with_update=True)
    if region.with_update(REGION, GAME) == upd:
        set_region(upd)
        say(f'  game update 1.04 installed (Demon\'s Souls {R["name"]})')
        return
    no = os.path.join(GAME, '.no_update')   # the player chose 1.00 (remembered; mac/setup_steps.py too)
    if args.get('with_update') and os.path.isfile(no):
        os.remove(no)
    if args.get('no_update') and not os.path.isfile(no) and not auto:
        keep_100(no)
    if os.path.isfile(no) and not args.get('no_update'):
        args = dict(args, no_update=True, no_update_why=f'you chose 1.00 before; {SETUP_NAME} --with-update installs it')
    if args.get('no_update') or os.environ.get('DS_NO_UPDATE') == '1':
        say('  game update 1.04: not installed (' + (args.get('no_update_why') or '--no-update')
            + '); the disc\'s version 1.00 is built')
        return
    import ps3_update
    tid = R['title_id']
    pkg = args.get('update') or cfg.get('update')
    if pkg and not os.path.isfile(pkg):
        pkg = None
    if not pkg:
        pkg = ps3_update.find(tid, update_dirs(cfg))
    if not pkg:
        say(f'  Demon\'s Souls {R["name"]} has an official update, version 1.04 (48 MB), that players of this disc')
        say('  use (a PS3 installs it when the disc goes in). Sony still serves it to anyone from its update server;')
        say('  it only works with the disc. This port builds the updated game when it is there.')
        if auto or args.get('with_update'):   # --with-update: the player said yes already (BUILD.bat's question)
            say('  downloading it from Sony\'s update server...')
        elif ask('  Download the update from Sony\'s update server now? [Y/n] ').lower() == 'n':
            keep_100(no)
            say(f'  Going on with the disc\'s version 1.00 (remembered: {SETUP_NAME} --with-update installs the update'
                ' later).')
            return
        try:
            pkg = ps3_update.download(tid, os.path.join(ROOT, 'updates'))
        except ps3_update.UpdateError as e:
            if progress.gui():
                c = progress.classify_text(str(e)) or 'update_missing'
                fail(f'the official update 1.04 could not be downloaded from Sony\'s update server: {e}',
                     'network' if c == 'update_missing' and 'could not download' in str(e) else c,
                     host=progress.host_of(ps3_update.UPDATES[tid]['url']))
            say(f'  {e}')
            say(f'  Going on with the disc\'s version 1.00. Run {SETUP_NAME} again to try the update again, or put')
            say('  the update\'s .pkg in the updates folder yourself (rusty-psn downloads it, for example).')
            return
    cfg['update'] = os.path.abspath(pkg); save_config(cfg)
    keys = fetch_update_keys()
    if not keys:
        if progress.gui():
            fail('the keys for the update could not be downloaded', 'network', host='raw.githubusercontent.com')
        say('  Going on with the disc\'s version 1.00 (no keys for the update).')
        return
    say(f'  installing update 1.04 from {os.path.basename(pkg)}...')
    try:
        ps3_update.install(pkg, GAME, keys)
    except ps3_update.UpdateError as e:
        fail(f'the update could not be installed: {e}', 'update_missing')
    set_region(upd)
    say(f'  Demon\'s Souls {R["name"]}')
    # The PC Remaster mod's copy (hard links to game/) still has the disc's files: link it to the updated ones.
    # The boss rush and co-op copies rebuild on their own (their stamps hold game/.update).
    if os.path.isfile(os.path.join(ROOT, 'game_remaster', 'REMASTER_INSTALLED.txt')):
        import install_remaster
        n, _, k = install_remaster.refresh(ROOT)
        say(f'  game_remaster (PC Remaster mod): {n} files now the updated game\'s, the mod\'s {k} kept')


def keep_100(no):
    """Remember that the player keeps the disc's 1.00: not asked again (game/.no_update, as on the Mac / Linux)."""
    try:
        with open(no, 'w', encoding='utf-8') as f:
            f.write('The disc\'s version 1.00 is kept: the official update 1.04 is not installed. '
                    'SETUP.bat --with-update (DES_UPDATE=1 on the Mac / native Linux) installs it.\n')
    except OSError:
        pass


def offer_update():
    """BUILD.bat, before it builds: an Asian / Japanese setup made before the update support still has the disc's
    1.00. Asks once whether to install update 1.04 (a "no" is remembered). Exit code 3: yes, BUILD.bat runs the
    setup then (it installs the update, decrypts the new EBOOT, recompiles and builds); 0: build as before."""
    upd = R.get('update')
    if not upd or not sys.stdin or not sys.stdin.isatty() or os.environ.get('DS_ASSUME_YES') == '1':
        return 0
    no = os.path.join(GAME, '.no_update')
    if (region.with_update(REGION, GAME) == upd or os.path.isfile(no) or os.environ.get('DS_NO_UPDATE') == '1'
            or not os.path.isfile(os.path.join(GAME, '.extracted'))):
        return 0
    say(f'Demon\'s Souls {R["name"]}: this disc has an official update, version 1.04, that the port supports now.')
    say('  Its players have it on a PS3, and co-op works on it. Installing it downloads 48 MB from Sony\'s update')
    say('  server, then recompiles and builds the updated game (about as long as the first setup).')
    say('  Your saves stay as they are.')
    try:
        a = ask('  Install update 1.04 now? [Y/n] ')
    except SystemExit:   # no answer (input closed; NUL counts as a console on Windows): build as before
        return 0
    if a.lower() == 'n':
        keep_100(no)
        say(f'  Keeping 1.00 (not asked again; {SETUP_NAME} --with-update installs it later).\n')
        return 0
    return 3


FETCH_KEYS_LIMIT = 1500   # seconds, a backstop only: fetch_keys.py times out and retries by itself


def run_fetch_keys():
    """Runs tools/fetch_keys.py and shows its progress as it comes (docs/NOTES.md fix 334).
    (exit code, stdout, stderr)."""
    p = subprocess.Popen([sys.executable, os.path.join(ROOT, 'tools', 'fetch_keys.py')], stdin=subprocess.DEVNULL,
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors='replace')
    err = []
    with p:   # closes the pipes
        late = threading.Timer(FETCH_KEYS_LIMIT, p.kill)
        late.start()
        try:
            for line in p.stderr:
                err.append(line)
                if not line.startswith('error:'):   # the caller says that one
                    say(line.rstrip())
            out = p.stdout.read()
            p.wait()
        finally:
            late.cancel()
            if p.poll() is None:
                p.kill()
    return p.returncode, out, ''.join(err)


def fetch_update_keys():
    """The key file with the update keys (tools/fetch_keys.py; fetched again if it is from before the update
    support). Its path, or None."""
    try:
        code, out, err = run_fetch_keys()
    except OSError as e:
        say(f'  could not get the keys ({e})')
        return None
    keys = out.strip().splitlines()[-1] if code == 0 and out.strip() else ''
    if not keys or not os.path.isfile(keys):
        say('  could not get the keys (' + (err.strip().splitlines() or ['no output'])[-1] + ')')
        return None
    runstate.save_state(ROOT, keys_file=keys)   # outside this folder: setup/cleanup.py deletes it from here
    return keys


# --- MOD MENU ITEM LIST (opt-in DES_MODMENU=1; docs/NOTES.md fix 254) -------------------------------------
def step_item_catalog():
    """Builds gamedata/modmenu/items.tsv, the mod menu's item list, from the player's own game files
    (tools/make_item_catalog.py; nothing of the game goes into the repo). Runs after the game files are in place, at
    setup and at every update (BUILD.bat's --offer-update path runs it through refresh_item_catalog when the list is missing or stale). A failure is only a warning: the menu then shows no items
    page, the game and the build are not affected. By hand: python tools/make_item_catalog.py"""
    try:
        r = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'make_item_catalog.py'), '--game', GAME,
                            '--gamedata', os.environ.get('PS3_GAMEDATA_ROOT') or os.path.join(ROOT, 'gamedata')],
                           capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=300)
        out = (r.stdout + r.stderr).strip()
    except Exception as e:   # no tool, no Python, timeout: a warning, never a failed setup
        r, out = None, str(e)
    if r is None or r.returncode:
        say('  WARNING: the mod menu item list was not made (' + (out.splitlines() or ['?'])[-1] + '); the game is not affected.')
    elif out:
        say('  ' + out.splitlines()[0])


def refresh_item_catalog():
    """BUILD.bat's --offer-update path: makes items.tsv when the game files are extracted and the list is missing or older
    than the tool (BUILD.bat never runs step_game unless the 1.04 update is chosen). Never fails the build."""
    try:
        if not os.path.isfile(os.path.join(GAME, '.extracted')):
            return
        tsv = os.path.join(os.environ.get('PS3_GAMEDATA_ROOT') or os.path.join(ROOT, 'gamedata'), 'modmenu', 'items.tsv')
        tool = os.path.join(ROOT, 'tools', 'make_item_catalog.py')
        if os.path.isfile(tsv) and os.path.getmtime(tsv) >= os.path.getmtime(tool):
            return
        step_item_catalog()
    except Exception:
        pass


def step_game(args, cfg):
    step(1, 'game files')
    import repair
    extracted = os.path.isfile(os.path.join(GAME, '.extracted'))
    if extracted and not os.path.isfile(os.path.join(USRDIR, 'EBOOT.BIN')) and repair.has_record(ROOT):
        # a damaged install: only the bad files are replaced. A full extraction would also undo update 1.04
        say('  EBOOT.BIN is missing: repairing the game files')
        repair.repair_from_setup(args, cfg)
    if extracted and os.path.isfile(os.path.join(USRDIR, 'EBOOT.BIN')):
        say('  already extracted')
        step_update(args, cfg)
        repair.warn_if_damaged(ROOT)
        step_item_catalog()
        return
    image = get_image(args, cfg)
    cfg['image'] = image; save_config(cfg)
    repair.drop_record(ROOT)   # it describes the files that are about to be written over
    kind, expected, key_path, stream, zinfo = 'folder', None, None, None, None
    if os.path.isdir(image):
        sfo = os.path.join(image, 'PS3_GAME', 'PARAM.SFO')
        use_release(region.sfo_title_id(open(sfo, 'rb').read()) if os.path.isfile(sfo) else None)
        expected = copy_folder_dump(image)
    else:
        import iso_extract
        try:
            use_release(iso_extract.title_id(image))
            needs_key, check = iso_extract.probe(image)
        except SystemExit as e:   # iso_extract says what is wrong and exits
            if e.code in (0, None, 1, 2) and progress.error_sent():
                raise
            fail(f'the disc image cannot be read: {e.code if isinstance(e.code, str) else image}', 'image_unreadable')
        except (OSError, ValueError, IndexError, KeyError) as e:
            if progress.classify(e)[0] == 'disk_space':
                raise
            fail(f'the disc image cannot be read ({e})', 'image_unreadable')
        key, key_path = disc_key_ex(args, image, needs_key, check)
        say('  extracting all game files (about 8 GB, a few minutes)...')
        zinfo = iso_extract.zip_info(image)
        kind = 'zip' if zinfo else 'iso'

        def each(done, total, name):
            progress.progress('game', done, total, 'files')
            progress.check_cancel()
        stream = iso_extract.extract(image, GAME, ['--all'], key, on_file=each,
                                     hash_stream=os.environ.get('DS_NO_STREAM_HASH') != '1')
        expected = stream['sizes']
        say('  restoring the real file names from the disc\'s UDF file system...')
        run([sys.executable, os.path.join(ROOT, 'tools', 'udf_rename.py'), image, GAME], code='image_unreadable')
    if not os.path.isfile(os.path.join(USRDIR, 'EBOOT.BIN')):
        fail('no PS3_GAME/USRDIR/EBOOT.BIN after extraction', 'image_unreadable')
    ok, why = disc_cleanup.check_extracted(GAME, expected)   # before the marker: an incomplete tree is never kept
    if not ok:
        fail(f'the game files are incomplete: {why}. Check that the disc image (or the dumped folder) is complete, then run '
             'the setup again (the extraction starts over).',
             'image_unreadable')
    try:   # what was installed from which file (the one-line .extracted below stays as the Mac launcher reads it)
        disc_cleanup.write_phase_a(ROOT, kind=kind, image=image, region_key=REGION, title_id=R['title_id'],
                                   expected_sizes=expected, key_path=key_path, stream=stream, zip_info=zinfo)
    except OSError as e:
        say(f'  (could not write the install record: {e})')
    repair.record_install(ROOT, image, R['title_id'], stream)
    open(os.path.join(GAME, '.extracted'), 'w').write(image + '\n')
    step_update(args, cfg)
    step_item_catalog()


# --- 2. EBOOT.BIN -> EBOOT.elf -----------------------------------------------------------------

def find_rpcs3(args, cfg):
    """rpcs3.exe on Windows; on Linux the rpcs3 command or RPCS3's AppImage (in deps/rpcs3,
    ~/Applications or ~/Downloads, where people keep AppImages)."""
    cands = [args.get('rpcs3'), os.environ.get('RPCS3'), cfg.get('rpcs3')]
    if os.name == 'nt':
        cands.append(os.path.join(ROOT, 'deps', 'rpcs3', 'rpcs3.exe'))
    else:
        for d in (os.path.join(ROOT, 'deps', 'rpcs3'), '~/Applications', '~/Downloads'):
            cands += sorted(glob.glob(os.path.join(os.path.expanduser(d), '[Rr][Pp][Cc][Ss]3*.AppImage')),
                            reverse=True)
    cands.append(shutil.which('rpcs3'))
    for c in cands:
        if c and os.path.isdir(c):
            inner = [os.path.join(c, 'rpcs3.exe' if os.name == 'nt' else 'rpcs3')]
            inner += sorted(glob.glob(os.path.join(c, '*.AppImage')), reverse=True)
            c = next((i for i in inner if os.path.isfile(i)), None)
        if c and os.path.isfile(c):
            return os.path.abspath(c)
    return None


def download_rpcs3_windows():
    """Windows: the newest RPCS3 build from RPCS3's own GitHub releases (checked against the sha256 they
    publish), unpacked into deps/rpcs3 by Windows' own tar.exe (it reads .7z)."""
    try:
        rel = json.load(urllib.request.urlopen(RPCS3_WIN_RELEASES, timeout=60))
        a = next(a for a in rel['assets'] if a['name'].endswith('_win64_msvc.7z'))
        want = urllib.request.urlopen(a['browser_download_url'] + '.sha256', timeout=60).read().decode().split()[0].lower()
    except (OSError, ValueError, KeyError, StopIteration, IndexError) as e:
        say(f'  could not look up the RPCS3 download ({e})')
        return None
    d = os.path.join(ROOT, 'deps', 'rpcs3')
    os.makedirs(d, exist_ok=True)
    arc = os.path.join(ROOT, 'deps', a['name'])
    say(f'  downloading {a["name"]} ({a["size"] >> 20} MB) from {a["browser_download_url"]}')
    h = hashlib.sha256()
    try:
        with urllib.request.urlopen(a['browser_download_url'], timeout=120) as r, open(arc, 'wb') as f:
            while True:
                b = r.read(1 << 20)
                if not b:
                    break
                h.update(b)
                f.write(b)
    except OSError as e:
        say(f'  download failed: {e}')
        return None
    try:
        if h.hexdigest() != want:
            say('  the RPCS3 download does not match its checksum; not using it')
            return None
        tar = os.path.join(sysdir(), 'tar.exe')
        if os.environ.get('DS_TEST_NO_TAR') == '1':   # tests: as on Windows 10, whose tar cannot read RPCS3's .7z
            tar = ''
        if not (tar and os.path.isfile(tar) and subprocess.run([tar, '-xf', arc, '-C', d], stderr=subprocess.DEVNULL).returncode == 0):
            say('  Windows\' own tar cannot unpack it here (no LZMA before Windows 11 23H2): using 7-Zip\'s 7zr.exe')
            z = os.path.join(ROOT, 'deps', '7zr.exe')
            try:
                data = urllib.request.urlopen(SEVENZR_URL, timeout=120).read()
            except OSError as e:
                say(f'  downloading 7zr.exe failed: {e}')
                return None
            if hashlib.sha256(data).hexdigest() != SEVENZR_SHA256:
                say('  7zr.exe does not match its checksum; not using it')
                return None
            with open(z, 'wb') as f:
                f.write(data)
            if subprocess.run([z, 'x', arc, '-o' + d, '-y'], stdout=subprocess.DEVNULL).returncode:
                say(f'  could not unpack {a["name"]}')
                return None
    finally:
        os.remove(arc)
    exe = os.path.join(d, 'rpcs3.exe')
    return exe if os.path.isfile(exe) else None


def sysdir():
    """The 64-bit System32 (a 32-bit Python sees SysWOW64 there; Sysnative is the real one)."""
    w = os.environ.get('SystemRoot', r'C:\Windows')
    n = os.path.join(w, 'Sysnative')
    return n if os.path.isdir(n) else os.path.join(w, 'System32')


def file_version(p):
    """(major, minor) of a Windows file's version resource, or None."""
    try:
        import ctypes
        from ctypes import wintypes
        v = ctypes.windll.version
        size = v.GetFileVersionInfoSizeW(p, None)
        if not size:
            return None
        buf = ctypes.create_string_buffer(size)
        if not v.GetFileVersionInfoW(p, 0, size, buf):
            return None
        ptr, n = ctypes.c_void_p(), wintypes.UINT()
        if not v.VerQueryValueW(buf, '\\', ctypes.byref(ptr), ctypes.byref(n)):
            return None
        ffi = ctypes.cast(ptr, ctypes.POINTER(wintypes.DWORD * 4)).contents   # VS_FIXEDFILEINFO
        return ffi[2] >> 16, ffi[2] & 0xFFFF
    except (OSError, AttributeError, ValueError):
        return None


def vc_versions():
    names = ('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll')
    return [file_version(os.path.join(sysdir(), n)) if os.path.isfile(os.path.join(sysdir(), n)) else None for n in names]


def vc_current():
    if os.environ.get('DS_TEST_NO_VCRT') == '1':   # tests: act as if the runtime were missing
        return False
    return all(v is not None and v >= VCRT_MIN for v in vc_versions())


def vc_runtime_ok(who='RPCS3'):
    """RPCS3's Windows build needs a recent Microsoft Visual C++ runtime (MSVCP140.dll and friends) in System32, which
    most PCs have from games and other programs. The setup installs nothing on the PC (NOTES fix 242), so without
    it RPCS3 is not used: the key route (decrypt_without_rpcs3) is the normal one, and the player can decrypt by
    hand. (xwin.exe gets its one DLL next to it instead: build.py xwin_vcruntime.)"""
    if vc_current():
        return True
    have = vc_versions()[0]
    say(f'  {who} needs the Microsoft Visual C++ runtime ' +
        (f'{VCRT_MIN[0]}.{VCRT_MIN[1]} or newer (this PC has {have[0]}.{have[1]}).' if have else 'which is not installed on this PC.'))
    say('  The setup installs nothing on your PC, so it is not used here.')
    return False


def download_rpcs3():
    """Linux: the newest RPCS3 AppImage from RPCS3's own GitHub releases -> deps/rpcs3."""
    try:
        rel = json.load(urllib.request.urlopen(RPCS3_LINUX_RELEASES, timeout=60))
        a = next(a for a in rel['assets'] if a['name'].endswith('_linux64.AppImage'))
    except (OSError, ValueError, KeyError, StopIteration) as e:
        say(f'  could not look up the RPCS3 download ({e})')
        return None
    out = os.path.join(ROOT, 'deps', 'rpcs3', a['name'])
    os.makedirs(os.path.dirname(out), exist_ok=True)
    say(f'  downloading {a["name"]} ({a["size"] >> 20} MB) from {a["browser_download_url"]}')
    try:
        with urllib.request.urlopen(a['browser_download_url'], timeout=120) as r, open(out + '.part', 'wb') as f:
            shutil.copyfileobj(r, f, 1 << 20)
    except OSError as e:
        say(f'  download failed: {e}')
        return None
    os.replace(out + '.part', out)
    os.chmod(out, 0o755)
    return out


def decrypt_without_rpcs3(eboot, tested_bin):
    """EBOOT.BIN -> EBOOT.elf in Python (docs/NOTES.md fix 97): tools/fetch_keys.py downloads the PS3's application
    keys from RPCS3's public source (one file at a pinned commit, checked against its SHA-256) into a private file
    outside this folder, and tools/decrypt_self.py decrypts with them -- byte-identical to rpcs3 --decrypt. No
    emulator download, no Vulkan driver, no administrator problems. False: use RPCS3 as before."""
    global DECRYPT_WHY
    fetch = os.path.join(ROOT, 'tools', 'fetch_keys.py')
    dec = os.path.join(ROOT, 'tools', 'decrypt_self.py')
    if not (os.path.isfile(fetch) and os.path.isfile(dec)):
        DECRYPT_WHY = 'internal'
        return False
    say('  The game\'s EBOOT.BIN is a signed+encrypted PS3 executable (SELF). It is decrypted with the PS3\'s')
    say('  application keys, which RPCS3 (the PS3 emulator, open source) publishes in its source code.')
    # under the launcher this download is listed on its Ready screen before Install: no question
    if not progress.gui() and ask('  Download that key file from RPCS3\'s GitHub now (one small file, checked against its SHA-256;'
                                  ' the keys go to a private file outside this folder)? [Y/n] ').lower() == 'n':
        DECRYPT_WHY = 'declined'
        return False
    then = '' if LIFT_ONLY else '; using RPCS3 instead'   # RPCS3 does not run in Termux
    try:
        code, stdout, err = run_fetch_keys()
    except OSError as e:
        say(f'  could not get the keys ({e}){then}')
        DECRYPT_WHY = 'network'
        return False
    keys = stdout.strip().splitlines()[-1] if code == 0 and stdout.strip() else ''
    if not keys or not os.path.isfile(keys):
        say('  could not get the keys (' + (err.strip().splitlines() or ['no output'])[-1] + ')' + then)
        DECRYPT_WHY = progress.classify_text(err) or 'network'
        return False
    runstate.save_state(ROOT, keys_file=keys)   # outside this folder: setup/cleanup.py deletes it from here
    out = os.path.join(USRDIR, 'EBOOT.elf')
    try:
        r = subprocess.run([sys.executable, dec, eboot, '-o', out, '--keys', keys], capture_output=True, text=True,
                           timeout=300, stdin=subprocess.DEVNULL)
    except (OSError, subprocess.TimeoutExpired) as e:
        r = None
        say(f'  the decrypt did not run ({e})')
    if not r or r.returncode or not os.path.isfile(out):
        if r is not None:
            say('  the decrypt failed (' + ((r.stderr or r.stdout).strip().splitlines() or ['no output'])[-1] + ')')
        if os.path.isfile(out):
            os.remove(out)
        if not LIFT_ONLY:
            say('  using RPCS3 instead')
        DECRYPT_WHY = 'decrypt'
        return False
    if tested_bin and sha256(out) != EBOOT_ELF_SHA256:   # the tested EBOOT.BIN must give the tested EBOOT.elf
        os.remove(out)
        say(f'  the decrypted EBOOT.elf is not the expected one{then}')
        DECRYPT_WHY = 'mismatch'
        return False
    say('  decrypted without RPCS3')
    return True


DECRYPT_WHY = None   # why decrypt_without_rpcs3 gave up: network, tls, decrypt, mismatch, declined, internal


def decrypt_failed_gui(eboot):
    """Under the launcher the key route is the only one (RPCS3 would need a console and maybe the Visual C++
    runtime): its failure is the error, with the code that says why."""
    why = DECRYPT_WHY or 'decrypt'
    if why in ('network', 'tls'):
        fail('the PS3 keys could not be downloaded from RPCS3\'s GitHub', why, host='raw.githubusercontent.com')
    if why == 'mismatch':
        fail('EBOOT.BIN decrypted to an EBOOT.elf that is not the tested one', 'eboot_hash')
    if not vc_current():
        fail('EBOOT.BIN could not be decrypted with the keys, and RPCS3 (the other way) needs the Microsoft Visual '
             'C++ runtime, which is not installed and which the setup does not install', 'rpcs3_needs_runtime')
    fail(f'EBOOT.BIN could not be decrypted ({eboot})', 'eboot_hash')


def decrypt_failed_android():
    """android/termux_build.sh: the key route is the only one (no RPCS3 on Android), so say what can be done there."""
    why = DECRYPT_WHY or 'decrypt'
    elf = os.path.join(os.path.realpath(USRDIR), 'EBOOT.elf')
    say()
    if why in ('network', 'tls'):
        import fetch_keys
        say('The keys that decrypt the game could not be downloaded from GitHub.')
        say('1. Connect to a good Wi-Fi network and run the same command again. Finished steps are kept.')
        say('2. If that fails, open these two links in the phone\'s browser and save both files to Download:')
        say('   ' + fetch_keys.KEY_VAULT_URL)
        say('   ' + fetch_keys.KEY_VAULT_H_URL)
        say('   Then run the same command again. It finds them there.')
        fail('the keys could not be downloaded (see above)', why)
    if why == 'declined':
        say('The key file is needed to decrypt the game.')
        say('Run the same command again and press Enter at the download question.')
        fail('the key download was declined', 'eboot_hash')
    if why == 'disk_space':
        say('Free some space on the phone and run the same command again.')
        fail('the storage is full', why)
    say('Run the same command again. If it fails the same way, report it and attach port/termux_build.log.')
    say('If the setup warned above that EBOOT.BIN is not the tested one, use an unchanged dump of your disc.')
    say('A decrypted EBOOT.elf made on a computer also works, put here:')
    say('   ' + elf)
    fail('EBOOT.BIN could not be decrypted (see above)', 'eboot_hash')


def step_decrypt(args, cfg):
    step(2, 'decrypt EBOOT.BIN')
    eboot = os.path.join(USRDIR, 'EBOOT.BIN')
    h = sha256(eboot)
    if h != EBOOT_BIN_SHA256 and progress.gui():
        fail(f'EBOOT.BIN is not the tested one (sha256 {h}): this port is made for Demon\'s Souls {R["name"]} '
             f'{R["serial"]} version 1.00 as on the disc', 'eboot_hash', sha256=h)
    if h != EBOOT_BIN_SHA256:
        say(f'  WARNING: EBOOT.BIN is not the tested one (sha256 {h}).')
        say(f'  This port is made for Demon\'s Souls {R["name"]} {R["serial"]} version 1.00 as on the disc'
            ' (or the other supported release);')
        say('  the patches will most likely not apply to another region or an updated EBOOT.')
        if ask('  Continue anyway? [y/N] ').lower() != 'y':
            sys.exit(1)
    elf = find_eboot_elf()
    if not elf and not args.get('rpcs3') and decrypt_without_rpcs3(eboot, h == EBOOT_BIN_SHA256):
        elf = find_eboot_elf()
    if not elf and progress.gui():
        decrypt_failed_gui(eboot)
    if not elf and args.get('lift_only'):   # on an Android device: there is no RPCS3 to fall back to
        decrypt_failed_android()
    if not elf:
        rpcs3 = find_rpcs3(args, cfg)
        # RPCS3 needs Microsoft's Visual C++ runtime, which the setup does not install: download it only when the
        # PC has the runtime already (then it is deleted again after the decrypt, setup/cleanup.py)
        if not rpcs3 and os.name == 'nt' and vc_runtime_ok():
            say('  The game\'s EBOOT.BIN is a signed+encrypted PS3 executable (SELF); RPCS3 (the PS3')
            say('  emulator, open source) decrypts it, once. It is not part of this kit.')
            if ask('  Download RPCS3 from its GitHub releases now (~40 MB, into deps\\rpcs3; deleted after)? [Y/n] ').lower() != 'n':
                rpcs3 = download_rpcs3_windows()
        elif not rpcs3 and os.name == 'nt':
            say(f'  Run {SETUP_NAME} again to retry the key download (check the internet connection), or decrypt by hand:')
        if not rpcs3 and os.name != 'nt':
            say('  The game\'s EBOOT.BIN is a signed+encrypted PS3 executable (SELF); RPCS3 (the PS3')
            say('  emulator, open source) decrypts it. It is not part of this kit.')
            if ask('  Download RPCS3\'s Linux AppImage from its GitHub releases now (~80 MB)? [Y/n] ').lower() != 'n':
                rpcs3 = download_rpcs3()
        name = 'rpcs3.exe' if os.name == 'nt' else 'RPCS3 AppImage'
        while not rpcs3:
            say('  The game\'s EBOOT.BIN is a signed+encrypted PS3 executable (SELF); RPCS3 decrypts it.')
            say(f'  Get RPCS3 from https://rpcs3.net/download (unzip it anywhere), then drag the {name}')
            say('  here and press Enter. (Or decrypt it yourself: RPCS3 -> Utilities -> Decrypt PS3')
            say(f'  Binaries -> {eboot}, then just press Enter.)')
            t = ask(f'  {name}: ')
            if not t and find_eboot_elf():
                break
            rpcs3 = find_rpcs3({'rpcs3': t}, {})
        if rpcs3:
            cfg['rpcs3'] = rpcs3; save_config(cfg)
            say('  running rpcs3 --decrypt (a window may flash up)')
            # Decrypting needs no graphics, but RPCS3 still loads the Vulkan driver at start, and a broken one
            # crashes it before it writes anything (Windows Sandbox's virtual GPU: an access violation inside
            # vk_icdNegotiateLoaderICDInterfaceVersion). These standard Vulkan loader settings hide every driver --
            # except in a process running as administrator, where the loader ignores them (Windows Sandbox runs
            # everything as administrator). A vulkan-1.dll stub next to rpcs3.exe is no way out: RPCS3 refuses to
            # start with one there ("module vulkan-1.dll was incorrectly installed").
            nodrv = os.path.join(ROOT, 'no-vulkan-driver.json')   # never exists
            env = dict(os.environ, VK_ICD_FILENAMES=nodrv, VK_DRIVER_FILES=nodrv, VK_LOADER_DRIVERS_DISABLE='*')
            if rpcs3.endswith('.AppImage'):
                env['APPIMAGE_EXTRACT_AND_RUN'] = '1'   # runs without FUSE (a Steam Deck or a container may lack it)
            for attempt in range(3):
                if attempt:
                    say(f'  no EBOOT.elf yet: trying again ({attempt + 1} of 3)')
                try:
                    r = subprocess.run([rpcs3, '--decrypt', eboot], timeout=300, env=env,
                                       stdin=subprocess.DEVNULL)   # a failed decrypt asks for a key on stdin
                    if r.returncode and not find_eboot_elf():
                        say(f'  RPCS3 stopped with exit code {r.returncode:#x}'
                            f' (its log: {os.path.join(os.path.dirname(rpcs3), "log", "RPCS3.log")})')
                except subprocess.TimeoutExpired:
                    say('  RPCS3 took over 5 minutes and was stopped')
                except OSError as e:
                    say(f'  could not run {rpcs3}: {e}')
                    break
                if find_eboot_elf():
                    break
        elf = find_eboot_elf()
        while not elf:
            say(f'  RPCS3 did not write EBOOT.elf (is another RPCS3 window open? close it and run {SETUP_NAME}')
            say('  again), or decrypt by hand: RPCS3 -> Utilities -> Decrypt PS3 Binaries ->')
            say(f'  {eboot}  -- it writes EBOOT.elf next to it.')
            if ask('  Press Enter when EBOOT.elf is there (or type q to quit): ').lower() == 'q':
                sys.exit(1)
            elf = find_eboot_elf()
    h = sha256(elf)
    if h != EBOOT_ELF_SHA256 and progress.gui():
        fail(f'EBOOT.elf differs from the tested one (sha256 {h})', 'eboot_hash', sha256=h)
    if h != EBOOT_ELF_SHA256:
        say(f'  WARNING: EBOOT.elf differs from the tested one (sha256 {h}).')
        if ask('  Continue anyway? [y/N] ').lower() != 'y':
            sys.exit(1)
    else:
        say('  EBOOT.elf OK (matches the tested build)')


# --- 3. ps3recomp -------------------------------------------------------------------------------

def git(*a, cwd=None, check=True):
    r = subprocess.run(['git', *a], cwd=cwd, capture_output=True, text=True)
    if r.returncode and os.name == 'nt' and a and a[0] in ('clone', 'fetch') and _tls_trouble(r.stderr):
        # Git's own certificate file is missing or unreadable ("error adding trust anchors from file ...
        # ca-bundle.crt", GitHub #49): ask Windows' certificate store instead (schannel), which every Windows has.
        say('  git could not check GitHub\'s certificate with its own file: trying Windows\' certificate store')
        r = subprocess.run(['git', '-c', 'http.sslBackend=schannel', *a], cwd=cwd, capture_output=True, text=True)
    if check and r.returncode:
        code = progress.classify_text(r.stderr) or ('network' if a and a[0] in ('clone', 'fetch') else 'internal')
        fail(f'git {" ".join(a)} failed:\n{r.stdout}{r.stderr}', code,
             **({'host': 'github.com'} if code in ('network', 'tls') else {}))
    return r


def _tls_trouble(err):
    e = (err or '').lower()
    return any(s in e for s in ('trust anchors', 'ca-bundle', 'certificate file', 'ssl certificate',
                                'certificate problem', 'ssl_ctx', 'cafile', 'unable to get local issuer'))


def step_ps3recomp():
    step(3, 'ps3recomp (static recompiler + PS3 runtime) at the tested commit, with this port\'s patch')
    mark = os.path.join(PS3RECOMP, '.ds_patched')
    if os.path.isfile(mark):
        state = patch_sync.sync_runtime(PS3RECOMP_COMMIT)   # an update since: re-apply the patch
        if state == 'current':
            say('  already set up')
        if state in ('current', 'updated'):
            return
        say('  setting it up again')
    if not os.path.isdir(os.path.join(PS3RECOMP, '.git')):
        os.makedirs(os.path.dirname(PS3RECOMP), exist_ok=True)
        say(f'  cloning {PS3RECOMP_URL}')
        git('clone', '-q', PS3RECOMP_URL, PS3RECOMP)
    if git('cat-file', '-e', PS3RECOMP_COMMIT + '^{commit}', cwd=PS3RECOMP, check=False).returncode:
        git('fetch', '-q', 'origin', cwd=PS3RECOMP)
    git('-c', 'advice.detachedHead=false', 'checkout', '-q', '-f', PS3RECOMP_COMMIT, cwd=PS3RECOMP)
    git('reset', '-q', '--hard', cwd=PS3RECOMP)
    git('clean', '-q', '-fd', cwd=PS3RECOMP)
    git(*patch_sync.GIT_EOL, 'apply', '--whitespace=nowarn', os.path.join(ROOT, 'patches', 'ps3recomp-local.patch'),
        cwd=PS3RECOMP)   # GIT_EOL: the commit's mixed CRLF / LF files (patch_sync.py)
    with open(os.path.join(ROOT, 'patches', 'ps3recomp-local.patch'), 'rb') as f:
        patch_sync.save_runtime_state(PS3RECOMP_COMMIT, f.read())
    say('  patched')


# --- 4 + 5. recompile ---------------------------------------------------------------------------

def lift_inputs():
    """What the recompiled code is made from besides the EBOOT; if this changes, an update needs a
    full recompile, not just the lifted-code patch again (setup/patch_sync.py). For the US release the string is
    the same as before region support, so an existing US setup is not recompiled."""
    with open(os.path.join(ROOT, 'tools', 'lift_spurs_jobs.py'), 'rb') as f:
        tool = hashlib.sha256(f.read().replace(b'\r\n', b'\n')).hexdigest()[:16]
    return f'{PS3RECOMP_COMMIT} {" ".join(LIFT_ARGS)} {SPURS_JOBS} {tool}'


def step_lift():
    """Steps 4 and 5; the protocol's 'lift' and 'patch' steps (their start / done events are sent from here)."""
    progress.step('lift', 'start')
    step(4, 'recompile the game code (PPU + SPU) -- a few minutes')
    mark = os.path.join(PORT, '.lifted')
    if os.path.isfile(mark):
        state = patch_sync.sync_lifted(lift_inputs())   # an update since: re-apply lifted-code.patch
        if state == 'current':
            say('  already done')
        if state in ('current', 'updated'):
            progress.step('lift', 'done')
            progress.step('patch', 'start')
            progress.step('patch', 'done')
            return
        os.remove(mark)   # 'relift': recompile from scratch below
    # The lifter's output goes into a fresh folder first and is merged into port/ afterwards, file by file, only
    # where the bytes differ (patch_sync.merge_tree): wiping port/recompiled and writing it all again gave every
    # chunk a new timestamp, so an update recompiled the whole game (91 CPU-minutes) even when 3 chunks differed.
    # Nothing in port/ is touched until the new code is complete, patch included.
    stage = os.path.join(PORT, '.stage')
    shutil.rmtree(stage, ignore_errors=True)
    if os.path.isdir(stage):   # something in it could not be deleted (Windows: read-only, or held open): a stage
        fail(f'could not clear {stage} (left from an earlier run): delete that folder and run this again',
             'file_in_use', path=stage)
    os.makedirs(os.path.join(stage, 'game'))
    elf = os.path.join(stage, 'game', 'EBOOT.ELF')
    shutil.copyfile(find_eboot_elf(), elf)
    T = os.path.join(PS3RECOMP, 'tools')
    py = sys.executable
    logs = os.path.join(PORT, 'logs'); os.makedirs(logs, exist_ok=True)
    # progress: the 128 PPU chunks as the lifter writes them, then the SPU images (+3 for the steps around them)
    chunks = int(LIFT_ARGS[LIFT_ARGS.index('--chunks') + 1]) if '--chunks' in LIFT_ARGS else 128
    total = chunks + 4

    def lifted(extra=0):
        def watch():
            n = len(glob.glob(os.path.join(stage, 'recompiled', 'ppu_recomp_[0-9]*.c*')))
            progress.progress('lift', min(n, chunks) + extra, total, 'chunks')
        return watch
    progress.progress('lift', 0, total, 'chunks', force=True)
    run([py, os.path.join(T, 'ppu_loader.py'), 'game/EBOOT.ELF', '-o', 'out/'], stage,
        os.path.join(logs, 'ppu_loader.log'), code='lift_failed')
    say('  lifting 94,000 PPU functions (about a minute or two)...')
    run([py, os.path.join(T, 'ppu_lifter.py'), 'game/EBOOT.ELF', '--functions', 'out/EBOOT.functions.json',
         '--hle-stubs', 'out/EBOOT.imports.json', *LIFT_ARGS, '--output', 'recompiled/',
         '--jobs', str(build.default_jobs())], stage,
        os.path.join(logs, 'ppu_lifter.log'), code='lift_failed', watch=lifted(1))
    progress.progress('lift', chunks + 1, total, 'chunks', force=True)
    run([py, os.path.join(T, 'extract_spu_images.py'), 'game/EBOOT.ELF', '--output', 'spu/images'], stage,
        os.path.join(logs, 'spu_extract.log'), code='lift_failed')
    progress.progress('lift', chunks + 2, total, 'chunks', force=True)
    run([py, os.path.join(T, 'build_spu_workloads.py'), '--images', 'spu/images', '--lifted', 'spu',
         '--out', 'spu/spu_workloads.c', '--constructor'], stage, os.path.join(logs, 'spu_lift.log'),
        code='lift_failed')
    progress.progress('lift', chunks + 3, total, 'chunks', force=True)
    raw = open(elf, 'rb').read()
    os.makedirs(os.path.join(stage, 'spu_miss'), exist_ok=True)
    for off, size, fp in SPURS_JOBS:
        open(os.path.join(stage, 'spu_miss', f'spujob_{fp}_{size}.bin'), 'wb').write(raw[off:off + size])
    run([py, os.path.join(ROOT, 'tools', 'lift_spurs_jobs.py'), PS3RECOMP, 'spu_miss', 'spu'], stage,
        os.path.join(logs, 'spu_jobs.log'), code='lift_failed')
    progress.progress('lift', total, total, 'chunks', force=True)
    progress.step('lift', 'done')

    progress.step('patch', 'start')
    step(5, 'apply this port\'s edits to the recompiled code')
    n = 0
    for sub in ('recompiled', 'spu'):
        for d, _, fs in os.walk(os.path.join(stage, sub)):
            for f in fs:
                if f.endswith(('.c', '.cpp', '.h')):
                    p = os.path.join(d, f); b = open(p, 'rb').read()
                    if b'\r\n' in b:
                        open(p, 'wb').write(b.replace(b'\r\n', b'\n')); n += 1
    patch = os.path.join(ROOT, 'patches', LIFTED_PATCH)
    # port/ sits inside this repo's checkout: keep git from finding that repo, or it would take the
    # patch's paths as relative to the checkout's top instead of port/
    r = subprocess.run(['git', 'apply', '--whitespace=nowarn', '-p1', patch], cwd=stage, capture_output=True,
                       text=True, env=dict(os.environ, GIT_CEILING_DIRECTORIES=ROOT))
    if r.returncode:
        shutil.rmtree(stage, ignore_errors=True)
        fail(f'patches/{LIFTED_PATCH} did not apply:\n{r.stdout}{r.stderr}', 'patch_failed', patch=LIFTED_PATCH)
    say('  keeping the files that did not change (the build compiles only the ones that did)...')
    w = k = rm = 0
    for sub in ('out', 'recompiled', 'spu', 'spu_miss'):
        a_, b_, c_ = patch_sync.merge_tree(os.path.join(stage, sub), os.path.join(PORT, sub))
        w += a_; k += b_; rm += c_
    os.makedirs(os.path.join(PORT, 'game'), exist_ok=True)
    w += patch_sync.merge_file(elf, os.path.join(PORT, 'game', 'EBOOT.ELF'))
    shutil.rmtree(stage, ignore_errors=True)
    say(f'  {w} file(s) changed, {k} unchanged' + (f', {rm} removed' if rm else ''))
    with open(patch, 'rb') as f:
        patch_sync.save_lifted_state(f.read(), lift_inputs())
    say('  done')
    progress.step('patch', 'done')


def long_path_warning():
    """Windows limits paths to 260 characters unless LongPathsEnabled is set (it is not on a new PC); the
    build's deepest paths are ~130 characters inside the folder, so a long folder path breaks it midway."""
    if os.name != 'nt' or len(ROOT) <= 100:
        return
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SYSTEM\CurrentControlSet\Control\FileSystem') as k:
            if winreg.QueryValueEx(k, 'LongPathsEnabled')[0] == 1:
                return
    except OSError:
        pass
    say(f'  NOTE: this folder\'s path is long ({len(ROOT)} characters): {ROOT}')
    say('  Windows limits paths to 260 characters and the build goes ~130 deep, so it may fail partway.')
    say('  Moving the folder somewhere short (for example C:\\Games\\DemonsSouls) avoids that.')
    if progress.gui():   # the launcher warned on its folder screen already
        progress.msg(f'This folder\'s path is long ({len(ROOT)} characters) and Windows\' long paths are off: '
                     'the build may fail partway.', 'warn', code='path_long')
        return
    if ask('  Continue here anyway? [y/N] ').lower() != 'y':
        sys.exit(1)


MOVED = os.path.join(ROOT, 'MOVED_TO.txt')   # where choose_folder copied this kit (DemonsSoulsLauncher.exe follows it)
NEED_GB = build.DEPS['need_gb']               # README "What you need" (setup/deps.json, the launcher's number too)
KIT_NAME = 'DemonsSouls'                     # the folder made inside a chosen folder that has other things in it


def is_kit(d):
    return os.path.isfile(os.path.join(d, 'SETUP.bat')) and os.path.isfile(os.path.join(d, 'setup', 'setup.py'))


def start_setup_in(dest):
    """SETUP.bat in dest, in a window of its own, with this run's arguments (the disc image dragged in, say).
    'call' first: cmd /c keeps the quotes of a path with spaces then."""
    argv = sys.argv[1:]
    if os.path.basename(sys.argv[0]).lower() == 'run.py' and argv[:1] == ['install']:
        argv = argv[1:]   # SETUP.bat adds run.py's op itself
    subprocess.Popen(['cmd', '/c', 'call', os.path.join(dest, 'SETUP.bat')] + argv, cwd=dest,
                     creationflags=subprocess.CREATE_NEW_CONSOLE,
                     env=dict(os.environ, DS_INSTALL_HERE='1'))   # the copy there is fresh too: don't ask again
    say(f'\nSetup goes on in the new window, in {dest}.')
    say(f'From now on play from there: {os.path.join(dest, "DemonsSoulsLauncher.exe")}')
    say('(the launcher in this folder opens that one). This folder is not needed any more: you can delete it.')


def choose_folder():
    """Windows, a fresh copy of the kit (nothing set up here yet): where to install. The game files and the build
    go in the kit's own folder, so another folder means copying the kit there (a few MB now, before anything is
    big) and going on with SETUP.bat there. Enter keeps this folder. True: it goes on elsewhere, stop here.
    DS_INSTALL_HERE=1 or DS_ASSUME_YES=1 (tests): no question (DS_ASK_FOLDER=1: asked even then)."""
    if os.name != 'nt' or progress.gui():   # the launcher chose the folder itself (run.py install --target)
        return False
    if os.path.isfile(MOVED):
        with open(MOVED, encoding='utf-8') as f:
            dest = f.readline().strip()
        if dest and is_kit(dest):
            say(f'The install was moved to {dest} (MOVED_TO.txt): running SETUP there.')
            start_setup_in(dest)
            return True
    if os.environ.get('DS_INSTALL_HERE') == '1' or (os.environ.get('DS_ASSUME_YES') == '1'
                                                     and os.environ.get('DS_ASK_FOLDER') != '1'):   # tests
        return False
    if any(os.path.exists(os.path.join(ROOT, d)) for d in ('game', 'port', 'gamedata', 'game_remaster')):
        return False   # set up here already (or started): it stays
    def free_gb(d):
        while d and not os.path.isdir(d):
            d = os.path.dirname(d) if os.path.dirname(d) != d else ''
        try:
            return shutil.disk_usage(d).free / 2**30 if d else None
        except OSError:
            return None
    here_free = free_gb(ROOT)
    say('Where to install: the game files and the build go in this folder')
    say(f'  {ROOT}' + (f'  ({here_free:.0f} GB free there; about {NEED_GB} GB are needed)' if here_free is not None else ''))
    while True:
        t = ask('  Press Enter to install here, or type (or drag in) another folder, for example D:\\Games: ')
        if not t:
            return False
        dest = os.path.abspath(os.path.expandvars(os.path.expanduser(t)))
        if os.path.normcase(dest) == os.path.normcase(ROOT):
            return False
        if os.path.normcase(dest).startswith(os.path.normcase(ROOT) + os.sep):
            say('  That folder is inside this one: choose another.')
            continue
        drive = os.path.splitdrive(dest)[0]
        if not drive or not os.path.isdir(drive + os.sep):
            say(f'  {dest}: no such drive.')
            continue
        if os.path.isdir(dest) and os.listdir(dest) and not is_kit(dest):
            dest = os.path.join(dest, KIT_NAME)   # D:\Games -> D:\Games\DemonsSouls
            if os.path.isdir(dest) and os.listdir(dest) and not is_kit(dest):
                say(f'  {dest} already has other files in it: choose another folder.')
                continue
        if any(c in dest for c in '[]&'):
            say(f'  {dest}: the build tools cannot handle [ ] or & in a path: choose another folder.')
            continue
        gb = free_gb(dest)
        if gb is not None and gb < NEED_GB:
            if ask(f'  Only {gb:.0f} GB free there; about {NEED_GB} GB are needed. Use it anyway? [y/N] ').lower() != 'y':
                continue
        if len(dest) > 100:
            say(f'  NOTE: a long path ({len(dest)} characters) may hit Windows\' 260-character limit in the build.')
        break
    copy_kit(dest)
    start_setup_in(dest)
    return True


def target_dir(t):
    """choose_folder's rule for a chosen folder: a folder with other things in it gets a DemonsSouls folder."""
    dest = os.path.abspath(os.path.expandvars(os.path.expanduser(t)))
    # game.dkey alone is the launcher's "Remember the key", written there just before the install starts
    if os.path.isdir(dest) and [n for n in os.listdir(dest) if n.lower() != 'game.dkey'] and not is_kit(dest):
        dest = os.path.join(dest, KIT_NAME)   # D:\Games -> D:\Games\DemonsSouls
    return dest


def copy_kit(dest):
    """The kit copied to dest (a few MB: nothing big is made yet), and MOVED_TO.txt here pointing there
    (DemonsSoulsLauncher.exe follows it). run.py install --target does the same without a question."""
    if is_kit(dest):
        say(f'  {dest} has the port already: SETUP goes on there (nothing copied).')
    else:
        say(f'  copying the port to {dest} ...')
        skip_top = {'.venv', 'logs', 'MOVED_TO.txt'}   # .venv can't move (SETUP.bat makes it again there)
        def ignore(d, names):
            top = os.path.normcase(os.path.abspath(d)) == os.path.normcase(ROOT)
            return [n for n in names if n == '__pycache__' or (top and n in skip_top)]
        shutil.copytree(ROOT, dest, ignore=ignore, dirs_exist_ok=True)
    with open(MOVED, 'w', encoding='utf-8') as f:
        f.write(dest + '\n\nSETUP.bat installed the game in the folder above (the first line), not here: '
                       'play from there. DemonsSoulsLauncher.exe in this folder opens the one there.\n')
    return dest


def finish_record():
    """Phase B of game/.install_manifest.json: what the finished game/ looks like (setup/disc_cleanup.py). Silent."""
    try:
        exe = os.path.join(build.BUILD, 'DemonsSoulsRecomp' + build.EXE)
        disc_cleanup.write_phase_b(ROOT, {'eboot_bin_sha256': EBOOT_BIN_SHA256, 'eboot_elf_sha256': EBOOT_ELF_SHA256}, exe)
    except OSError:
        pass


def parse_args(a):
    """SETUP.bat's arguments: [image] [--key HEX|file] [--rpcs3 exe] [--jobs N] [--update PKG|yes|no]
    [--no-update] [--with-update] [--lift-only]. --update yes / no are the launcher's switch (run.py)."""
    args, a = {}, list(a)
    while a:
        x = a.pop(0)
        if x in ('--key', '--rpcs3', '--jobs', '--update') and a:
            args[x[2:]] = a.pop(0)
        elif x == '--no-update':
            args['no_update'] = True
        elif x == '--with-update':
            args['with_update'] = True
        elif x == '--lift-only':   # android/termux_build.sh: the game's code only, no PC build
            args['lift_only'] = True
        elif x in ('-h', '--help'):
            args['help'] = True
        else:
            args['image'] = x
    u = (args.get('update') or '').lower()
    if u in ('yes', 'no'):
        args.pop('update')
        args['with_update' if u == 'yes' else 'no_update'] = True
    start = os.environ.get('DS_START_DIR')   # linux/setup.sh and the AppImage change the folder before this runs
    for k in ('image', 'key', 'rpcs3', 'update') if start else ():
        if args.get(k) and not os.path.exists(args[k]) and os.path.exists(os.path.join(start, args[k])):
            args[k] = os.path.join(start, args[k])
    return args


def fail_build():
    """The build failed: why, as a protocol code (build.py remembers what the compiler said)."""
    last = build.LAST_RUN
    if last.get('disk_full'):
        fail('the disk is full: the build could not finish', 'disk_space')
    if last.get('blocked'):
        fail('Windows blocked one of the build tools (Smart App Control or another app control policy)',
             'app_control')
    fail('the build failed -- see the messages above', 'build_failed', detail=last.get('first_error'),
         log=last.get('log'))


def install(args):
    """The setup's steps, each a protocol step (run.py install, and SETUP.bat through it): game, decrypt, toolkit,
    lift + patch, compiler, build, launcher, cleanup. Every step skips what is done already."""
    if shutil.which('git') is None:
        fail(f'git is not installed ({SETUP_NAME} normally checks this)')
    global LIFT_ONLY
    LIFT_ONLY = bool(args.get('lift_only'))
    cfg = load_config()
    say("Demon's Souls (USA BLUS-30443 / Europe BLES-00932 / Asia BCAS-20071 / Japan BCJS-30022) -- ps3recomp PC port setup")
    with progress.stage('game', 'image_unreadable'):
        step_game(args, cfg)
    with progress.stage('decrypt', 'eboot_hash'):
        step_decrypt(args, cfg)
    with progress.stage('toolkit'):
        step_ps3recomp()
    try:
        step_lift()
    except SystemExit as e:
        if e.code not in (0, None):
            progress.step(progress.current_step() or 'lift', 'fail')
        raise
    except Exception as e:   # noqa: BLE001 -- the code for the step it happened in
        sid = progress.current_step() or 'lift'
        progress.step(sid, 'fail')
        code, extra = progress.classify(e)
        import traceback
        traceback.print_exc(file=sys.stdout)
        fail(f'{e.__class__.__name__}: {e}', code if code != 'internal' else
             ('patch_failed' if sid == 'patch' else 'lift_failed'), **extra)
    if args.get('lift_only'):
        say('\nThe game\'s code is in port/. (--lift-only: nothing is built here.)')
        return
    step(6, 'build DemonsSoulsRecomp.exe (the first build takes a while: 10-30 minutes)')
    for d in ('hdd0', 'hdd1', 'no_flash', 'logs'):
        os.makedirs(os.path.join(ROOT, d), exist_ok=True)
    with progress.stage('compiler', 'compiler') as st:
        have = build.ensure_compiler()
        if have is None:
            fail('the compiler could not be set up -- see the messages above', 'compiler')
        if have == 'vs':
            st.skip('Visual Studio 2022 + LLVM are installed')
    with progress.stage('build', 'build_failed'):
        if build.build(jobs=args.get('jobs')):
            fail_build()
    finish_record()
    import update
    with progress.stage('launcher') as st:
        try:
            why = update.update_launcher()
        except progress.Failure as e:   # a bad download, an antivirus: the game is built and PLAY.bat starts it
            if progress.gui():
                raise
            why = str(e)
            say(f'  launcher: not updated ({e})')
        if why:
            st.skip(why)
    say('\nCleaning up what only the setup needed (the compiler and what updates need stay):')
    import cleanup
    with progress.stage('cleanup'):
        cleanup.safe_run(root=ROOT)
    have = os.name != 'nt' or os.path.isfile(os.path.join(ROOT, update.LAUNCHER)) or 'DS_PLAY_HINT' in os.environ
    say('\nAll done. ' + (PLAY_HINT if have else NO_LAUNCHER_HINT))


def main():
    build.no_quickedit()   # a click in the window must not pause the setup
    if sys.argv[1:] == ['--offer-update']:
        refresh_item_catalog()   # BUILD.bat: a setup from before the Items page gets its item list without SETUP.bat
        sys.exit(offer_update())
    if choose_folder():
        return
    long_path_warning()
    args = parse_args(sys.argv[1:])
    if args.get('help'):
        say(__doc__); return
    install(args)


if __name__ == '__main__':
    main()
