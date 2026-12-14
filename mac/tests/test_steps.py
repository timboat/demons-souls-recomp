"""setup/steps.py and the DS_PROGRESS hooks of setup/setup.py: probe, the step runner, '@@need' on every prompt, the
game step with a synthetic disc image. Temp folders only; the kit is faked by patching setup.py's paths."""
import io
import json
import os
import sys
import tempfile
import unittest
import zipfile
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'setup'), str(ROOT / 'tools'), str(Path(__file__).parent)]
import disc_cleanup as dc
import ds_fixtures as fx
import progress
import setup as S
import steps


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='ds steps ')
        self.addCleanup(self.tmp.cleanup)
        self.t = Path(self.tmp.name)
        self.kit = self.t / 'kit'
        fx.fake_kit(self.kit)
        for name, val in (('ROOT', str(self.kit)), ('GAME', str(self.kit / 'game')),
                          ('USRDIR', str(self.kit / 'game' / 'PS3_GAME' / 'USRDIR')), ('PORT', str(self.kit / 'port')),
                          ('CONFIG', str(self.kit / 'setup' / 'local_config.json'))):
            p = patch.object(S, name, val)
            p.start()
            self.addCleanup(p.stop)
        env = patch.dict(os.environ, {'DS_TRASH_BACKEND': 'builtin', 'XDG_DATA_HOME': str(self.t / 'xdg')})
        env.start()
        self.addCleanup(env.stop)
        for k in ('DS_PROGRESS', 'DS_ASSUME_YES', 'DS_CONTINUE_ANYWAY', 'DS_IMAGE_FORBIDDEN', 'DS_NO_UPDATE'):
            os.environ.pop(k, None)
        region = S.REGION
        self.addCleanup(S.set_region, region)
        self.disc = self.t / 'disc'
        self.disc.mkdir()
        self.iso = self.disc / 'Demon Souls (USA).iso'
        self.sizes = fx.make_iso(str(self.iso), extra={'/PS3_GAME/USRDIR/A.DAT': b'a' * 5000})

    def lines(self, fn):
        buf = io.StringIO()
        with redirect_stdout(buf):
            try:
                rc = fn()
            except SystemExit as e:
                rc = e.code
        return rc, buf.getvalue().splitlines()


class Ask(Base):
    def test_without_the_flag_it_reads_stdin(self):
        with patch('builtins.input', return_value=' typed '), redirect_stdout(io.StringIO()):
            self.assertEqual(S.ask('prompt: '), 'typed')

    def test_yes_default_under_progress(self):
        os.environ['DS_PROGRESS'] = '1'
        with patch('builtins.input', side_effect=AssertionError('stdin must not be read')):
            rc, lines = self.lines(lambda: S.ask('Download? [Y/n] '))
        self.assertEqual(rc, '')

    def test_other_prompts_become_need_and_exit_10(self):
        os.environ['DS_PROGRESS'] = '1'
        for prompt, what in (('  Continue anyway? [y/N] ', 'confirm'), ('  Press Enter when EBOOT.elf is there: ', 'input')):
            with self.subTest(prompt=prompt), patch('builtins.input', side_effect=AssertionError('stdin read')):
                rc, lines = self.lines(lambda: S.ask(prompt))
                self.assertEqual(rc, progress.NEED_EXIT)
                self.assertEqual(progress.parse(lines[-1])[:2], ('need', what))
        rc, lines = self.lines(lambda: S.ask('Disc key: ', need='key'))
        self.assertEqual(progress.parse(lines[-1])[:2], ('need', 'key'))

    def test_continue_anyway(self):
        os.environ.update(DS_PROGRESS='1', DS_CONTINUE_ANYWAY='1')
        rc, _ = self.lines(lambda: S.ask('  Continue anyway? [y/N] '))
        self.assertEqual(rc, progress.NEED_EXIT, 'a yes that was never asked for this prompt is not a yes')
        rc, _ = self.lines(lambda: S.ask('  Continue anyway? [y/N] '))
        self.assertEqual(rc, 'y', 'after the prompt was shown, the same prompt takes the yes (once)')
        rc, _ = self.lines(lambda: S.ask('  EBOOT.elf differs. Continue anyway? [y/N] '))
        self.assertEqual(rc, progress.NEED_EXIT, 'another warning is not covered')

    def test_fail_emits_an_error_under_progress_only(self):
        rc, lines = self.lines(lambda: S.fail('it broke'))
        self.assertEqual(lines, ['', 'ERROR: it broke'])
        os.environ['DS_PROGRESS'] = '1'
        S.CURRENT[0] = 'lift'
        rc, lines = self.lines(lambda: S.fail('it broke'))
        self.assertEqual(progress.parse(lines[-1]), ('error', 'lift', '1', 'it broke'))

    def test_no_progress_lines_without_the_flag(self):
        rc, lines = self.lines(lambda: S.step(4, 'recompile'))
        self.assertEqual(lines, ['', '=== [4/6] recompile'])

    def test_get_image_forbidden(self):
        os.environ['DS_IMAGE_FORBIDDEN'] = '1'
        with self.assertRaises(RuntimeError):
            S.get_image({'image': str(self.iso)}, {})


