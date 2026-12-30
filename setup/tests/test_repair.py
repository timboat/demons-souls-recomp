"""setup/repair.py with small fake discs: what is reported, what is replaced and what is never touched."""
import contextlib
import hashlib
import json
import os
import shutil
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
for p in (os.path.join(ROOT, 'setup'), os.path.join(ROOT, 'tools'), os.path.join(ROOT, 'mac', 'tests')):
    sys.path.insert(0, p)

import cleanup  # noqa: E402
import disc_cleanup  # noqa: E402
import ds_fixtures  # noqa: E402
import progress  # noqa: E402
import ps3_update  # noqa: E402
import iso_extract  # noqa: E402
import repair  # noqa: E402
import setup  # noqa: E402

EXTRA = {'/PS3_GAME/USRDIR/A.B.DCX': b'a' * 5000,        # a dotted name: udf_rename lower-cases it (a.b.dcx)
         '/PS3_GAME/USRDIR/SOUND.BIN': b's' * 3000,
         '/PS3_GAME/USRDIR/EMPTY.TXT': b'e' * 10}
A, S = 'PS3_GAME/USRDIR/a.b.dcx', 'PS3_GAME/USRDIR/sound.bin'
E = 'PS3_GAME/USRDIR/EBOOT.BIN'


def read(p):
    with open(p, 'rb') as f:
        return f.read()


def write(p, data):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'wb') as f:
        f.write(data)


def snapshot(folder):
    out = {}
    for d, _, fs in os.walk(folder):
        for f in fs:
            p = os.path.join(d, f)
            out[os.path.relpath(p, folder).replace(os.sep, '/')] = read(p)
    return out


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix='ds_repair_')
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.root = os.path.join(self.tmp, 'kit')
        self.game = os.path.join(self.root, 'game')
        self.iso = os.path.join(self.tmp, 'disc.iso')
        ds_fixtures.make_iso(self.iso, extra=EXTRA)
        for target, value in (('say', lambda *a: None), ('ask', mock.Mock(side_effect=AssertionError('asked')))):
            patch = mock.patch.object(setup, target, value)
            patch.start()
            self.addCleanup(patch.stop)
        for patch in (mock.patch.object(repair, 'say', lambda *a: None),
                      mock.patch.dict(os.environ, {'DS_IMAGE_FORBIDDEN': '0'})):
            patch.start()
            self.addCleanup(patch.stop)
        self.addCleanup(setup.set_region, setup.REGION)
        progress.set_root(self.root)   # events and cancel.request in the fake kit, not in this repository
        self.addCleanup(progress.set_root, None)
        self.addCleanup(progress._state.update, cancel=False, cancel_t=0.0, step=None, error=None)
        self.install()

    def install(self):
        """As the game step leaves it."""
        stream = iso_extract.extract(self.iso, self.game, ['--all'], None, hash_stream=True)
        import udf_rename
        for old, new in udf_rename.disc_paths(self.iso).items():
            if old != new and os.path.exists(self.game + old):
                os.replace(self.game + old, self.game + new)
        self.stream = stream
        repair.record_install(self.root, self.iso, 'BLUS30443', stream)
        write(os.path.join(self.game, '.extracted'), (self.iso + '\n').encode())
        self.clean = snapshot(self.game)

    def path(self, rel):
        return os.path.join(self.game, *rel.split('/'))

    def repair(self, full=False, **args):
        return repair.repair(self.root, dict({'image': self.iso, 'yes': True}, **args), {}, full)

    def bad(self, full=False):
        return sorted(repair.check(self.root, {}, {}, full))


class Check(Base):
    def test_record(self):
        rec = repair.load_record(self.root)
        self.assertEqual(rec['files'][A], [5000, hashlib.sha256(b'a' * 5000).hexdigest()])
        self.assertEqual(self.bad(True), [])

    def test_sizes_then_content(self):
        os.remove(self.path(A))
        write(self.path(S), b'x' * 3000)            # same size, other content
        write(self.path(E), b'SCE\0short')
        self.assertEqual(self.bad(), [(E, 'size'), (A, 'missing')])
        self.assertEqual(self.bad(True), [(E, 'size'), (A, 'missing'), (S, 'content')])
        self.assertEqual(sorted(repair.quick_check(self.root)), [(E, 'size'), (A, 'missing')])


