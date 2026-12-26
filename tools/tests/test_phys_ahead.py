"""Tests for the reading ahead in Havok's step (DES_PHYS_AHEAD in project/ds_phys_native.cpp, NOTES fix 477).

  python3 tools/tests/test_phys_ahead.py

Made-up islands only, no game runs. Needs a C++ compiler and port/recompiled (or $DS_RECOMP_DIR, any disc's) with the hooks of fix 477. The program's own
loops run without the hooks at all, and with them at 0, 1 and 2: memory, results and the order of the pairs have to be the same, no address
outside the guest may be read, and with 1 what a pair or a body reads has to have been asked for before its turn. The lifter's text and
lift_opt's for Windows and Android. Lowest priority, one program at a time.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.append(os.environ.get('DES_TEST_LIB', HERE))
from test_break_native import WHY, function, here, opening, program    # noqa: E402
from test_lock_native import CXX, DEPS, IDLE, PORT       # noqa: E402

LIFTED = ('011E3DE8', '01216780', '0122EFE8')
HOOKS = {'011E3DE8': 3, '011E5A98': 4, '01216780': 1, '0122B770': 2, '012905B8': 1, '012991C0': 1}           # calls in the functions
NATIVE = os.path.join(ROOT, 'project', 'ds_phys_native.cpp')
FAULTS = {                                                # in the native part: what is taken out or changed
    'one block too few': ('i < n && i < 2; i++', 'i < n && i < 1; i++'),
    'no look at where a pointer leads': ('return ea >= 0x10000u && ea < 0xD0000000u - n && (ppu_vm_size == 0 || ea < ppu_vm_size - n);', 'return ea || n;'),
    'the shape is left out': ('ahead(ahead_be32(c), 0x20);', ''),
    'the last body is left out': ('k <= AWAY && k < left;', 'k <= AWAY && k < left - 1;'),
    'it writes': ('if (first && near_) ahead_far(near_, dispatcher);', 'if (far_) vm_base[far_ + 0x2F] ^= 1;'),
}
TASKS = int(os.environ.get('DES_TEST_ROUNDS', '4000'))


def hooked():
    return bool(CXX and DEPS and PORT) and 'ds_phys_ahead_pair' in function('011E3DE8')[0]


def lifted(plain):
    out = ''
    for name in LIFTED:
        t, whole, _ = function(name)
        if not out:
            out = opening(whole)
            out += 'extern "C" int ds_phys_direct_task(uint32_t job);\n'
        out += ''.join(l + '\n' for l in whole[:whole.index(t)].split('\n')[-4:] if l.startswith('extern "C"')) + t
    if plain:
        out = ''.join(l for l in out.splitlines(True) if 'ds_phys_hint(' not in l and 'ds_phys_ahead_' not in l)
        out = re.sub(r'if \(ds_phys_direct_task\([^;]*;[^;]*; \}', '', out)
    # the test counts the pairs of a task: its own function calls the program's for each one
    out, n = re.subn(here(r'(ctx->lr = 0x011E403C; )func_0122EFE8\(ctx\)'), r'\1func_pair(ctx)', out)
    assert n == 1, 'the call for a pair'
    return out


@unittest.skipUnless(hooked(), 'needs a C++ compiler and a build folder with the hooks of fix 477' if PORT else WHY)
class Ahead(unittest.TestCase):
    PASSES = None

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe, cls.args, cls.unit = {}, {}, {}
        for kind in ('plain', 'hooks'):
            src = os.path.join(cls.tmp.name, kind)
            os.mkdir(src)
            shutil.copy(os.path.join(PORT, 'ppu_recomp.h'), src)
            with open(os.path.join(src, 'ppu_recomp_900.cpp'), 'w', encoding='latin-1') as f:
                f.write('#include "ppu_recomp.h"\nvoid func_pair(ppu_context*);\n' + lifted(kind == 'plain'))
            define = ['-DPLAIN'] if kind == 'plain' else []
            if cls.PASSES:
                opt = src + '-opt'
                cls.check([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), src, opt, '--passes', cls.PASSES, '-j', '1'])
                if 'noalias' in cls.PASSES:                                        # the hooks must not cost the function its __restrict
                    with open(os.path.join(opt, 'ppu_recomp_900.cpp'), encoding='latin-1') as h:
                        assert here('void func_01216780(ppu_context* __restrict ctx)') in h.read(), 'noalias'
                src, define = opt, define + ['-DLIFT_OPT']
            inc = ['-I' + src, '-I' + HERE, '-I' + os.path.join(ROOT, 'project')] + ['-I' + os.path.join(DEPS, *p) for p in (('include',), ('runtime', 'ppu'), ('runtime', 'spu'), ('runtime', 'memory'), ('libs', 'sync'))]
            cls.args[kind] = define, inc
            cls.unit[kind] = cls.compile(os.path.join(src, 'ppu_recomp_900.cpp'), kind + '-unit', '-O1', define, inc)
            cls.exe[kind] = cls.link(cls.compile(program('test_phys_ahead.cpp', cls.tmp.name), kind, '-O2', define, inc), cls.unit[kind], kind)

    @classmethod
    def compile(cls, path, name, level, define, inc):
        o = os.path.join(cls.tmp.name, name + '.o')
        if 'clang-cl' in os.path.basename(CXX):
            cls.check([CXX, '/nologo', '-w', '/EHsc', '-std:c++20', '-fno-strict-aliasing', '-fwrapv'] + define + inc + [level, '-c', path, '/Fo' + o])
        else:
            cls.check([CXX, '-w', '-std=c++20', '-fno-strict-aliasing', '-fwrapv'] + define + inc + [level, '-c', path, '-o', o])
        return o

    @classmethod
    def link(cls, a, b, name):
        exe = os.path.join(cls.tmp.name, name + '.exe')
        cls.check([CXX, '/nologo', a, b, '/Fe' + exe] if 'clang-cl' in os.path.basename(CXX) else [CXX, a, b, '-pthread', '-o', exe])
        return exe

    @staticmethod
    def check(cmd):
        r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', **IDLE)
        if r.returncode:
            raise AssertionError((r.stdout + r.stderr)[-4000:])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_one(self, kind, seed, **env):
        e = {k: v for k, v in os.environ.items() if not k.startswith('DES_PHYS')}
        e.update(env)
        return subprocess.run([self.exe[kind], str(TASKS), str(seed)], capture_output=True, text=True, env=e, timeout=100, **IDLE)

    def go(self, kind, seed, **env):
        r = self.run_one(kind, seed, **env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-3000:])
        return r.stdout, r.stderr

    def test_same(self):
        for seed in (1, 2, 3):
            want = None
            for kind, mode in (('plain', '-'), ('hooks', '0'), ('hooks', '1'), ('hooks', '2')):
                out, err = self.go(kind, seed, **({'DES_PHYS_AHEAD': mode} if mode != '-' else {}))
                print('%s seed %d, %s %s: %s' % (self.PASSES or 'as lifted', seed, kind, mode, out), end='')
                result = re.search(r'(\d+ pairs .*, result \w+), asked for (\d+) lines; .* blocks (\S+) %, .* pair (\S+) %, .* by the end (\S+) %', out)
                want = want or result[1]
                self.assertEqual(result[1], want)
                if mode == '1':
                    self.assertEqual(result.groups()[2:], ('100.0',) * 3)
                    self.assertIn('reading ahead: pairs', err)
                elif mode == '2':
                    self.assertGreater(int(result[2]), 0)
                else:
                    self.assertEqual((result[2], err), ('0', ''))

    def test_faults(self):
        """Every fault put into the native part has to be noticed."""
        with open(program('test_phys_ahead.cpp', self.tmp.name), encoding='ascii') as h:
            test = h.read()
        with open(NATIVE, encoding='utf-8') as h:
            text = h.read()
        good = re.search(r'result (\w+)', self.go('plain', 1)[0])[1]
        for name, (a, b) in FAULTS.items():
            self.assertEqual(text.count(a), 1, name)
            unit, whole = os.path.join(self.tmp.name, 'fault_native.cpp'), os.path.join(self.tmp.name, 'fault.cpp')
            with open(unit, 'w', encoding='utf-8') as f:
                f.write(text.replace(a, b))
            with open(whole, 'w', encoding='ascii') as f:
                f.write(test.replace('"../../project/ds_phys_native.cpp"', '"fault_native.cpp"'))
            self.exe['fault'] = self.link(self.compile(whole, 'fault', '-O2', *self.args['hooks']), self.unit['hooks'], 'fault')
            r = self.run_one('fault', 1, DES_PHYS_AHEAD='1')
            found = 'ended with %d' % r.returncode if r.returncode else 'other results' if good not in r.stdout else \
                'not asked for' if r.stdout.count(' 100.0 %') != 3 else ''
            print('fault "%s": %s' % (name, found or 'NOT FOUND'))
            self.assertTrue(found, name)

    def test_functions(self):
        for name, n in HOOKS.items():
            self.assertEqual(len(re.findall(r'(?m)^ +ds_phys_(?:hint|ahead_\w+)\(', function(name)[0])), n, name)


class AheadLiftOpt(Ahead):
    PASSES = 'drain,mem,so,cs,cr'                   # project/CMakeLists.txt's for Windows


class AheadAndroid(Ahead):
    PASSES = 'drain,mem,so,cs,cr,noalias,vscr,vbyte,nan,tail'       # Android's without the vector pass, built for this machine


if __name__ == '__main__':
    unittest.main()