class GameStep(Base):
    def run_game(self, args=None, cfg=None):
        with patch.object(S, 'run', lambda *a, **k: None), patch.object(S, 'step_update', lambda *a, **k: None):
            return self.lines(lambda: S.step_game(args or {'image': str(self.iso)}, cfg if cfg is not None else {}))

    def test_extracts_checks_records_and_marks(self):
        rc, lines = self.run_game()
        self.assertIsNone(rc)
        game = self.kit / 'game'
        self.assertEqual((game / '.extracted').read_text(), str(self.iso) + '\n', 'the one-line marker is unchanged')
        m = dc.load_manifest(str(self.kit))
        self.assertEqual(m['source']['kind'], 'iso')
        self.assertEqual(m['source']['size'], self.iso.stat().st_size)
        self.assertEqual(m['source']['path'], str(self.iso))
        self.assertEqual(m['region'], 'US')
        self.assertEqual(m['disc'], {'file_count': 3, 'total_bytes': sum(self.sizes.values()),
                                     'sizes': sorted(self.sizes.values())})
        self.assertEqual(len(m['source']['stream_sha256']), 64)
        self.assertEqual(m['sidecars'], [])
        self.assertEqual(sorted(json.loads((game / dc.MANIFEST).read_text())), sorted(m))
        self.assertFalse(any('@@' in l for l in lines))

    def test_a_truncated_extraction_never_gets_the_marker(self):
        def cut(*a, **k):   # what the udf_rename step would have left: one file cut short
            (self.kit / 'game' / 'PS3_GAME' / 'USRDIR' / 'A.DAT').write_bytes(b'a' * 100)
        with patch.object(S, 'run', cut), patch.object(S, 'step_update', lambda *a, **k: None):
            rc, lines = self.lines(lambda: S.step_game({'image': str(self.iso)}, {}))
        self.assertEqual(rc, 1)
        self.assertTrue(any('incomplete' in l for l in lines))
        self.assertFalse((self.kit / 'game' / '.extracted').exists())
        self.assertIsNone(dc.load_manifest(str(self.kit)))
        # the next run starts over and succeeds
        rc, _ = self.run_game()
        self.assertIsNone(rc)
        self.assertTrue((self.kit / 'game' / '.extracted').exists())

    def test_early_return_is_unchanged(self):
        self.run_game()
        mtime = (self.kit / 'game' / dc.MANIFEST).stat().st_mtime_ns
        rc, lines = self.run_game(args={}, cfg={})   # no image given: it is not needed any more
        self.assertIsNone(rc)
        self.assertIn('  already extracted', lines)
        self.assertEqual((self.kit / 'game' / dc.MANIFEST).stat().st_mtime_ns, mtime)

    def test_zip_source_records_member_and_others(self):
        z = self.disc / 'redump.zip'
        with zipfile.ZipFile(z, 'w') as zf:
            zf.write(self.iso, 'game.iso')
            zf.writestr('game.cue', 'x')
            zf.writestr('game.dkey', 'x')
        rc, _ = self.run_game({'image': str(z)})
        self.assertIsNone(rc)
        s = dc.load_manifest(str(self.kit))['source']
        self.assertEqual((s['kind'], s['zip_member'], s['zip_other_members']), ('zip', 'game.iso', 2))

    def test_folder_dump(self):
        d = self.t / 'dump'
        (d / 'PS3_GAME' / 'USRDIR').mkdir(parents=True)
        (d / 'PS3_GAME' / 'PARAM.SFO').write_bytes(fx.sfo('BLES00932'))
        (d / 'PS3_GAME' / 'USRDIR' / 'EBOOT.BIN').write_bytes(b'SCE\0abc')
        (d / 'PS3_UPDATE').mkdir()
        (d / 'PS3_UPDATE' / 'PS3UPDAT.PUP').write_bytes(b'u' * 99)
        rc, _ = self.run_game({'image': str(d)})
        self.assertIsNone(rc)
        m = dc.load_manifest(str(self.kit))
        self.assertEqual((m['source']['kind'], m['region'], m['disc']['file_count']), ('folder', 'EU', 2))
        self.assertEqual(dc.delete_eligible(dict(m, verified={'ok': True, 'manifest_id': m['id']}), None, str(self.kit))['reasons'],
                         ['kind_folder'])

    def test_encrypted_image_without_key_asks_and_records_the_matched_key(self):
        os.environ['DS_PROGRESS'] = '1'
        key = self.disc / 'Demon Souls (USA).dkey'
        key.write_bytes(b'k' * 16)
        other = self.disc / 'A other.dkey'
        other.write_bytes(b'o' * 16)
        with patch.object(S.iso_extract if hasattr(S, 'iso_extract') else __import__('iso_extract'), 'probe',
                          lambda p: (True, lambda k: k == b'k' * 16)):
            rc, lines = self.lines(lambda: S.disc_key_ex({}, str(self.iso), True, lambda k: k == b'k' * 16))
        self.assertEqual(rc, (b'k' * 16, str(key)), 'the file named like the image wins over another .dkey in the folder')
        self.assertEqual(S.disc_key({}, str(self.iso), True, lambda k: k == b'k' * 16), b'k' * 16, 'the old return value')
        # no key at all: '@@need key', exit 10, no browser
        key.unlink(); other.unlink()
        with patch('webbrowser.open', side_effect=AssertionError('no browser')):
            rc, lines = self.lines(lambda: S.disc_key({}, str(self.iso), True, lambda k: False))
        self.assertEqual(rc, progress.NEED_EXIT)
        self.assertEqual(progress.parse(lines[-1])[:2], ('need', 'key'))


