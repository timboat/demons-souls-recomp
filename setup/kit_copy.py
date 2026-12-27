"""The Linux AppImage's copies into the data folder (linux/appimage/AppRun), and the one file of the kit that players
edit (setup/update.py uses player_file too). docs/NOTES.md 489.

  kit_copy.py files <kit's repo folder> <data folder>   only the files that differ
  kit_copy.py tools <AppImage's root> <deps/kit>        the tools; prints the folder to use

files: AppRun copied every file at every start. The new dates made ninja compile project/ again each time.
tools: an AppImage is mounted at another /tmp/.mount_* path at every start, and CMake writes the full paths of ninja,
clang-cl and Python into the build folder. From the second start on the build stopped while configuring. So the
tools the build uses are copied once to deps/kit/<kit-id>; usr/lib/kit-id changes only with their versions.
"""
import hashlib, os, shutil, stat, sys

INPUT_MAP = 'linux/native/input.toml'   # the keyboard and pad map: the player's own once edited
# every version of it a release or the repository has had (sha256, line ends as LF)
SHIPPED = {
    '204f22879612741194f77b2f31202b31678332da9be785f0d7affe24272d6e8f',
}
TOOLS = ('opt', 'usr/lib', 'usr/share/tcltk')   # the bundled Python finds its libraries in usr/lib


def sha(data):
    return hashlib.sha256(data.replace(b'\r\n', b'\n')).hexdigest()


def player_file(root, rel, data):
    """True when `rel` is the input map and the player changed it: the new one then goes beside it as .new. Else the
    caller writes it, and which one was written is remembered in deps/, so a later version still replaces it."""
    if rel.replace('\\', '/') != INPUT_MAP:
        return False
    path, note = os.path.join(root, *INPUT_MAP.split('/')), os.path.join(root, 'deps', 'input_map_shipped.txt')
    try:
        with open(path, 'rb') as f:
            have = sha(f.read())
    except OSError:
        have = None
    try:
        with open(note, encoding='ascii') as f:
            known = SHIPPED | {f.read().strip()}
    except (OSError, ValueError):
        known = SHIPPED
    if have is None or have == sha(data) or have in known:
        try:
            os.makedirs(os.path.dirname(note), exist_ok=True)
            with open(note, 'w', encoding='ascii') as f:
                f.write(sha(data) + '\n')
        except OSError:
            pass
        return False
    with open(path + '.new', 'wb') as f:
        f.write(data)
    print(f'  {INPUT_MAP}: you changed it, so yours stays; the new one is {INPUT_MAP}.new', file=sys.stderr, flush=True)
    return True


def copy_files(src, dst):
    """Returns how many files were written."""
    n = 0
    for d, dirs, files in os.walk(src):
        dirs.sort()
        rel = os.path.relpath(d, src)
        out = dst if rel == '.' else os.path.join(dst, rel)
        os.makedirs(out, exist_ok=True)
        for name in files:
            s, t = os.path.join(d, name), os.path.join(out, name)
            with open(s, 'rb') as f:
                data = f.read()
            mode = stat.S_IMODE(os.stat(s).st_mode) | stat.S_IWUSR
            try:
                with open(t, 'rb') as f:
                    same = f.read() == data
            except OSError:
                same = False
            if not same:
                if player_file(dst, name if rel == '.' else os.path.join(rel, name), data):
                    continue
                tmp = t + '.kit-new'
                with open(tmp, 'wb') as f:
                    f.write(data)
                os.chmod(tmp, mode)
                os.replace(tmp, t)
                n += 1
            elif stat.S_IMODE(os.stat(t).st_mode) != mode:
                os.chmod(t, mode)
    return n


def kit_id(app):
    try:
        with open(os.path.join(app, 'usr', 'lib', 'kit-id'), encoding='ascii') as f:
            k = f.read().strip()
    except (OSError, ValueError):
        k = ''
    return k if k and all(c.isalnum() or c in '.-_' for c in k) and k.strip('.') else 'unnamed'


def copy_tools(app, kits):
    """The folder with this kit's tools, copied there when it is not yet."""
    out = os.path.join(kits, kit_id(app))
    done = os.path.join(out, '.complete')
    if not os.path.isfile(done):
        print('  copying the kit\'s tools into the data folder (once per version, about 0.5 GB)', file=sys.stderr, flush=True)
        part = out + '.part'
        for old in (part, out):
            if os.path.isdir(old):
                shutil.rmtree(old)
        try:
            for t in TOOLS:
                s = os.path.join(app, *t.split('/'))
                if os.path.isdir(s):
                    shutil.copytree(s, os.path.join(part, *t.split('/')), symlinks=True)
            with open(os.path.join(part, '.complete'), 'w') as f:
                f.write('\n')
            os.replace(part, out)
        except (OSError, shutil.Error):
            shutil.rmtree(part, ignore_errors=True)
            raise
    for name in os.listdir(kits):   # an older kit's tools
        p = os.path.join(kits, name)
        if p != out and os.path.isdir(p) and not os.path.islink(p) and \
                (name.endswith('.part') or os.path.isfile(os.path.join(p, '.complete'))):
            shutil.rmtree(p, ignore_errors=True)
    return out


def main(a):
    if len(a) != 3 or a[0] not in ('files', 'tools'):
        print(__doc__, file=sys.stderr)
        return 2
    try:
        if a[0] == 'files':
            copy_files(a[1], a[2])
        else:
            print(copy_tools(a[1], a[2]))
    except (OSError, shutil.Error) as e:
        print(f'  could not copy the kit into the data folder: {e}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
