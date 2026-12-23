"""The guest's vblank clock and the frame that is late (NOTES fix 384): cuts the three pieces of code out of boot_main.cpp and cellGcmSys.c
and runs them against a made-up frame loop (late_frame_check.cpp)."""
import os, re, subprocess, sys, tempfile, unittest
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from test_fx_native import DEPS, clang, read   # noqa: E402


def cut(text, a, b):
    i = text.index(a)
    return text[i:text.index(b, i)]


class LateFrame(unittest.TestCase):
    def test_clock(self):
        cxx = clang()
        boot, gcm = (os.path.join(DEPS, *p.split('/')) for p in ('runtime/ppu/tests/boot_main.cpp', 'libs/video/cellGcmSys.c'))
        if not cxx or not os.path.exists(boot) or 'tick_moved' not in read(boot):
            self.skipTest('no clang or runtime with fix 384')
        clock = cut(read(boot), "    static int said = 0;   /* the lock's state", '    for (;;) {')
        loop = cut(read(boot), '        tick_moved();\n        if (drained)', '        if (fired >= 240)')
        late = cut(read(gcm), 'double g_gcm_vblank_period_us', '\n/* Only deliver a flip completion')
        with tempfile.TemporaryDirectory() as t:
            for name, text in (('clock.inc', clock), ('loop.inc', loop), ('late.inc', late)):
                with open(os.path.join(t, name), 'w', encoding='utf-8') as f:
                    f.write(text)
            exe = os.path.join(t, 'check.exe')
            subprocess.run([cxx, '-x', 'c++', '-std=c++17', '-O1', '-w', '-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_DEPRECATE',
                            *('-D%s_TEXT="%s"' % (n.upper(), os.path.join(t, n + '.inc').replace('\\', '/')) for n in ('clock', 'loop', 'late')),
                            os.path.join(HERE, 'late_frame_check.cpp'), '-o', exe], check=True)
            for args in (('0', '0', '0'), ('1', '0', '0'), ('0', '1', '0'), ('1', '1', '0'), ('0', '0', '1'), ('1', '1', '1')):
                r = subprocess.run([exe, *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=60)
                sys.stderr.write('drain ticks %s, late frame %s, display lock %s\n%s' % (*args, r.stdout))
                self.assertEqual(r.returncode, 0, r.stdout)


if __name__ == '__main__':
    unittest.main()