class Probe(Base):
    def test_iso(self):
        r = steps.probe(str(self.iso))
        self.assertEqual((r['kind'], r['supported'], r['region'], r['title_id'], r['encrypted']), ('iso', True, 'US', 'BLUS30443', False))
        self.assertIsNone(r['key_found'])
        self.assertEqual(r['need_bytes'], steps.NEED_GB * 2**30)
        self.assertFalse(r['update_available'])

    def test_key_next_to_the_image(self):
        (self.disc / 'Demon Souls (USA).dkey').write_bytes(b'k' * 16)
        self.assertEqual(steps.probe(str(self.iso))['key_found'], str(self.disc / 'Demon Souls (USA).dkey'))

    def test_unsupported_title_and_regions(self):
        iso = self.disc / 'other.iso'
        fx.make_iso(str(iso), title_id='BLUS12345')
        r = steps.probe(str(iso))
        self.assertFalse(r['supported'])
        self.assertIn('BLUS12345', r['reason'])
        asia = self.disc / 'asia.iso'
        fx.make_iso(str(asia), title_id='BCAS20071')
        r = steps.probe(str(asia))
        self.assertEqual((r['region'], r['update_available']), ('ASIA', True))

    def test_zip_pkg_folder_garbage(self):
        z = self.disc / 'a.zip'
        with zipfile.ZipFile(z, 'w') as zf:
            zf.write(self.iso, 'a.iso')
            zf.writestr('a.cue', 'c')
        r = steps.probe(str(z))
        self.assertEqual((r['kind'], r['supported'], r['zip_other_members']), ('zip', True, 1))
        empty = self.disc / 'e.zip'
        with zipfile.ZipFile(empty, 'w') as zf:
            zf.writestr('readme.txt', 'x')
        self.assertFalse(steps.probe(str(empty))['supported'])
        pkg = self.disc / 'x.pkg'
        pkg.write_bytes(b'pkg')
        r = steps.probe(str(pkg))
        self.assertEqual((r['kind'], r['supported']), ('pkg', False))
        self.assertIn('PKG', r['reason'])
        self.assertFalse(steps.probe(str(self.disc))['supported'])
        junk = self.disc / 'notes.txt'
        junk.write_text('hi')
        self.assertFalse(steps.probe(str(junk))['supported'])
        self.assertEqual(steps.probe(str(self.disc / 'nope.iso'))['reason'], 'not found')

    def test_folder(self):
        d = self.t / 'dump'
        (d / 'PS3_GAME').mkdir(parents=True)
        (d / 'PS3_GAME' / 'PARAM.SFO').write_bytes(fx.sfo('BLUS30443'))
        r = steps.probe(str(d))
        self.assertEqual((r['kind'], r['supported'], r['encrypted']), ('folder', True, False))

    def test_a_probe_extracts_nothing(self):
        steps.probe(str(self.iso))
        self.assertEqual(list((self.kit / 'game').iterdir()), [])

    def test_cli(self):
        buf = io.StringIO()
        with redirect_stdout(buf):
            self.assertEqual(steps.main(['probe', str(self.iso)]), 0)
        self.assertEqual(json.loads(buf.getvalue())['region'], 'US')