class Repair(Base):
    def test_only_bad_files_change(self):
        for rel, data in (('gamedata/save.dat', b'save'), ('mods/m.zip', b'mod'), ('textures/replace/t.png', b'tex')):
            write(os.path.join(self.root, rel), data)
        write(self.path('PS3_GAME/USRDIR/my_own.txt'), b'mine')
        os.remove(self.path(A))
        write(self.path(S), b'broken')
        good = os.stat(self.path(E)).st_mtime_ns
        self.assertEqual(self.repair(), 2)
        after = snapshot(self.game)
        self.assertEqual(after.pop('PS3_GAME/USRDIR/my_own.txt'), b'mine')
        self.assertEqual(after, self.clean)
        self.assertEqual(os.stat(self.path(E)).st_mtime_ns, good)
        self.assertEqual(read(os.path.join(self.root, 'gamedata', 'save.dat')), b'save')
        kept = snapshot(os.path.join(self.root, 'repair_backup'))
        self.assertEqual(list(kept.values()), [b'broken'])
        self.assertFalse(os.path.exists(os.path.join(self.game, repair.STAGE)))

    def test_folder_dump_source(self):
        dump = os.path.join(self.tmp, 'dump')
        shutil.copytree(self.game, dump, ignore=shutil.ignore_patterns('.*'))
        write(os.path.join(dump, 'PS3_UPDATE', 'x.pup'), b'u')
        os.remove(self.path(A))
        self.repair(image=dump)
        self.assertEqual(snapshot(self.game), self.clean)

    def test_folder_dump_with_junk_added_later(self):
        dump = os.path.join(self.tmp, 'dump')
        shutil.copytree(self.game, dump, ignore=shutil.ignore_patterns('.*'))
        for rel in ('PS3_GAME/.DS_Store', 'PS3_GAME/USRDIR/Thumbs.db', 'PS3_GAME/USRDIR/my note.txt'):
            write(os.path.join(dump, *rel.split('/')), b'junk')
        os.remove(self.path(A))
        self.repair(image=dump)
        self.assertEqual(snapshot(self.game), self.clean)

    def test_missing_translated_file_is_verified(self):
        write(os.path.join(self.game, 'arabic_backup', 'sound.bin'), b's' * 3000)
        os.remove(self.path(S))
        other = os.path.join(self.tmp, 'other.iso')
        ds_fixtures.make_iso(other, extra=dict(EXTRA, **{'/PS3_GAME/USRDIR/SOUND.BIN': b'Z' * 3000}))
        self.assert_refused(other)
        self.assertEqual(self.repair(), 1)
        self.assertEqual(read(self.path(S)), b's' * 3000)

    def test_cancel_and_progress(self):
        os.remove(self.path(A))
        write(os.path.join(self.root, 'logs', 'cancel.request'), b'')
        with mock.patch.object(progress, '_write_stdout'), self.assertRaises(SystemExit) as e:
            self.repair()
        self.assertEqual(e.exception.code, 2)
        self.assertFalse(os.path.exists(self.path(A)))
        os.remove(os.path.join(self.root, 'logs', 'cancel.request'))
        progress._state.update(cancel=False, cancel_t=0.0)
        self.repair()
        with open(progress.events_path(), encoding='utf-8') as f:
            self.assertIn('"ev":"progress"', f.read())

    def test_zip_source(self):
        import zipfile
        z = os.path.join(self.tmp, 'disc.zip')
        with zipfile.ZipFile(z, 'w') as f:
            f.write(self.iso, 'disc.iso')
        os.remove(self.path(A))
        self.repair(image=z)
        self.assertEqual(snapshot(self.game), self.clean)

    def assert_refused(self, image, full=False):
        before = {k: v for k, v in snapshot(self.game).items() if not k.startswith(repair.STAGE)}
        with self.assertRaises(repair.Refused):
            self.repair(full, image=image)
        after = {k: v for k, v in snapshot(self.game).items() if not k.startswith(repair.STAGE)}
        self.assertEqual(after, before)

    def test_wrong_images_are_refused(self):
        os.remove(self.path(A))
        other = os.path.join(self.tmp, 'other.iso')
        ds_fixtures.make_iso(other, title_id='BLES00932', extra=EXTRA)                        # other region
        self.assert_refused(other)
        ds_fixtures.make_iso(other, title_id='NPXX00000', extra=EXTRA)                        # other title
        self.assert_refused(other)
        ds_fixtures.make_iso(other, extra=dict(EXTRA, **{'/PS3_GAME/USRDIR/MORE.BIN': b'm'}))  # other file list
        self.assert_refused(other)
        ds_fixtures.make_iso(other, extra=dict(EXTRA, **{'/PS3_GAME/USRDIR/A.B.DCX': b'Z' * 5000}))  # other content
        self.assert_refused(other)

    def test_one_bad_read_changes_nothing_and_resumes(self):
        os.remove(self.path(A))
        write(self.path(S), b'broken')
        other = os.path.join(self.tmp, 'other.iso')
        ds_fixtures.make_iso(other, extra=dict(EXTRA, **{'/PS3_GAME/USRDIR/SOUND.BIN': b'Z' * 3000}))
        self.assert_refused(other)
        self.assertEqual(read(self.path(S)), b'broken')
        self.assertFalse(os.path.exists(self.path(A)))
        self.repair()
        self.assertEqual(snapshot(self.game), self.clean)

    def test_interrupted_move_resumes(self):
        os.remove(self.path(A))
        write(self.path(S), b'broken')
        real, calls = os.replace, []

        def cut(a, b):
            if repair.STAGE in a and repair.STAGE not in b and '.raw' not in a:
                calls.append(b)
                if len(calls) == 2:
                    raise KeyboardInterrupt
            return real(a, b)
        with mock.patch.object(os, 'replace', cut), self.assertRaises(KeyboardInterrupt):
            self.repair()
        self.repair()
        self.assertEqual(snapshot(self.game), self.clean)

    def test_hard_linked_copies_follow(self):
        write(self.path(S), b'broken')
        copy = os.path.join(self.root, 'game_remaster', *S.split('/'))
        mine = os.path.join(self.root, 'game_mod', *S.split('/'))
        os.makedirs(os.path.dirname(copy))
        os.link(self.path(S), copy)
        write(mine, b'my model')
        self.repair()
        self.assertEqual(read(copy), b's' * 3000)
        self.assertEqual(read(mine), b'my model')

    def test_record_cannot_leave_the_folder(self):
        outside = os.path.join(self.root, 'keep.txt')
        write(outside, b'keep')
        with open(repair.record_path(self.root), 'w', encoding='utf-8') as f:
            json.dump({'schema': 1, 'title_id': 'BLUS30443', 'files': {'../keep.txt': [1, None]}}, f)
        self.assertIsNone(repair.load_record(self.root))
        for bad in ('../x', '/x', 'a/../../x', 'c:/x', 'a\\x', '.extracted'):
            self.assertFalse(repair.safe_rel(bad), bad)
        self.assertEqual(read(outside), b'keep')

    def test_translation_files_are_left(self):
        write(self.path(S), b'translated text, longer than before' * 100)
        write(os.path.join(self.game, 'arabic_backup', 'sound.bin'), b's' * 3000)
        self.assertEqual(self.bad(True), [])
        self.assertEqual(self.repair(True), 0)


