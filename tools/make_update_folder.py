#!/usr/bin/env python3
"""Make a drag-and-drop update folder for one person (not a public release).

  python tools/make_update_folder.py [--ref HEAD] [--out private/update-folder] [--label TEXT] [--name Zack]

What it makes (all in --out, plus a .zip of the same):

  READ ME FIRST.txt      the four steps, in plain words
  FILES/                 this commit's kit files for Windows, laid out exactly like the install folder:
                         drag everything INSIDE it onto the DemonsSoulsRecomp folder and choose "Replace"

It is the same set of files as a release's Windows ZIP (git archive of the commit, without linux/ and mac/):
no game, no generated code, no compiled program -- those stay in the person's own folder (game\\, port\\, deps\\,
saves, settings: the ZIP has none of them, so nothing there can be overwritten). The next BUILD.bat does the rest:
it brings the generated code up to date (compiling only the files that come out different, setup/patch_sync.py) and
says before it starts how much it will compile (setup/build_plan.py).

Every file is dated a minute ago, NOT a day back like a public release's ZIP: the build compares timestamps, so a changed
file dated before the person's last build would be skipped as "already built" (a release can date back because its
readers last built weeks ago; this folder is applied right away, maybe a day after a build). A ZIP has no time zone:
for someone west of here the files read as a few hours in the future, which BUILD.bat's fix_future_times() dates to
"now" again; east of here a few hours old, harmless unless the last build was that recent. VERSION says which commit
this is, so the launcher's "Check for updates" offers the next public release over it.
"""
import argparse, datetime, io, os, subprocess, sys, tarfile, time, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
README = """\
{title}
{rule}

This is an update for your DemonsSoulsRecomp folder. It is not a public release.

 1. Close the game and the launcher.
 2. Open the folder called FILES (next to this text). Select everything inside it
    (Ctrl+A) and drag it onto your DemonsSoulsRecomp folder (the one with SETUP.bat,
    BUILD.bat and the folder called game in it).
    Windows asks what to do with files that already exist: choose "Replace the files
    in the destination".
 3. Double-click BUILD.bat in your DemonsSoulsRecomp folder.
 4. When it finishes, start the game as usual (PLAY.bat or the launcher).

What to expect in step 3
  * It first brings the game code up to date from your own EBOOT.elf. That takes a minute
    or two, and it only replaces the files that really come out different.
  * Then it says how much it will compile. If it says "BIG UPDATE" it can take a while
    (it tells you how long, roughly). You can leave it running; closing it is safe and the
    next BUILD.bat carries on where it stopped.
  * Your game files, saves, settings and the built game stay where they are. Nothing is
    deleted; only the kit's own files are replaced.

If something goes wrong, send me logs\\build_last.txt from your DemonsSoulsRecomp folder.

({label})
"""


def git(*a, text=True):
    return subprocess.run(['git', '-C', ROOT, *a], check=True, capture_output=True, text=text).stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--ref', default='HEAD', help='commit or branch to package (default HEAD)')
    ap.add_argument('--out', default=os.path.join(ROOT, 'private', 'update-folder'))
    ap.add_argument('--label', default='', help='text for VERSION and the README footer (default: the commit)')
    ap.add_argument('--name', default='', help="whose update this is, for the README title (e.g. 'Zack')")
    a = ap.parse_args()

    sha = git('rev-parse', '--short', a.ref).strip()
    try:
        tag = git('describe', '--tags', '--abbrev=0', a.ref).strip()
    except subprocess.CalledProcessError:
        tag = 'unreleased'
    label = a.label or f'{tag}+{sha}'
    if git('status', '--porcelain', '--untracked-files=no').strip() and a.ref == 'HEAD':
        print('note: the working tree has uncommitted changes; they are NOT in the package (it is made from the commit).')

    raw = subprocess.run(['git', '-C', ROOT, 'archive', '--format=tar', a.ref], check=True, capture_output=True).stdout
    mtime = time.time() - 60
    when = time.localtime(mtime)[:6]
    files = []
    with tarfile.open(fileobj=io.BytesIO(raw)) as t:
        for m in t.getmembers():
            if not m.isfile() or m.name.startswith(('linux/', 'mac/', '.github/')):
                continue
            files.append((m.name, t.extractfile(m).read()))
    files.append(('VERSION', (label + '\n').encode()))
    names = [n for n, _ in files]
    must = ['SETUP.bat', 'BUILD.bat', 'PLAY.bat', 'setup/update.py', 'setup/build_plan.py', 'setup/patch_sync.py',
            'patches/ps3recomp-local.patch', 'patches/lifted-code.patch']
    missing = [m for m in must if m not in names]
    if missing:
        sys.exit(f'this commit lacks {missing}: is it the update branch?')
    bad = [n for n in names if n.lower().endswith(('.elf', '.self', '.sprx', '.sdat', '.pam', '.dcx', '.iso', '.dkey', '.pup'))]
    if bad:
        sys.exit(f'game files in the package?! {bad}')

    out = os.path.abspath(a.out)
    if os.path.exists(out):
        sys.exit(f'{out} exists already: remove it first (nothing is overwritten here).')
    title = f"Update for {a.name}" if a.name else 'Update'
    readme = README.format(title=title, rule='=' * len(title), label=label).replace('\n', '\r\n')
    for rel, data in files:
        p = os.path.join(out, 'FILES', *rel.split('/'))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as f:
            f.write(data)
        os.utime(p, (mtime, mtime))
    rp = os.path.join(out, 'READ ME FIRST.txt')
    with open(rp, 'w', encoding='utf-8', newline='') as f:
        f.write(readme)
    zp = out + '.zip'
    with zipfile.ZipFile(zp, 'w', zipfile.ZIP_DEFLATED) as z:
        base = os.path.basename(out)
        i = zipfile.ZipInfo(f'{base}/READ ME FIRST.txt', date_time=when)
        i.compress_type = zipfile.ZIP_DEFLATED
        z.writestr(i, readme.encode('utf-8'))
        for rel, data in files:
            i = zipfile.ZipInfo(f'{base}/FILES/{rel}', date_time=when)
            i.compress_type = zipfile.ZIP_DEFLATED
            i.external_attr = 0o644 << 16
            z.writestr(i, data)
    print(f'{len(files)} files from {a.ref} ({sha}), VERSION "{label}"')
    print(f'folder: {out}')
    print(f'zip:    {zp} ({os.path.getsize(zp) >> 10} KB)')


if __name__ == '__main__':
    main()
