"""setup/disc_cleanup.py: the install manifest, the extraction check, delete_eligible() and the trash. Only synthetic files
in temp folders: no real disc image, no real game/."""
import io
import json
import os
import stat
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
import iso_extract


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='ds oneclick ')
        self.addCleanup(self.tmp.cleanup)
        self.t = Path(self.tmp.name)
        self.kit = self.t / 'kit'
        fx.fake_kit(self.kit, with_game=True)
        self.disc = self.t / 'discs'
        self.disc.mkdir()
        self.iso = self.disc / 'Demons Souls.iso'
        self.iso.write_bytes(b'0123456789' * 100)
        self.env = patch.dict(os.environ, {'DS_TRASH_BACKEND': 'builtin', 'XDG_DATA_HOME': str(self.t / 'xdg')})
        self.env.start()
        self.addCleanup(self.env.stop)

    def manifest(self, **over):
        m = dc.write_phase_a(str(self.kit), kind='iso', image=str(self.iso), region_key='US', title_id='BLUS30443',
                             expected_sizes=dc.tree_sizes(str(self.kit / 'game')), key_path=None, stream={'sha256': 'ab', 'hashed_bytes': 9})
        m = dc.write_phase_b(str(self.kit)) or m   # the finished game/ (the delete offer re-checks it: game_intact)
        m['verified'] = {'ok': True, 'manifest_id': m['id']}
        m.update(over)
        dc.save_manifest(str(self.kit), m)
        return m

    def elig(self, m=None, **kw):
        m = m or dc.load_manifest(str(self.kit))
        return dc.delete_eligible(m, dc.observe(m['source']['path']), str(self.kit), **kw)


class Extraction(Base):
    def test_check_extracted(self):
        g = self.kit / 'game'
        (g / 'a').write_bytes(b'x' * 10)
        (g / 'sub').mkdir()
        (g / 'sub' / 'b').write_bytes(b'y' * 20)
        (g / '.extracted').write_text('x')   # top-level dot files are not counted
        self.assertTrue(dc.check_extracted(str(g), [10, 20])[0])
        self.assertTrue(dc.check_extracted(str(g), [10])[0], 'extra files in game/ are tolerated')
        ok, why = dc.check_extracted(str(g), [10, 20, 30])
        self.assertFalse(ok)
        self.assertIn('missing', why)
        (g / 'sub' / 'b').write_bytes(b'y' * 19)   # truncated
        self.assertFalse(dc.check_extracted(str(g), [10, 20])[0])

    def test_real_extraction_of_a_synthetic_iso(self):
        iso = self.t / 'x.iso'
        sizes = fx.make_iso(str(iso), extra={'/PS3_GAME/USRDIR/A.DAT': b'a' * 5000})
        out = self.t / 'out'
        r = iso_extract.extract(str(iso), str(out), ['--all'], None, hash_stream=True)
        self.assertEqual(sorted(r['sizes']), sorted(sizes.values()), 'PS3_UPDATE is not extracted')
        self.assertEqual(r['files'], 3)
        self.assertEqual(len(r['sha256']), 64)
        self.assertTrue(dc.check_extracted(str(out), r['sizes'])[0])
        self.assertEqual(set(iso_extract.listing(str(iso))), set(sizes))
        # the same hash twice: it is the hash of the bytes read
        self.assertEqual(iso_extract.extract(str(iso), str(self.t / 'o2'), ['--all'], None, hash_stream=True)['sha256'], r['sha256'])
        calls = []
        iso_extract.extract(str(iso), str(self.t / 'o3'), ['--all'], None, on_progress=lambda *a: calls.append(a))
        self.assertEqual(calls[-1][0], calls[-1][1])

    def test_image_forbidden(self):
        iso = self.t / 'x.iso'
        fx.make_iso(str(iso))
        with patch.dict(os.environ, {'DS_IMAGE_FORBIDDEN': '1'}):
            with self.assertRaises(RuntimeError):
                iso_extract.open_image(str(iso))
        iso_extract.open_image(str(iso)).close()