class Legacy(Base):
    """Installs from before the record existed."""

    def setUp(self):
        super().setUp()
        repair.drop_record(self.root)

    def test_check_needs_the_image(self):
        with self.assertRaisesRegex(repair.Refused, 'disc image'):
            repair.check(self.root, {}, {})

    def manifest(self, kind='iso', sizes=None, stream=True):
        disc_cleanup.write_phase_a(self.root, kind=kind, image=self.iso, region_key='us', title_id='BLUS30443',
                                   expected_sizes=sizes or self.stream['sizes'], stream=self.stream if stream else None)

    def test_sizes_noted_with_a_translation_in(self):
        """The noted list holds the translated sizes and the folder of originals; the translation is out again now."""
        rel = A[len(repair.USR):]
        write(os.path.join(self.game, 'xx_backup', *rel.split('/')), b'a' * 5000)
        write(os.path.join(self.game, 'xx_backup', 'INSTALLED.txt'), b'x')
        write(self.path(A), b'translated')
        sizes = repair.disc_cleanup.game_snapshot(self.game)
        shutil.rmtree(os.path.join(self.game, 'xx_backup'))
        write(self.path(A), b'a' * 5000)
        with mock.patch.object(repair.disc_cleanup, 'load_manifest', lambda root: {'final': {'files': sizes}}):
            self.assertEqual(repair.check(self.root, {}, {}), [])
            write(self.path(A), b'short')
            self.assertEqual(repair.check(self.root, {}, {}), [(A, 'size')])

    def test_the_installed_from_image_is_trusted(self):
        self.manifest()
        write(self.path(S), b'x' * 3000)
        self.assertEqual(self.repair(), 1)      # the content is compared without --full this first time
        self.assertEqual(read(self.path(S)), b's' * 3000)
        self.assertIsNotNone(repair.load_record(self.root))

    def test_damaged_image_is_refused(self):
        """A good install, and an image that has since been damaged without changing size."""
        self.manifest()
        data = read(self.iso).replace(b's' * 3000, b'Z' * 3000)
        write(self.iso, data)
        with self.assertRaisesRegex(repair.Refused, 'not the same file'):
            self.repair()
        self.assertEqual(read(self.path(S)), b's' * 3000)
        self.assertIsNone(repair.load_record(self.root))

    def test_unproven_image_needs_trust(self):
        write(self.path(S), b'x' * 3000)
        with self.assertRaisesRegex(repair.Refused, 'trust-image'):
            self.repair()
        self.assertEqual(read(self.path(S)), b'x' * 3000)
        self.assertIsNone(repair.load_record(self.root))
        self.assertEqual(self.repair(trust_image=True), 1)
        self.assertEqual(read(self.path(S)), b's' * 3000)

    def test_unproven_image_restores_missing_files(self):
        os.remove(self.path(A))
        self.assertEqual(self.repair(), 1)
        self.assertEqual(read(self.path(A)), b'a' * 5000)

    def test_check_writes_no_record(self):
        write(self.path(S), b'x' * 3000)
        before = snapshot(self.game)
        self.assertEqual(repair.check(self.root, {'image': self.iso}, {}), [(S, 'content')])
        self.assertEqual(snapshot(self.game), before)

    def test_declined_writes_no_record(self):
        os.remove(self.path(A))
        with mock.patch.object(setup, 'ask', return_value='n'), self.assertRaises(repair.Refused):
            repair.repair(self.root, {'image': self.iso}, {})
        self.assertIsNone(repair.load_record(self.root))

    def dump_install(self, junk):
        """A folder dump install from before the record, as setup.copy_folder_dump made it."""
        dump = os.path.join(self.tmp, 'dump')
        shutil.copytree(self.game, dump, ignore=shutil.ignore_patterns('.*'))
        for rel, data in junk.items():
            write(os.path.join(dump, *rel.split('/')), data)
        shutil.rmtree(self.game)
        with mock.patch.object(setup, 'GAME', self.game):
            sizes = setup.copy_folder_dump(dump)
        write(os.path.join(self.game, '.extracted'), (dump + '\n').encode())
        self.manifest('folder', sizes, stream=False)
        return dump

    def test_folder_dump_with_junk_from_the_start(self):
        dump = self.dump_install({'.DS_Store': b'j' * 77, 'PS3_GAME/.DS_Store': b'k' * 99})
        os.remove(self.path(A))
        self.assertEqual(self.repair(image=dump), 1)
        self.assertEqual(read(self.path(A)), b'a' * 5000)

    def test_folder_dump_without_hard_links(self):
        """Python in Termux has no os.link, and Android's shared storage may refuse a file's rights."""
        have = os.link
        for refuse in (False, True):
            with self.subTest(refuse=refuse):
                del os.link
                try:
                    with mock.patch.object(shutil, 'copystat', side_effect=PermissionError(1, 'no')) if refuse else contextlib.nullcontext():
                        dump = self.dump_install({'PS3_UPDATE/PS3UPDAT.PUP': b'u' * 50}) if not refuse else None
                        if refuse:
                            repair.link_or_copy(self.path(A), os.path.join(self.tmp, 'one'))
                            self.assertEqual(read(os.path.join(self.tmp, 'one')), read(self.path(A)))
                        else:
                            self.assertEqual(read(self.path(A)), b'a' * 5000)
                            self.assertFalse(os.path.samefile(self.path(A), os.path.join(dump, *A.split('/'))))
                            self.assertFalse(os.path.exists(self.path('PS3_UPDATE')))
                finally:
                    os.link = have

    def test_folder_dump_with_files_added_later(self):
        dump = self.dump_install({})
        write(os.path.join(dump, 'PS3_GAME', 'note.txt'), b'n' * 41)
        write(os.path.join(dump, 'PS3_GAME', '.DS_Store'), b'j' * 77)
        os.remove(self.path(A))
        self.assertEqual(self.repair(image=dump), 1)
        self.assertFalse(os.path.exists(self.path('PS3_GAME/note.txt')))

    def test_other_content_is_not_adopted(self):
        other = os.path.join(self.tmp, 'other.iso')
        ds_fixtures.make_iso(other, extra={k: b'Z' * len(v) for k, v in EXTRA.items()}, eboot=b'SCE\0' + b'Q' * 5000)
        with self.assertRaises(repair.Refused):
            self.repair(image=other)
        self.assertIsNone(repair.load_record(self.root))
        self.assertEqual(snapshot(self.game), {k: v for k, v in self.clean.items() if k != repair.RECORD})