class PathRules(unittest.TestCase):
    def test_windows_rules(self):
        self.assertIsNone(steps.path_problem(r'C:\Games\Demons Souls', windows=True))
        for bad in (r'C:\Games [x]\DS', r'C:\A&B', r'\\server\share\DS'):
            self.assertIsNotNone(steps.path_problem(bad, windows=True), bad)
        self.assertIsNone(steps.path_problem('/home/me/[x]', windows=False))


class Runner(Base):
    def install(self, plan, argv=()):
        os.environ.pop('DS_PROGRESS', None)
        with patch.object(steps, 'cmd_verify_inner', lambda run: {'ok': True, 'problems': [], 'steps': []}), \
                patch.dict(os.environ):
            return self.lines(lambda: steps.cmd_install(list(argv), steps=plan))

    def test_steps_are_wrapped_and_done_is_emitted(self):
        plan = [('boot', lambda run: None), ('game', lambda run: run.setup.say('  already extracted')),
                ('lift', lambda run: run.setup.say('  lifting 94,000 PPU functions'))]
        rc, lines = self.install(plan)
        self.assertEqual(rc, 0, lines)
        recs = [progress.parse(l) for l in lines if l.startswith('@@')]
        self.assertEqual([(r[0], r[1], r[2]) for r in recs if r[0] == 'step'],
                         [('step', 'boot', 'start'), ('step', 'boot', 'done'), ('step', 'game', 'start'),
                          ('step', 'game', 'skip'), ('step', 'lift', 'start'), ('step', 'lift', 'done')])
        self.assertEqual(recs[-1][:2], ('done', 'installed'))

    def test_need_stops_with_exit_10_and_nothing_after(self):
        calls = []
        plan = [('game', lambda run: run.setup.ask('  Continue anyway? [y/N] ')), ('lift', lambda run: calls.append(1))]
        rc, lines = self.install(plan)
        self.assertEqual(rc, 10)
        self.assertEqual(calls, [])
        self.assertEqual(progress.parse(lines[-1])[:2], ('need', 'confirm'))
        self.assertFalse(any(l.startswith('@@error') for l in lines))

    def test_continue_anyway_resumes(self):
        def plan_fn(run):
            run.setup.say('  WARNING: the path is long')
            self.assertEqual(run.setup.ask('  Continue here anyway? [y/N] '), 'y')
        rc, lines = self.install([('game', plan_fn)])
        self.assertEqual(rc, 10, lines)   # asked first: the dialog text carries the warning line, not only the prompt
        need = progress.parse(lines[-1])
        self.assertEqual(need[:2], ('need', 'confirm'))
        self.assertIn('the path is long', need[3])
        rc, lines = self.install([('game', plan_fn)], ['--continue-anyway'])
        self.assertEqual(rc, 0, lines)

    def test_continue_anyway_is_for_that_warning_only(self):
        def first(run):
            run.setup.ask('  Continue here anyway? [y/N] ')
        self.install([('game', first)])   # stops on the first warning (and remembers which one)

        def both(run):
            run.setup.ask('  Continue here anyway? [y/N] ')
            run.setup.say('  WARNING: EBOOT.BIN is not the tested one')
            run.setup.ask('  Continue anyway? [y/N] ')
        rc, lines = self.install([('game', both)], ['--continue-anyway'])
        self.assertEqual(rc, 10, 'the second, different warning is shown to the person too')
        self.assertIn('not the tested one', progress.parse(lines[-1])[3])
        rc, lines = self.install([('game', both)], ['--continue-anyway'])
        self.assertEqual(rc, 0, 'and it can be answered in its turn')

    def test_a_second_install_in_the_same_folder_is_refused(self):
        import fcntl
        root = str(self.kit)
        os.makedirs(os.path.join(root, 'logs'), exist_ok=True)
        with open(os.path.join(root, 'logs', '.install.lock'), 'a+b') as held:
            fcntl.flock(held.fileno(), fcntl.LOCK_EX)
            rc, lines = self.install([('game', lambda run: self.fail('must not run'))])
        self.assertEqual(rc, 1)
        self.assertIn('already running', progress.parse([l for l in lines if l.startswith('@@error')][0])[3])

    def test_failure_is_an_error_line_and_exit_1(self):
        def boom(run):
            raise ValueError('kaputt')
        rc, lines = self.install([('lift', boom)])
        self.assertEqual(rc, 1)
        self.assertEqual(progress.parse([l for l in lines if l.startswith('@@error')][0])[0], 'error')
        rc, lines = self.install([('game', lambda run: run.setup.fail('the build failed'))])
        self.assertEqual(rc, 1)
        self.assertEqual(sum(l.startswith('@@error') for l in lines), 1, 'one @@error, not two')

    def test_string_exit_becomes_an_error(self):
        rc, lines = self.install([('game', lambda run: sys.exit('x.iso: not a PS3 game disc image?'))])
        self.assertEqual(rc, 1)
        self.assertIn('not a PS3 game disc image', [l for l in lines if l.startswith('@@error')][0])

    def test_classify(self):
        self.assertEqual(steps.classify('lift', ['  already done']), 'skip')
        self.assertEqual(steps.classify('lift', ['  lifting 94,000', '  done']), 'done')
        self.assertEqual(steps.classify('game', ['  already extracted', '  installing update 1.04 from x']), 'done')
        self.assertEqual(steps.classify('game', ['  already extracted', "  game update 1.04 installed"]), 'skip')
        self.assertEqual(steps.classify('build', []), 'done')

    def test_args(self):
        a = steps.parse_args(['x.iso', '--key', 'AB', '--no-update', '--accept-license', '--continue-anyway', '--jobs', '4'])
        self.assertEqual(a, {'image': 'x.iso', 'key': 'AB', 'no_update': True, 'accept_license': True, 'continue_anyway': True, 'jobs': '4'})
        with self.assertRaises(SystemExit):
            steps.parse_args(['--nope'])

    def test_state(self):
        st, flags = steps.install_state(str(self.kit))
        self.assertEqual(st, 'fresh')
        (self.kit / 'game' / 'PS3_GAME' / 'USRDIR').mkdir(parents=True)
        (self.kit / 'game' / 'PS3_GAME' / 'USRDIR' / 'EBOOT.BIN').write_bytes(b'x')
        (self.kit / 'game' / '.extracted').write_text('x')
        self.assertEqual(steps.install_state(str(self.kit))[0], 'partial')
        (self.kit / 'game' / 'PS3_GAME' / 'USRDIR' / 'EBOOT.elf').write_bytes(b'x')
        (self.kit / 'deps' / 'ps3recomp').mkdir(parents=True)
        (self.kit / 'deps' / 'ps3recomp' / '.ds_patched').write_text('x')
        (self.kit / 'port' / '.lifted').write_text('x')
        (self.kit / 'port' / 'build_opt').mkdir()
        self.assertEqual(steps.install_state(str(self.kit))[0], 'partial')
        (self.kit / 'port' / 'build_opt' / 'DemonsSoulsRecomp').write_bytes(b'x')
        self.assertEqual(steps.install_state(str(self.kit))[0], 'installed')


