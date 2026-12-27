"""The installer window (linux/native/installer.py) on a Steam Deck's 1280x800, driven in a copy of the port that has a
stand-in build.sh: a failed install, a finished one with the offer to delete the disc image, the discs it names."""
import os, shutil, subprocess, sys, tempfile, time, unittest
from unittest import mock

try:
    import tkinter
except ImportError:     # no Tk (the build container)
    tkinter = None

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
SHOTS = os.environ.get('DES_TEST_SHOTS')    # a shell command that takes a picture, $1 = its name

BUILD = r'''#!/bin/bash
here=$(dirname "$0")
if [ "$1" = deps ]; then
  [ -n "$FAKE_SLOW" ] && sleep 30
  [ -z "$FAKE_BOX" ] || [ -f "$here/boxed" ] || { echo "ERROR: missing: clang"; exit 1; }
  exit 0
fi
echo "==> venv"; echo "==> game"
if [ -n "$FAKE_FAIL" ]; then
  for i in $(seq 40); do echo "line $i of the log"; done
  echo "ERROR: the disc key does not fit this image: it is the key of another disc, or a digit is missing"
  exit 1
fi
for s in decrypt toolkit lift build; do echo "==> $s"; done
'''
CLEANUP = r'''import json, sys
if 'status' in sys.argv:
    print(json.dumps({'eligible': True, 'name': "Demon's Souls (USA).zip", 'token': 't', 'sidecar': {'path': '/x/disc.dkey'},
      'offer': {'title': 'Free up 8.1 GB: delete your disc image?', 'body': 'The game is installed and no longer needs ' * 6,
                'keep_label': 'Keep it', 'delete_label': 'Move the image to the trash',
                'note_bin': 'The trash does not free the space until it is emptied.'}}))
'''


def walk(w):
    yield w
    for c in w.winfo_children():
        yield from walk(c)


@unittest.skipUnless(tkinter and os.environ.get('DISPLAY'), 'needs Tk and a display')
class Installer(unittest.TestCase):
    def setUp(self):
        self.t = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.t, True)
        for d in ('linux/native', 'setup', 'tools'):
            os.makedirs(os.path.join(self.t, d))
        for f in ('linux/native/installer.py', 'setup/region.py', 'tools/iso_extract.py'):
            shutil.copy(os.path.join(ROOT, f), os.path.join(self.t, f))
        for f, text in (('linux/native/build.sh', BUILD), ('linux/native/steam.py', ''), ('setup/disc_cleanup.py', CLEANUP),
                        ('disc.iso', 'not a disc')):
            with open(os.path.join(self.t, f), 'w') as o:
                o.write(text)

    def drive(self, body, **env):
        """The window in a process of its own (it has threads, and Tk wants its thread): body gets root and helpers."""
        code = 'import sys; sys.path[:0] = [%r, %r]\nimport test_installer_ui as t\nt.run(%r, %r)\n' % (
            os.path.join(self.t, 'linux', 'native'), HERE, self.t, body)
        r = subprocess.run([sys.executable, '-W', 'ignore', '-c', code], capture_output=True, text=True, timeout=60,
                           env=dict(os.environ, XDG_DATA_HOME=os.path.join(self.t, 'data'), DES_ISO='', DES_KEY='', **env))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_a_failed_install_keeps_every_button_on_the_screen(self):
        self.drive('failed', FAKE_FAIL='1')

    def test_a_finished_install_keeps_every_button_on_the_screen(self):
        self.drive('finished')

    def test_a_half_made_container_is_completed(self):
        with open(os.path.join(self.t, 'distrobox'), 'w') as f:
            f.write('#!/bin/bash\necho "$@" >> %s/calls\n[ "$1" = list ] && echo "id | des-build | Up | arch" || '
                    'touch %s/linux/native/boxed\n' % (self.t, self.t))
        os.chmod(f.name, 0o755)
        self.drive('finished', FAKE_BOX='1', PATH=self.t + ':' + os.environ['PATH'])
        with open(os.path.join(self.t, 'calls')) as f:
            calls = f.read()
        self.assertIn('enter des-build -- sudo sh -c', calls)
        self.assertIn('pacman -Syu --noconfirm --needed clang', calls)
        self.assertNotIn('create', calls)

    def test_cancel_in_the_first_step_is_not_a_failure(self):
        self.drive('cancel', FAKE_SLOW='1')

    def test_the_packages(self):
        sys.path.insert(0, os.path.join(ROOT, 'linux', 'native'))
        import installer
        with mock.patch.object(installer.shutil, 'which', lambda c: '/usr/bin/' + c):
            for code, name in ((0, 'ffmpeg-devel'), (1, 'ffmpeg-free-devel')):
                with mock.patch.object(installer.subprocess, 'run', lambda *a, **k: mock.Mock(returncode=code)):
                    self.assertIn(name, installer.packages('fedora'))
                    self.assertFalse([p for p in installer.without_ffmpeg(installer.packages('fedora')) if 'ffmpeg' in p])
        for clang, ostree, want in ((None, True, True), ('/usr/bin/clang', True, False), (None, False, False)):
            with mock.patch.object(installer.shutil, 'which', lambda c: clang), \
                    mock.patch.object(installer, 'distro_family', lambda: 'fedora'), \
                    mock.patch.object(installer, 'is_deck', lambda: False), \
                    mock.patch.object(installer.os.path, 'exists', lambda p: ostree):
                self.assertEqual(installer.needs_box(), want)

    def test_the_discs(self):
        self.drive('discs')


