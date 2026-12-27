"""Updates a copy of this kit that was not made with git clone (a release ZIP, or GitHub's "Download ZIP"):
asks GitHub for the newest release, downloads its ZIP (checked against the sha256 GitHub publishes for it) and
copies its files over this folder. The launcher's "Check for updates" runs it (--check, then --install) and then
BUILD.bat, which rebuilds what changed. A git clone updates with git pull instead.

  update.py --check            prints latest=<tag>, current=<tag or unknown>, note=<line>... ; exit 1 on error
  update.py --install          downloads the newest release and copies it over this folder
  update.py --install --zip F --tag T   the same from a ZIP on disk (tests)
  update.py --launcher [--newest]       Linux, from linux/native/build.sh: the launcher window's program if this folder
                               has none (--newest: also a newer one); never an error

The launcher's own path is setup/run.py update --check / --install (the progress protocol, never a build: the
rebuild runs as a new process with the new build.py). Its last step, update_launcher(), puts the newest release's
DemonsSoulsLauncher-Windows.exe in this folder (git clones never get the release ZIP; DES_KEEP_LAUNCHER=1: never), on
Linux beside a native build DemonsSoulsLauncher-Linux.AppImage.

Only the kit's own files are written: game\\, port\\, deps\\, .venv\\, saves, logs and settings are not in the ZIP
and are never touched. VERSION (written last) says which release this folder now has.
"""
import hashlib, json, os, platform, re, sys, time, urllib.request, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kit_copy                                                  # noqa: E402
import netcert                                                   # noqa: E402
import progress                                                  # noqa: E402
import runstate                                                  # noqa: E402
netcert.install()   # HTTPS on a fresh Windows: let Windows fetch missing root certificates (netcert.py)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO = 'timboat/demons-souls-recomp'
API = f'https://api.github.com/repos/{REPO}/releases/latest'
VERSION = os.path.join(ROOT, 'VERSION')
LAUNCHER_ASSET = 'DemonsSoulsLauncher-Windows.exe'   # the Tauri launcher, built by CI (release.yml)
LAUNCHER = 'DemonsSoulsLauncher.exe'
LINUX_ASSET = 'DemonsSoulsLauncher-Linux.AppImage'   # the same window for Linux (launcher-linux.yml), x86-64 only
LINUX_LAUNCHER = 'DemonsSoulsLauncher.AppImage'      # linux/native/launcher.py starts it when it is there
CLASSIC = 'DemonsSoulsLauncher-classic.exe'          # the Win32 launcher of releases before NOTES fix 347
# never written, even if a ZIP had them: what SETUP makes on this PC and what the player keeps
KEEP = {'game', 'game_remaster', 'game_mod', 'game_bossrush', 'game_coop', 'updates', 'bossrush', 'port', 'deps', '.venv', '.git', 'hdd0',
        'hdd1', 'gamedata', 'logs', 'perf', 'captures', 'launcher.ini', 'update_pending.txt',
        'mods', 'game_mods', 'game_random', 'random'}


def say(msg=''):
    print(msg, flush=True)


# The launcher reads --check through a pipe as UTF-8; a piped Python writes the ANSI code page by default, where a
# character of the release notes such as an arrow would not even encode.
try:
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
except (AttributeError, ValueError):
    pass


def release():
    """The newest release as GitHub's API describes it."""
    req = urllib.request.Request(API, headers={'Accept': 'application/vnd.github+json',
                                               'User-Agent': 'DemonsSoulsRecomp-updater'})
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.load(r)


def latest(rel=None):
    rel = rel or release()
    # Releases have one download per platform: DemonsSoulsRecomp-<tag>-Windows.zip, and DemonsSoulsRecomp_<tag>-macOS /
    # -Linux (with "_", so that older copies of this file, which take the first "DemonsSoulsRecomp-*.zip" on every
    # system, never pick them). Before that there was one ZIP, DemonsSoulsRecomp-<tag>.zip.
    end = {'linux': '-Linux.zip', 'darwin': '-macOS.zip'}.get(sys.platform)
    own = next((a for a in rel['assets'] if end and a['name'].startswith('DemonsSoulsRecomp_') and
                a['name'].endswith(end)), None)
    if own:
        return rel['tag_name'], own, rel.get('body') or ''
    ours = [a for a in rel['assets'] if a['name'].startswith('DemonsSoulsRecomp-') and a['name'].endswith('.zip')]
    a = next((a for a in ours if a['name'].endswith('-Windows.zip')), None) or next(iter(ours))
    return rel['tag_name'], a, rel.get('body') or ''


