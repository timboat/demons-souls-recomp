"""setup/runstate.py: done markers, stale, the lock, setup_state.json, status (fake trees only).

Run: python -m unittest discover -s setup/tests   (from the repository root), or from setup/tests.
"""
import json, os, subprocess, sys, tempfile, time, unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import runstate  # noqa: E402


def touch(root, *rel, data=b'x'):
    p = os.path.join(root, *rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'wb') as f:
        f.write(data)
    return p


class Tree(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        self.env = mock.patch.dict(os.environ, {'DS_TEST_NO_VS': '1', 'DS_TEST_GAME_RUNNING': '0'})
        self.env.start()

    def tearDown(self):
        self.env.stop()
        self.tmp.cleanup()


class Markers(Tree):
    def test_empty_kit_is_all_todo(self):
        s = runstate.state(self.root)
        self.assertEqual(set(s), set(runstate.INSTALL_STEPS))
        self.assertEqual(set(s.values()), {'todo'} if os.name == 'nt' else {'todo', 'done'})

    def test_markers(self):
        r = self.root
        exe = '.exe' if os.name == 'nt' else ''
        touch(r, '.venv', 'Scripts' if os.name == 'nt' else 'bin', 'python' + exe)
        touch(r, '.venv', 'ds_requirements.sha256')
        touch(r, 'game', 'PS3_GAME', 'USRDIR', 'EBOOT.BIN')
        touch(r, 'game', '.extracted')
        touch(r, 'game', 'PS3_GAME', 'USRDIR', 'EBOOT.elf')
        touch(r, 'deps', 'ps3recomp', '.ds_patched')
        touch(r, 'port', '.lifted')
        touch(r, 'deps', 'llvm', 'clang+llvm-23', 'bin', 'clang-cl' + exe)
        touch(r, 'deps', 'xwin', '.ds_done')
        s = runstate.state(r)
        for k in ('venv', 'game', 'decrypt', 'toolkit', 'lift', 'patch', 'compiler'):
            self.assertEqual(s[k], 'done', k)
        self.assertEqual(s['build'], 'todo')
        self.assertEqual(runstate.compiler_state(r), ('portable', False))

    def test_extracted_needs_its_marker(self):
        touch(self.root, 'game', 'PS3_GAME', 'USRDIR', 'EBOOT.BIN')   # an extraction killed halfway
        self.assertEqual(runstate.state(self.root)['game'], 'todo')

    def test_compiler_needs_licence_until_xwin_is_there(self):
        self.assertEqual(runstate.compiler_state(self.root), ('none', True))
        touch(self.root, 'deps', 'xwin', '.ds_done')
        self.assertEqual(runstate.compiler_state(self.root), ('none', False))

    def test_licence_accepted_once_survives_the_deep_cleanup(self):
        # cleanup --deep deletes deps/xwin but keeps the mark build.py wrote when xwin finished
        touch(self.root, 'deps', '.ms_licence_accepted')
        self.assertEqual(runstate.compiler_state(self.root), ('none', False))


class Stale(Tree):
    def build(self):
        for n in runstate.PLAY_STALE_PATCHES:
            touch(self.root, 'patches', n, data=n.encode())
            touch(self.root, 'port', 'build_opt', 'built', n, data=n.encode())
        touch(self.root, 'port', 'build_opt', 'DemonsSoulsRecomp' if sys.platform == 'darwin' else 'DemonsSoulsRecomp.exe')

    def test_current_build(self):
        self.build()
        self.assertFalse(runstate.stale(self.root))
        self.assertEqual(runstate.state(self.root)['build'], 'done')

    def test_changed_patch(self):
        self.build()
        touch(self.root, 'patches', 'lifted-code.patch', data=b'new')
        self.assertTrue(runstate.stale(self.root))
        st = runstate.status(self.root)
        self.assertTrue(st['stale'])
        self.assertEqual(st['state']['build'], 'todo')

    def test_update_pending(self):
        self.build()
        exe = runstate.built_exe(self.root)
        os.utime(exe, (time.time() - 60, time.time() - 60))
        touch(self.root, 'update_pending.txt')
        self.assertTrue(runstate.stale(self.root))
        # an exe built after the marker (BUILD.bat by hand): not stale any more
        os.utime(exe, (time.time() + 60, time.time() + 60))
        self.assertFalse(runstate.stale(self.root))

    def test_update_pending_is_set_and_cleared(self):
        self.build()
        os.utime(runstate.built_exe(self.root), (time.time() - 60, time.time() - 60))
        runstate.set_update_pending(self.root, True)
        self.assertTrue(runstate.stale(self.root))
        runstate.set_update_pending(self.root, False)
        self.assertFalse(os.path.exists(os.path.join(self.root, 'update_pending.txt')))
        self.assertFalse(runstate.stale(self.root))

    def test_no_build_is_not_stale_but_todo(self):
        st = runstate.status(self.root)
        self.assertFalse(st['stale'])
        self.assertFalse(st['has_build'])


class Lock(Tree):
    def test_exclusive(self):
        info = runstate.acquire(self.root, 'build')
        self.assertEqual(info['pid'], os.getpid())
        with open(runstate.lock_path(self.root), encoding='utf-8') as f:
            text = f.read()
        self.assertNotIn(' ', text)
        # PLAY.bat reads the pid as the 4th token split on : , }
        toks = [t for t in text.replace('}', ':').replace(',', ':').split(':') if t]
        self.assertEqual(toks[3], str(os.getpid()))
        child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'])
        try:
            runstate.release(self.root)
            runstate.acquire(self.root, 'install', pid=child.pid)
            with self.assertRaises(runstate.Locked) as cm:
                runstate.acquire(self.root, 'build')
            self.assertEqual((cm.exception.info['pid'], cm.exception.info['op']), (child.pid, 'install'))
            self.assertEqual(runstate.status(self.root)['lock'], {'op': 'install', 'pid': child.pid})
        finally:
            child.kill()
            child.wait()
        # its owner is gone: stale, taken over
        info = runstate.acquire(self.root, 'build')
        self.assertEqual(info['op'], 'build')
        runstate.release(self.root)
        self.assertFalse(os.path.exists(runstate.lock_path(self.root)))

    def test_reused_pid_is_not_the_owner(self):
        child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'])
        try:
            time.sleep(0.5)
            self.assertTrue(runstate.pid_alive(child.pid, time.time()))
            self.assertFalse(runstate.pid_alive(child.pid, time.time() - 3600))   # started after the lock
        finally:
            child.kill()
            child.wait()

    def test_ps_elapsed_time(self):   # macOS: the process's age from `ps -o etime=`
        for text, secs in (('00:07', 7), ('  12:34\n', 754), ('01:02:03', 3723), ('3-00:00:01', 259201)):
            self.assertEqual(runstate._etime_seconds(text), secs, text)
        for text in ('', 'x', '7', '1:2:3:4', '-1:00', 'a-00:01'):
            self.assertIsNone(runstate._etime_seconds(text), text)
        self.assertIsNone(runstate._mac_proc_start('no pid'))

    def test_garbage_lock_is_stale(self):
        touch(self.root, 'logs', 'setup.lock', data=b'not json')
        self.assertIsNone(runstate.read_lock(self.root))
        runstate.acquire(self.root, 'cleanup')
        runstate.release(self.root)

    def test_release_only_own(self):
        runstate.acquire(self.root, 'build', pid=4242424)
        runstate.release(self.root)
        self.assertTrue(os.path.exists(runstate.lock_path(self.root)))


class StateFile(Tree):
    def test_never_stores_a_key(self):
        runstate.save_state(self.root, op='install', inputs={'image': 'D:/x.iso'}, key='00' * 16)
        runstate.save_state(self.root, ok=False, step='lift', code='lift_failed')
        d = runstate.load_state(self.root)
        self.assertNotIn('key', d)
        self.assertEqual((d['op'], d['ok'], d['step'], d['inputs']['image']), ('install', False, 'lift', 'D:/x.iso'))
        st = runstate.status(self.root)
        self.assertEqual(st['last'], {'op': 'install', 'ok': False, 'step': 'lift', 'code': 'lift_failed'})


class Launcher(Tree):
    def test_tauri_or_classic(self):
        t = touch(self.root, 'a.exe', data=b'MZ' + b'\0' * (1 << 20) + b'..WebView2Loader..')
        c = touch(self.root, 'b.exe', data=b'MZ classic launcher')
        self.assertTrue(runstate.is_tauri_launcher(t))
        self.assertFalse(runstate.is_tauri_launcher(c))
        self.assertFalse(runstate.is_tauri_launcher(os.path.join(self.root, 'none.exe')))


class GameRunning(Tree):
    def test_override(self):
        os.environ['DS_TEST_GAME_RUNNING'] = '1'
        self.assertTrue(runstate.game_running(self.root))

    def test_none_here(self):
        os.environ.pop('DS_TEST_GAME_RUNNING')
        self.assertFalse(runstate.game_running(self.root))


if __name__ == '__main__':
    unittest.main()