class Eligibility(Base):
    def test_ok_when_untouched(self):
        self.manifest()
        r = self.elig()
        self.assertEqual(r, {'eligible': True, 'reasons': [], 'kind': 'iso'})

    def test_no_manifest(self):
        self.assertEqual(dc.delete_eligible(None, None, str(self.kit))['reasons'], ['no_manifest'])

    def test_not_verified(self):
        m = self.manifest()
        m.pop('verified')
        self.assertEqual(self.elig(m)['reasons'], ['not_verified'])
        self.assertTrue(self.elig(m, verified=True)['eligible'])

    def test_verified_for_another_install(self):
        m = self.manifest()
        m['verified']['manifest_id'] = 'other'
        self.assertIn('not_verified', self.elig(m)['reasons'])

    def test_size_and_mtime_changed(self):
        self.manifest()
        self.iso.write_bytes(b'x' * 1001)
        self.assertIn('size_changed', self.elig()['reasons'])
        self.manifest()
        st = os.stat(self.iso)
        os.utime(self.iso, ns=(st.st_atime_ns, st.st_mtime_ns + 5_000_000_000))
        r = self.elig()['reasons']
        self.assertIn('mtime_changed', r)
        self.assertNotIn('size_changed', r)

    def test_gone(self):
        self.manifest()
        self.iso.unlink()
        self.assertEqual(self.elig()['reasons'], ['gone'])

    @unittest.skipIf(os.name == 'nt', 'symlinks need rights on Windows')
    def test_symlink(self):
        m = self.manifest()
        real = self.disc / 'real.iso'
        real.write_bytes(b'0123456789' * 100)
        self.iso.unlink()
        os.symlink(real, self.iso)
        m['source'].update(size=1000, mtime_ns=os.lstat(self.iso).st_mtime_ns)
        r = self.elig(m)['reasons']
        self.assertIn('symlink', r)

    def test_replaced_file_has_another_identity(self):
        m = self.manifest()
        st = os.stat(self.iso)
        data = self.iso.read_bytes()
        self.iso.unlink()
        self.iso.write_bytes(data)   # same size, a new file
        os.utime(self.iso, ns=(st.st_atime_ns, st.st_mtime_ns))
        r = self.elig(m)
        if (m['source']['dev'], m['source']['ino']) != (os.stat(self.iso).st_dev, os.stat(self.iso).st_ino):
            self.assertIn('identity_changed', r['reasons'])

    def test_inside_the_kit(self):
        for sub in ('', 'game', 'updates', 'deps/x', 'port', 'hdd0'):
            with self.subTest(sub=sub):
                d = self.kit / sub
                d.mkdir(parents=True, exist_ok=True)
                f = d / 'in kit.iso'
                f.write_bytes(b'z' * 50)
                self.iso = f
                m = dc.write_phase_a(str(self.kit), kind='iso', image=str(f), region_key='US', title_id='x',
                                     expected_sizes=[1])
                m['verified'] = {'ok': True, 'manifest_id': m['id']}
                self.assertIn('inside_kit', self.elig(m)['reasons'])

    def test_a_similarly_named_folder_is_not_the_kit(self):
        other = self.t / 'kit2'
        other.mkdir()
        f = other / 'a.iso'
        f.write_bytes(b'q')
        m = dc.write_phase_a(str(self.kit), kind='iso', image=str(f), region_key='US', title_id='x', expected_sizes=[1])
        m['verified'] = {'ok': True, 'manifest_id': m['id']}
        self.assertNotIn('inside_kit', self.elig(m)['reasons'])

    def test_kinds(self):
        m = self.manifest()
        m['source']['kind'] = 'folder'
        self.assertEqual(self.elig(m)['reasons'], ['kind_folder'])
        m['source']['kind'] = 'pkg'
        self.assertEqual(self.elig(m)['reasons'], ['kind_unsupported'])
        m['source']['kind'] = 'zip'
        self.assertIn('ext', self.elig(m)['reasons'], 'a .iso path recorded as a zip is refused')

    def test_drive_root(self):
        m = self.manifest()
        m['source']['path'] = os.path.abspath(os.sep)
        self.assertIn('drive_root', dc.delete_eligible(m, {'exists': True, 'is_file': True, 'size': 1000,
                                                           'mtime_ns': m['source']['mtime_ns']}, str(self.kit), verified=True)['reasons'])

    def test_state_flags(self):
        m = self.manifest()
        base = dc.observe(m['source']['path'])
        for flag in ('locked', 'mounted', 'network', 'readonly'):
            with self.subTest(flag=flag):
                r = dc.delete_eligible(m, dict(base, **{flag: True}), str(self.kit))
                self.assertEqual(r['reasons'], [flag])
                self.assertIn(flag, dc.REASON_TEXT)

    def test_already_deleted(self):
        m = self.manifest()
        m['source']['deleted'] = {'when': 'x', 'how': 'trash'}
        self.assertEqual(self.elig(m)['reasons'], ['already_deleted'])

    def test_every_reason_has_a_text(self):
        for code in ('no_manifest', 'not_verified', 'gone', 'symlink', 'reparse', 'size_changed', 'mtime_changed',
                     'identity_changed', 'inside_kit', 'drive_root', 'locked', 'mounted', 'network', 'readonly'):
            self.assertIn(code, dc.REASON_TEXT)