def current():
    try:
        with open(VERSION, encoding='utf-8') as f:
            return f.read().strip() or 'unknown'
    except OSError:
        return 'unknown'


def notes(body, n=6):
    """The release notes' "New in this release" list (else their start), as plain short lines."""
    lines = body.replace('\r', '').split('\n')
    try:
        i = next(k for k, l in enumerate(lines) if l.lower().startswith('## new'))
        lines = lines[i + 1:]
    except StopIteration:
        pass
    out = []
    for l in lines:
        if l.startswith('## '):
            break
        l = re.sub(r'\[([^\]]+)\]\([^)]+\)', r'\1', l).replace('**', '').replace('`', '').strip()   # [text](url) -> text
        if l.startswith('- '):
            out.append(l)
        elif l and out:
            out[-1] += ' ' + l
        if len(out) >= n:
            break
    return [o if len(o) <= 200 else o[:197] + '...' for o in out]


def check():
    try:
        tag, a, body = latest()
    except (OSError, ValueError, KeyError, StopIteration) as e:
        say(f'error=could not ask GitHub ({e})')
        if progress.jsonl():
            code, extra = progress.classify(e, API)
            progress.emit('error', code=code if code in ('network', 'tls') else 'network', text=f'could not ask '
                          f'GitHub for the newest release ({e})', **dict({'host': 'api.github.com'}, **extra))
        return 1
    say(f'latest={tag}')
    say(f'current={current()}')
    say(f'size={a.get("size", 0)}')
    for l in notes(body):
        say(f'note={l}')
    progress.emit('update', kind='zip', current=current(), latest=tag, notes='\n'.join(notes(body)),
                  size=int(a.get('size') or 0), available=tag != current(), behind=None, dirty=False)
    return 0


def digest(a):
    """The sha256 GitHub publishes for a release asset ('' for an asset from before GitHub had digests)."""
    want = (a.get('digest') or '').lower()
    return want[7:] if want.startswith('sha256:') else ''


def download(a, dest, sid='download'):
    """An asset to dest, through dest.part (resumed after a cut, setup/dl.py), checked against its digest."""
    import dl
    say(f'  downloading {a["name"]} ({max(1, a.get("size", 0) >> 10)} KB) from GitHub')
    try:
        dl.fetch(a['browser_download_url'], dest, digest(a) or None, a['name'], sid, size=a.get('size'),
                 timeout=120)
    except progress.Failure as e:
        if e.code == 'download_hash':
            raise ValueError('the download does not match the checksum GitHub publishes for it') from e
        raise


def same_bytes(path, data):
    """True when the file exists and holds exactly these bytes."""
    try:
        if os.path.getsize(path) != len(data):
            return False
        with open(path, 'rb') as f:
            return f.read() == data
    except OSError:
        return False


def put(path, data, mode=0):
    """Write a file through a temporary name; the launcher's own exe may still be running for a moment after it
    started this update: wait for it, and as a last resort rename the running exe aside (Windows allows that).
    A file that already holds these bytes is left alone (its timestamp too): the build compares timestamps, so
    rewriting every file of a release would recompile the whole program even when only a few files changed.
    mode: the ZIP's permission bits (Linux and macOS: the scripts stay executable); 0 = the old file's.
    Returns True when the file was written."""
    if same_bytes(path, data):
        if mode & 0o111 and os.name != 'nt' and not os.access(path, os.X_OK):
            os.chmod(path, mode)
        return False
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + '.new'
    with open(tmp, 'wb') as f:
        f.write(data)
    if os.name != 'nt':
        if not mode and os.path.exists(path):
            mode = os.stat(path).st_mode & 0o777
        if mode:
            os.chmod(tmp, mode)
    for _ in range(40):
        try:
            os.replace(tmp, path)
            return True
        except PermissionError:
            time.sleep(0.25)
    old = path + '.old'
    try:
        if os.path.exists(old):
            os.remove(old)
    except OSError:
        pass
    try:
        os.replace(path, old)
        os.replace(tmp, path)
    except PermissionError as e:   # an antivirus scan or an open program still holds it
        raise progress.Failure('file_in_use', f'{path} could not be replaced (it is in use: {e})', path=path) from e
    return True


def install(zip_path=None, tag=None):
    os.makedirs(os.path.join(ROOT, 'deps'), exist_ok=True)
    own = zip_path is None
    if own:
        tag, a, _ = latest()
        zip_path = os.path.join(ROOT, 'deps', 'update.zip')
        download(a, zip_path)
    apply(zip_path, tag)
    if own:
        os.remove(zip_path)
    return 0


