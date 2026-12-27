#!/usr/bin/env python3
"""Demon's Souls - one-click installer for the native Linux build.

Choose your disc image (any disc of setup/region.py), paste its disc key if it is an encrypted (Redump) image, press Install.
The rest is automatic:
  1. the build tools: checked. CMake, Ninja and Python come portable into the port's folder (.venv, deps/python);
     the compiler and the libraries the game links (clang, lld, SDL2, glslang, SPIRV-Tools, the Vulkan
     headers, FFmpeg) are the distribution's: when they are missing they are installed through its package
     manager after a question and one password prompt (pkexec) -- the one exception to "nothing installed"
     (docs/NOTES.md fix 242; the AppImage needs none of them). On SteamOS, Bazzite and the like a "des-build"
     distrobox container is made for the compile instead, since those have no compiler of their own
  2. linux/native/build.sh with every step -- game files from your image, the EBOOT decrypted, the
     toolkit, the recompiled code, the compile -- its "==> step" lines and ninja's [n/N] drive the
     progress
  3. the applications-menu entries (where Steam's "Add a Non-Steam Game" finds them), then Play or the
     launcher (linux/native/launcher.py)
Safe to run again: every step skips what is already done, so after a failure or a Cancel, Install
continues where it stopped.

Run from a checkout (python3 linux/native/installer.py, or linux/native/install.sh, which also gets Tk
for Python if it is missing). Run on its own -- just this file -- it first clones the port (git) into the
folder it shows, branch DES_SOURCES_BRANCH (default main) of DES_SOURCES_URL.
"""
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import threading
import time
import getpass
import json

SOURCES_URL = os.environ.get('DES_SOURCES_URL', 'https://github.com/timboat/demons-souls-recomp')
SOURCES_BRANCH = os.environ.get('DES_SOURCES_BRANCH', 'main')
BOX = 'des-build'
# One disk figure for every installer (setup/deps.json need_gb): about 11 GB when installed, 14 at the peak;
# the SteamOS container (Arch image + compiler) comes on top. This was 30 here and 14 in setup.py.
NEED_GB = 14
BOX_EXTRA_GB = 8

HERE = os.path.dirname(os.path.abspath(__file__))
IN_CHECKOUT = os.path.isfile(os.path.join(HERE, 'build.sh')) and os.path.basename(HERE) == 'native'
DEFAULT_ROOT = (os.path.dirname(os.path.dirname(HERE)) if IN_CHECKOUT
                else os.path.expanduser('~/DemonsSoulsRecomp-native'))

# The discs the port is made for: (name, serial, Redump page with the "Disc Key" line). setup/region.py's when the port
# is here; this copy only for the installer run on its own, before it has cloned the port.
DISCS = [('USA', 'BLUS-30443', 'http://redump.org/disc/16199/'), ('Europe', 'BLES-00932', 'http://redump.org/disc/28776/'),
         ('Asia', 'BCAS-20071', 'http://redump.org/disc/63200/'), ('Japan', 'BCJS-30022', 'http://redump.org/disc/59863/')]
if IN_CHECKOUT:
    try:
        sys.path.insert(0, os.path.join(DEFAULT_ROOT, 'setup'))
        import region
        DISCS = [(x['name'], x['serial'], x['redump_page']) for x in region.REGIONS.values() if 'update_of' not in x]
    except (ImportError, AttributeError, KeyError):
        pass


def disc_of(path):
    """The DISCS entry of a disc image, or None: not chosen yet, not known, or the port is not here to read it with."""
    if not IN_CHECKOUT or not os.path.isfile(path):
        return None
    try:
        sys.path.insert(0, os.path.join(DEFAULT_ROOT, 'tools'))
        import iso_extract
        tid = iso_extract.title_id(path)
    except (Exception, SystemExit):     # not a disc image, or a cut-off one: Install says which
        return None
    return next((d for d in DISCS if d[1].replace('-', '') == tid), None)


# Build tools by distribution family: the compiler and the libraries linux/native/build.sh links (and git).
# CMake, Ninja (.venv) and Python with Tk (deps/python, get_python.sh) are not here: they come portable.
PACKAGES = {
    'arch': ['pacman', '-S', '--needed', '--noconfirm', 'clang', 'lld', 'sdl2', 'glslang',
             'spirv-tools', 'vulkan-headers', 'vulkan-icd-loader', 'ffmpeg', 'git'],
    'debian': ['apt-get', 'install', '-y', 'clang', 'lld', 'libsdl2-dev', 'glslang-dev',
               'glslang-tools', 'spirv-tools', 'libvulkan-dev', 'libavcodec-dev', 'libavutil-dev', 'git', 'curl'],
    'fedora': ['dnf', 'install', '-y', 'clang', 'lld', 'SDL2-devel', 'glslang-devel',
               'spirv-tools-devel', 'vulkan-loader-devel', 'vulkan-headers', 'ffmpeg-free-devel', 'git'],
}
BOX_PACKAGES = ['clang', 'lld', 'cmake', 'ninja', 'sdl2-compat', 'glslang', 'spirv-tools', 'vulkan-headers',
                'vulkan-radeon', 'vulkan-intel', 'ffmpeg', 'python', 'git']