class Update(Base):
    """Update 1.04 replaced files: never reported bad against the disc, repaired from the update."""
    NEW = b'from the update, longer'

    def setUp(self):
        super().setUp()
        write(os.path.join(self.game, '.disc_files', *S.split('/')), read(self.path(S)))
        write(self.path(S), self.NEW)

    def marker(self, written=True):
        m = {'title_id': 'BLUS30443', 'version': '01.04'}
        if written:
            m['written'] = {S: [len(self.NEW), hashlib.sha256(self.NEW).hexdigest()]}
        write(os.path.join(self.game, '.update'), json.dumps(m).encode())

    def test_updated_file_is_fine(self):
        self.marker()
        self.assertEqual(self.bad(True), [])
        self.assertEqual(self.repair(True), 0)
        self.assertEqual(read(self.path(S)), self.NEW)

    def test_without_the_list_it_is_not_compared(self):
        self.marker(written=False)
        self.assertEqual(self.bad(), [])
        with self.assertRaisesRegex(repair.Refused, 'only checked for being there'):
            self.bad(True)

    def test_old_install_is_compared_with_the_package(self):
        self.marker(written=False)
        write(self.path(S), b'cut')
        with mock.patch.object(repair, 'find_update', return_value=('pkg', 'keys')) as find, \
             mock.patch.object(repair, 'update_contents', return_value={S: self.NEW}):
            with mock.patch.object(setup, 'load_config', return_value={}), \
                 mock.patch.object(setup, 'ask', return_value=''):
                self.assertEqual(repair.run(self.root, 'auto', False, {'image': self.iso}), 0)
        self.assertTrue(find.called)
        self.assertEqual(read(self.path(S)), self.NEW)
        self.assertEqual(self.bad(True), [])     # the list was noted: no package needed any more

    def test_check_deletes_only_the_key_it_fetched(self):
        self.marker(written=False)
        pkg = os.path.join(self.root, 'updates', 'BLUS30443.pkg')
        key = os.path.join(self.tmp, 'demons-souls-recomp', 'keys', 'self_keys.txt')
        write(pkg, b'pkg')

        def fetch():
            write(key, b'k')
            return key
        for had in (False, True):
            if had:
                write(key, b'mine')
            with mock.patch.object(repair, 'ROOT', self.root), mock.patch.object(setup, 'load_config', return_value={}), \
                 mock.patch.object(setup, 'fetch_update_keys', fetch), mock.patch.object(setup, 'use_release'), \
                 mock.patch.object(cleanup, 'default_keys_file', return_value=key), \
                 mock.patch.object(ps3_update, 'find', return_value=pkg), \
                 mock.patch.object(repair, 'update_contents', return_value={S: self.NEW}):
                self.assertEqual(repair.main(['check']), 0)
            self.assertTrue(os.path.isfile(pkg))
            self.assertEqual(os.path.isfile(key), had)

    def test_repaired_from_the_update(self):
        self.marker()
        write(self.path(S), b'broken')
        os.remove(self.path(A))
        with mock.patch.object(repair, 'find_update', return_value=('pkg', 'keys')), \
             mock.patch.object(repair, 'update_contents', return_value={S: self.NEW}):
            self.assertEqual(self.repair(), 2)
        self.assertEqual(read(self.path(S)), self.NEW)
        self.assertEqual(read(self.path(A)), b'a' * 5000)

    def test_interrupted_update(self):
        with self.assertRaisesRegex(repair.Refused, 'interrupted'):
            self.repair()
        self.assertEqual(read(self.path(S)), self.NEW)


