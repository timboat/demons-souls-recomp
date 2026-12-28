"""PLAY.bat's new parts, run for real in cmd but cut out of the file into a harness in a fake folder (PLAY.bat itself
is never run: it would start, or close, a game): DES_BUILD_CHECKED=1 skips the stale test (the Tauri launcher has
decided), and a live logs/setup.lock stops it while a setup or build may be linking the exe.

Run: python -m unittest discover -s setup/tests   (from the repository root), or from setup/tests.
"""
import json, os, subprocess, sys, tempfile, time, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))


def play_lines():
    with open(os.path.join(REPO, 'PLAY.bat'), encoding='utf-8', errors='replace') as f:
        return f.read().splitlines()


def cut(lines, first, last):
    """The lines from the one starting with `first` to the next one starting with `last` (both included)."""
    i = next(k for k, l in enumerate(lines) if (l.strip() == first if first.startswith(':') else l.startswith(first)))
    j = next(k for k in range(i + 1, len(lines)) if lines[k].startswith(last))
    return lines[i:j + 1]


def harness(fake):
    L = play_lines()
    body = cut(L, 'if exist "%D%\\logs\\setup.lock" call :lock_live', 'call :stale')
    labels = cut(L, ':lock_live', 'exit /b 1') + cut(L, ':stale', 'exit /b 0')
    bat = ['@echo off', 'setlocal', f'set "D={fake}"'] + body + [
        'if not defined STALE goto play', 'echo WOULD_REBUILD', 'exit /b 5',
        ':play', 'echo PLAY', 'exit /b 0'] + labels
    p = os.path.join(fake, 'harness.bat')
    with open(p, 'w', newline='\r\n') as f:
        f.write('\n'.join(bat) + '\n')
    return p


@unittest.skipUnless(os.name == 'nt', 'cmd')
class PlayBat(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = os.path.join(self.tmp.name, "kit (x)")
        os.makedirs(os.path.join(self.d, 'logs'))
        os.makedirs(os.path.join(self.d, 'patches'))
        self.assertNotIn('DemonsSouls-play', self.d)
        self.bat = harness(self.d)

    def tearDown(self):
        self.tmp.cleanup()

    def run_bat(self, **env):
        e = dict(os.environ, DES_LAUNCHER='1')
        e.pop('DES_BUILD_CHECKED', None)
        e.update(env)
        r = subprocess.run(['cmd', '/d', '/c', self.bat], capture_output=True, text=True, env=e,
                           stdin=subprocess.DEVNULL, timeout=60)
        return r.returncode, r.stdout

    def test_stale_without_a_build(self):
        rc, out = self.run_bat()
        self.assertEqual(rc, 5, out)

    def test_build_checked_skips_the_stale_test(self):
        rc, out = self.run_bat(DES_BUILD_CHECKED='1')
        self.assertEqual((rc, out.strip()), (0, 'PLAY'))

    def test_current_build_plays(self):
        os.makedirs(os.path.join(self.d, 'port', 'build_opt', 'built'))
        for n in ('ps3recomp-local.patch', 'lifted-code.patch', 'lifted-code-eu.patch',
                  'lifted-code-asia.patch', 'lifted-code-japan.patch', 'lifted-code-asia104.patch', 'lifted-code-japan104.patch'):
            for sub in ('patches', os.path.join('port', 'build_opt', 'built')):
                with open(os.path.join(self.d, sub, n), 'w') as f:
                    f.write(n)
        rc, out = self.run_bat()
        self.assertEqual(rc, 0, out)

    def test_the_rate_as_it_was_chosen(self):
        """DES_FPS_ASKED, for the game's Settings menu (NOTES 497): before auto becomes a number."""
        bat = os.path.join(self.d, 'asked.bat')
        with open(bat, 'w', newline='\r\n') as f:
            f.write('\n'.join(['@echo off'] + cut(play_lines(), 'set "DES_FPS_ASKED=', 'if "%DES_FPS%"=="" call :auto_fps')
                              + ['echo %DES_FPS_ASKED%/%DES_FPS%', 'exit /b 0', ':auto_fps', 'set DES_FPS=50', 'exit /b 0']) + '\n')
        for fps, want in (('', 'auto/50'), ('30', '30/30'), ('unlimited', 'unlimited/unlimited')):
            env = dict(os.environ, DES_FPS=fps, DES_FPS_ASKED='old')
            r = subprocess.run(['cmd', '/d', '/c', bat], capture_output=True, text=True, env=env, timeout=60)
            self.assertEqual(r.stdout.strip(), want)

    def lock(self, pid):
        with open(os.path.join(self.d, 'logs', 'setup.lock'), 'w') as f:
            f.write(json.dumps({'op': 'build', 'pid': pid, 'start': round(time.time(), 3)}, separators=(',', ':')))

    def test_live_lock_stops_it(self):
        p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'])
        try:
            self.lock(p.pid)
            rc, out = self.run_bat(DES_BUILD_CHECKED='1')
            self.assertEqual(rc, 1, out)
            self.assertIn(f'process {p.pid}', out)
        finally:
            p.kill()
            p.wait()

    def test_stale_lock_is_ignored(self):
        p = subprocess.Popen([sys.executable, '-c', 'pass'])
        p.wait()
        self.lock(p.pid)
        rc, out = self.run_bat(DES_BUILD_CHECKED='1')
        self.assertEqual((rc, out.strip()), (0, 'PLAY'))

    def test_lock_with_a_reused_pid_is_ignored(self):
        # a setup window closed with X left its lock; the pid now belongs to another program (not python.exe)
        p = subprocess.Popen(['ping', '-n', '60', '127.0.0.1'], stdout=subprocess.DEVNULL)
        try:
            self.lock(p.pid)
            rc, out = self.run_bat(DES_BUILD_CHECKED='1')
            self.assertEqual((rc, out.strip()), (0, 'PLAY'))
        finally:
            p.kill()
            p.wait()

    def test_runstate_writes_what_play_bat_reads(self):
        sys.path.insert(0, os.path.join(REPO, 'setup'))
        import runstate
        p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'])
        try:
            runstate.acquire(self.d, 'install', pid=p.pid)
            rc, out = self.run_bat(DES_BUILD_CHECKED='1')
            self.assertEqual(rc, 1, out)
        finally:
            p.kill()
            p.wait()


if __name__ == '__main__':
    unittest.main()
