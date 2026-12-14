"""The '@@' line protocol (setup/progress.py): golden vectors shared with the C++ test, emit() gating, formatting."""
import io
import os
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'setup'))
import progress

VECTORS = ROOT / 'mac' / 'tests' / 'progress_vectors.txt'


class Vectors(unittest.TestCase):
    def test_golden_vectors(self):
        vs = progress.load_vectors(VECTORS)
        self.assertGreater(len(vs), 25)
        for raw, want in vs:
            with self.subTest(raw=raw):
                self.assertEqual(progress.parse(raw), want)

    def test_crlf_is_stripped(self):
        self.assertEqual(progress.parse('@@step game start 0\r\n'), ('step', 'game', 'start', '0'))


class Emit(unittest.TestCase):
    def capture(self, env, *a):
        buf = io.StringIO()
        with patch.dict(os.environ, env, clear=False), redirect_stdout(buf):
            r = progress.emit(*a)
        return r, buf.getvalue()

    def test_silent_without_ds_progress(self):
        os.environ.pop('DS_PROGRESS', None)
        r, out = self.capture({'DS_PROGRESS': '0'}, 'progress', 'game', 5, 'x')
        self.assertEqual((r, out), (False, ''))

    def test_unknown_after_a_percent_repeats_the_percent(self):
        progress.BEST.clear()
        _, a = self.capture({'DS_PROGRESS': '1'}, 'progress', 'sdk', 35, 'llvm')
        _, b = self.capture({'DS_PROGRESS': '1'}, 'progress', 'sdk', -1, 'sdk')
        _, c = self.capture({'DS_PROGRESS': '1'}, 'progress', 'lift', -1, 'lift')
        self.assertEqual(progress.parse(b.strip())[:3], ('progress', 'sdk', '35'))
        self.assertEqual(progress.parse(c.strip())[:3], ('progress', 'lift', '-1'))
        progress.BEST.clear()

    def test_one_line_each_and_roundtrip(self):
        cases = [('progress', 'game', 42, 'extracting\nthe\r\ngame'), ('progress', 'build', -1, ''),
                 ('step', 'lift', 'done', 12), ('need', 'key', 'a key please'), ('error', 'build', 1, 'it broke'),
                 ('done', 'installed', 'ready')]
        for c in cases:
            with self.subTest(c=c):
                r, out = self.capture({'DS_PROGRESS': '1'}, *c)
                self.assertTrue(r)
                self.assertEqual(out.count('\n'), 1)
                self.assertNotIn('\r', out)
                k, *_ = progress.parse(out)
                self.assertEqual(k, c[0])

    def test_clamps_and_rejects(self):
        self.assertEqual(progress.format_line('progress', 'a b', 250, 't'), '@@progress a_b 100 t')
        self.assertEqual(progress.format_line('progress', 'x', -7, 't'), '@@progress x -1 t')
        with self.assertRaises(ValueError):
            progress.format_line('step', 'x', 'paused', 0)
        with self.assertRaises(ValueError):
            progress.format_line('nope', 'x')

    def test_unicode_survives(self):
        line = progress.format_line('progress', 'game', 5, 'ディスク ä')
        self.assertEqual(progress.parse(line)[3], 'ディスク ä')


class Stream(unittest.TestCase):
    def test_split_on_cr_lf_crlf(self):
        chunks = [b'a\rb\r', b'\nc\n', b'd', b'e\r\nf']
        self.assertEqual(list(progress.split_stream(chunks)), ['a', 'b', 'c', 'de', 'f'])

    def test_split_utf8_across_chunks(self):
        b = 'ä日本\n'.encode()
        self.assertEqual(list(progress.split_stream([b[:2], b[2:5], b[5:]])), ['ä日本'])


class Weights(unittest.TestCase):
    W = {'a': 10, 'b': 30, 'c': 60}

    def test_weighted(self):
        self.assertAlmostEqual(progress.weighted_percent(self.W, 'a', 50), 5)
        self.assertAlmostEqual(progress.weighted_percent(self.W, 'b', 50, ['a']), 25)
        self.assertAlmostEqual(progress.weighted_percent(self.W, 'c', -1, ['a', 'b']), 40)
        self.assertAlmostEqual(progress.weighted_percent(self.W, 'c', 100, ['a', 'b', 'c']), 100)


if __name__ == '__main__':
    unittest.main()
