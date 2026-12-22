#!/usr/bin/env python3
"""tools/ftrace_frames.py and tprof_samples.py on a made-up trace (NOTES fix 371). Needs no game.
    python tools/tests/test_ftrace_frames.py"""
import contextlib, io, os, runpy, subprocess, sys, tempfile, unittest
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, 'tools')); sys.dont_write_bytecode = True
import ftrace_frames as F, tprof_samples as P

MAIN, HG, HAVOK, SPU, REND = 11, 12, 13, 14, 15
HEAD = '# ps3_ftrace start_us=0.000 end_us=40000.000 spans=9 dropped=0 base_us=5000000.000 detail=1\n' \
       'T 1 main\nT 2 HighGraphics\nT 3 Havok PPU Thread\nH 1 11\nH 2 12\nH 3 13\n'
def sp(kind, who, a, b, t0, t1, c, ht, cpu=0): return '%d %d %x %x %.3f %.3f %x %d %d\n' % (kind, who, a, b, t0 * 1e3, t1 * 1e3, c, cpu, ht)
# one frame from 1 to 31 ms: main waits for Havok (condition 5) until 21, works to 25 and signals the render thread's work (8)
TRACE = HEAD + ''.join((
    sp(F.PRESENT, 0, 1, 0, .9, 1, 100, REND), sp(F.PRESENT, 0, 2, 0, 30.9, 31, 200, REND),
    sp(F.SYSCALL, 9, 107, 0x100, 1, 25, 8, REND), sp(F.WAKE, 1, 108, 0x200, 24.99, 25, 8, MAIN),
    sp(F.SYSCALL, 1, 107, 0x2A668C, 3, 21, 5, MAIN), sp(F.WAKE, 3, 108, 0x300, 20.99, 21, 5, HAVOK),
    sp(F.USLEEP, 3, 9, 0x10D3B44, 10, 14, 0, HAVOK),
    sp(F.HLE, 3, 0xD06918C4, 0x10D0F8C, 15, 16, 0x30000000, HAVOK),
    sp(F.SPU_POST, 71, 7, 0, 2, 2, 0x4000, HAVOK), sp(F.SPU_BUSY, 71, 8, 0, 2.5, 20, 0x4000, SPU, 9000),
    sp(F.SPU_WAIT, 7, 0, 0x11BF8, 4, 9, HAVOK, SPU)))


class Frames(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.TemporaryDirectory(); self.f = os.path.join(self.d.name, 'ft.txt')
        with open(self.f, 'w') as f: f.write(TRACE)
    def tearDown(self): self.d.cleanup()

    def test_chain(self):
        _, names, hts, spans = F.read(self.f); T = F.Trace(spans, names, hts)
        self.assertEqual(names[3], 'Havok PPU Thread')
        x, y = T.pres; p = T.path(T.rht, y[1], x[1]); c = F.fold(p)
        self.assertAlmostEqual(sum(c.values()), 30, 3)     # the pieces are the frame
        self.assertAlmostEqual(c['render thread'], 6, 1)
        self.assertAlmostEqual(c['main'], 4, 1)      # the waking call is 0.01 long
        self.assertAlmostEqual(c['WAIT Havok PPU Thread: job queue mutex (usleep poll)'], 4, 3)
        self.assertAlmostEqual(c['WAIT Havok PPU Thread: job queue mutex (in turn)'], 1, 3)
        self.assertAlmostEqual(c['Havok PPU Thread'], 15, 1)

    def test_command_line(self):
        out = io.StringIO(); old = sys.argv
        sys.argv = ['ftrace_frames.py', self.f, '--event', 'at:0:0.04', '--totals']
        try:
            with contextlib.redirect_stdout(out): F.main()
        finally: sys.argv = old
        s = out.getvalue()
        self.assertIn('1 frames in 0.0 s, longest 30.0 ms', s)
        self.assertRegex(s, r'SPU Havok collide +1 tasks +17\.50 ms wall +9\.00 ms CPU +waits: job queue empty 5\.00')

    def test_older_report_reads_the_new_file(self):
        rep = os.path.join(ROOT, 'deps', 'ps3recomp', 'tools', 'ftrace_report.py')
        if not os.path.isfile(rep): self.skipTest('no deps/ps3recomp')
        head, names, spans = runpy.run_path(rep)['load'](self.f)
        self.assertEqual(len(spans), 11); self.assertEqual(names[1], 'main')

    def test_samples(self):
        with open(os.path.join(self.d.name, 'x.map'), 'w') as f:
            f.write(' Preferred load address is 0000000140000000\n 0001:00000000 ?func_0123DB40@@YAXPEAUppu_context@@@Z 0000000140001000 a.obj\n'
                    ' 0001:00001000 spu_getllar_poll_wait 0000000140002000 a.obj\n')
        tp = os.path.join(self.d.name, 'tp.txt')
        with open(tp, 'w') as f: f.write('# tprof samples 2 interval_us 500\n13 5000.0 500.0 1010\n13 5500.0 500.0 1020\n')
        s = P.load(tp, P.Sym(f.name.replace('tp.txt', 'x.map')))
        self.assertEqual([x[3][0][:2] for x in s[13]], [('ppu', 0x123DB40)] * 2)
        r = subprocess.run([sys.executable, '-B', os.path.join(ROOT, 'tools', 'tprof_samples.py'), tp, self.f, os.path.join(self.d.name, 'x.map'), '--event', 'at:0:0.04'],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr); self.assertIn('Havok PPU Thread: 1.0 ms of CPU', r.stdout); self.assertIn('func_0123DB40', r.stdout)


if __name__ == '__main__': unittest.main()
