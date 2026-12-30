"""The Arabic title movie (translations/arabic/make_ar_title_movie.py): a frame is the same whichever process draws it.
No game files; needs numpy and Pillow. Run: python3 tools/tests/test_arabic_movie.py"""
import hashlib, os, shutil, subprocess, sys, tempfile, unittest
HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'translations', 'arabic')
sys.path.insert(0, HERE)
try:
    import make_ar_title_movie as m
    from PIL import Image
except ImportError:
    m = None


@unittest.skipIf(m is None, 'needs numpy and Pillow')
class Movie(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.old = m.W, m.H, m.SW, m.SH
        self.addCleanup(lambda: [setattr(m, k, v) for k, v in zip(('W', 'H', 'SW', 'SH'), self.old)])
        m.W, m.H, m.SW, m.SH = 320, 180, 160, 90        # small, so the whole movie takes seconds

    def all(self, name):
        d = os.path.join(self.dir, name)
        self.assertEqual(sorted(os.listdir(d)), ['f%04d.png' % (t + 1) for t in range(m.N)])
        return [hashlib.sha1(Image.open(os.path.join(d, f)).tobytes()).hexdigest() for f in sorted(os.listdir(d))]

    def test_split_is_the_same(self):
        one, many = os.path.join(self.dir, 'one'), os.path.join(self.dir, 'many')
        m.frames(one)
        for k in (2, 0, 1):
            m.frames(many, part=k, parts=3)
        self.assertGreater(len(set(self.all('one'))), 250)
        self.assertEqual(self.all('one'), self.all('many'))
        for t in (3, 61, 62, 140, 299):                 # what a process that failed left out
            os.remove(os.path.join(many, 'f%04d.png' % (t + 1)))
        m.frames(many, only_missing=True)
        self.assertEqual(self.all('one'), self.all('many'))

    def start(self, part):
        return subprocess.Popen([sys.executable, os.path.join(HERE, 'make_ar_title_movie.py'), '--part', part,
                                 '--frames', self.dir], stdin=subprocess.PIPE)

    def test_process(self):
        p = self.start('299/300')
        self.assertEqual(p.wait(60), 0)
        self.assertEqual(os.listdir(self.dir), ['f0300.png'])
        p.stdin.close()

    def test_ends_with_its_starter(self):
        p = self.start('0/1')
        p.stdin.close()
        self.assertEqual(p.wait(20), 1)


if __name__ == '__main__':
    unittest.main()