class Recycle(unittest.TestCase):
    GB = 2**30

    def test_decisions(self):
        d = dc.recycle_decision
        self.assertEqual(d(8 * self.GB, 3, 20 * self.GB, False, 500 * self.GB), 'recycle')
        self.assertEqual(d(8 * self.GB, 3, 5 * self.GB, False, 500 * self.GB), 'permanent')
        self.assertEqual(d(8 * self.GB, 3, None, False, 500 * self.GB), 'recycle', '5 % of 500 GB is 25 GB')
        self.assertEqual(d(8 * self.GB, 3, None, False, 100 * self.GB), 'unknown')
        self.assertEqual(d(8 * self.GB, 4, None, False, 500 * self.GB), 'permanent', 'network drive')
        self.assertEqual(d(8 * self.GB, 2, 50 * self.GB, False, 500 * self.GB), 'permanent', 'removable')
        self.assertEqual(d(1, 3, 50 * self.GB, True, 500 * self.GB), 'permanent', 'bin bypassed by policy')
        self.assertEqual(d(1, 3, None, False, 0), 'unknown')


@unittest.skipIf(os.name == 'nt', 'the freedesktop trash')
class XdgTrash(Base):
    def test_moves_into_the_trash_with_an_info_file(self):
        f = self.disc / 'a b.iso'
        f.write_bytes(b'data')
        r = dc.xdg_trash(str(f), data_home=str(self.t / 'xdg'))
        self.assertTrue(r['ok'], r)
        self.assertFalse(f.exists())
        trash = self.t / 'xdg' / 'Trash'
        self.assertEqual((trash / 'files' / 'a b.iso').read_bytes(), b'data')
        info = (trash / 'info' / 'a b.iso.trashinfo').read_text()
        self.assertIn('[Trash Info]', info)
        self.assertIn('Path=' + str(self.disc).replace(' ', '%20') + '/a%20b.iso', info)

    def test_name_collision_gets_a_new_name(self):
        for i in range(2):
            f = self.disc / 'same.iso'
            f.write_bytes(b'%d' % i)
            self.assertTrue(dc.xdg_trash(str(f), data_home=str(self.t / 'xdg'))['ok'])
        files = sorted(p.name for p in (self.t / 'xdg' / 'Trash' / 'files').iterdir())
        self.assertEqual(files, ['same.iso', 'same.iso.1'])

    def test_missing_file_is_a_clear_failure(self):
        r = dc.xdg_trash(str(self.disc / 'nope.iso'), data_home=str(self.t / 'xdg'))
        self.assertFalse(r['ok'])

    def test_another_filesystem_without_a_trash_is_refused_not_deleted(self):
        f = self.disc / 'x.iso'
        f.write_bytes(b'data')
        with patch.object(dc.os, 'stat', side_effect=lambda p, *a, **k: type('S', (), {'st_dev': -1, 'st_mode': 0})()):
            r = dc.xdg_trash(str(f), data_home=str(self.t / 'xdg'))
        self.assertFalse(r['ok'])
        self.assertTrue(f.exists(), 'never deleted when the trash cannot be used')
        self.assertIn('delete the file yourself', r['message'])


