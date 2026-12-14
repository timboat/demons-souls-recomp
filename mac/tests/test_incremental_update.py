"""An update must recompile only what changed: unchanged files keep their timestamps.

The build (ninja) compares timestamps, never content. So the update ZIP (setup/update.py put) and the recompile of
the game code (setup/patch_sync.py merge_tree) write a file only when its bytes differ.
"""
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'setup'))
import patch_sync
import update

OLD = 1_000_000_000_000_000_000   # an old timestamp in ns (2001)


def write(p, data, old=True):
    p = Path(p)
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(data)
    if old:
        os.utime(p, ns=(OLD, OLD))


def mtime(p):
    return os.stat(p).st_mtime_ns


def tree(p):
    p = Path(p)
    return {str(f.relative_to(p)): f.read_bytes() for f in sorted(p.rglob('*')) if f.is_file()}


class MergeTree(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.src = Path(self.tmp.name) / 'src'
        self.dst = Path(self.tmp.name) / 'dst'

    def tearDown(self):
        self.tmp.cleanup()

    def test_equal_files_keep_their_timestamp(self):
        for d in (self.src, self.dst):
            write(d / 'a.cpp', b'same\n', old=False)
            write(d / 'sub' / 'b.cpp', b'also same\n', old=False)
        for f in ('a.cpp', 'sub/b.cpp'):
            os.utime(self.dst / f, ns=(OLD, OLD))
        self.assertEqual(patch_sync.merge_tree(self.src, self.dst), (0, 2, 0))
        self.assertEqual(mtime(self.dst / 'a.cpp'), OLD)
        self.assertEqual(mtime(self.dst / 'sub' / 'b.cpp'), OLD)

    def test_changed_files_are_replaced_and_get_a_new_timestamp(self):
        write(self.src / 'a.cpp', b'new\n', old=False)
        write(self.src / 'b.cpp', b'same\n', old=False)
        write(self.dst / 'a.cpp', b'old\n')
        write(self.dst / 'b.cpp', b'same\n')
        self.assertEqual(patch_sync.merge_tree(self.src, self.dst), (1, 1, 0))
        self.assertEqual((self.dst / 'a.cpp').read_bytes(), b'new\n')
        self.assertGreater(mtime(self.dst / 'a.cpp'), OLD)   # ninja must see it as newer than its object
        self.assertEqual(mtime(self.dst / 'b.cpp'), OLD)

    def test_same_size_different_content_is_found(self):
        write(self.src / 'a.cpp', b'abcdefgh')
        write(self.dst / 'a.cpp', b'abcdefgX')
        self.assertEqual(patch_sync.merge_tree(self.src, self.dst)[0], 1)
        self.assertEqual((self.dst / 'a.cpp').read_bytes(), b'abcdefgh')

    def test_big_file_differing_late_is_found(self):
        a = b'x' * (3 << 20)
        write(self.src / 'big.cpp', a)
        write(self.dst / 'big.cpp', a[:-1] + b'y')
        self.assertEqual(patch_sync.merge_tree(self.src, self.dst)[0], 1)
        self.assertEqual((self.dst / 'big.cpp').read_bytes(), a)

    def test_new_and_removed_files_and_folders(self):
        write(self.src / 'keep.cpp', b'k')
        write(self.src / 'new' / 'n.cpp', b'n')
        write(self.dst / 'keep.cpp', b'k')
        write(self.dst / 'gone.cpp', b'g')
        write(self.dst / 'olddir' / 'x' / 'g.cpp', b'g')
        self.assertEqual(patch_sync.merge_tree(self.src, self.dst), (1, 1, 2))
        self.assertEqual(tree(self.dst), tree(self.src))
        self.assertFalse((self.dst / 'olddir').exists())   # emptied folders go too

    def test_missing_destination_is_made(self):
        write(self.src / 'a' / 'b.cpp', b'b')
        self.assertEqual(patch_sync.merge_tree(self.src, self.dst), (1, 0, 0))
        self.assertEqual(tree(self.dst), tree(self.src))

    def test_empty_source_empties_the_destination(self):
        self.src.mkdir()
        write(self.dst / 'a.cpp', b'a')
        self.assertEqual(patch_sync.merge_tree(self.src, self.dst), (0, 0, 1))
        self.assertEqual(tree(self.dst), {})

    def test_file_where_the_source_has_a_folder(self):
        write(self.src / 'x' / 'f.cpp', b'f')
        write(self.dst / 'x', b'a file where a folder goes')
        patch_sync.merge_tree(self.src, self.dst)
        self.assertEqual(tree(self.dst), tree(self.src))

    def test_folder_where_the_source_has_a_file(self):
        write(self.src / 'x', b'now a file')
        write(self.dst / 'x' / 'f.cpp', b'f')
        patch_sync.merge_tree(self.src, self.dst)
        self.assertEqual(tree(self.dst), tree(self.src))

    def test_a_file_whose_name_differs_only_in_letter_case_is_not_removed(self):
        # macOS (case-insensitive disk): the lifter's foo.c and the disk's Foo.c are one file, and the removal pass
        # must not delete it after it was counted as kept. On a case-sensitive disk both names stay (harmless).
        write(self.src / 'sub' / 'foo.c', b'same')
        write(self.dst / 'sub' / 'Foo.c', b'same')
        patch_sync.merge_tree(self.src, self.dst)
        self.assertTrue((self.dst / 'sub' / 'foo.c').exists())
        self.assertTrue(any(f.name.lower() == 'foo.c' for f in (self.dst / 'sub').iterdir()))

    def test_replace_tries_again_while_windows_says_busy(self):
        write(self.src / 'a.cpp', b'new')
        write(self.dst / 'a.cpp', b'old')
        real = os.replace
        n = []

        def busy(a, b):
            n.append(1)
            if len(n) < 3:
                raise PermissionError('a virus scanner has it open')
            return real(a, b)
        with patch.object(os, 'replace', busy), patch('time.sleep'):
            patch_sync.merge_tree(self.src, self.dst)
        self.assertEqual((self.dst / 'a.cpp').read_bytes(), b'new')
        self.assertEqual(len(n), 3)

    def test_interrupted_lift_is_noticed_from_the_stage_alone(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(patch_sync, 'PORT', tmp):
            (Path(tmp) / '.stage').mkdir()
            self.assertEqual(patch_sync.sync_lifted('inputs'), 'relift')

    def test_rerun_after_an_interruption_gives_the_same_tree(self):
        for i in range(6):
            write(self.src / f'c{i}.cpp', b'new %d' % i)
            write(self.dst / f'c{i}.cpp', b'old %d' % i)
        real = os.replace
        calls = []

        def crash(a, b):
            calls.append(b)
            if len(calls) == 3:
                raise OSError('power cut')
            return real(a, b)
        with patch.object(os, 'replace', crash):
            with self.assertRaises(OSError):
                patch_sync.merge_tree(self.src, self.dst)
        # whatever was done, a rerun finishes it and leaves no temporary names behind
        w, k, r = patch_sync.merge_tree(self.src, self.dst)
        self.assertEqual(w + k, 6)
        self.assertEqual(tree(self.dst), tree(self.src))

    def test_merge_file(self):
        write(self.src / 'e.elf', b'elf')
        write(self.dst / 'e.elf', b'elf')
        self.assertEqual(patch_sync.merge_file(self.src / 'e.elf', self.dst / 'e.elf'), 0)
        self.assertEqual(mtime(self.dst / 'e.elf'), OLD)
        write(self.src / 'e.elf', b'ELF')
        self.assertEqual(patch_sync.merge_file(self.src / 'e.elf', self.dst / 'e.elf'), 1)
        self.assertEqual((self.dst / 'e.elf').read_bytes(), b'ELF')
        self.assertEqual(patch_sync.merge_file(self.src / 'e.elf', self.dst / 'new' / 'e.elf'), 1)

    def test_differential_against_a_fresh_copy(self):
        """Any pair of trees: after the merge dst equals src byte for byte, and exactly the differing files got a
        new timestamp."""
        import random
        rnd = random.Random(7)
        for trial in range(25):
            names = [f'd{rnd.randrange(3)}/f{i}.cpp' if rnd.random() < .5 else f'f{i}.cpp' for i in range(12)]
            s = Path(self.tmp.name) / f's{trial}'
            d = Path(self.tmp.name) / f'd{trial}'
            differ = set()
            for n in names:
                data = bytes(rnd.randrange(256) for _ in range(rnd.randrange(0, 40)))
                r = rnd.random()
                if r < .15:        # only in src
                    write(s / n, data)
                    differ.add(n)
                elif r < .30:      # only in dst
                    write(d / n, data)
                elif r < .55:      # differs
                    write(s / n, data)
                    write(d / n, data + b'!')
                    differ.add(n)
                else:              # same
                    write(s / n, data)
                    write(d / n, data)
            d.mkdir(exist_ok=True)
            s.mkdir(exist_ok=True)
            patch_sync.merge_tree(s, d)
            self.assertEqual(tree(d), tree(s))
            for n in tree(s):
                self.assertEqual(mtime(d / n) != OLD, n in differ, (trial, n))


class SameInputs(unittest.TestCase):
    OLDT = '9c3933aab918a0bd'
    NEWT = 'a2163264a025b5d8'
    BASE = 'abc123 --code-end 0x16bb5e4 --chunks 128 [(1, 2, "x")]'

    def test_identical(self):
        self.assertTrue(patch_sync.same_inputs(f'{self.BASE} {self.NEWT}', f'{self.BASE} {self.NEWT}'))

    def test_known_equivalent_tool_versions(self):
        self.assertTrue(patch_sync.same_inputs(f'{self.BASE} {self.OLDT}', f'{self.BASE} {self.NEWT}'))
        self.assertTrue(patch_sync.same_inputs(f'{self.BASE} {self.NEWT}', f'{self.BASE} {self.OLDT}'))

    def test_unknown_tool_version_relifts(self):
        self.assertFalse(patch_sync.same_inputs(f'{self.BASE} {self.OLDT}', f'{self.BASE} 0123456789abcdef'))

    def test_other_inputs_still_relift(self):
        for other in ('def456 --code-end 0x16bb5e4 --chunks 128 [(1, 2, "x")]',
                      'abc123 --code-end 0x16bd05c --chunks 128 [(1, 2, "x")]',
                      'abc123 --code-end 0x16bb5e4 --chunks 128 [(9, 2, "x")]'):
            self.assertFalse(patch_sync.same_inputs(f'{self.BASE} {self.OLDT}', f'{other} {self.NEWT}'), other)

    def test_malformed(self):
        self.assertFalse(patch_sync.same_inputs('', f'{self.BASE} {self.NEWT}'))
        self.assertFalse(patch_sync.same_inputs(self.OLDT, self.NEWT))   # nothing but the tool: not a lift_inputs()

    def test_sync_lifted_keeps_an_install_made_with_the_other_tool(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(patch_sync, 'PORT', tmp):
            patch_sync.save_lifted_state(patch_sync._read(patch_sync.LIFTED_PATCH), f'{self.BASE} {self.OLDT}')
            self.assertEqual(patch_sync.sync_lifted(f'{self.BASE} {self.NEWT}'), 'current')
            with open(os.path.join(tmp, '.lifted')) as f:   # the mark now names the tool in use
                self.assertTrue(f.read().startswith(f'inputs {self.BASE} {self.NEWT}\n'))
            self.assertEqual(patch_sync.sync_lifted(f'{self.BASE} 0123456789abcdef'), 'relift')


class UpdatePut(unittest.TestCase):
    def test_identical_file_is_left_alone(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, 'project', 'a.cpp')
            write(p, b'int main(){}\n')
            self.assertFalse(update.put(p, b'int main(){}\n'))
            self.assertEqual(mtime(p), OLD)
            self.assertFalse(os.path.exists(p + '.new'))

    def test_changed_file_is_written(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, 'a.cpp')
            write(p, b'one')
            self.assertTrue(update.put(p, b'two'))
            self.assertEqual(Path(p).read_bytes(), b'two')
            self.assertGreater(mtime(p), OLD)
            self.assertFalse(os.path.exists(p + '.new'))

    def test_same_size_different_content(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, 'a.cpp')
            write(p, b'abc')
            self.assertTrue(update.put(p, b'abd'))
            self.assertEqual(Path(p).read_bytes(), b'abd')

    def test_new_file_and_folder(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, 'x', 'y', 'a.cpp')
            self.assertTrue(update.put(p, b'new'))
            self.assertEqual(Path(p).read_bytes(), b'new')

    def test_empty_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, 'e')
            self.assertTrue(update.put(p, b''))
            self.assertFalse(update.put(p, b''))

    def test_install_overlays_a_release_zip_and_touches_only_what_changed(self):
        import zipfile
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / 'kit'
            write(root / 'project' / 'same.cpp', b'same')
            write(root / 'project' / 'edit.cpp', b'before')
            write(root / 'port' / 'recompiled' / 'ppu_recomp_001.cpp', b'game code')   # KEEP: never touched
            z = Path(tmp) / 'rel.zip'
            with zipfile.ZipFile(z, 'w') as zf:
                zf.writestr('DemonsSoulsRecomp-v1/project/same.cpp', b'same')
                zf.writestr('DemonsSoulsRecomp-v1/project/edit.cpp', b'after')
                zf.writestr('DemonsSoulsRecomp-v1/project/added.cpp', b'added')
                zf.writestr('DemonsSoulsRecomp-v1/port/recompiled/ppu_recomp_001.cpp', b'from the zip')
            with patch.object(update, 'ROOT', str(root)), patch.object(update, 'VERSION', str(root / 'VERSION')):
                update.install(str(z), 'v1')
            self.assertEqual(mtime(root / 'project' / 'same.cpp'), OLD)
            self.assertGreater(mtime(root / 'project' / 'edit.cpp'), OLD)
            self.assertEqual((root / 'project' / 'edit.cpp').read_bytes(), b'after')
            self.assertEqual((root / 'project' / 'added.cpp').read_bytes(), b'added')
            self.assertEqual((root / 'port' / 'recompiled' / 'ppu_recomp_001.cpp').read_bytes(), b'game code')


if __name__ == '__main__':
    unittest.main()
