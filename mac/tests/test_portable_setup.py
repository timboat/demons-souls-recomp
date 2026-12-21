"""The setup installs nothing on the PC (docs/NOTES.md fix 242): no winget, no elevated installer, no package
manager run for the player, pip without a cache, the VC++ runtime for xwin.exe app-local, and the cleanup wired in.

Run: python -m unittest mac.tests.test_portable_setup   (from the repository root), or from mac/tests.
"""
import io, os, re, subprocess, sys, tempfile, unittest
from contextlib import redirect_stdout
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, 'setup'))
sys.path.insert(0, os.path.join(REPO, 'tools'))
import build  # noqa: E402
import setup  # noqa: E402


def read(rel):
    with open(os.path.join(REPO, *rel.split('/')), encoding='utf-8', errors='replace') as f:
        return f.read()


def code_lines(text, comment):
    """The lines that run, without comments (a comment may name what is no longer done)."""
    return [l for l in text.splitlines() if not l.strip().lower().startswith(comment)]


# Everything a player runs on Windows, the Android starters and the shared setup code
WINDOWS = ['SETUP.bat', 'BUILD.bat', 'PLAY.bat', 'ANDROID.bat', 'setup/get_python.bat', 'setup/fetch.ps1',
           'setup/setup.py', 'setup/build.py', 'setup/update.py', 'setup/cleanup.py', 'setup/patch_sync.py']
SHELL = ['android/setup.sh', 'android/env.sh', 'android/build_deps.sh', 'android/build_so.sh', 'android/build_apk.sh',
         'linux/setup.sh', 'linux/native/build.sh', 'mac/rebuild.sh', 'mac/install.sh']


class NothingInstalled(unittest.TestCase):
    def test_no_system_installer_is_run(self):
        bad = re.compile(r'\b(winget|choco|msiexec)\b|-Verb\s+RunAs', re.I)
        for rel in WINDOWS:
            comment = ('rem ', '::') if rel.endswith('.bat') else ('#',)
            for l in code_lines(read(rel), comment):
                if rel.endswith('.py') and l.strip().startswith(('"""', "'''")):
                    continue
                self.assertIsNone(bad.search(l) if not l.strip().startswith(('say(', 'echo')) else None,
                                  f'{rel}: {l.strip()}')

    def test_pip_keeps_no_cache(self):
        for rel in WINDOWS + SHELL:
            for l in code_lines(read(rel), ('rem ', '#')):
                if re.search(r'-m pip install|pip\'?, \'install\'', l):
                    self.assertIn('no-cache-dir', l, f'{rel}: {l.strip()}')
        self.assertIn('set "PIP_NO_CACHE_DIR=1"', read('SETUP.bat'))
        self.assertIn('set "PIP_NO_CACHE_DIR=1"', read('BUILD.bat'))

    def test_venv_is_made_from_the_portable_python(self):
        for rel in ('SETUP.bat', 'BUILD.bat'):
            text = '\n'.join(code_lines(read(rel), ('rem ',)))
            self.assertNotRegex(text, r'set "PY=py -3"|set "PY=python"', rel)
            self.assertIn('set "PY=deps\\python\\tools\\python.exe"', text, rel)

    def test_no_compiler_install_offered(self):
        self.assertFalse(hasattr(build, 'winget'))
        calls = []
        with mock.patch.object(build, 'find_vs', return_value=(None, None)), \
                mock.patch.object(build, 'ask', return_value='n'), \
                mock.patch.object(build.subprocess, 'run', side_effect=lambda *a, **k: calls.append(a)), \
                redirect_stdout(io.StringIO()) as out:
            self.assertIsNone(build.tools())
        self.assertEqual(calls, [])
        self.assertIn('install them yourself', out.getvalue())
        with mock.patch.object(build, 'find_vs', return_value=('C:/VS', 'C:/VS/vcvars64.bat')), \
                mock.patch.object(build, 'find_llvm', return_value=None), \
                mock.patch.object(build, 'ask', return_value='n'), \
                mock.patch.object(build.subprocess, 'run', side_effect=lambda *a, **k: calls.append(a)), \
                redirect_stdout(io.StringIO()) as out:
            self.assertIsNone(build.tools())
        self.assertEqual(calls, [])
        self.assertIn('install it yourself', out.getvalue())

    def test_missing_vc_runtime_installs_nothing(self):
        self.assertFalse(hasattr(setup, 'install_vcredist'))
        with mock.patch.dict(os.environ, {'DS_TEST_NO_VCRT': '1'}), \
                mock.patch.object(setup.subprocess, 'run', side_effect=AssertionError('nothing may run')), \
                mock.patch.object(setup, 'ask', side_effect=AssertionError('nothing to ask')), \
                redirect_stdout(io.StringIO()) as out:
            self.assertFalse(setup.vc_runtime_ok())
        self.assertIn('installs nothing', out.getvalue())


