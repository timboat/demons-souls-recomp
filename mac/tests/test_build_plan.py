"""setup/build_plan.py: the "how much will this build compile, is it a big one" message (docs/NOTES.md fix 229).

Run: python -m unittest mac.tests.test_build_plan   (from the repository root)
"""
import os, shutil, subprocess, sys, tempfile, unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'setup'))
import build_plan as B   # noqa: E402


def listing(chunks=0, spu=0, other=0, extra=()):
    """A ninja -n listing: [n/N] lines."""
    steps = ['Re-running CMake...'] if extra == () else list(extra)
    steps += [f'Building CXX object port/build_opt/CMakeFiles/x.dir/recompiled/ppu_recomp_{i:03d}.cpp.obj'
              for i in range(chunks)]
    steps += [f'Building C object port/build_opt/spu/job_{i}/spu_recomp.c.obj' for i in range(spu)]
    steps += [f'Building CXX object port/build_opt/CMakeFiles/x.dir/runtime/file{i}.cpp.obj' for i in range(other)]
    steps += ['Linking CXX executable DemonsSoulsRecomp.exe']
    n = len(steps)
    return '\n'.join(f'[{i + 1}/{n}] {s}' for i, s in enumerate(steps)) + '\n'


class Parse(unittest.TestCase):
    def test_counts(self):
        p = B.parse(listing(chunks=5, spu=3, other=7))
        self.assertEqual((p['chunks'], p['spu'], p['other']), (5, 3, 7))
        self.assertEqual(p['compiles'], 15)
        self.assertEqual(p['steps'], 1 + 15 + 1)

    def test_no_work(self):
        p = B.parse('ninja: no work to do.\n')
        self.assertEqual(p, {'steps': 0, 'chunks': 0, 'spu': 0, 'other': 0, 'compiles': 0})
        self.assertEqual(B.message(p, 129, 8), [])

    def test_garbage_and_windows_paths(self):
        self.assertEqual(B.parse('')['steps'], 0)
        t = '[1/2] Building CXX object port\\build_opt\\x\\ppu_recomp_007.cpp.obj\r\n[2/2] Linking CXX executable a.exe\r\n'
        self.assertEqual(B.parse(t)['chunks'], 1)

    def test_chunk_name_is_not_prefix_matched(self):
        # ppu_recomp.h-only steps and ppu_recomp_helpers files are not generated chunks
        self.assertEqual(B.parse('[1/1] Building CXX object a/ppu_recomp_helpers.cpp.obj\n')['chunks'], 0)


class Minutes(unittest.TestCase):
    def test_scales_with_cores(self):
        p = B.parse(listing(chunks=129, spu=38, other=150))
        m8, m16 = B.minutes(p, 8), B.minutes(p, 16)
        self.assertAlmostEqual(m8 / m16, 2.0, delta=0.15)
        self.assertGreater(m8, 10)     # the real cost on 8 cores (measured 91 CPU-minutes)

    def test_one_file_is_a_floor(self):
        p = B.parse(listing(chunks=1))
        self.assertGreaterEqual(B.minutes(p, 64) * 60, B.CHUNK_SEC)

    def test_zero_jobs_does_not_divide(self):
        self.assertGreater(B.minutes(B.parse(listing(chunks=2)), 0), 0)

    def test_span_words(self):
        self.assertEqual(B.span(0.2), 'under a minute')
        self.assertEqual(B.span(1), 'about 1 minute')
        self.assertEqual(B.span(3.4), 'about 3 minutes')
        self.assertEqual(B.span(23), 'about 25 minutes')
        self.assertEqual(B.span(60), 'about 1 hour')
        self.assertEqual(B.span(75), 'about 1 hour 15 minutes')
        self.assertEqual(B.span(130), 'about 2 hours 10 minutes')