@unittest.skipIf(os.name == 'nt', 'the freedesktop trash')
class Commands(Base):
    def test_status_and_trash(self):
        m = self.manifest()
        st = dc.status(str(self.kit))
        self.assertTrue(st['eligible'], st)
        self.assertEqual(st['token'], m['id'])
        self.assertIn('Keep it', st['offer']['keep_label'])
        self.assertTrue(self.iso.exists(), 'status never deletes')
        # the wrong token
        self.assertFalse(dc.trash(str(self.kit), 'wrong')['ok'])
        self.assertTrue(self.iso.exists())
        cfgp = self.kit / 'setup' / 'local_config.json'
        cfgp.write_text(json.dumps({'image': str(self.iso), 'rpcs3': 'x'}))
        r = dc.trash(str(self.kit), m['id'])
        self.assertTrue(r['ok'], r)
        self.assertFalse(self.iso.exists())
        self.assertEqual(dc.load_manifest(str(self.kit))['source']['deleted']['how'], 'trash')
        self.assertEqual(json.loads(cfgp.read_text()), {'rpcs3': 'x'}, 'cfg image cleared, the rest kept')
        self.assertEqual(dc.status(str(self.kit))['reasons'], ['already_deleted'])
        self.assertFalse(dc.trash(str(self.kit), m['id'])['ok'], 'not twice')

    def test_changed_file_is_not_trashed(self):
        m = self.manifest()
        self.iso.write_bytes(b'changed since the install')
        r = dc.trash(str(self.kit), m['id'])
        self.assertFalse(r['ok'])
        self.assertTrue(self.iso.exists())
        self.assertIn('changed since the install', r['message'])

    def test_key_only_when_asked_and_only_the_recorded_one(self):
        key = self.disc / 'Demons Souls.dkey'
        other = self.disc / 'Other.dkey'
        key.write_bytes(b'k' * 16)
        other.write_bytes(b'o' * 16)
        m = dc.write_phase_a(str(self.kit), kind='iso', image=str(self.iso), region_key='US', title_id='x',
                             expected_sizes=dc.tree_sizes(str(self.kit / 'game')), key_path=str(key))
        m = dc.write_phase_b(str(self.kit)) or m
        m['verified'] = {'ok': True, 'manifest_id': m['id']}
        dc.save_manifest(str(self.kit), m)
        self.assertEqual(dc.status(str(self.kit))['sidecar'], {'path': str(key), 'default_checked': False})
        r = dc.trash(str(self.kit), m['id'], with_key=True)
        self.assertTrue(r['ok'] and r['key_moved'], r)
        self.assertFalse(key.exists())
        self.assertTrue(other.exists(), 'another .dkey in the folder is never touched')

    def test_key_stays_without_the_flag(self):
        key = self.disc / 'Demons Souls.dkey'
        key.write_bytes(b'k' * 16)
        m = dc.write_phase_a(str(self.kit), kind='iso', image=str(self.iso), region_key='US', title_id='x',
                             expected_sizes=dc.tree_sizes(str(self.kit / 'game')), key_path=str(key))
        m = dc.write_phase_b(str(self.kit)) or m
        m['verified'] = {'ok': True, 'manifest_id': m['id']}
        dc.save_manifest(str(self.kit), m)
        self.assertTrue(dc.trash(str(self.kit), m['id'])['ok'])
        self.assertTrue(key.exists())

    def test_cli_json(self):
        m = self.manifest()
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = dc.main(['status', '--root', str(self.kit)])
        self.assertEqual(rc, 0)
        self.assertTrue(json.loads(buf.getvalue())['eligible'])
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = dc.main(['trash', '--root', str(self.kit), '--token', 'nope'])
        self.assertEqual(rc, 1)
        self.assertTrue(self.iso.exists())


