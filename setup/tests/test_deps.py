"""setup/deps.json is the one place the portable downloads are pinned (gui_design.md C4).

Run: python -m unittest discover -s setup/tests   (from the repository root), or from setup/tests.
"""
import hashlib, json, os, re, shutil, subprocess, sys, tempfile, unittest, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, 'setup'))


def read(rel):
    with open(os.path.join(REPO, *rel.split('/')), encoding='utf-8', errors='replace') as f:
        return f.read()


class Pins(unittest.TestCase):
    def setUp(self):
        self.deps = json.loads(read('setup/deps.json'))

    def test_shape(self):
        self.assertIsInstance(self.deps['need_gb'], int)
        for name in ('python', 'mingit', 'portablegit', 'llvm', 'xwin', 'sdl2'):
            d = self.deps['deps'][name]
            for k in ('name', 'version', 'url', 'unpack', 'dest'):
                self.assertTrue(d.get(k), f'{name}.{k}')
            self.assertTrue(d['url'].startswith('https://'), name)
            if name != 'xwin':
                self.assertRegex(d['sha256'], r'^[0-9a-f]{64}$', name)
        self.assertEqual(self.deps['deps']['python']['exe'], 'deps/python/tools/python.exe')

    def test_no_pin_written_anywhere_else(self):
        hashes = {d['sha256'] for d in self.deps['deps'].values() if d.get('sha256')}
        urls = {d['url'] for d in self.deps['deps'].values()}
        for rel in ('SETUP.bat', 'BUILD.bat', 'ANDROID.bat', 'setup/get_python.bat', 'setup/fetch.ps1',
                    'setup/build.py', 'setup/setup.py', 'setup/run.py'):
            if not os.path.isfile(os.path.join(REPO, *rel.split('/'))):
                continue
            text = read(rel)
            for h in hashes:
                self.assertNotIn(h, text, rel)
            for u in urls:
                self.assertNotIn(u, text, rel)

    def test_build_and_setup_read_it(self):
        import build
        self.assertEqual(build.LLVM_WIN_SHA256, self.deps['deps']['llvm']['sha256'])
        self.assertEqual(build.XWIN_VERSION, self.deps['deps']['xwin']['version'])
        self.assertIn('-Dep python', read('setup/get_python.bat'))
        self.assertIn('-Dep mingit', read('SETUP.bat'))
        self.assertIn('-Dep mingit', read('BUILD.bat'))
        self.assertIn('-Dep portablegit', read('ANDROID.bat'))


@unittest.skipUnless(os.name == 'nt', 'SDL2.dll is a Windows file')
class Sdl2Dll(unittest.TestCase):
    """build.sdl2_dll: SDL2.dll beside the exe from a pinned zip (here a file:// URL), and never a failed build."""

    def run_step(self, sha_ok=True, dll_ok=True, there=True):
        import build
        with tempfile.TemporaryDirectory() as t:
            src = os.path.join(t, 'src.zip')
            if there:
                with zipfile.ZipFile(src, 'w') as z:
                    z.writestr('SDL2.dll', b'MZ fake sdl')
            sha = lambda b: hashlib.sha256(b).hexdigest()
            data = b''
            if there:
                with open(src, 'rb') as f:
                    data = f.read()
            pin = {'name': 'Fake SDL', 'url': 'file:///' + src.replace('\\', '/'), 'dest': 'deps/sdl2',
                   'sha256': sha(data) if sha_ok else '0' * 64, 'dll_sha256': sha(b'MZ fake sdl') if dll_ok else '0' * 64}
            exe_dir = os.path.join(t, 'port', 'build_opt')
            os.makedirs(exe_dir)
            old = build.ROOT, build.BUILD, build.DEPS
            build.ROOT, build.BUILD, build.DEPS = t, exe_dir, {'deps': {'sdl2': pin}}
            try:
                build.sdl2_dll()
                build.sdl2_dll()   # a second build
            finally:
                build.ROOT, build.BUILD, build.DEPS = old
            return os.path.isfile(os.path.join(exe_dir, 'SDL2.dll'))

    def test_copied_beside_the_exe(self):
        self.assertTrue(self.run_step())

    def test_wrong_zip_hash(self):
        self.assertFalse(self.run_step(sha_ok=False))

    def test_wrong_dll_hash(self):
        self.assertFalse(self.run_step(dll_ok=False))

    def test_download_fails(self):
        self.assertFalse(self.run_step(there=False))


@unittest.skipUnless(os.name == 'nt' and shutil.which('powershell'), 'Windows PowerShell')
class FetchPs1(unittest.TestCase):
    """fetch.ps1 -Dep reads its pin from a deps.json (a file:// URL: no network)."""

    def run_fetch(self, sha):
        with tempfile.TemporaryDirectory() as t:
            src = os.path.join(t, 'src.zip')
            with zipfile.ZipFile(src, 'w') as z:
                z.writestr('tools/python.exe', b'MZ fake')
            with open(src, 'rb') as f:
                digest = hashlib.sha256(f.read()).hexdigest() if sha is None else sha
            deps = os.path.join(t, "it's [deps].json")
            with open(deps, 'w', encoding='utf-8') as f:
                json.dump({'deps': {'fake': {'name': 'Fake 1', 'url': 'file:///' + src.replace('\\', '/'),
                                             'sha256': digest, 'unpack': 'zip'}}}, f)
            dest = os.path.join(t, 'out [x]', 'python')
            os.makedirs(os.path.dirname(dest))
            env = dict(os.environ, DS_FETCH=os.path.join(REPO, 'setup', 'fetch.ps1'), DS_DEPS=deps, DS_DEST=dest)
            r = subprocess.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command',
                                '& ([scriptblock]::Create([IO.File]::ReadAllText($env:DS_FETCH))) -Dep fake '
                                '-DepsFile $env:DS_DEPS -Dest $env:DS_DEST; exit $LASTEXITCODE'],
                               env=env, capture_output=True, text=True, timeout=120)
            return r, os.path.isfile(os.path.join(dest, 'tools', 'python.exe'))

    def test_dep_from_deps_json(self):
        r, ok = self.run_fetch(None)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertTrue(ok)
        self.assertIn('Fake 1', r.stdout)

    def test_wrong_hash_unpacks_nothing(self):
        r, ok = self.run_fetch('0' * 64)
        self.assertEqual(r.returncode, 1)
        self.assertFalse(ok)


if __name__ == '__main__':
    unittest.main()