class VerifyFinal(Base):
    def test_phase_b_is_written_once_and_the_dry_run_result_is_recorded(self):
        iso = self.iso
        with patch.object(S, 'run', lambda *a, **k: None), patch.object(S, 'step_update', lambda *a, **k: None), \
                redirect_stdout(io.StringIO()):
            S.step_game({'image': str(iso)}, {})
        run = steps.Run({})
        run.setup = S
        with patch.object(dc, 'verify_image_free', lambda root, go: {'ok': True, 'problems': [], 'steps': []}), \
                redirect_stdout(io.StringIO()):
            steps.cmd_verify_inner(run)
            first = dc.load_manifest(str(self.kit))['final']['written_utc']
            m = dc.load_manifest(str(self.kit))
            m['final']['written_utc'] = 'kept'
            dc.save_manifest(str(self.kit), m)
            steps.cmd_verify_inner(run)
        self.assertIn('final', dc.load_manifest(str(self.kit)))
        self.assertEqual(dc.load_manifest(str(self.kit))['final']['written_utc'], 'kept', 'not rewritten by a later verify')
        self.assertIn('PS3_GAME/USRDIR/EBOOT.BIN', dc.load_manifest(str(self.kit))['final']['files'])

    def test_native_paths(self):
        with patch.object(steps, 'NATIVE', True):
            self.assertTrue(steps.exe_path(S).endswith(os.path.join('port', 'build_linux', 'DemonsSoulsRecomp')))
            self.assertTrue(steps.sdk_done(S))
            (self.kit / 'port' / 'build_linux').mkdir(parents=True)
            (self.kit / 'port' / 'build_linux' / 'DemonsSoulsRecomp').write_bytes(b'x')
            self.assertTrue(steps.install_state(str(self.kit))[1]['exe'])


    def test_a_failing_dry_run_step_says_nothing_as_an_error(self):
        """Found by the e2e run: a step that fails inside the verify (setup.fail prints '@@error') ended a good install
        with an error page, since the launcher treats any '@@error' as failed. The dry run's failure is in 'problems'."""
        run = steps.Run({})
        run.setup = S

        def boom():
            S.fail('toolkit could not be cloned')
        with patch.dict(os.environ, {'DS_PROGRESS': '1'}), patch.object(steps, 'verify_steps', lambda s: [('toolkit', boom)]), \
                patch.object(steps, 'sdk_done', lambda s: True):
            rc, lines = self.lines(lambda: steps.cmd_verify_inner(run)['ok'])
        self.assertFalse(rc)
        self.assertFalse([l for l in lines if l.startswith('@@error') or l.startswith('@@need')], lines)
        self.assertEqual(steps.progress.MUTED, set(), 'unmuted again afterwards')


class VerifySteps(Base):
    def test_game_step_is_a_noop_and_cannot_touch_the_image(self):
        self.run_install_game()
        os.environ['DS_IMAGE_FORBIDDEN'] = '1'
        os.environ['DS_NO_UPDATE'] = '1'
        said = steps.capture(S, dict(steps.verify_steps(S))['game'])
        self.assertEqual(steps.classify('game', said), 'skip')
        # without the marker the same step would need the image: it fails instead of reading it
        (self.kit / 'game' / '.extracted').unlink()
        with self.assertRaises(RuntimeError):
            dict(steps.verify_steps(S))['game']()

    def run_install_game(self):
        with patch.object(S, 'run', lambda *a, **k: None), patch.object(S, 'step_update', lambda *a, **k: None), \
                redirect_stdout(io.StringIO()):
            S.step_game({'image': str(self.iso)}, {})


if __name__ == '__main__':
    unittest.main()