class VerifyImageFree(Base):
    def test_all_skip_and_nothing_changes(self):
        self.manifest()
        game = self.kit / 'game'
        (game / 'a.dat').write_bytes(b'12345')
        dc.write_phase_b(str(self.kit))
        res = dc.verify_image_free(str(self.kit), lambda: [('game', 'skip'), ('lift', 'skip')])
        self.assertTrue(res['ok'], res)
        self.assertTrue(dc.load_manifest(str(self.kit))['verified']['ok'])
        self.assertTrue(self.elig()['eligible'])

    def test_a_step_that_works_is_a_problem(self):
        self.manifest(); dc.write_phase_b(str(self.kit))
        res = dc.verify_image_free(str(self.kit), lambda: [('lift', 'done')])
        self.assertFalse(res['ok'])
        self.assertIn('not skip', res['problems'][0])
        self.assertFalse(self.elig()['eligible'])

    def test_a_step_that_changes_the_tree_is_a_problem(self):
        self.manifest(); dc.write_phase_b(str(self.kit))

        def run():
            (self.kit / 'game' / 'new.bin').write_bytes(b'x')
            return [('game', 'skip')]
        res = dc.verify_image_free(str(self.kit), run)
        self.assertFalse(res['ok'])
        self.assertTrue(any('changed during the dry run' in p for p in res['problems']))

    def test_a_step_that_opens_the_image_fails_the_check(self):
        iso = self.t / 'x.iso'
        fx.make_iso(str(iso))
        self.manifest(); dc.write_phase_b(str(self.kit))

        def run():
            iso_extract.open_image(str(iso))
            return [('game', 'skip')]
        res = dc.verify_image_free(str(self.kit), run)
        self.assertFalse(res['ok'])
        self.assertIn('DS_IMAGE_FORBIDDEN', ' '.join(res['problems']))
        self.assertNotIn('DS_IMAGE_FORBIDDEN', os.environ, 'the flag is put back')

    def test_a_missing_game_file_fails_the_final_check(self):
        self.manifest()
        (self.kit / 'game' / 'a.dat').write_bytes(b'12345')
        dc.write_phase_b(str(self.kit))
        (self.kit / 'game' / 'a.dat').unlink()
        res = dc.verify_image_free(str(self.kit), lambda: [])
        self.assertFalse(res['ok'])
        self.assertIn('missing: a.dat', res['problems'])

    def test_phase_b_contents(self):
        self.manifest()
        usr = self.kit / 'game' / 'PS3_GAME' / 'USRDIR'
        (usr / 'EBOOT.elf').write_bytes(b'\x7fELFxx')
        m = dc.write_phase_b(str(self.kit), {'eboot_bin_sha256': 'nope', 'eboot_elf_sha256': dc._sha256(str(usr / 'EBOOT.elf'))})
        f = m['final']
        self.assertTrue(f['eboot_elf_tested'])
        self.assertFalse(f['eboot_bin_tested'])
        self.assertIn('PS3_GAME/USRDIR/EBOOT.BIN', f['files'])
        self.assertNotIn('.install_manifest.json', f['files'])
        self.assertIsNone(dc.write_phase_b(str(self.t / 'nokit')), 'no manifest: nothing made up')


class OfferText(Base):
    def test_texts(self):
        m = self.manifest()
        t = dc.offer_texts(m)
        self.assertIn('Demons Souls.iso', t['body'])
        self.assertIn('Keep it if you want to install on another PC', t['body'])
        self.assertTrue(t['delete_label'].startswith('Move the image to the Recycle Bin'))
        m['source']['kind'] = 'zip'
        m['source']['zip_other_members'] = 2
        self.assertIn('2 other file', dc.offer_texts(m)['body'])


class Rechecks(Base):
    def test_a_game_file_deleted_after_the_proof_withdraws_the_offer(self):
        m = self.manifest()
        self.assertTrue(dc.status(str(self.kit))['eligible'])
        (self.kit / 'game' / 'PS3_GAME' / 'USRDIR' / 'EBOOT.BIN').unlink()
        st = dc.status(str(self.kit))
        self.assertFalse(st['eligible'])
        self.assertEqual(st['reasons'], ['game_changed'])
        r = dc.trash(str(self.kit), m['id'])
        self.assertFalse(r['ok'])
        self.assertTrue(self.iso.exists(), 'the image stays')

    def test_a_truncated_game_file_withdraws_the_offer(self):
        self.manifest()
        (self.kit / 'game' / 'PS3_GAME' / 'USRDIR' / 'EBOOT.BIN').write_bytes(b'x')
        self.assertEqual(dc.status(str(self.kit))['reasons'], ['game_changed'])

    def test_a_zip_with_other_members_is_not_offered(self):
        m = self.manifest()
        m['source']['kind'] = 'zip'
        m['source']['zip_other_members'] = 2
        self.assertIn('zip_other', dc.delete_eligible(m, dc.observe(m['source']['path']), str(self.kit))['reasons'])
        m['source']['zip_other_members'] = 0
        self.assertNotIn('zip_other', dc.delete_eligible(m, dc.observe(m['source']['path']), str(self.kit))['reasons'])

    def test_the_proof_compares_with_the_discs_listing_not_only_with_a_fresh_snapshot(self):
        sizes = dc.tree_sizes(str(self.kit / 'game'))
        g = self.kit / 'game' / 'PS3_GAME' / 'USRDIR'
        (g / 'DATA.BIN').write_bytes(b'd' * 777)
        m = dc.write_phase_a(str(self.kit), kind='iso', image=str(self.iso), region_key='US', title_id='x',
                             expected_sizes=sizes + [777])
        (g / 'DATA.BIN').unlink()   # damaged before the snapshot of phase B is taken
        dc.write_phase_b(str(self.kit))
        probs = dc.check_final(str(self.kit))
        self.assertTrue(any('disc listing' in p for p in probs), probs)