def run(root_dir, what):
    import installer
    size = (1280, 800)

    def drive(root, *_a):
        def wait(cond, secs=20):
            end = time.time() + secs
            while time.time() < end and not cond():
                root.update()
                time.sleep(.01)
            assert cond(), 'timed out'
            for _ in range(20):
                root.update()
                time.sleep(.01)

        def widget(text):
            return next((w for w in walk(root) if w.winfo_class() in ('TButton', 'TLabel', 'TCheckbutton') and
                         text in str(w.cget('text')) and w.winfo_viewable()), None)

        def message(text):
            return any(w.winfo_class() == 'TLabel' and str(w.cget('textvariable')) and
                       text in str(root.getvar(str(w.cget('textvariable')))) for w in walk(root))

        def on_screen(*texts):
            for x in texts:
                w = widget(x)
                assert w is not None, x + ': not shown'
                p = w
                while p is not None:
                    top, end = w.winfo_rooty() - p.winfo_rooty(), w.winfo_rooty() + w.winfo_height() - p.winfo_rooty()
                    assert top >= 0 and end <= p.winfo_height(), '%s: cut off (%d-%d of %d)' % (x, top, end, p.winfo_height())
                    p = p.master
            assert root.winfo_height() <= size[1] - 60, 'window %d high' % root.winfo_height()

        def shot(name):
            if SHOTS:
                subprocess.run(['bash', '-c', SHOTS, 'shot', name])
        wait(lambda: widget('Install') is not None)
        on_screen('Install', 'Cancel', 'Copy report', 'Show details', 'Choose file...', 'Paste', 'Find it...')
        shot('start')
        if what == 'discs':
            import region
            for r in region.REGIONS.values():
                assert widget(r['serial']), r['serial']
            root.clipboard_clear()
            root.clipboard_append(' 00112233445566778899AABBCCDDEEFF\n')
            widget('Paste').invoke()
            assert any(w.winfo_class() == 'TEntry' and w.get() == '00112233445566778899AABBCCDDEEFF' for w in walk(root))
            return root.destroy()
        [w for w in walk(root) if w.winfo_class() == 'TEntry'][0].insert(0, os.path.join(root_dir, 'disc.iso'))
        widget('Install').invoke() if str(widget('Install').winfo_class()) == 'TButton' else \
            [w for w in walk(root) if w.winfo_class() == 'TButton' and w.cget('text') == 'Install'][0].invoke()
        if what == 'cancel':
            b = [w for w in walk(root) if w.winfo_class() == 'TButton' and w.cget('text') == 'Cancel'][0]
            wait(lambda: b.instate(['!disabled']))
            b.invoke()
            wait(lambda: message('Cancelled. Press Install to continue'))
            return root.destroy()
        if what == 'failed':
            wait(lambda: message('The install stopped') and widget('Hide details') is not None)
            shot('failed')
            on_screen('Cancel', 'Copy report', 'Hide details')
            b = [w for w in walk(root) if w.winfo_class() == 'TButton' and w.cget('text') == 'Install'][0]
            assert b.winfo_rooty() + b.winfo_height() <= root.winfo_rooty() + root.winfo_height() and b.instate(['!disabled'])
            e = [w for w in walk(root) if w.winfo_class() == 'TEntry'][1]     # the key: to be put right for the next try
            root.focus_force()
            e.focus_set()
            wait(lambda: e.winfo_rooty() >= root.winfo_rooty() and
                 e.winfo_rooty() + e.winfo_height() <= e.master.master.master.winfo_rooty() + e.master.master.master.winfo_height())
        else:
            wait(lambda: widget('Keep it') is not None)
            shot('finished')
            on_screen('Play', 'Open the launcher', 'Add to Steam', 'Keep it', 'Move the image', 'Copy report', 'Show details')
            widget('Show details').invoke()
            wait(lambda: widget('Hide details') is not None)
            shot('finished_details')
            on_screen('Play', 'Open the launcher', 'Keep it', 'Move the image', 'Copy report', 'Hide details')
        root.destroy()

    from tkinter import messagebox
    with mock.patch.object(tkinter.Misc, 'winfo_screenheight', lambda self: size[1]), \
            mock.patch.object(tkinter.Misc, 'mainloop', drive), mock.patch.object(installer, 'is_deck', lambda: True), \
            mock.patch.object(installer, 'needs_box', lambda: bool(os.environ.get('FAKE_BOX'))), \
            mock.patch.object(messagebox, 'askyesno', lambda *a, **k: True):
        # threads hand their lines over with after(): outside mainloop Tk only takes them while the window is updated
        real = tkinter.Misc.after
        import queue, threading
        jobs, main = queue.Queue(), threading.current_thread()

        def after(self, ms, func=None, *args):
            if threading.current_thread() is not main:
                return jobs.put((self, ms, func, args))
            return real(self, ms, func, *args)
        update = tkinter.Misc.update

        def pump(self):
            while not jobs.empty():
                w, ms, func, args = jobs.get()
                real(w, ms, func, *args)
            update(self)
        with mock.patch.object(tkinter.Misc, 'after', after), mock.patch.object(tkinter.Misc, 'update', pump):
            installer.main()


if __name__ == '__main__':
    unittest.main()