class XwinRuntime(unittest.TestCase):
    """xwin.exe gets VCRUNTIME140.dll next to it from the setup's own Python, instead of an installed runtime."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        self.py = os.path.join(self.root, 'deps', 'python', 'tools')
        os.makedirs(self.py)
        for n in build.VCRUNTIME_DLLS:
            with open(os.path.join(self.py, n), 'wb') as f:
                f.write(b'dll ' + n.encode())
        self.bin = os.path.join(self.root, 'deps', 'xwin-bin')
        os.makedirs(self.bin)
        self.xwin = os.path.join(self.bin, 'xwin.exe')
        open(self.xwin, 'wb').close()
        empty = os.path.join(self.root, 'empty')
        os.makedirs(empty)
        self.patches = [mock.patch.object(build, 'ROOT', self.root), mock.patch.object(build.sys, 'base_prefix', empty),
                        mock.patch.object(build.sys, 'executable', os.path.join(empty, 'python.exe')),
                        mock.patch.dict(os.environ, {'DS_TEST_NO_VCRT': '1'})]
        for p in self.patches:
            p.start()

    def tearDown(self):
        for p in reversed(self.patches):
            p.stop()
        self.tmp.cleanup()

    @unittest.skipUnless(os.name == 'nt', 'Windows only (elsewhere xwin needs no Visual C++ runtime)')
    def test_copied_next_to_our_xwin(self):
        with redirect_stdout(io.StringIO()):
            self.assertTrue(build.xwin_vcruntime(self.xwin))
        for n in build.VCRUNTIME_DLLS:
            with open(os.path.join(self.bin, n), 'rb') as f:
                self.assertEqual(f.read(), b'dll ' + n.encode())

    @unittest.skipUnless(os.name == 'nt', 'Windows only')
    def test_not_found_says_so(self):
        for n in build.VCRUNTIME_DLLS:
            os.remove(os.path.join(self.py, n))
        with redirect_stdout(io.StringIO()) as out:
            self.assertFalse(build.xwin_vcruntime(self.xwin))
        self.assertIn('VCRUNTIME140.dll', out.getvalue())

    @unittest.skipUnless(os.name == 'nt', 'Windows only')
    def test_someone_elses_xwin_is_left_alone(self):
        other = os.path.join(self.root, 'tools', 'xwin.exe')
        os.makedirs(os.path.dirname(other))
        open(other, 'wb').close()
        with redirect_stdout(io.StringIO()):
            build.xwin_vcruntime(other)
        self.assertEqual(sorted(os.listdir(os.path.dirname(other))), ['xwin.exe'])

    def test_other_systems_need_nothing(self):
        with mock.patch.object(build.os, 'name', 'posix'):
            self.assertTrue(build.xwin_vcruntime(self.xwin))


class LinuxAndMac(unittest.TestCase):
    def test_native_linux_needs_no_password_for_python_tk_cmake_ninja(self):
        import importlib.util
        spec = importlib.util.spec_from_file_location('ds_installer', os.path.join(REPO, 'linux', 'native', 'installer.py'))
        inst = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(inst)
        for fam, pk in inst.PACKAGES.items():
            for p in ('cmake', 'ninja', 'ninja-build', 'python', 'python3', 'python3-venv', 'python3-tk',
                      'python3-tkinter', 'tk'):
                self.assertNotIn(p, pk, fam)
            self.assertIn('clang', pk, fam)   # the compiler stays the distribution's
        sh = '\n'.join(code_lines(read('linux/native/install.sh'), ('#',)))
        self.assertNotRegex(sh, r'\b(pkexec|sudo|apt-get|dnf|pacman|zypper)\b')
        self.assertIn('get_python.sh', sh)

    def test_portable_python_is_pinned(self):
        g = read('linux/native/get_python.sh')
        self.assertEqual(len(re.findall(r'sha=[0-9a-f]{64}\b', g)), 2)
        self.assertIn('sha256sum -c', g)
        self.assertIn('install_only.tar.gz', g)

    def test_cmake_ninja_not_from_homebrew(self):
        rs = read('mac/launcher/src-tauri/src/install.rs')
        needs = rs[rs.index('pub const BREW_NEEDS'):rs.index('];', rs.index('pub const BREW_NEEDS'))]
        self.assertNotIn('"cmake"', needs)
        self.assertNotIn('"ninja"', needs)
        self.assertIn('path+=("$DES_VENV/bin")', read('mac/rebuild.sh'))


class CleanupWiredIn(unittest.TestCase):
    def test_after_setup_and_after_every_full_build(self):
        s = read('setup/setup.py')
        # setup.install(): the build step, then (after the launcher step) the cleanup step
        self.assertRegex(s, r'if build\.build\(.*\n.*fail_build\(\)\n(.*\n){0,15}.*cleanup\.safe_run\(root=ROOT\)')
        b = read('setup/build.py')
        self.assertRegex(b, r"rc = build\(jobs, a\)\n    if rc == 0 and not a:.*\n        import cleanup\n"
                            r"        cleanup\.safe_run\(root=ROOT\)")

    def test_linux_and_mac_builds_clean_up(self):
        self.assertIn('"$VPY" "$DES_ROOT/setup/cleanup.py" || true', read('linux/native/build.sh'))
        self.assertIn('"$VPY" "$DES_ROOT/setup/cleanup.py" || true', read('mac/rebuild.sh'))

    def test_android_setup_cleans_its_own(self):
        sh = read('android/setup.sh')
        self.assertIn('"$PY" "$(winp "$DES_ROOT/setup/cleanup.py")" --android', sh)
        self.assertEqual(sh.count('\n  tidy\n') + sh.count('{ tidy;') + sh.count('\ntidy\n'), 3, 'every normal end')


if __name__ == '__main__':
    unittest.main()