class WindowsTrash(unittest.TestCase):
    """win_trash's decisions with the Windows calls faked: a refusal in the shell's own dialog must end it."""
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='ds win ')
        self.addCleanup(self.tmp.cleanup)
        self.f = Path(self.tmp.name) / 'x.iso'
        self.f.write_bytes(b'0' * 100)

    def run_it(self, facts, shell, allow):
        calls = []
        k32 = type('K', (), {'DeleteFileW': staticmethod(lambda p: calls.append('DeleteFileW') or 1)})
        win = type('W', (), {'kernel32': k32})
        with patch.object(dc, '_win_recycle_facts', return_value=facts), \
                patch.object(dc, '_win_shfileop', side_effect=lambda p, confirmed=False: calls.append(('shell', confirmed)) or (shell and (self.f.unlink() or True))), \
                patch('ctypes.windll', win, create=True):
            r = dc.win_trash(str(self.f), allow)
        return r, calls

    def test_no_through_the_shell_dialog_ends_it(self):
        for facts in ((3, None, False, 1000), (3, None, False, 10**9), (3, 10**6, False, 10**9)):   # unknown, recycle
            with self.subTest(facts=facts):
                r, calls = self.run_it(facts, False, True)
                self.assertFalse(r['ok'])
                self.assertNotIn('DeleteFileW', calls)
                self.assertTrue(self.f.exists())

    def test_the_bin_takes_it(self):
        r, calls = self.run_it((3, 10**6, False, 10**9), True, False)
        self.assertEqual(calls, [('shell', False)])   # the shell keeps its own nuke warning when nobody confirmed
        self.assertEqual(r['how'], 'recycle')

    def test_a_confirmed_permanent_delete_is_only_for_a_bin_that_cannot_take_it(self):
        r, calls = self.run_it((3, 10, False, 10**9), True, False)   # 100 bytes > 10 bytes limit: permanent
        self.assertTrue(r['need_permanent'])
        self.assertEqual(calls, [])
        self.f.write_bytes(b'0' * 100)
        r, calls = self.run_it((2, None, False, 10**9), True, True)   # a removable drive: no bin, confirmed
        self.assertEqual(calls, ['DeleteFileW'])



VECTORS = Path(__file__).parent / 'eligibility_vectors.txt'
HEADER = ("# Golden vectors for disc_cleanup.delete_eligible(): this Python test and mac/tests/test_launcher_install.cpp must give\n"
          "# the same reasons. Regenerate with: python3 mac/tests/test_disc_cleanup.py --regen-vectors\n"
          "# name, kind, path, realpath, size, mtime_ns, dev, ino, deleted, verified, kit | exists, is_file, is_symlink,\n"
          "# is_reparse, size, mtime_ns, dev, ino, realpath, locked, mounted, network, readonly | expected reasons (- = none)\n")
KIT = '/home/u/DemonsSouls'
SRC = dict(kind='iso', path='/home/u/Downloads/Demons Souls.iso', realpath='/home/u/Downloads/Demons Souls.iso', size=8000, mtime_ns=111,
           dev=7, ino=99, deleted=0, verified=1)
ST = dict(exists=1, is_file=1, is_symlink=0, is_reparse=0, size=8000, mtime_ns=111, dev=7, ino=99,
          realpath='/home/u/Downloads/Demons Souls.iso', locked=0, mounted=0, network=0, readonly=0)