def apply(zip_path, tag):
    """The release ZIP's files over this folder (KEEP never), then VERSION. Returns how many files changed."""
    n = same = 0
    with zipfile.ZipFile(zip_path) as z:
        items = z.infolist()
        for k, i in enumerate(items):
            progress.progress('apply', k + 1, len(items), 'files')
            parts = i.filename.replace('\\', '/').split('/')
            # only the release's own folder (DemonsSoulsRecomp-<tag>/...), plain relative names, nothing KEEP
            # names in any letter case (Windows does not tell them apart)
            if (i.is_dir() or len(parts) < 2 or not parts[0].startswith('DemonsSoulsRecomp-') or not parts[-1] or
                    any(p in ('', '.', '..') or ':' in p for p in parts[1:]) or parts[1].lower() in KEEP):
                continue
            data = z.read(i)
            if kit_copy.player_file(ROOT, '/'.join(parts[1:]), data):   # an input.toml the player changed
                same += 1
                continue
            if put(os.path.join(ROOT, *parts[1:]), data, (i.external_attr >> 16) & 0o777 if i.create_system == 3 else 0):
                n += 1
            else:
                same += 1
    with open(VERSION, 'w', encoding='utf-8') as f:
        f.write(tag + '\n')
    say(f'  {tag}: {n} files changed, {same} already the same (your game files, build, saves and settings were not touched)')
    return n


def sha256_file(path):
    h = hashlib.sha256()
    try:
        with open(path, 'rb') as f:
            for b in iter(lambda: f.read(1 << 20), b''):
                h.update(b)
    except OSError:
        return None
    return h.hexdigest()


def _still(root):
    """What the player has when the launcher was not downloaded."""
    if os.name != 'nt':
        return ('keeping this one' if os.path.isfile(os.path.join(root, LINUX_LAUNCHER)) else
                'linux/native/launcher.py opens its own simpler window')
    if os.path.isfile(os.path.join(root, LAUNCHER)):
        return 'keeping this one'
    return 'this folder has no launcher yet. PLAY.bat starts the game, and the next BUILD.bat tries again'


def webview2_present():
    """The Edge WebView2 Runtime, which the Tauri launcher's window needs (win.rs webview2_present reads the same)."""
    import winreg
    key = r'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}'
    for hive, view in ((winreg.HKEY_LOCAL_MACHINE, winreg.KEY_WOW64_32KEY),
                       (winreg.HKEY_LOCAL_MACHINE, winreg.KEY_WOW64_64KEY), (winreg.HKEY_CURRENT_USER, 0)):
        try:
            with winreg.OpenKey(hive, key, 0, winreg.KEY_READ | view) as k:
                if winreg.QueryValueEx(k, 'pv')[0] not in ('', '0.0.0.0'):
                    return True
        except OSError:
            pass
    return False


def remove_classic(root=None):
    """Delete the classic launcher that older releases and builds left here, once this folder has the Tauri one and
    this PC can show it (without WebView2 the classic is the only launcher that opens: it stays until then).
    Windows does not delete a program that is running: it stays then, and the next update or build tries again.
    Returns True when it was deleted."""
    root = root or ROOT
    old = os.path.join(root, CLASSIC)
    if not os.path.isfile(old) or not runstate.is_tauri_launcher(os.path.join(root, LAUNCHER)):
        return False
    if not webview2_present():
        text = (f'{LAUNCHER} needs the Microsoft Edge WebView2 Runtime, which this PC does not have. Install it from '
                f'https://developer.microsoft.com/microsoft-edge/webview2. Until then the old launcher {CLASSIC} stays, '
                'but it is no longer updated.')
        progress.msg(text, 'warn')
        say('  ' + text)
        return False
    try:
        os.remove(old)
    except OSError as e:
        text = (f'The old launcher {CLASSIC} could not be removed ({e.strerror or e}). It is no longer updated: '
                f'close it and use {LAUNCHER}.')
        progress.msg(text, 'warn')
        say('  ' + text)
        return False
    text = (f'The old launcher {CLASSIC} was removed. {LAUNCHER} has your settings. A shortcut to the old one no longer '
            f'works: make a new one to {LAUNCHER}.')
    progress.msg(text)
    say('  ' + text)
    return True


def ensure_launcher(root=None):
    """After a build: the game build makes no launcher, so a folder without the Tauri one (a git clone, or an update
    started by a classic launcher) gets the newest release's. Nothing here fails the build."""
    if os.name != 'nt':
        return
    root = root or ROOT
    try:
        if not runstate.is_tauri_launcher(os.path.join(root, LAUNCHER)):
            update_launcher(root=root)
        remove_classic(root)
    except Exception as e:   # noqa: BLE001 -- the game is built: a launcher problem is only a warning
        progress.msg(f'The launcher could not be updated ({e}); {_still(root)}.', 'warn')
        say(f'  launcher: not updated ({e}); {_still(root)}')


