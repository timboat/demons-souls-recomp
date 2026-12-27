"""The Saves / Mods windows open and list (needs a display; skipped without one: the headless logic is in
test_launcher_data.py)."""
import os, sys, tempfile, unittest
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
                    mock.patch.object(tkinter.Misc, 'winfo_screenheight', lambda self: 800), \
                    mock.patch.object(tkinter.Misc, 'mainloop', drive):
                launcher.main_window(steam=True)
        self.assertGreater(len(set(seen)), 20)
        self.assertEqual(wrong, [])


if __name__ == '__main__':
    unittest.main()
