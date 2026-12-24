"""Two pieces of the runtime, cut out and run by themselves: the lwmutex calls of ppu_sysprx.cpp (a try-lock of a lock another
thread holds gives EBUSY) and the reservation list of ppu_loader.cpp (one entry per context). Windows only: the pieces use its
locks directly, and elsewhere runtime/platform/win32_compat would have to be linked."""
import os, subprocess, sys, tempfile, unittest
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from test_fx_native import DEPS, clang, read   # noqa: E402


def cut(name, start, end):
    text = read(os.path.join(DEPS, 'runtime', 'ppu', name))
    a = text.index(start)
    return text[a:text.index(end, a)]


class LwmutexResv(unittest.TestCase):
    @unittest.skipUnless(sys.platform == 'win32', 'Windows only')
    def test_pieces(self):
        cxx = clang()
        if not cxx:
            self.skipTest('no clang++')
        if not os.path.exists(os.path.join(DEPS, 'runtime', 'ppu', 'ppu_sysprx.cpp')):
            self.skipTest('no runtime in ' + DEPS)
        with tempfile.TemporaryDirectory() as t:
            with open(os.path.join(t, 'lwmutex.inc'), 'w', encoding='utf-8') as f:
                f.write(cut('ppu_sysprx.cpp', '#define LWM_OWNER', '/* sys_lwcond (sysPrxForUser)'))
            with open(os.path.join(t, 'resv.inc'), 'w', encoding='utf-8') as f:
                f.write(cut('ppu_loader.cpp', '#define PPU_RESV_MAX', "/* Where every guest thread is"))
                f.write(cut('ppu_loader.cpp', 'extern "C" void ppu_resv_break_store', '/* Break every PPU reservation'))
            exe = os.path.join(t, 'check.exe')
            subprocess.run([cxx, '-x', 'c++', '-std=c++17', '-O1', '-w', '-D_CRT_SECURE_NO_WARNINGS', '-I', t,
                            os.path.join(HERE, 'lwmutex_resv_check.cpp'), '-o', exe], check=True)
            for arg in ('run', 'full'):
                r = subprocess.run([exe, arg], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
                sys.stderr.write(r.stdout)
                if arg == 'run':
                    self.assertEqual(r.returncode, 0, r.stdout)
                else:   # the 129th context stops the program and says why
                    self.assertNotEqual(r.returncode, 0)
                    self.assertIn('more than 128 thread contexts', r.stdout)
                    self.assertNotIn('went on', r.stdout)


if __name__ == '__main__':
    unittest.main()
