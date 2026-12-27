"""A disc image that is cut off is refused before the extraction, on every way in (docs/NOTES.md 488)."""
import os, sys, tempfile, unittest, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
for d in ('setup', 'tools', os.path.join('mac', 'tests')):
    sys.path.insert(0, os.path.join(ROOT, d))
import ds_fixtures      # noqa: E402
import iso_extract      # noqa: E402
import progress         # noqa: E402
import setup_checks     # noqa: E402


class CutOffImage(unittest.TestCase):
    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.addCleanup(self.t.cleanup)
        self.iso = os.path.join(self.t.name, "Demon's Souls.iso")
        # update=False: the image ends with a file the setup needs
        ds_fixtures.make_iso(self.iso, extra={'/PS3_GAME/USRDIR/zz_last.bin': b'z' * 9000}, update=False)
        with open(self.iso, 'rb') as f:
            self.data = f.read()
        with iso_extract.open_image(self.iso) as f:
            files = iso_extract.iso9660_files(iso_extract.read_meta(f)[0])
        self.end = max(lba * 2048 + size for lba, size in files.values() if size)
        self.eboot = files['/PS3_GAME/USRDIR/EBOOT.BIN'][0] * 2048

    def cut(self, n):
        with open(self.iso, 'wb') as f:
            f.write(self.data[:n])

    def refused(self, call):
        with self.assertRaises(SystemExit) as e:
            call(self.iso)
        self.assertIn("Demon's Souls.iso is incomplete", str(e.exception.code))

    def test_whole(self):
        self.assertEqual(iso_extract.title_id(self.iso), 'BLUS30443')
        self.assertFalse(iso_extract.probe(self.iso)[0])

    def test_nothing_missing_but_padding(self):
        self.cut(self.end)
        self.assertEqual(iso_extract.title_id(self.iso), 'BLUS30443')
        iso_extract.probe(self.iso)

    def test_cut_off(self):
        for n in (self.end - 1, self.eboot + 100):
            self.cut(n)
            self.refused(iso_extract.title_id)
            self.refused(iso_extract.probe)

    def test_only_the_system_update_missing(self):
        """PS3_UPDATE is never extracted: an image without its end is fine when only that is gone."""
        ds_fixtures.make_iso(self.iso, update=True)
        with iso_extract.open_image(self.iso) as f:
            files = iso_extract.iso9660_files(iso_extract.read_meta(f)[0])
        upd = [v[0] * 2048 for k, v in files.items() if k.startswith('/PS3_UPDATE/')]
        need = max(v[0] * 2048 + v[1] for k, v in files.items() if not k.startswith('/PS3_UPDATE/'))
        if not upd or min(upd) < need:
            self.skipTest('the fixture puts the update before the game files')
        with open(self.iso, 'rb') as f:
            self.data = f.read()
        self.cut(min(upd))
        self.assertEqual(iso_extract.title_id(self.iso), 'BLUS30443')

    def test_launcher_answer(self):
        self.cut(self.end - 1)
        with self.assertRaises(progress.Failure) as e:
            setup_checks.image_info(self.iso)
        self.assertEqual(e.exception.code, 'image_unreadable')
        self.assertIn('is incomplete', str(e.exception))

    def test_zip(self):
        z = os.path.join(self.t.name, 'game.zip')
        with zipfile.ZipFile(z, 'w') as f:
            f.write(self.iso, 'game.iso')
        self.assertEqual(iso_extract.title_id(z), 'BLUS30443')
        with open(z, 'rb') as f:
            b = f.read()
        with open(z, 'wb') as f:
            f.write(b[:len(b) // 2])
        with self.assertRaises(SystemExit) as e:
            iso_extract.title_id(z)
        self.assertIn('game.zip is incomplete or damaged', str(e.exception.code))


if __name__ == '__main__':
    unittest.main()
