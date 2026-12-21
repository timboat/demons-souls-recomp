"""Under the launcher (DS_GUI=1) nothing ever waits for an answer (gui_design.md C3): input() is patched to fail,
every op runs in --dry-run, and each former question either takes its option or ends in its error code.
Fake trees only: nothing is downloaded, installed or built.

Run: python -m unittest discover -s setup/tests   (from the repository root), or from setup/tests.
"""
import builtins, io, json, os, subprocess, sys, tempfile, unittest
from contextlib import redirect_stdout
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, 'setup'))
sys.path.insert(0, os.path.join(REPO, 'tools'))
import build  # noqa: E402
import progress  # noqa: E402
import run as RUN  # noqa: E402
import setup  # noqa: E402
import setup_checks  # noqa: E402
import update  # noqa: E402


def no_input(*a, **k):
    raise AssertionError('input() was called under DS_GUI=1: ' + repr(a))


class Gui(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        progress.set_root(self.tmp.name)
        progress._rate.clear()
        progress._state.update(step=None, error=None, cancel=False, cancel_t=0.0)
        self.patches = [mock.patch.dict(os.environ, {'DS_GUI': '1', 'DS_PROGRESS': 'jsonl', 'DS_NO_BROWSER': '1'}),
                        mock.patch.object(builtins, 'input', no_input)]
        for p in self.patches:
            p.start()
        for k in ('DS_ACCEPT_MS_LICENSE', 'DS_ASSUME_YES', 'DS_XWIN_DIR', 'DS_HELLO_SENT', 'DS_RUN_WORKER'):
            os.environ.pop(k, None)

    def tearDown(self):
        for p in reversed(self.patches):
            p.stop()
        progress.set_root(None)
        self.tmp.cleanup()

    def events(self, text):
        return [json.loads(l[5:]) for l in text.splitlines() if l.startswith('@@DS ')]

    def code_of(self, fn, *a, **k):
        """Run fn; it must end with SystemExit and exactly one error event: its code (and the event)."""
        progress._state['error'] = None
        with redirect_stdout(io.StringIO()) as out, self.assertRaises(SystemExit) as cm:
            fn(*a, **k)
        self.assertNotEqual(cm.exception.code, 0)
        errs = [e for e in self.events(out.getvalue()) if e['ev'] == 'error']
        self.assertEqual(len(errs), 1, out.getvalue())
        return errs[0]['code'], errs[0]


class EveryOpDryRun(Gui):
    def test_every_op(self):
        for argv in (['install', '--dry-run'], ['install', '--dry-run', '--update', 'no', '--jobs', '2'],
                     ['build', '--dry-run'], ['build', '--plan-only', '--dry-run'], ['update', '--install', '--dry-run'],
                     ['update', '--check', '--dry-run'], ['cleanup', '--dry-run'], ['cleanup', '--deep', '--dry-run'],
                     ['status'], ['check']):
            progress._state.update(error=None)
            with redirect_stdout(io.StringIO()) as out:
                rc = RUN.main(argv + ['--progress', 'jsonl'])
            ev = self.events(out.getvalue())
            self.assertEqual(rc, 0, (argv, out.getvalue()[-2000:]))
            self.assertEqual([e['ev'] for e in ev].count('done'), 1, argv)
            self.assertEqual(ev[-1]['ev'], 'done', argv)
            self.assertTrue(ev[-1]['ok'], argv)


class Questions(Gui):
    """Each question of setup.py / build.py -> its option or its code."""

    def test_ask_itself_fails(self):
        self.assertEqual(self.code_of(setup.ask, '  Continue anyway? [y/N] ')[0], 'internal')
        self.assertEqual(self.code_of(build.ask, '  Use it? [Y/n] ')[0], 'internal')

    def test_choose_folder_is_the_launchers(self):
        with mock.patch.object(setup.os, 'name', 'nt'):
            self.assertFalse(setup.choose_folder())

    def test_no_image(self):
        self.assertEqual(self.code_of(setup.get_image, {}, {})[0], 'image_missing')
        c, e = self.code_of(setup.get_image, {'image': os.path.join(self.tmp.name, 'gone.iso')}, {})
        self.assertEqual(c, 'image_missing')

    def test_disc_key(self):
        img = os.path.join(self.tmp.name, 'Demon.iso')
        open(img, 'wb').close()
        with mock.patch.dict(sys.modules, {'iso_extract': mock.MagicMock(parse_key=lambda t: b'k' * 16)}):
            c, e = self.code_of(setup.disc_key, {}, img, True, lambda k: False)
            self.assertEqual(c, 'disc_key_missing')
            self.assertTrue(e['page'].startswith('http://redump.org/'))
            c, e = self.code_of(setup.disc_key, {'key': '00' * 16}, img, True, lambda k: False)
            self.assertEqual(c, 'disc_key_wrong')
            with redirect_stdout(io.StringIO()):
                self.assertEqual(setup.disc_key({'key': '00' * 16}, img, True, lambda k: True), b'k' * 16)

    def test_remembered_key_is_read(self):
        # the launcher's "Remember the key" writes <kit>/game.dkey; a later run (Continue) finds it there
        img_dir = os.path.join(self.tmp.name, 'images')
        kit = os.path.join(self.tmp.name, 'kit')
        os.makedirs(img_dir)
        os.makedirs(kit)
        img = os.path.join(img_dir, 'Demon.iso')
        open(img, 'wb').close()
        with open(os.path.join(kit, 'game.dkey'), 'w') as f:
            f.write('AB' * 16 + '\n')
        seen = []
        def parse(t):
            seen.append(t)
            return b'k' * 16
        with mock.patch.dict(sys.modules, {'iso_extract': mock.MagicMock(parse_key=parse)}), \
                mock.patch.object(setup, 'ROOT', kit), redirect_stdout(io.StringIO()):
            self.assertEqual(setup.disc_key({}, img, True, lambda k: True), b'k' * 16)
        self.assertEqual(seen, [os.path.join(kit, 'game.dkey')])
        with mock.patch.dict(sys.modules, {'iso_extract': mock.MagicMock(parse_key=parse)}):
            self.assertEqual(setup_checks.key_beside(img, None, (kit,)), 'beside')
            self.assertEqual(setup_checks.key_beside(img, None, ()), 'none')

    def test_target_with_only_the_remembered_key_is_used_as_it_is(self):
        d = os.path.join(self.tmp.name, 'Games', 'DemonsSouls')
        os.makedirs(d)
        with open(os.path.join(d, 'game.dkey'), 'w') as f:
            f.write('AB' * 16 + '\n')
        self.assertEqual(setup.target_dir(d), os.path.abspath(d))
        with open(os.path.join(d, 'other.txt'), 'w') as f:
            f.write('x')
        self.assertEqual(setup.target_dir(d), os.path.join(os.path.abspath(d), setup.KIT_NAME))

    def test_unknown_disc(self):
        c, e = self.code_of(setup.use_release, 'BLES09999')
        self.assertEqual((c, e['title_id']), ('not_demons_souls', 'BLES09999'))

    def test_eboot_not_tested(self):
        usr = os.path.join(self.tmp.name, 'USRDIR')
        os.makedirs(usr)
        with open(os.path.join(usr, 'EBOOT.BIN'), 'wb') as f:
            f.write(b'not the tested one')
        with mock.patch.object(setup, 'USRDIR', usr):
            self.assertEqual(self.code_of(setup.step_decrypt, {}, {})[0], 'eboot_hash')

    def test_decrypt_failures(self):
        for why, code in (('network', 'network'), ('tls', 'tls'), ('mismatch', 'eboot_hash')):
            with mock.patch.object(setup, 'DECRYPT_WHY', why):
                self.assertEqual(self.code_of(setup.decrypt_failed_gui, 'EBOOT.BIN')[0], code, why)
        with mock.patch.object(setup, 'DECRYPT_WHY', 'decrypt'), mock.patch.dict(os.environ, {'DS_TEST_NO_VCRT': '1'}):
            self.assertEqual(self.code_of(setup.decrypt_failed_gui, 'EBOOT.BIN')[0], 'rpcs3_needs_runtime')

    def test_keys_download_is_not_a_question(self):
        calls = []
        def fake_fetch():
            calls.append(1)
            return 1, '', 'fatal: Could not resolve host: raw.githubusercontent.com'
        with mock.patch.object(setup, 'run_fetch_keys', fake_fetch), redirect_stdout(io.StringIO()):
            self.assertFalse(setup.decrypt_without_rpcs3('EBOOT.BIN', True))
        self.assertEqual(len(calls), 1)   # fetch_keys.py ran without a question
        self.assertEqual(setup.DECRYPT_WHY, 'network')

    @unittest.skipUnless(os.name == 'nt', 'Windows only (the registry)')
    def test_long_path_is_a_warning(self):
        import winreg as W
        with mock.patch.object(setup, 'ROOT', 'C:\\' + 'x' * 120), mock.patch.object(setup.os, 'name', 'nt'), \
                mock.patch.object(W, 'OpenKey', side_effect=OSError('no key')), redirect_stdout(io.StringIO()) as out:
            setup.long_path_warning()
        ev = self.events(out.getvalue())
        self.assertEqual((ev[-1]['ev'], ev[-1]['level'], ev[-1]['code']), ('msg', 'warn', 'path_long'))

    def test_update_104_is_an_option(self):
        a = setup.parse_args(['--update', 'no', 'x.iso'])
        self.assertEqual((a.get('no_update'), a.get('image')), (True, 'x.iso'))
        self.assertTrue(setup.parse_args(['--update', 'yes'])['with_update'])
        self.assertEqual(setup.parse_args(['--update', 'U.pkg'])['update'], 'U.pkg')

    def test_run_failure_has_the_steps_code(self):
        self.assertEqual(self.code_of(setup.run, [sys.executable, '-c', 'raise SystemExit(3)'], code='lift_failed')[0],
                         'lift_failed')

    def test_build_failure_codes(self):
        for last, code in (({'disk_full': True}, 'disk_space'), ({'blocked': True}, 'app_control'),
                           ({'first_error': 'x.cpp(1): error: nope'}, 'build_failed')):
            with mock.patch.dict(build.LAST_RUN, last, clear=True):
                c, e = self.code_of(setup.fail_build)
                self.assertEqual(c, code)
        with mock.patch.dict(build.LAST_RUN, {'first_error': 'x.cpp(1): error: nope'}, clear=True):
            self.assertEqual(self.code_of(setup.fail_build)[1]['detail'], 'x.cpp(1): error: nope')


class Compiler(Gui):
    def setUp(self):
        super().setUp()
        self.mark = os.path.join(self.tmp.name, 'deps', '.portable_compiler')
        self.p2 = [mock.patch.object(build, 'PORTABLE_MARK', self.mark),
                   mock.patch.object(build, 'XWIN_DIR', os.path.join(self.tmp.name, 'deps', 'xwin')),
                   mock.patch.object(build, 'ROOT', self.tmp.name)]
        for p in self.p2:
            p.start()

    def tearDown(self):
        for p in reversed(self.p2):
            p.stop()
        super().tearDown()

    def test_portable_compiler_without_a_question(self):
        with mock.patch.object(build.os, 'name', 'nt'), redirect_stdout(io.StringIO()):
            self.assertTrue(build.offer_portable('no Visual Studio'))
        self.assertTrue(os.path.isfile(self.mark))

    def test_licence_before_any_download(self):
        dl = mock.MagicMock()
        with mock.patch.object(build, 'use_xwin', return_value=True), \
                mock.patch.object(build, 'find_llvm_cross', return_value=None), \
                mock.patch.object(build, 'download_llvm', dl), mock.patch.object(build.os, 'name', 'nt'):
            c, e = self.code_of(build.ensure_compiler)
        self.assertEqual(c, 'licence_needed')
        dl.assert_not_called()
        self.assertTrue(e['url'].startswith('https://go.microsoft.com/'))
        dx = mock.MagicMock()
        with mock.patch.object(build, 'download_xwin', dx), mock.patch.object(build, 'find_xwin', return_value=None):
            self.assertEqual(self.code_of(build.xwin_sdk)[0], 'licence_needed')
        dx.assert_not_called()

    def test_licence_passes_accept_license_to_xwin(self):
        os.environ['DS_ACCEPT_MS_LICENSE'] = '1'
        seen = []

        class P:
            def __init__(self, cmd, **k):
                seen.append(cmd)
                self.pid = 1

            def wait(self, timeout=None):
                return 1

            def poll(self):
                return 1
        with mock.patch.object(build, 'find_xwin', return_value='xwin.exe'), \
                mock.patch.object(build, 'xwin_vcruntime', return_value=True), \
                mock.patch.object(build.subprocess, 'Popen', P):
            c, e = self.code_of(build.xwin_sdk)
        self.assertEqual(seen[0][:2], ['xwin.exe', '--accept-license'])
        self.assertEqual((c, e['host']), ('network', 'download.visualstudio.microsoft.com'))

    @unittest.skipUnless(os.name == 'nt', 'Windows only')
    def test_xwin_without_vc_runtime_is_a_clear_error(self):
        b = os.path.join(self.tmp.name, 'deps', 'xwin-bin')
        os.makedirs(b)
        xw = os.path.join(b, 'xwin.exe')
        open(xw, 'wb').close()
        empty = os.path.join(self.tmp.name, 'empty')
        os.makedirs(empty)
        with mock.patch.dict(os.environ, {'DS_TEST_NO_VCRT': '1'}), \
                mock.patch.object(build.sys, 'base_prefix', empty), \
                mock.patch.object(build.sys, 'executable', os.path.join(empty, 'python.exe')):
            c, e = self.code_of(build.xwin_vcruntime, xw)
        self.assertEqual((c, e['missing']), ('compiler', 'vcruntime140.dll'))

    def test_app_control(self):
        err = OSError(None, 'blocked')
        err.winerror = 4551
        self.assertEqual(self.code_of(build.blocked, err, 'clang-cl.exe')[0], 'app_control')


class Updates(Gui):
    def test_put_in_use_is_file_in_use(self):
        p = os.path.join(self.tmp.name, 'PLAY.bat')
        with open(p, 'wb') as f:
            f.write(b'old')
        with mock.patch.object(update.os, 'replace', side_effect=PermissionError(13, 'in use')), \
                mock.patch.object(update.time, 'sleep', lambda s: None):
            with self.assertRaises(progress.Failure) as cm:
                update.put(p, b'new')
        self.assertEqual(cm.exception.code, 'file_in_use')

    def test_launcher_step_offline_is_skipped_not_failed(self):
        with mock.patch.object(update.os, 'name', 'nt'), \
                mock.patch.object(update, 'release', side_effect=OSError('offline')), \
                redirect_stdout(io.StringIO()) as out:
            self.assertEqual(update.update_launcher(root=self.tmp.name), 'offline')
        self.assertEqual(self.events(out.getvalue())[-1]['level'], 'warn')

    def test_launcher_step_opt_out(self):
        with mock.patch.object(update.os, 'name', 'nt'), mock.patch.dict(os.environ, {'DES_KEEP_LAUNCHER': '1'}):
            self.assertEqual(update.update_launcher(root=self.tmp.name), 'DES_KEEP_LAUNCHER=1')

    def test_launcher_step_current_is_left_alone(self):
        import hashlib
        exe = os.path.join(self.tmp.name, 'DemonsSoulsLauncher.exe')
        with open(exe, 'wb') as f:
            f.write(b'MZ tauri WebView2')
        rel = {'tag_name': 'v1', 'assets': [{'name': 'DemonsSoulsLauncher-Windows.exe', 'browser_download_url': 'x',
                                             'digest': 'sha256:' + hashlib.sha256(b'MZ tauri WebView2').hexdigest()}]}
        with mock.patch.object(update.os, 'name', 'nt'), redirect_stdout(io.StringIO()):
            self.assertIsNone(update.update_launcher(rel, self.tmp.name))

    def test_launcher_step_replaces_a_classic(self):
        import hashlib
        exe = os.path.join(self.tmp.name, 'DemonsSoulsLauncher.exe')
        with open(exe, 'wb') as f:
            f.write(b'MZ classic')
        new = b'MZ tauri WebView2 new'
        rel = {'tag_name': 'v2', 'assets': [{'name': 'DemonsSoulsLauncher-Windows.exe', 'browser_download_url': 'u',
                                             'size': len(new), 'digest': 'sha256:' + hashlib.sha256(new).hexdigest()}]}

        def fake_fetch(url, dest, sha, *a, **k):
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            with open(dest, 'wb') as f:
                f.write(new)
            return dest
        import dl
        with mock.patch.object(update.os, 'name', 'nt'), mock.patch.object(dl, 'fetch', fake_fetch), \
                redirect_stdout(io.StringIO()):
            self.assertIsNone(update.update_launcher(rel, self.tmp.name))
        with open(exe, 'rb') as f:
            self.assertEqual(f.read(), new)
        self.assertFalse(os.path.exists(os.path.join(self.tmp.name, 'deps', 'DemonsSoulsLauncher-Windows.exe')))

    # --- the classic launcher of older releases (NOTES fix 347) ---

    def exe(self, name, data=None):
        p = os.path.join(self.tmp.name, name)
        if data is not None:
            with open(p, 'wb') as f:
                f.write(data)
        return p

    def ensure(self, webview2=True, **patches):
        patches['webview2_present'] = lambda: webview2
        with mock.patch.object(update.os, 'name', 'nt'), mock.patch.multiple(update, **patches), \
                redirect_stdout(io.StringIO()) as out:
            update.ensure_launcher(self.tmp.name)
        return self.events(out.getvalue())

    def test_classic_goes_when_the_tauri_one_is_there(self):
        self.exe('DemonsSoulsLauncher.exe', b'MZ WebView2')
        old = self.exe('DemonsSoulsLauncher-classic.exe', b'MZ classic')
        ev = self.ensure(update_launcher=mock.Mock(side_effect=AssertionError('nothing to download')))
        self.assertFalse(os.path.exists(old))
        self.assertIn('shortcut', ev[-1]['text'])

    @unittest.skipUnless(os.name == 'nt', 'Windows file locks')
    def test_running_classic_stays_and_nothing_fails(self):
        self.exe('DemonsSoulsLauncher.exe', b'MZ WebView2')
        old = self.exe('DemonsSoulsLauncher-classic.exe', b'MZ classic')
        with open(old, 'rb'):   # like a running program: it cannot be deleted
            ev = self.ensure()
        self.assertTrue(os.path.exists(old))
        self.assertEqual(ev[-1]['level'], 'warn')

    def test_classic_stays_without_webview2(self):
        self.exe('DemonsSoulsLauncher.exe', b'MZ WebView2')
        old = self.exe('DemonsSoulsLauncher-classic.exe', b'MZ classic')
        ev = self.ensure(webview2=False)
        self.assertTrue(os.path.exists(old), 'the only launcher that opens on this PC')
        self.assertIn('WebView2 Runtime', ev[-1]['text'])

    @unittest.skipUnless(os.name == 'nt', 'the registry')
    def test_webview2_check_reads_the_registry(self):
        import winreg
        with mock.patch.object(winreg, 'OpenKey', side_effect=FileNotFoundError):
            self.assertFalse(update.webview2_present())
        for pv, want in (('0.0.0.0', False), ('', False), ('130.0.1', True)):
            with mock.patch.object(winreg, 'OpenKey'), mock.patch.object(winreg, 'QueryValueEx', return_value=(pv, 1)):
                self.assertEqual(update.webview2_present(), want)

    def test_build_offline_keeps_the_classic_and_names_play_bat(self):
        old = self.exe('DemonsSoulsLauncher-classic.exe', b'MZ classic')
        ev = self.ensure(release=mock.Mock(side_effect=OSError('offline')))
        self.assertTrue(os.path.exists(old), 'the only launcher here is never deleted')
        self.assertIn('PLAY.bat', ev[-1]['text'])

    def test_build_survives_a_bad_launcher_download(self):
        import progress
        ev = self.ensure(update_launcher=mock.Mock(side_effect=progress.Failure('download_hash', 'bad hash')))
        self.assertEqual([e['ev'] for e in ev], ['msg'])   # a warning, no error event
        ev = self.ensure(update_launcher=mock.Mock(side_effect=RuntimeError('anything')))
        self.assertEqual([e['ev'] for e in ev], ['msg'])


class Folders(unittest.TestCase):
    def test_path_problems(self):
        for p in ('C:\\Games\\a&b', 'C:\\Games\\[x]', 'C:\\Games\\100%', 'C:\\Games\\wow!'):
            self.assertEqual(setup_checks.path_problem(p)[0], 'path_chars', p)
        # a backslash is not a separator off Windows: there the network form is two leading slashes
        unc = '\\\\server\\share\\DS' if os.name == 'nt' else '//server/share/DS'
        self.assertEqual(setup_checks.path_problem(unc)[0], 'path_unc')
        self.assertIsNone(setup_checks.path_problem("C:\\Games\\Demon's Souls (copy)"))

    def test_warnings(self):
        self.assertTrue(any('non-English' in w for w in setup_checks.warnings_for('C:\\Spiele\\Dämon')))
        self.assertTrue(any('OneDrive' in w for w in setup_checks.warnings_for('C:\\Users\\a\\OneDrive\\DS')))
        with mock.patch.object(setup_checks, 'long_paths_enabled', return_value=False):
            self.assertTrue(any('long' in w for w in setup_checks.warnings_for('C:\\' + 'x' * 120)))
        self.assertEqual(setup_checks.warnings_for('C:\\Games\\DemonsSouls'), [])


if __name__ == '__main__':
    unittest.main()
