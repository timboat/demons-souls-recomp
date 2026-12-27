"""The Saves / Mods windows open and list (needs a display; skipped without one: the headless logic is in
test_launcher_data.py)."""
import os, sys, tempfile, time, unittest
from unittest import mock
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))

try:
    import tkinter
    _r = tkinter.Tk()
    _r.destroy()
    HAVE_TK = True
except Exception:   # no tkinter, or no display
    HAVE_TK = False


@unittest.skipUnless(HAVE_TK, 'no display')
class Windows(unittest.TestCase):
    def test_saves_and_mods(self):
        import launcher, launcher_data as D
        with tempfile.TemporaryDirectory() as t:
            os.environ['PS3_GAMEDATA_ROOT'] = os.path.join(t, 'gamedata')
            try:
                sd = os.path.join(D.savedata(), 'BLUS30443DEMONSS005')
                os.makedirs(sd)
                with open(os.path.join(sd, 'PARAM.PFD'), 'w') as f:
                    f.write('USR-DATA\n')
                r = tkinter.Tk()
                w = launcher.show_saves(r, lambda: True, lambda s: None)
                r.update()
                from tkinter import ttk
                def trees(x):
                    return [c for c in x.winfo_children() if isinstance(c, ttk.Treeview)]
                self.assertEqual(trees(w)[0].get_children(), ('BLUS30443DEMONSS005',))
                launcher.show_mods(r).destroy()
                w.destroy()
                r.destroy()
            finally:
                os.environ.pop('PS3_GAMEDATA_ROOT', None)

    def test_every_item_can_be_reached_on_a_low_screen(self):
        """On a Steam Deck's 800 px the settings are higher than the window: each item the controller or the arrow
        keys go to has to be scrolled into view."""
        import launcher
        seen, wrong = [], []

        def drive(root, *_a):
            def shown(path):
                w = root.nametowidget(path)
                p, top, end = w, w.winfo_rooty(), w.winfo_rooty() + w.winfo_height()
                while p is not None and top >= p.winfo_rooty() and end <= p.winfo_rooty() + p.winfo_height():
                    p = p.master
                return p is None
            root.update()
            for key in ('<Up>', '<Down>'):
                for _ in range(60):
                    root.tk.call('event', 'generate', root.tk.call('focus', '-lastfor', '.'), key)
                    root.update()
                    path = str(root.tk.call('focus', '-lastfor', '.'))
                    seen.append(path)
                    if not shown(path):
                        wrong.append((key, path))
            root.destroy()

        with tempfile.TemporaryDirectory() as t:
            with mock.patch.object(launcher, 'CONF_DIR', t), mock.patch.object(launcher, 'CONF', os.path.join(t, 'c.json')), \
                    mock.patch.object(launcher.threading, 'Thread'), \
                    mock.patch.object(tkinter.Misc, 'winfo_screenheight', lambda self: 800), \
                    mock.patch.object(tkinter.Misc, 'mainloop', drive):
                launcher.main_window(steam=True)
        self.assertGreater(len(set(seen)), 20)
        self.assertEqual(wrong, [])

    def test_the_controller_works_the_pages(self):
        """Each page opened from the launcher gets what the controller does: up / down scroll it, B closes it, and
        the main window under it does not move. From Steam the window may not have the keyboard focus at all."""
        import launcher
        got = {}

        class Pad(launcher.Gamepads):
            todo = []

            def poll(self):
                return [Pad.todo.pop(0)] if Pad.todo else []

        def drive(root, *_a):
            def press(*acts):
                Pad.todo += acts
                end = time.time() + 5
                while Pad.todo and time.time() < end:
                    root.update()
                    time.sleep(.005)
                for _ in range(10):
                    root.update()
                    time.sleep(.005)
            press('up', 'down')
            main = str(root.tk.call('focus', '-lastfor', '.'))
            for name in ('credits', 'saves', 'mods', 'updates'):
                f = getattr(launcher, 'show_' + name)
                win = f(root, *{'saves': (lambda: True, lambda t: None), 'updates': (lambda k: None, lambda: True)}.get(name, ()))
                root.update()
                before = win.page_scroll.yview() if win.page_scroll else None
                press('down', 'down')
                after = win.page_scroll.yview() if win.page_scroll else None
                press('b')
                got[name] = (before, after, bool(win.winfo_exists()), str(root.tk.call('focus', '-lastfor', '.')) == main)
                if win.winfo_exists():
                    win.destroy()
            root.destroy()

        with tempfile.TemporaryDirectory() as t:
            with mock.patch.object(launcher, 'CONF_DIR', t), mock.patch.object(launcher, 'CONF', os.path.join(t, 'c.json')), \
                    mock.patch.object(launcher.threading, 'Thread'), \
                    mock.patch.object(launcher, 'Gamepads', Pad), mock.patch.object(tkinter.Misc, 'mainloop', drive):
                launcher.main_window(steam=True)
        self.assertEqual(sorted(got), ['credits', 'mods', 'saves', 'updates'])
        for name, (before, after, still_open, same) in got.items():
            self.assertFalse(still_open, name + ': B did not close it')
            self.assertTrue(same, name + ': the main window took the presses')
        self.assertGreater(got['credits'][1][0], got['credits'][0][0])


if __name__ == '__main__':
    unittest.main()
