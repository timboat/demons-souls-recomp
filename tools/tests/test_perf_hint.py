"""Android's performance hints (android/android_main.cpp): cuts the arithmetic out and runs it on made-up frames and threads
(perf_hint_check.cpp)."""
import os, subprocess, sys, tempfile, unittest
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from test_fx_native import ROOT, clang, read   # noqa: E402


def build(cxx, folder):
    text = read(os.path.join(ROOT, 'android', 'android_main.cpp'))
    a = text.index('// ---- the arithmetic, without the hint calls')
    inc, exe = os.path.join(folder, 'hint.inc'), os.path.join(folder, 'check.exe')
    with open(inc, 'w', encoding='utf-8') as f:
        f.write(text[a:text.index('// ---- end of the arithmetic ----', a)])
    subprocess.run([cxx, '-x', 'c++', '-std=c++17', '-O1', '-Wall', '-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_DEPRECATE',
                    '-DHINT_TEXT="%s"' % inc.replace('\\', '/'), os.path.join(HERE, 'perf_hint_check.cpp'), '-o', exe], check=True)
    return exe


class PerfHint(unittest.TestCase):
    def test_arithmetic(self):
        cxx = clang()
        if not cxx:
            self.skipTest('no clang++')
        with tempfile.TemporaryDirectory() as t:
            r = subprocess.run([build(cxx, t)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
            sys.stderr.write(r.stdout)
            self.assertEqual(r.returncode, 0, r.stdout)


if __name__ == '__main__':
    unittest.main()