class Package(Base):
    """tools/ps3_update.py with a stand-in package: what it records, and what a repair reads from it."""

    def pkg(self):
        items = {'USRDIR/SOUND.BIN': b'new sound', 'USRDIR/ADDED.BIN': b'added', 'USRDIR/nowhere/x.bin': b'x'}

        class Pkg:
            def items(self):
                return [(n, n, len(d), 1) for n, d in items.items()]

            def data(self, off, size):
                return items[off]
        return Pkg(), {}

    def test_written_and_contents(self):
        import ps3_update
        with mock.patch.object(ps3_update, 'open_update', return_value=self.pkg()):
            upd = repair.update_contents('pkg', 'keys', 'BLUS30443', repair.load_record(self.root)['files'])
            self.assertEqual(upd, {S: b'new sound', 'PS3_GAME/USRDIR/ADDED.BIN': b'added'})
            with mock.patch.object(ps3_update, 'title_of', return_value='BCAS20071'), \
                 mock.patch.object(ps3_update, 'sha256', return_value='0'), mock.patch.object(ps3_update, 'log'):
                ps3_update.install('pkg', self.game)
        marker = ps3_update.installed(self.game)
        self.assertEqual(sorted(marker['written']), ['PS3_GAME/USRDIR/ADDED.BIN', S])
        self.assertEqual(self.bad(True), [])
        os.remove(self.path('PS3_GAME/USRDIR/ADDED.BIN'))
        self.assertEqual(self.bad(), [('PS3_GAME/USRDIR/ADDED.BIN', 'missing')])


