"""perf_report.py's sound lines (NOTES fix 345), on a made-up recording.

    python -B tools/tests/test_perf_report_sound.py
"""
import os, subprocess, sys, tempfile, unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import make_report   # noqa: E402


def snd(delay=35.0, hold=15.0, voice=1, **kw):
    d = dict(rate=187.5, queue=15.0, min=10.0, max=20.0, hold=hold, delay=delay, dry=0, late=0, dropped=0, missed=0,
             gaps=0, voice=voice, voicelost=0, reopen=0)
    d.update(kw)
    return 'snd ' + ' '.join('%s=%s' % kv for kv in d.items())


def recording(sound):
    out = ['# 1000000 info test']
    for i in range(60 * 120):
        t = 1000000 + int(i * 1e6 / 60) + (500000 if i >= 3000 else 0)   # one 0.5 s freeze at 50 s
        out.append('# %d step 0.01667 0 0 1 1 0 0 2000' % t)
        out.append('%d %d 0 100 0 %d %d %d %d 2000 500' % (t + 5000, i, i, i, i, i + 1))
        if i % 60 == 0:
            out += ['# %d %s' % (t, x) for x in sound(i // 60)]
    return '\n'.join(out) + '\n'


def report(text):
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, 'perf.txt')
        with open(p, 'w', encoding='utf-8') as f:
            f.write(text)
        r = subprocess.run([sys.executable, '-B', os.path.join(ROOT, 'tools', 'perf_report.py'), p], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return r.stdout


class Sound(unittest.TestCase):
    def test_old_recording(self):
        self.assertNotIn('sound:', report(recording(lambda s: [])))

    def test_steady(self):
        o = report(recording(lambda s: [snd()] + (['sndinfo bus=HDAUDIO hz=48000 ch=2'] if s == 0 else [])))
        self.assertIn('median 35 ms, worst second 35 ms', o)
        self.assertIn('HDAUDIO', o)
        self.assertNotIn('Bluetooth', o)
        self.assertIn('behind by 10 ms or more: 0 of 120 s\n', o)
        self.assertIn('lost 0.5 s to real time in 1 freezes', o)
        self.assertNotIn('no output device', o)

    def test_growing_delay_and_marks(self):
        def s(i):
            r = [snd(delay=35.0 + i, voice=17 if i == 70 else 1, missed=2 if i == 70 else 0)]
            return r + (['mark 1'] if i == 75 else []) + (['sndinfo bus=BTHENUM hz=48000 ch=2'] if i == 0 else [])
        o = report(recording(s))
        self.assertIn('first 40 s 55 ms, last 40 s 135 ms', o)
        self.assertIn('Bluetooth', o)
        self.assertIn('1 of 120 s, at most 85 ms (at 70 s)', o)
        self.assertRegex(o, r'mark 1 at 75\.\d s, 10 s before: mixer to speaker 100-110 ms, voice synthesis up to 85 ms behind, dry 0, missed 2')

    def test_device_gone(self):
        o = report(recording(lambda s: [snd(delay=-1.0, queue=-1.0, hold=-1.0) if 20 <= s < 25 else snd(reopen=int(s == 25))]))
        self.assertIn('no output device for 5 s (first at 20 s)', o)
        self.assertIn('device reopened 1', o)

    def test_cut_line(self):
        self.assertIn('sound:', report(recording(lambda s: [snd(), 'snd rate=18', 'snd rate=1x'])))

    def test_trim_keeps_the_device(self):
        text = '# 1 sndinfo bus=USB\n# 2 thr 5\n# 900000000 mark 1\n'
        self.assertIn('sndinfo', make_report.trim(text)[0])
        self.assertNotIn('thr', make_report.trim(text)[0])
        self.assertTrue(make_report.NOTABLE.search('[cellAudio] output device: bus=USB'))


if __name__ == '__main__':
    unittest.main()