class Message(unittest.TestCase):
    def test_small_update_is_one_quiet_line(self):
        lines = B.message(B.parse(listing(chunks=3)), 129, 8)
        self.assertEqual(len(lines), 1)
        self.assertIn('3 of 129 game code files', lines[0])
        self.assertNotIn('BIG', lines[0])

    def test_runtime_only_change_says_nothing(self):
        self.assertEqual(B.message(B.parse(listing(other=4)), 129, 8), [])

    def test_whole_game_is_a_big_update(self):
        lines = B.message(B.parse(listing(chunks=129, spu=38, other=40)), 129, 8)
        text = '\n'.join(lines)
        self.assertIn('BIG BUILD', text)
        self.assertIn('nearly all of the game code', text)
        self.assertIn('Stopping it is safe', text)
        self.assertIn('about', text)

    def test_partly_big_depends_on_the_cores(self):
        p = B.parse(listing(chunks=60))
        text = '\n'.join(B.message(p, 129, 4))          # 60 x 40 s on 4 cores = 10 minutes
        self.assertIn('BIG BUILD', text)
        self.assertIn('60 of 129 game code files', text)
        self.assertNotIn('nearly all', text)
        # the same files on 32 cores are 1.3 minutes: a quiet line, no warning (it never promises "under a minute"
        # next to a BIG label)
        quiet = B.message(p, 129, 32)
        self.assertEqual(len(quiet), 1)
        self.assertNotIn('BIG', quiet[0])

    def test_big_label_never_with_under_a_minute(self):
        for chunks in (1, 5, 20, 40, 129):
            for jobs in (1, 2, 4, 8, 16, 32, 64):
                lines = B.message(B.parse(listing(chunks=chunks)), 129, jobs)
                if any('BIG' in l for l in lines):
                    self.assertNotIn('under a minute', '\n'.join(lines))

    def test_first_build_is_told_as_expected(self):
        text = '\n'.join(B.message(B.parse(listing(chunks=129, spu=38)), 129, 8, first_build=True))
        self.assertIn('first build', text)
        self.assertNotIn('BIG', text)
        self.assertIn('later updates only compile what changed', text)

    def test_big_by_time_alone(self):
        p = B.parse(listing(chunks=10, spu=40))
        self.assertTrue(B.is_big(p, 1))
        self.assertFalse(B.is_big(B.parse(listing(chunks=2)), 8))

    def test_only_spu_rebuild_is_worded_for_spu(self):
        # flipping DS_AVX2 rebuilds the SPU images (about 25 s each)
        text = '\n'.join(B.message(B.parse(listing(spu=20)), 128, 1))
        self.assertIn('BIG BUILD: 20 files', text)
        self.assertNotIn('0 game code', text)

    def test_resumed_first_build_is_not_called_a_release_change(self):
        text = '\n'.join(B.message(B.parse(listing(chunks=108)), 128, 4))
        self.assertNotIn('this release changes', text)
        self.assertIn('when a build was stopped earlier', text)

    def test_total_unknown(self):
        text = '\n'.join(B.message(B.parse(listing(chunks=40)), 0, 8))
        self.assertIn('40 game code files', text)

    def test_total_smaller_than_plan_is_not_shown(self):
        # a stale count must never print "50 of 12"
        text = '\n'.join(B.message(B.parse(listing(chunks=50)), 12, 8))
        self.assertNotIn(' of 12', text)

    def test_count_chunks(self):
        d = tempfile.mkdtemp()
        try:
            for n in ('ppu_recomp_000.cpp', 'ppu_recomp_001.cpp', 'ppu_recomp.h', 'ppu_hle_nids.cpp',
                      'ppu_recomp_table.cpp'):
                open(os.path.join(d, n), 'w').close()
            self.assertEqual(B.count_chunks(d), 2)
            self.assertEqual(B.count_chunks(os.path.join(d, 'nope')), 0)
        finally:
            shutil.rmtree(d)


@unittest.skipUnless(shutil.which('ninja'), 'ninja not installed')
class RealNinja(unittest.TestCase):
    """The format this parses is the one the installed ninja prints."""
    def test_dry_run(self):
        d = tempfile.mkdtemp()
        try:
            with open(os.path.join(d, 'build.ninja'), 'w') as f:
                f.write('rule cxx\n  command = cp $in $out\n  description = Building CXX object $out\n')
                for i in range(4):
                    open(os.path.join(d, f'ppu_recomp_{i:03d}.cpp'), 'w').close()
                    f.write(f'build out/ppu_recomp_{i:03d}.cpp.obj: cxx ppu_recomp_{i:03d}.cpp\n')
                open(os.path.join(d, 'spu_recomp.c'), 'w').close()
                f.write('build out/spu/spu_recomp.c.obj: cxx spu_recomp.c\n')
            r = subprocess.run(['ninja', '-C', d, '-n'], capture_output=True, text=True)
            plan = B.parse(r.stdout)
            self.assertEqual((plan['chunks'], plan['spu']), (4, 1))
            # nothing to do after the files exist
            os.makedirs(os.path.join(d, 'out', 'spu'), exist_ok=True)
            subprocess.run(['ninja', '-C', d], capture_output=True)
            r = subprocess.run(['ninja', '-C', d, '-n'], capture_output=True, text=True)
            self.assertEqual(B.parse(r.stdout)['compiles'], 0)
        finally:
            shutil.rmtree(d)


@unittest.skipUnless(shutil.which('ninja') and shutil.which('cmake') and shutil.which('cc'),
                     'cmake, ninja or a C compiler not installed')
class GlobbedProject(unittest.TestCase):
    """The real trap (found by the review): the project globs its sources with CONFIGURE_DEPENDS, and then a plain
    "ninja -n" lists only "re-checking globbed directories / re-running CMake" and no compile at all."""
    def test_plan_lists_the_compiles(self):
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'setup'))
        import build as BUILD
        d = tempfile.mkdtemp()
        try:
            os.makedirs(os.path.join(d, 'src'))
            for i in range(1, 4):
                with open(os.path.join(d, 'src', f'ppu_recomp_00{i}.c'), 'w') as f:
                    f.write(f'int f{i}(void){{return {i};}}\n')
            with open(os.path.join(d, 'CMakeLists.txt'), 'w') as f:
                f.write('cmake_minimum_required(VERSION 3.16)\nproject(t C)\n'
                        'file(GLOB S CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/*.c")\nadd_library(t STATIC ${S})\n')
            b = os.path.join(d, 'b')
            run = lambda *c: subprocess.run(c, capture_output=True, text=True)   # noqa: E731
            self.assertEqual(run('cmake', '-S', d, '-B', b, '-G', 'Ninja').returncode, 0)
            self.assertEqual(run('ninja', '-C', b).returncode, 0)
            os.utime(os.path.join(d, 'src', 'ppu_recomp_002.c'), (time_now() + 5, time_now() + 5))
            plain = run('ninja', '-C', b, '-n').stdout
            self.assertEqual(B.parse(plain)['chunks'], 0)            # the trap: plain -n says nothing useful
            text = BUILD.ninja_plan_text(shutil.which('ninja'), b)
            self.assertEqual(B.parse(text)['chunks'], 1)             # the copy of the manifest walks the real graph
            self.assertFalse(os.path.exists(os.path.join(b, 'plan.ninja')))   # and leaves nothing behind
            self.assertEqual(B.parse(BUILD.ninja_plan_text('/nonexistent/ninja', b))['steps'], 0)
        finally:
            shutil.rmtree(d, ignore_errors=True)


def time_now():
    import time
    return time.time()


if __name__ == '__main__':
    unittest.main()