CASES = [
    ('untouched', {}, {}),
    ('not verified', dict(verified=0), {}),
    ('size changed', {}, dict(size=8001)),
    ('mtime changed', {}, dict(mtime_ns=112)),
    ('gone', {}, dict(exists=0)),
    ('symlink', {}, dict(is_symlink=1, is_file=0)),
    ('reparse point', {}, dict(is_reparse=1)),
    ('a directory', {}, dict(is_file=0)),
    ('replaced file', {}, dict(ino=100)),
    ('real path moved', {}, dict(realpath='/mnt/other/Demons Souls.iso')),
    ('inside the kit', dict(path=KIT + '/x.iso', realpath=KIT + '/x.iso'), dict(realpath=KIT + '/x.iso')),
    ('inside kit game', dict(path=KIT + '/game/x.iso', realpath=KIT + '/game/x.iso'), dict(realpath=KIT + '/game/x.iso')),
    ('kit sibling', dict(path=KIT + '2/x.iso', realpath=KIT + '2/x.iso'), dict(realpath=KIT + '2/x.iso')),
    ('kit itself', dict(path=KIT, realpath=KIT), dict(realpath=KIT)),
    ('drive root', dict(path='/', realpath='/'), dict(realpath='/')),
    ('locked', {}, dict(locked=1)),
    ('mounted', {}, dict(mounted=1)),
    ('network', {}, dict(network=1)),
    ('read only', {}, dict(readonly=1)),
    ('everything wrong', dict(verified=0), dict(size=1, mtime_ns=2, locked=1, network=1)),
    ('folder dump', dict(kind='folder'), {}),
    ('pkg', dict(kind='pkg', path='/home/u/x.pkg'), {}),
    ('zip ok', dict(kind='zip', path='/home/u/Downloads/redump.zip', realpath='/home/u/Downloads/redump.zip'),
     dict(realpath='/home/u/Downloads/redump.zip')),
    ('zip recorded as iso path', dict(kind='zip'), {}),
    ('iso recorded as zip path', dict(path='/home/u/a.zip', realpath='/home/u/a.zip'), dict(realpath='/home/u/a.zip')),
    ('already deleted', dict(deleted=1), {}),
    ('unknown identity ok', dict(dev=0, ino=0), dict(dev=0, ino=0)),
    ('trailing slash kit', dict(path=KIT + '/x.iso', realpath=KIT + '/x.iso'), dict(realpath=KIT + '/x.iso')),
]


def vector_rows():
    rows = []
    for name, so, so_st in CASES:
        src, st = dict(SRC, **so), dict(ST, **so_st)
        m = {'id': 'i', 'source': {k: src[k] for k in ('kind', 'path', 'realpath', 'size', 'mtime_ns', 'dev', 'ino')},
             'verified': {'ok': bool(src['verified']), 'manifest_id': 'i'}}
        m['source']['deleted'] = {'when': 'x'} if src['deleted'] else None
        state = {k: (bool(st[k]) if k in ('exists', 'is_file', 'is_symlink', 'is_reparse', 'locked', 'mounted', 'network',
                                          'readonly') else st[k]) for k in st}
        kit = KIT + '/' if name == 'trailing slash kit' else KIT
        r = dc.delete_eligible(m, state, kit)['reasons']
        left = [name, src['kind'], src['path'], src['realpath'], src['size'], src['mtime_ns'], src['dev'], src['ino'],
                src['deleted'], src['verified'], kit]
        right = [int(st[k]) if isinstance(st[k], bool) or k in ('exists', 'is_file', 'is_symlink', 'is_reparse', 'locked',
                                                                'mounted', 'network', 'readonly') else st[k] for k in
                 ('exists', 'is_file', 'is_symlink', 'is_reparse', 'size', 'mtime_ns', 'dev', 'ino', 'realpath', 'locked',
                  'mounted', 'network', 'readonly')]
        rows.append('\t'.join(str(x) for x in left) + '\t|\t' + '\t'.join(str(x) for x in right) + '\t|\t' + (','.join(r) or '-'))
    return rows


@unittest.skipIf(os.name == 'nt', 'POSIX paths in the vectors')
class EligibilityVectors(unittest.TestCase):
    def test_vectors_file_is_current(self):
        self.assertEqual(VECTORS.read_text(encoding='utf-8'), HEADER + '\n'.join(vector_rows()) + '\n',
                         'regenerate: python3 mac/tests/test_disc_cleanup.py --regen-vectors')

    def test_expected_reasons_are_sane(self):
        by = {r.split('\t')[0]: r.split('\t')[-1] for r in vector_rows()}
        self.assertEqual(by['untouched'], '-')
        self.assertEqual(by['unknown identity ok'], '-')
        self.assertEqual(by['zip ok'], '-')
        self.assertEqual(by['kit sibling'], '-')
        self.assertEqual(by['inside kit game'], 'inside_kit')
        self.assertEqual(by['kit itself'], 'ext,inside_kit')
        self.assertEqual(by['folder dump'], 'kind_folder')
        self.assertEqual(by['drive root'], 'ext,drive_root')


if __name__ == '__main__':
    if '--regen-vectors' in sys.argv:
        VECTORS.write_text(HEADER + '\n'.join(vector_rows()) + '\n', encoding='utf-8')
        print('wrote', VECTORS)
    else:
        unittest.main()