def launcher_here(root):
    """(file in this folder, release asset, None) of this system's launcher window, or (None, None, why there is none)."""
    if os.name == 'nt':
        return LAUNCHER, LAUNCHER_ASSET, None
    if not sys.platform.startswith('linux') or platform.machine().lower() not in ('x86_64', 'amd64'):
        return None, None, 'the launcher download is for Windows and Linux PCs'
    if not os.path.isdir(os.path.join(root, 'port', 'build_linux')):   # the Proton kit has no use for it
        return None, None, 'the launcher window for Linux works with the native build only'
    return LINUX_LAUNCHER, LINUX_ASSET, None


def linux_launcher(newest=False, root=None):
    """linux/native/build.sh, after a good build: a git clone has no launcher window, and git pull brings no newer one.
    newest: the build belongs to an update. Whatever goes wrong here, the game is built and launcher.py works."""
    root = root or ROOT
    try:
        if newest or not os.path.isfile(os.path.join(root, LINUX_LAUNCHER)):
            why = update_launcher(root=root)
            if why and why != 'offline':
                say(f'  launcher: {why}')
    except Exception as e:   # noqa: BLE001
        say(f'  launcher: not updated ({e}); {_still(root)}')
    return 0


def update_launcher(rel=None, root=None):
    """The protocol's 'launcher' step (after an install's build, and after update --install): the newest release's
    DemonsSoulsLauncher-Windows.exe (checked against its digest) as this folder's DemonsSoulsLauncher.exe, through
    put() (it copes with the running launcher). Release ZIPs carry it already; this is for git clones, which have no
    launcher otherwise. A classic launcher beside it goes (remove_classic). Linux: launcher_here's names. Offline, or no such asset: skipped with a
    message, never an error. Returns None when it is current or was written, else why it was skipped."""
    root = root or ROOT
    name, asset, why = launcher_here(root)
    if why:
        return why
    if os.environ.get('DES_KEEP_LAUNCHER', '').strip() == '1':
        return 'DES_KEEP_LAUNCHER=1'
    try:
        rel = rel or release()
        a = next((a for a in rel.get('assets', []) if a.get('name') == asset), None)
    except Exception as e:   # noqa: BLE001 -- offline is fine here
        progress.msg(f'Could not check for a newer launcher ({e}); {_still(root)}.', 'warn')
        say(f'  launcher: not checked ({e}); {_still(root)}')
        return 'offline'
    if not a or not digest(a):
        say(f'  launcher: the newest release has no {asset}; {_still(root)}')
        return f'the newest release has no {asset}'
    dest = os.path.join(root, name)
    if sha256_file(dest) == digest(a):
        say('  launcher: up to date')
        if os.name == 'nt':
            remove_classic(root)
        elif not os.access(dest, os.X_OK):
            os.chmod(dest, 0o755)
        return None
    import dl
    tmp = os.path.join(root, 'deps', asset)
    try:
        dl.fetch(a['browser_download_url'], tmp, digest(a), 'DemonsSoulsLauncher', 'launcher', size=a.get('size'),
                 timeout=120)
        with open(tmp, 'rb') as f:
            data = f.read()
    except progress.Failure as e:
        if e.code in ('network', 'tls'):
            progress.msg(f'Could not download the newer launcher ({e}); {_still(root)}.', 'warn')
            say(f'  launcher: not downloaded ({e}); {_still(root)}')
            return 'offline'
        raise
    finally:
        try:
            os.remove(tmp)
        except OSError:
            pass
    put(dest, data, 0o755)
    progress.check_written(dest, name)
    say(f'  launcher: {name} is now the one of {rel.get("tag_name", "the newest release")}')
    if os.name == 'nt':
        remove_classic(root)
    return None


if __name__ == '__main__':
    if '--install' in sys.argv:   # its own console window: a click must not pause it
        try:
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            import build
            build.no_quickedit()
        except Exception:
            pass
    a = sys.argv[1:]
    if '--launcher' in a:
        sys.exit(linux_launcher('--newest' in a))
    if '--check' in a:
        sys.exit(check())
    if '--install' in a:
        z = a[a.index('--zip') + 1] if '--zip' in a else None
        t = a[a.index('--tag') + 1] if '--tag' in a else None
        try:
            sys.exit(install(z, t))
        except (OSError, ValueError, KeyError, StopIteration, zipfile.BadZipFile, progress.Failure) as e:
            say(f'  the update failed: {e}')
            sys.exit(1)
    say(__doc__)
    sys.exit(2)