STEPS = [  # (build.sh step, what the checklist says)
    ('deps', 'Build tools'),
    ('venv', 'Python environment'),
    ('game', 'Game files from your disc image'),
    ('decrypt', 'Decrypt the game (EBOOT)'),
    ('toolkit', 'Recompilation toolkit'),
    ('lift', 'Recompile the game code'),
    ('build', 'Compile (the long part)'),
]
WEIGHT = {'deps': 1, 'venv': 2, 'game': 8, 'decrypt': 2, 'toolkit': 4, 'lift': 13, 'build': 70}


def os_release():
    d = {}
    try:
        for line in open('/etc/os-release'):
            if '=' in line:
                k, v = line.rstrip('\n').split('=', 1)
                d[k] = v.strip('"')
    except OSError:
        pass
    return d


def distro_family():
    r = os_release()
    ids = (r.get('ID', '') + ' ' + r.get('ID_LIKE', '')).split()
    if 'steamos' in ids:
        return 'steamos'
    for fam, keys in (('arch', ('arch', 'manjaro', 'endeavouros', 'cachyos')),
                      ('debian', ('debian', 'ubuntu', 'linuxmint', 'pop')),
                      ('fedora', ('fedora', 'rhel', 'nobara', 'bazzite'))):
        if any(k in ids for k in keys):
            return fam
    return None


def is_deck():
    try:
        return (open('/sys/class/dmi/id/board_vendor').read().strip() == 'Valve' and
                open('/sys/class/dmi/id/product_name').read().strip() in ('Jupiter', 'Galileo'))
    except OSError:
        return False


def needs_box():
    """The compile needs a container: SteamOS, or a system whose own files cannot be added to (SteamOS under another name
    on a Deck; Bazzite, Silverblue, Kinoite) and that has no compiler."""
    return distro_family() == 'steamos' or ((is_deck() or os.path.exists('/run/ostree-booted')) and
                                            not shutil.which('clang'))


