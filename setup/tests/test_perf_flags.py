"""setup/build.py perf_flags(): Windows default is lift_opt on (no noalias) and x86-64-v3 off; DES_MARCH=1 opts in (NOTES fix 324).

Run: python -m unittest discover -s setup/tests   (from the repository root), or from setup/tests.
"""
import io, os, sys, unittest
from contextlib import redirect_stdout
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import build  # noqa: E402


def flags(env, avx2=True, nt=True, v3_cpu=True):
    """(flags, printed text) with a given environment, host kind and CPU answer."""
    clean = {k: v for k, v in os.environ.items() if not k.startswith(('DES_MARCH', 'DES_LIFT_OPT', 'DES_PPU_HAVOK_O2', 'DES_PPU_BREAK_O2', 'DES_PPU_DRAW_O2', 'DES_SPU_'))}
    clean.update(env)
    out = io.StringIO()
    with mock.patch.dict(os.environ, clean, clear=True), mock.patch.object(build.os, 'name', 'nt' if nt else 'posix'), \
            mock.patch.object(build, 'cpu_has_v3', return_value=v3_cpu), redirect_stdout(out):
        f = build.perf_flags(avx2)
    return f, out.getvalue()


class PerfFlags(unittest.TestCase):
    def test_windows_default(self):
        f, text = flags({})
        self.assertIn('-DDS_LIFT_OPT=ON', f)
        self.assertIn('-DDS_LIFT_OPT_PASSES=drain,mem,so,cs,cr,vscr,vsse,nan', f)
        self.assertNotIn('noalias', ' '.join(f))
        self.assertIn('-DDS_MARCH_V3=OFF', f)
        self.assertIn('lift_opt, baseline x86-64 + AVX2', text)

    def test_v3_not_chosen_by_the_cpu(self):
        f, _ = flags({}, v3_cpu=True)
        self.assertIn('-DDS_MARCH_V3=OFF', f)
        f, _ = flags({'DES_MARCH': '0'})
        self.assertIn('-DDS_MARCH_V3=OFF', f)

    def test_v3_opt_in(self):
        f, text = flags({'DES_MARCH': '1'})
        self.assertIn('-DDS_MARCH_V3=ON', f)
        self.assertIn('x86-64-v3', text)
        self.assertNotIn('refuse', text)

    def test_v3_opt_in_on_a_cpu_without_it_warns(self):
        f, text = flags({'DES_MARCH': '1'}, v3_cpu=False)
        self.assertIn('-DDS_MARCH_V3=ON', f)
        self.assertIn('refuse to start', text)

    def test_v3_needs_avx2(self):
        f, text = flags({'DES_MARCH': '1'}, avx2=False)
        self.assertIn('-DDS_MARCH_V3=OFF', f)
        self.assertIn('baseline x86-64', text)

    def test_lift_opt_off(self):
        f, text = flags({'DES_LIFT_OPT': '0'})
        self.assertIn('-DDS_LIFT_OPT=OFF', f)
        self.assertNotIn('-DDS_LIFT_OPT_PASSES', ' '.join(f))
        self.assertIn('as lifted', text)

    def test_busy_units_at_o2(self):
        """on for Windows since NOTES fix 482, each with a way back"""
        f, text = flags({})
        names = ('HAVOK', 'BREAK', 'DRAW')
        for n in names:
            self.assertIn('-DDS_PPU_%s_O2=ON' % n, f)
        self.assertNotIn('O2', text)
        for n in names:
            f, text = flags({'DES_PPU_%s_O2' % n: '0'})
            for m in names:
                self.assertIn('-DDS_PPU_%s_O2=%s' % (m, 'OFF' if m == n else 'ON'), f)
            self.assertIn('DES_PPU_%s_O2=0' % n, text)

    def test_linux_prints_nothing_and_adds_no_lift_opt(self):
        f, text = flags({}, nt=False)
        self.assertEqual(f[0], '-DDS_MARCH_V3=OFF')
        self.assertTrue(all(x.startswith('-DDS_SPU_R') and x.endswith(('=OFF', '=0')) for x in f[1:]), f)
        self.assertEqual(text, '')

    def test_spu_switches(self):
        f, text = flags({})
        for o in ('RZ_ONLY=ON', 'RZ_SELECT=OFF', 'RZ_CHECK=OFF', 'REGIONS=ON', 'REGIONS_BLOCKS=40', 'REGIONS_CHECK=OFF'):
            self.assertIn('-DDS_SPU_' + o, f)
        self.assertNotIn('SPU', text)
        f, text = flags({}, avx2=False)
        for o in ('RZ_ONLY=OFF', 'REGIONS=OFF', 'REGIONS_BLOCKS=0', 'REGIONS_CHECK=OFF'):
            self.assertIn('-DDS_SPU_' + o, f)
        self.assertNotIn('SPU', text)
        f, text = flags({'DES_SPU_RZ': '0', 'DES_SPU_REGIONS': '0'})
        for o in ('RZ_ONLY=OFF', 'REGIONS=OFF', 'REGIONS_BLOCKS=0'):
            self.assertIn('-DDS_SPU_' + o, f)
        f, text = flags({'DES_SPU_RZ': '1', 'DES_SPU_REGIONS': '6,7', 'DES_SPU_REGIONS_CHECK': '1', 'DES_SPU_REGIONS_BLOCKS': '40'})
        for o in ('RZ_ONLY=ON', 'RZ_SELECT=OFF', 'RZ_CHECK=OFF', 'REGIONS=6,7', 'REGIONS_CHECK=ON', 'REGIONS_BLOCKS=40'):
            self.assertIn('-DDS_SPU_' + o, f)
        self.assertIn('compare build', text)
        self.assertIn('-DDS_SPU_RZ_CHECK=ON', flags({'DES_SPU_RZ': 'check'})[0])
        self.assertIn('-DDS_SPU_RZ_ONLY=OFF', flags({'DES_SPU_RZ': '1'}, avx2=False)[0])
        self.assertIn('-DDS_SPU_REGIONS_CHECK=OFF', flags({'DES_SPU_REGIONS_CHECK': '1', 'DES_SPU_REGIONS': '0'})[0])
        self.assertIn('ignored', flags({'DES_SPU_RZ': '1'}, avx2=False)[1])
        for bad in ({'DES_SPU_RZ': 'yes'}, {'DES_SPU_REGIONS': '6;7'}, {'DES_SPU_REGIONS_BLOCKS': '-1'}):
            with self.assertRaises(SystemExit):
                flags(bad)


if __name__ == '__main__':
    unittest.main()