class CaseOfAddedFiles(Base):
    """The disc's folder is MSG, the update package says msg."""

    def install(self):
        ds_fixtures.make_iso(self.iso, extra=dict(EXTRA, **{'/PS3_GAME/USRDIR/MSG/OLD.BIN': b'o' * 20}))
        super().install()

    def test_added_file_is_repaired(self):
        items = {'USRDIR/msg/new.bin': b'added by the update'}

        class Pkg:
            def items(self):
                return [(n, n, len(d), 1) for n, d in items.items()]

            def data(self, off, size):
                return items[off]
        new = 'PS3_GAME/USRDIR/MSG/new.bin'
        with mock.patch.object(ps3_update, 'open_update', return_value=(Pkg(), {})), \
             mock.patch.object(repair, 'find_update', return_value=('pkg', 'keys')):
            with mock.patch.object(ps3_update, 'title_of', return_value='BLUS30443'), \
                 mock.patch.object(ps3_update, 'sha256', return_value='0'), mock.patch.object(ps3_update, 'log'):
                ps3_update.install('pkg', self.game)
            self.assertIn(new, ps3_update.installed(self.game)['written'])
            os.remove(self.path(new))
            os.remove(self.path(A))
            self.assertEqual(self.repair(), 2)
        self.assertEqual(read(self.path(new)), b'added by the update')


class Setup(Base):
    def step(self):
        with mock.patch.multiple(setup, ROOT=self.root, GAME=self.game,
                                 USRDIR=os.path.join(self.game, 'PS3_GAME', 'USRDIR'),
                                 step_item_catalog=lambda: None, step_update=lambda *a, **k: None):
            said = []
            with mock.patch.object(setup, 'say', lambda m='': said.append(m)), \
                 mock.patch.object(repair, 'say', lambda m='': said.append(m)):
                setup.step_game({'image': self.iso}, {})
        return said

    def test_warns(self):
        os.remove(self.path(A))
        said = self.step()
        self.assertTrue(any('REPAIR' in m or 'repair.py' in m for m in said), said)
        self.assertFalse(os.path.exists(self.path(A)))

    def test_missing_eboot_repairs_instead_of_extracting_everything(self):
        os.remove(self.path(E))
        good = os.stat(self.path(S)).st_mtime_ns
        self.step()
        self.assertEqual(snapshot(self.game), self.clean)
        self.assertEqual(os.stat(self.path(S)).st_mtime_ns, good)

    def test_interrupted_update_and_missing_eboot(self):
        write(os.path.join(self.game, '.disc_files', *S.split('/')), read(self.path(S)))
        write(self.path(S), b'from the half installed update')
        os.remove(self.path(E))
        self.step()                                   # goes on to step_update, which finishes the update
        self.assertEqual(read(self.path(E)), b'SCE\0' + b'E' * 5000)
        self.assertEqual(read(self.path(S)), b'from the half installed update')


if __name__ == '__main__':
    unittest.main()