def packages(family):
    """The command that installs the build tools, or None. Fedora with RPM Fusion's FFmpeg: its own headers, the free
    ones conflict with it and dnf then installs nothing at all."""
    pk = PACKAGES.get(family)
    if family == 'fedora' and shutil.which('rpm') and subprocess.run(
            ['rpm', '-q', 'ffmpeg-libs'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
        pk = ['ffmpeg-devel' if p == 'ffmpeg-free-devel' else p for p in pk]
    return pk


def without_ffmpeg(pk):
    """The same command without FFmpeg's headers: the game then builds without its movies."""
    return [p for p in pk if p not in ('ffmpeg', 'ffmpeg-devel', 'ffmpeg-free-devel', 'libavcodec-dev', 'libavutil-dev')]


def box_tools_cmd():
    """The shell line that puts the build tools into the container. A stopped pacman leaves its lock behind: it goes, unless
    a pacman runs (the container sees the whole system's processes)."""
    inside = ('grep -qx pacman /proc/[0-9]*/comm 2>/dev/null || rm -f /var/lib/pacman/db.lck; '
              'pacman -Syu --noconfirm --needed ' + ' '.join(BOX_PACKAGES))
    return 'distrobox enter %s -- sudo sh -c %s' % (BOX, shlex.quote(inside))


def box_exists():
    if not shutil.which('distrobox'):
        return False
    try:
        out = subprocess.run(['distrobox', 'list'], capture_output=True, text=True, timeout=60).stdout
    except (OSError, subprocess.SubprocessError):
        return False
    return any(len(c) > 1 and c[1].strip() == BOX for c in (l.split('|') for l in out.splitlines()))


def key_ok(k):
    k = k.strip()
    return not k or re.fullmatch(r'[0-9A-Fa-f]{32}', k) is not None or os.path.isfile(os.path.expanduser(k))


def main():
    try:
        import tkinter as tk
        from tkinter import ttk, filedialog, messagebox
        os.environ.pop('DES_TK_PYTHON', None)
    except ImportError:
        py = os.path.join(DEFAULT_ROOT, 'deps', 'python', 'bin', 'python3')     # as in launcher.py
        if IN_CHECKOUT and os.access(py, os.X_OK) and os.path.realpath(py) != os.path.realpath(sys.executable or '') and \
                not os.environ.get('DES_TK_PYTHON'):
            os.environ['DES_TK_PYTHON'] = '1'
            os.execv(py, [py, os.path.abspath(__file__)] + sys.argv[1:])
        print('The installer needs Python with Tk (tkinter). Run linux/native/install.sh: it downloads a portable '
              'Python that has it into deps/python (nothing is installed system-wide).')
        return 1

    root = tk.Tk()
    root.title("Demon's Souls - install (native Linux)")
    style = ttk.Style(root)
    if 'clam' in style.theme_names():
        style.theme_use('clam')
    style.configure('Big.TButton', font=('TkDefaultFont', 12, 'bold'), padding=(18, 8))
    style.configure('Horizontal.TProgressbar', background='#3584e4')   # clam's own fill is light grey: full looks empty
    family = distro_family()
    st = {'proc': None, 'cancelled': False, 'step': None, 'started': 0.0, 'done_steps': set()}

    # The bar, the message, the details and the buttons keep their place at the bottom; the rest scrolls when the screen
    # is too low for all of it (a Steam Deck is 800 px tall, and a failed install opens the details).
    foot = ttk.Frame(root, padding=(14, 0, 14, 14))
    foot.pack(side='bottom', fill='x')
    canvas = tk.Canvas(root, highlightthickness=0, takefocus=0, yscrollincrement=1,
                       background=style.lookup('TFrame', 'background'))
    vbar = ttk.Scrollbar(root, orient='vertical', command=canvas.yview, takefocus=0)
    canvas.configure(yscrollcommand=vbar.set)
    canvas.pack(side='left', fill='both', expand=True)
    outer = ttk.Frame(canvas, padding=14)
    outer_id = canvas.create_window(0, 0, anchor='nw', window=outer)

    def fit(_e=None):
        canvas.configure(scrollregion=(0, 0, 1, outer.winfo_reqheight()))
        canvas.itemconfigure(outer_id, width=canvas.winfo_width())
        if outer.winfo_reqheight() > canvas.winfo_height():
            vbar.pack(side='right', fill='y', before=canvas)
        else:
            vbar.pack_forget()
            canvas.yview_moveto(0)
    canvas.bind('<Configure>', fit)
    outer.bind('<Configure>', fit)

    def see(e):     # Tab goes to an item that is scrolled away
        if str(e.widget).startswith(str(outer) + '.') and outer.winfo_reqheight() > canvas.winfo_height():
            y, first = e.widget.winfo_rooty() - outer.winfo_rooty(), canvas.canvasy(0)
            if y < first or y + e.widget.winfo_height() > first + canvas.winfo_height():
                canvas.yview_moveto(max(0, y - 40) / outer.winfo_reqheight())
    root.bind_all('<FocusIn>', see, add='+')

    def wheel(e):
        if str(e.widget).startswith(str(canvas)) and outer.winfo_reqheight() > canvas.winfo_height():
            canvas.yview_scroll(-60 if e.num == 4 else 60, 'units')
    root.bind_all('<Button-4>', wheel, add='+')
    root.bind_all('<Button-5>', wheel, add='+')
    foot_was = {'h': 0}

    def resize(_e=None):
        """The window follows the bottom part (details, Play, the offer) up to the height of the screen."""
        h = foot.winfo_reqheight()
        if h != foot_was['h'] and root.state() == 'normal':
            foot_was['h'] = h
            w = max(outer.winfo_reqwidth() + vbar.winfo_reqwidth(), foot.winfo_reqwidth(), root.winfo_width())
            root.geometry('%dx%d' % (w, min(outer.winfo_reqheight() + h, root.winfo_screenheight() - 60)))
    foot.bind('<Configure>', resize)

    ttk.Label(outer, text="Install Demon's Souls", font=('TkDefaultFont', 16, 'bold')).pack(anchor='w')
    ttk.Label(outer, wraplength=740, justify='left',
              text='The native Linux build of the PC port, made on this computer from your own copy of the game '
                   '(Demon\'s Souls for PS3: %s). Nothing of the game is downloaded.'
                   % ', '.join('%s %s' % d[:2] for d in DISCS)).pack(anchor='w', pady=(2, 10))
    if is_deck():
        ttk.Label(outer, wraplength=740, justify='left', foreground='#666',
                  text='On the Steam Deck, install in desktop mode: the right trackpad moves the pointer, the right '
                       'trigger clicks, Steam + X opens the keyboard. The touch screen works too. The finished game '
                       'plays with the controller.').pack(anchor='w', pady=(0, 10))

    form = ttk.Frame(outer)
    form.pack(fill='x')
    iso = tk.StringVar(value=os.environ.get('DES_ISO', ''))
    key = tk.StringVar(value=os.environ.get('DES_KEY', ''))
    dest = tk.StringVar(value=DEFAULT_ROOT)

    ttk.Label(form, text='1. Your disc image', font=('TkDefaultFont', 10, 'bold')).grid(row=0, column=0, columnspan=3, sticky='w')
    e_iso = ttk.Entry(form, textvariable=iso, width=56)
    e_iso.grid(row=1, column=0, sticky='we', pady=2)

    def pick_iso():
        p = filedialog.askopenfilename(title='Your Demon\'s Souls disc image (.iso, or a Redump .zip)',
                                       filetypes=[('Disc images', '*.iso *.ISO *.zip *.ZIP'), ('All files', '*')])
        if p:
            iso.set(p)

    def pick_folder():
        p = filedialog.askdirectory(title='A dumped disc folder (the one holding PS3_GAME)')
        if p:
            iso.set(p)
    b1 = ttk.Button(form, text='Choose file...', command=pick_iso)
    b1.grid(row=1, column=1, padx=(6, 0))
    b2 = ttk.Button(form, text='Folder...', command=pick_folder)
    b2.grid(row=1, column=2, padx=(6, 0))
    ttk.Label(form, foreground='#666', text='an .iso, a Redump .zip, or a dumped disc folder (holding PS3_GAME)').grid(
        row=2, column=0, columnspan=3, sticky='w')

    ttk.Label(form, text='2. Its disc key', font=('TkDefaultFont', 10, 'bold')).grid(row=3, column=0, columnspan=3, sticky='w', pady=(10, 0))
    e_key = ttk.Entry(form, textvariable=key, width=56, font=('TkFixedFont', 10))
    e_key.grid(row=4, column=0, sticky='we', pady=2)

    def open_redump(_e=None):
        """The Redump page of the chosen image's disc; the list of discs when that is not known."""
        d = disc_of(os.path.expanduser(iso.get().strip()))
        if d:
            return open_page(d[2])
        discs.tk_popup(b3.winfo_rootx(), b3.winfo_rooty() + b3.winfo_height())

    def open_page(url):
        subprocess.Popen(['xdg-open', url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def paste_key():    # no keyboard needed for it on a Steam Deck
        try:
            key.set(root.clipboard_get().strip())
        except tk.TclError:
            pass        # nothing on the clipboard, or no text
    b5 = ttk.Button(form, text='Paste', command=paste_key)
    b5.grid(row=4, column=1, padx=(6, 0))
    b3 = ttk.Button(form, text='Find it...', command=open_redump)
    b3.grid(row=4, column=2, padx=(6, 0))
    discs = tk.Menu(b3, tearoff=0)
    for name, serial, url in DISCS:
        discs.add_command(label='%s (%s) on Redump' % (name, serial), command=lambda u=url: open_page(u))
    ttk.Label(form, foreground='#666', wraplength=740, justify='left',
              text='The 32-character "Disc Key" on Redump\'s page for your disc: "Find it..." opens the page. Only an '
                   'encrypted (Redump) image needs it; a decrypted .iso or a disc folder does not, and a .dkey file next '
                   'to the image is found on its own.').grid(row=5, column=0, columnspan=3, sticky='w')

    ttk.Label(form, text='3. Install into', font=('TkDefaultFont', 10, 'bold')).grid(row=6, column=0, columnspan=3, sticky='w', pady=(10, 0))
    e_dest = ttk.Entry(form, textvariable=dest, width=56)
    e_dest.grid(row=7, column=0, sticky='we', pady=2)

    def pick_dest():
        p = filedialog.askdirectory(title='Where the game is built (about %d GB)' % need_gb(), mustexist=False)
        if p:
            dest.set(p)
    b4 = ttk.Button(form, text='Change...', command=pick_dest)
    b4.grid(row=7, column=1, columnspan=2, sticky='we', padx=(6, 0))
    if IN_CHECKOUT:   # this checkout is where the build goes
        e_dest.configure(state='disabled')
        b4.configure(state='disabled')
    space = tk.StringVar()
    ttk.Label(form, textvariable=space, foreground='#666').grid(row=8, column=0, columnspan=3, sticky='w')
    # the Asian and Japanese discs' official update 1.04 (mac/setup_steps.py step_update; DES_UPDATE)
    upd = tk.BooleanVar(value=os.environ.get('DES_UPDATE', '1').strip() != '0')
    c_upd = ttk.Checkbutton(form, variable=upd, text='Install the game\'s official update 1.04 (Asian and Japanese '
                                                      'discs only; downloaded from Sony\'s update server, 48 MB)')
    c_upd.grid(row=9, column=0, columnspan=3, sticky='w', pady=(10, 0))
    form.columnconfigure(0, weight=1)

    def game_there(rd):     # all of it: .extracted is written when the extraction is complete
        return os.path.isfile(os.path.join(rd, 'game', '.extracted')) and \
            os.path.isfile(os.path.join(rd, 'game', 'PS3_GAME', 'USRDIR', 'EBOOT.BIN'))

    def need_gb():
        rd = os.path.abspath(os.path.expanduser(dest.get().strip() or DEFAULT_ROOT))
        n = max(2, NEED_GB - (8 if game_there(rd) else 0))   # game/ is there: the image's 8 GB are not needed
        return n + (BOX_EXTRA_GB if needs_box() and not box_exists() else 0)

    def update_space(*_):
        d = dest.get().strip() or DEFAULT_ROOT
        while d and not os.path.isdir(d):
            d = os.path.dirname(d)
        try:
            free = shutil.disk_usage(d or '/').free / 1e9
            space.set('%.0f GB free there; the install needs about %d GB.' % (free, need_gb()))
        except OSError:
            space.set('')
    dest.trace_add('write', update_space)
    update_space()

    # --- progress -----------------------------------------------------------------------------------------
    prog = ttk.Frame(outer)
    prog.pack(fill='x', pady=(12, 0))
    checks = {}
    for i, (s, label) in enumerate(STEPS):
        var = tk.StringVar(value='     ' + label)
        ttk.Label(prog, textvariable=var).grid(row=i // 2, column=i % 2, sticky='w', padx=(0, 20))
        checks[s] = (var, label)
    bar = ttk.Progressbar(foot, maximum=100, mode='determinate')
    bar.pack(fill='x', pady=(8, 0))
    msg = tk.StringVar(value='')
    ttk.Label(foot, textvariable=msg, wraplength=740, justify='left').pack(anchor='w', pady=(4, 0))

    logframe = ttk.Frame(foot)
    logbox = tk.Text(logframe, height=8, wrap='none', font=('TkFixedFont', 9))
    sb = ttk.Scrollbar(logframe, command=logbox.yview)
    logbox.configure(yscrollcommand=sb.set, state='disabled')
    sb.pack(side='right', fill='y')
    logbox.pack(side='left', fill='both', expand=True)
    shown = {'log': False}

    def toggle_log():
        if shown['log']:
            logframe.pack_forget()
        else:
            logframe.pack(fill='both', expand=True, pady=(6, 0), before=btns)
        shown['log'] = not shown['log']
        b_log.configure(text='Hide details' if shown['log'] else 'Show details')

    def log(text):
        logbox.configure(state='normal')
        logbox.insert('end', text)
        if int(logbox.index('end-1c').split('.')[0]) > 5000:
            logbox.delete('1.0', '1500.0')
        logbox.see('end')
        logbox.configure(state='disabled')

    btns = ttk.Frame(foot)
    btns.pack(fill='x', pady=(10, 0))
    b_install = ttk.Button(btns, text='Install', style='Big.TButton')
    b_install.pack(side='left')
    b_cancel = ttk.Button(btns, text='Cancel', state='disabled')
    b_cancel.pack(side='left', padx=8)
    b_log = ttk.Button(btns, text='Show details', command=toggle_log)
    b_log.pack(side='right')

    def copy_report():   # the end of the log and the failure, without the user name, for a GitHub issue
        lines = logbox.get('1.0', 'end').strip().splitlines()[-200:]
        text = msg.get() + '\n\n' + '\n'.join(lines)
        for secret, repl in ((os.path.expanduser('~'), '~'), (getpass.getuser(), '<user>')):
            if len(secret) > 1:
                text = text.replace(secret, repl)
        root.clipboard_clear()
        root.clipboard_append(text)
        messagebox.showinfo('Demon\'s Souls', 'The report is on the clipboard (your user name is removed). Paste it into the '
                            'GitHub issue.')
    ttk.Button(btns, text='Copy report', command=copy_report).pack(side='right', padx=6)
    after = ttk.Frame(foot)   # Play / launcher, once installed
    offer = ttk.Frame(foot)   # the offer to delete the disc image, once the installer has proved nothing needs it

    inputs = (e_iso, e_key, e_dest, b1, b2, b4, b5, c_upd)

    def set_busy(busy):
        for w in inputs:
            if w in (e_dest, b4) and IN_CHECKOUT:
                continue
            w.configure(state='disabled' if busy else 'normal')
        b_install.configure(state='disabled' if busy else 'normal')
        b_cancel.configure(state='normal' if busy else 'disabled')

    def mark(step, state):
        var, label = checks[step]
        var.set({'run': '  >  ', 'ok': '  ✓  ', 'fail': '  ✗  ', '': '     '}[state] + label)

    def progress(step, frac=0.0):
        done = sum(WEIGHT[s] for s, _ in STEPS if s in st['done_steps'])
        cur = WEIGHT.get(step, 0) * max(0.0, min(1.0, frac))
        bar['value'] = 100.0 * (done + cur) / sum(WEIGHT.values())

    # --- running things -----------------------------------------------------------------------------------
    def run(argv, cwd, env, on_line, on_done):
        log('\n$ ' + ' '.join(shlex.quote(a) for a in argv) + '\n')
        try:
            p = subprocess.Popen(argv, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                 text=True, bufsize=1, start_new_session=True)
        except OSError as e:
            log('could not start: %s\n' % e)
            root.after(0, on_done, 127)
            return
        st['proc'] = p

        def reader():
            for line in p.stdout:
                root.after(0, log, line)
                if on_line:
                    root.after(0, on_line, line)
            code = p.wait()
            root.after(0, finish, code)

        def finish(code):
            st['proc'] = None
            if st['cancelled']:
                return fail('Cancelled. Press Install to continue where it stopped.')
            on_done(code)
        threading.Thread(target=reader, daemon=True).start()

    def fail(text):
        msg.set(text)
        set_busy(False)
        canvas.yview_moveto(0)      # the image and the key, to put them right
        if st['step']:
            mark(st['step'], 'fail')
        if not shown['log']:
            toggle_log()

    def root_dir():
        return os.path.abspath(os.path.expanduser(dest.get().strip() or DEFAULT_ROOT))

    def build_env():
        e = dict(os.environ)
        e['DES_ISO'] = os.path.expanduser(iso.get().strip())
        k = key.get().strip()
        if k:
            e['DES_KEY'] = os.path.expanduser(k) if os.path.isfile(os.path.expanduser(k)) else k
        else:
            e.pop('DES_KEY', None)
        e['DES_UPDATE'] = '1' if upd.get() else '0'
        e['DS_PROGRESS'] = 'jsonl'   # setup/progress.py: the Python steps' '@@DS {json}' events (docs/LAUNCHER.md)
        e['DS_NATIVE'] = '1'         # setup/disc_cleanup.py verify: the program is in port/build_linux
        return e

    def start():
        st['cancelled'] = False
        st['box_tried'] = False
        st['error'] = ''
        st['done_steps'] = set()
        for s, _ in STEPS:
            mark(s, '')
        after.pack_forget()
        img = os.path.expanduser(iso.get().strip())
        rd = root_dir()
        have_game = game_there(rd)
        if not have_game and not (img and os.path.exists(img)):
            messagebox.showinfo('Demon\'s Souls', 'Choose your disc image (or a dumped disc folder) first.')
            return
        if not key_ok(key.get()):
            messagebox.showinfo('Demon\'s Souls', 'The disc key is 32 characters, 0-9 and A-F (Redump\'s "Disc Key" '
                                'line), or the path of a .dkey file. Leave it empty for a decrypted image.')
            return
        if img.lower().endswith('.zip') and not key.get().strip() and not have_game:
            stem = os.path.splitext(img)[0]
            near = [f for f in os.listdir(os.path.dirname(img) or '.') if f.lower().endswith('.dkey')]
            if not os.path.isfile(stem + '.dkey') and not near:
                if not messagebox.askyesno('Demon\'s Souls', 'A Redump .zip is encrypted and needs its disc key '
                                           '(the "Find it..." button). Try without one anyway?'):
                    return
        try:
            free = shutil.disk_usage(rd if os.path.isdir(rd) else os.path.dirname(rd) or '/').free / 1e9
            if free < need_gb() and not have_game and not messagebox.askyesno(
                    'Demon\'s Souls', 'Only %.0f GB is free there and the install needs about %d GB. Go on anyway?'
                    % (free, need_gb())):
                return
        except OSError:
            pass
        set_busy(True)
        canvas.yview_moveto(1)      # the list of steps
        st['started'] = time.time()
        tick()
        get_sources()

    def tick():
        if st['proc'] is not None or b_cancel.instate(['!disabled']):
            m = int(time.time() - st['started']) // 60
            if st['step'] == 'build':
                root.title("Demon's Souls - installing (%d%%, %d min)" % (bar['value'], m))
            root.after(5000, tick)
        else:
            root.title("Demon's Souls - install (native Linux)")

    # 0. the sources: this checkout, or a clone
    def get_sources():
        rd = root_dir()
        if os.path.isfile(os.path.join(rd, 'linux', 'native', 'build.sh')):
            return tools()
        if os.path.exists(rd) and os.listdir(rd):
            return fail('%s is not empty and holds no copy of the port. Choose an empty or new folder.' % rd)
        if not shutil.which('git'):
            return need_tools('git is needed to download the port.')
        msg.set('Downloading the port (git clone, about 100 MB)...')
        os.makedirs(os.path.dirname(rd), exist_ok=True)
        run(['git', 'clone', '--branch', SOURCES_BRANCH, '--depth', '1', SOURCES_URL, rd], None, dict(os.environ),
            None, lambda code: tools() if code == 0 else
            fail('The download failed (git clone, exit code %d). Check the internet connection and press Install '
                 'again.' % code))

    # 1. the build tools
    def tools():
        st['step'] = 'deps'
        mark('deps', 'run')
        msg.set('Checking the build tools...')
        rd = root_dir()
        run(['bash', os.path.join(rd, 'linux', 'native', 'build.sh'), 'deps'], rd, build_env(), None,
            lambda code: build() if code == 0 else need_tools(None))

    def need_tools(why):
        if needs_box():
            if why:     # git, on the system itself
                return fail(why + ' Install it and press Install again.')
            if not shutil.which('distrobox'):
                return fail('This system has no compiler of its own, and distrobox, which this installer uses to get one, is '
                            'not here. Install distrobox and press Install again, or use the AppImage from the releases '
                            'page: it brings its own tools.')
            new = not box_exists()
            if not new and st['box_tried']:
                return fail('The build container "%s" is missing tools (see the details). Press Install to try '
                            'again after fixing it, or remove it (distrobox rm %s) and let Install make it '
                            'anew.' % (BOX, BOX))
            if not messagebox.askyesno('Demon\'s Souls', (
                    'This system has no compiler of its own, so the game is compiled in a container ("%s", Arch Linux, '
                    'about 2 GB downloaded once). Make it now?' if new else
                    'The build container "%s" is there but not complete: some tools are missing. Install them into it '
                    'now (up to 2 GB downloaded)?') % BOX):
                return fail('Stopped: the build container is needed on this system.')
            st['box_tried'] = True
            msg.set('Making the build container (a few minutes)...' if new else 'Completing the build container...')
            cmd = box_tools_cmd()
            if new:
                nvidia = '--nvidia ' if os.path.exists('/proc/driver/nvidia') else ''
                cmd = 'distrobox create -Y %s-n %s -i docker.io/library/archlinux:latest && %s' % (nvidia, BOX, cmd)
            return run(['bash', '-c', cmd], None, dict(os.environ), None,
                       lambda code: tools() if code == 0 else
                       fail('The build container could not be %s (exit code %d; the details say why).'
                            % ('made' if new else 'completed', code)))
        pk = packages(family)
        if not pk:
            return fail((why + ' ' if why else '') + 'Install the build tools your distribution names for: clang, lld, '
                        'SDL2, glslang, SPIRV-Tools, the Vulkan headers, FFmpeg (libavcodec), git. Then press Install '
                        'again.')
        line = ' '.join(pk)
        if not shutil.which('pkexec'):
            return fail('Missing build tools. Install them in a terminal, then press Install again:\n  sudo ' + line)
        if not messagebox.askyesno('Demon\'s Souls', (why + '\n\n' if why else '') + 'Some build tools are missing. '
                                   'Install them now? Your password is asked for, then this runs:\n\n' + line):
            return fail('Stopped: the build tools are needed. In a terminal: sudo ' + line)
        msg.set('Installing the build tools...')
        def install(pk, last):
            argv = ['pkexec'] + pk
            if family == 'debian':      # one broken extra source fails the update, not the install
                argv = ['pkexec', 'sh', '-c', 'apt-get update; ' + ' '.join(pk)]

            def done(code):
                if code == 0:
                    return get_sources()
                if family == 'fedora' and not last and code not in (126, 127):      # those: no password given
                    msg.set('That did not work. Trying once more without FFmpeg: the game then skips its movies...')
                    return install(without_ffmpeg(pk), True)
                fail('Installing the build tools failed (exit code %d). In a terminal: sudo %s' % (code, line))
            run(argv, None, dict(os.environ, DEBIAN_FRONTEND='noninteractive'), None, done)
        install(pk, False)

    # 2. everything else: linux/native/build.sh
    def build():
        st['done_steps'].add('deps')
        mark('deps', 'ok')
        progress('venv')
        rd = root_dir()
        msg.set('Installing. The compile takes a while: about an hour on a Steam Deck, less on a desktop PC.')

        def on_line(line):
            if line.startswith('@@DS '):   # setup/progress.py: protocol v1, one JSON object a line
                try:
                    ev = json.loads(line[5:])
                except ValueError:
                    return
                if ev.get('ev') == 'progress' and ev.get('id') == st['step'] and ev.get('id') in checks and ev.get('total'):
                    progress(ev['id'], min(1.0, ev.get('done', 0) / ev['total']))
                elif ev.get('ev') == 'error' and ev.get('text'):
                    st['error'] = str(ev['text']).strip()
                return
            if line.startswith('==> '):
                s = line[4:].split(' ', 1)[0].strip()
                if st['step'] and st['step'] != s and st['step'] in checks:
                    st['done_steps'].add(st['step'])
                    mark(st['step'], 'ok')
                if s in checks:
                    st['step'] = s
                    mark(s, 'run')
                    progress(s)
                return
            m = re.match(r'\[(\d+)/(\d+)\]', line)
            if m and st['step'] == 'build':
                progress('build', int(m.group(1)) / max(1, int(m.group(2))))
            elif line.startswith('ERROR: '):
                st['error'] = line[7:].strip()

        def on_done(code):
            if code == 0:
                for s, _ in STEPS:
                    st['done_steps'].add(s)
                    mark(s, 'ok')
                bar['value'] = 100
                # the icon and the Steam artwork, cut from the disc's own background picture
                msg.set('Making the icon and the Steam artwork...')
                return run([sys.executable or 'python3', os.path.join(rd, 'linux', 'native', 'steam.py'), 'art'],
                           rd, dict(os.environ), None, lambda _code: finished())
            text = st.get('error', '')
            text = (text[0].upper() + text[1:]).rstrip('.') + '.' if text else ''
            fail('The install stopped%s. %sPress Install to try again; it continues where it stopped.' % (
                ' at "%s"' % checks[st['step']][1] if st['step'] in checks else '',
                (text + ' ') if text else '(The details below say why.) '))
        run(['bash', os.path.join(rd, 'linux', 'native', 'build.sh'),
             'venv', 'game', 'decrypt', 'toolkit', 'lift', 'build'], rd, build_env(), on_line, on_done)

    # 3. done: menu entries, Play / launcher
    def finished():
        set_busy(False)
        rd = root_dir()
        launcher = os.path.join(rd, 'linux', 'native', 'launcher.py')
        try:
            add_menu_entries(rd, launcher)
            extra = ' "Demon\'s Souls (native)" is in your applications menu; Add to Steam puts it in your library.'
        except OSError:
            extra = ''
        msg.set('Installed in %d minutes.%s' % (int(time.time() - st['started']) // 60, extra))
        for w in after.winfo_children():
            w.destroy()
        py = sys.executable or 'python3'
        ttk.Button(after, text='Play', style='Big.TButton',
                   command=lambda: (subprocess.Popen([py, launcher, '--play'], cwd=rd, start_new_session=True),
                                    root.destroy())).pack(side='left')
        ttk.Button(after, text='Open the launcher (settings)',
                   command=lambda: (subprocess.Popen([py, launcher], cwd=rd, start_new_session=True),
                                    root.destroy())).pack(side='left', padx=8)
        ttk.Button(after, text='Add to Steam', command=lambda: add_to_steam(rd)).pack(side='left')
        after.pack(fill='x', pady=(10, 0), before=btns)
        offer_cleanup(rd)

    def offer_cleanup(rd):
        """Only when `disc_cleanup.py verify` proves the finished game does not need the image any more (every step is a no-op with
        the image forbidden, setup/disc_cleanup.py), and the recorded file is still what was installed from. Keep is the default;
        nothing is deleted without the second button, and only the one recorded file (to the trash, never os.remove)."""
        py = os.path.join(rd, '.venv', 'bin', 'python')
        py = py if os.path.isfile(py) else (sys.executable or 'python3')
        cleanup = os.path.join(rd, 'setup', 'disc_cleanup.py')
        if not os.path.isfile(cleanup):
            return

        def status(code):
            if code != 0:
                return
            try:
                r = subprocess.run([py, cleanup, 'status', '--root', rd], capture_output=True, text=True, timeout=60)
                info = json.loads(r.stdout.strip().splitlines()[-1])
            except (OSError, subprocess.SubprocessError, ValueError, IndexError):
                return
            for w in offer.winfo_children():
                w.destroy()
            if not info.get('eligible'):
                if info.get('kind') == 'folder' and info.get('reason_text'):   # a dumped folder is never deleted for you
                    ttk.Label(offer, text=info['reason_text'][0], wraplength=740, justify='left', foreground='#666').pack(anchor='w')
                    offer.pack(fill='x', pady=(10, 0), before=btns)
                return
            o = info['offer']
            ttk.Label(offer, text=o['title'], font=('TkDefaultFont', 11, 'bold')).pack(anchor='w')
            ttk.Label(offer, text=o['body'], wraplength=740, justify='left').pack(anchor='w', pady=(4, 2))
            ttk.Label(offer, text=o['note_bin'], foreground='#666').pack(anchor='w')
            key_var = tk.BooleanVar(value=False)
            if info.get('sidecar'):
                ttk.Checkbutton(offer, variable=key_var, text='Also move the key file %s (unticked: keep it)'
                                % os.path.basename(info['sidecar']['path'])).pack(anchor='w')
            row = ttk.Frame(offer)
            row.pack(anchor='w', pady=(6, 0))

            def keep():
                offer.pack_forget()
                msg.set('The disc image was kept. Nothing was deleted.')

            def delete():
                if not messagebox.askyesno('Delete the disc image?', 'Move %s to the trash?\n\nThe installer checked that the '
                                           'game no longer needs it. Keep it if you want to install on another PC or in '
                                           'another folder later.' % info['name'], default='no'):
                    return
                argv = [py, cleanup, 'trash', '--root', rd, '--token', info['token']] + (['--with-key'] if key_var.get() else [])
                try:
                    r = subprocess.run(argv, capture_output=True, text=True, timeout=300)
                    res = json.loads(r.stdout.strip().splitlines()[-1])
                except (OSError, subprocess.SubprocessError, ValueError, IndexError):
                    res = {'ok': False, 'message': 'The disc image was not touched.'}
                offer.pack_forget()
                msg.set(res.get('message', '') + (' The trash does not free the space until it is emptied.' if res.get('ok') else ''))
            b_keep = ttk.Button(row, text=o['keep_label'], command=keep)
            b_keep.pack(side='left')
            ttk.Button(row, text=o['delete_label'], command=delete).pack(side='left', padx=8)
            offer.pack(fill='x', pady=(10, 0), before=btns)
            b_keep.focus_set()   # Keep is the default
        run([py, cleanup, 'verify'], rd, dict(build_env(), DS_NATIVE='1'), None, status)

    def add_to_steam(rd):
        if subprocess.run(['pgrep', '-x', 'steam'], stdout=subprocess.DEVNULL).returncode == 0 and \
                not messagebox.askyesno('Demon\'s Souls', 'Steam has to close for a moment to add the game (it '
                                        'rewrites its list of games when it exits), then it opens again. Go on?'):
            return
        msg.set('Adding Demon\'s Souls to Steam, with its artwork...')
        set_busy(True)

        def done(code):
            set_busy(False)
            msg.set('In your Steam library as "Demon\'s Souls", with artwork from your disc. In game mode it opens '
                    'the launcher: press A on Play, or Start.' if code == 0 else
                    'Adding it to Steam failed (exit code %d; the details say why).' % code)
            if code and not shown['log']:
                toggle_log()
        run([sys.executable or 'python3', os.path.join(rd, 'linux', 'native', 'steam.py'), 'add', '--restart-steam'],
            rd, dict(os.environ), None, done)

    def add_menu_entries(rd, launcher):
        apps = os.path.join(os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'applications')
        os.makedirs(apps, exist_ok=True)
        icon = 'applications-games'
        for c in (os.path.join(rd, 'port', 'steam_art', 'icon.png'), os.path.join(rd, 'game', 'PS3_GAME', 'ICON0.PNG')):
            if os.path.isfile(c):
                icon = c
                break
        py = shlex.quote(sys.executable or 'python3')
        for fname, name, extra in (('demons-souls-native.desktop', "Demon's Souls (native)", ''),
                                   ('demons-souls-native-play.desktop', "Demon's Souls (native) - play", ' --play')):
            with open(os.path.join(apps, fname), 'w') as f:
                f.write('[Desktop Entry]\nType=Application\nName=%s\nExec=%s %s%s\nIcon=%s\nTerminal=false\n'
                        'Categories=Game;\nPath=%s\n' % (name, py, shlex.quote(launcher), extra, icon, rd))

    def cancel():
        p = st['proc']
        if not p or p.poll() is not None:
            return
        st['cancelled'] = True
        try:
            os.killpg(p.pid, signal.SIGTERM)
        except OSError:
            pass
        if st['step'] == 'build' and box_exists():   # the compile runs inside the container, outside this group
            subprocess.Popen(['distrobox', 'enter', BOX, '--', 'pkill', '-TERM', '-f', 'ninja -C ' + root_dir()],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def on_close():
        if st['proc'] is not None and st['proc'].poll() is None:
            if not messagebox.askyesno('Demon\'s Souls', 'The install is running. Stop it and quit? Install '
                                       'continues where it stopped next time.'):
                return
            cancel()
        root.destroy()

    b_install.configure(command=start)
    b_cancel.configure(command=cancel)
    root.protocol('WM_DELETE_WINDOW', on_close)
    if IN_CHECKOUT and os.access(os.path.join(DEFAULT_ROOT, 'port', 'build_linux', 'DemonsSoulsRecomp'), os.X_OK):
        msg.set('This copy is installed already. Install again checks every step and rebuilds what changed.')
    root.update_idletasks()
    canvas.configure(width=outer.winfo_reqwidth(), height=outer.winfo_reqheight())
    resize()
    root.minsize(outer.winfo_reqwidth() + vbar.winfo_reqwidth(), 500)
    root.mainloop()
    return 0


if __name__ == '__main__':
    sys.exit(main())
