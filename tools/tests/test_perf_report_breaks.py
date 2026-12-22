"""perf_report.py's broken objects lines (NOTES fix 363), on a made-up recording.

    python -B tools/tests/test_perf_report_breaks.py
"""
import os, sys, unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_perf_report_sound import report   # noqa: E402


def recording(debris):
    """60 s at 60 fps; while pieces move (20 to 30 s) every fifth frame is 20 ms late."""
    out, t = ['# 1000000 info test'], 1000000
    for i in range(3600):
        s = i // 60
        if debris and i == 20 * 60:
            out.append('# %d debris 240 1' % t)
        if debris and i == 30 * 60:
            out.append('# %d debris 0 0' % t)
        t += 16667 + (20000 if 20 <= s < 30 and i % 5 == 4 else 0)
        out.append('# %d step 0.01667 0 0 1 1 0 0 2000' % (t - 5000))
        out.append('%d %d 0 100 0 %d %d %d %d 2000 500' % (t, i, i, i, i, i + 1))
    return '\n'.join(out) + '\n'


class Breaks(unittest.TestCase):
    def test_no_debris_lines(self):
        self.assertNotIn('broken objects', report(recording(False)))

    def test_slow_while_pieces_move(self):
        o = report(recording(True))
        self.assertIn('at most 240', o)
        self.assertIn('reduction level 1', o)
        on = next(l for l in o.splitlines() if 'with pieces moving:' in l)
        off = next(l for l in o.splitlines() if 'without:' in l)
        self.assertIn('longest 36.7', on)
        self.assertIn('mean frame 16.7 ms', off)
        self.assertIn('99th percentile 16.7', off)

    def test_copies_at_a_mark(self):
        t = 1000000 + 50 * 1000000
        more = ''.join('# %d copies 60 0 %d\n' % (1000000 + i * 1000000, 240 if i > 40 else 0) for i in range(1, 50))
        o = report(recording(False) + more + '# %d mark 1\n' % t)
        line = next(l for l in o.splitlines() if 'full-size' in l)
        self.assertRegex(line, r'10 s: 4\.\d a frame \(whole log 1\.\d\)')


if __name__ == '__main__':
    unittest.main()
