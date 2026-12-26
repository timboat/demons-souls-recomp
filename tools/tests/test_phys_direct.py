"""Tests for the rounds of time of impact without the job queue (DES_PHYS_DIRECT in project/ds_phys_native.cpp, NOTES fix 460).

  python3 tools/tests/test_phys_direct.py

Made-up pairs only, no game runs. Needs what test_phys_rounds.py needs, and port/recompiled with the hooks of fix 460. The program's own round
(func_011DD538), thread loop, task, results and job queue run with and without the switch; what a pair gets to see, the results and their
order, the queue and the memory afterwards have to be the same. Then the native part gets faults on purpose, and each has to be found.
The lifter's text and lift_opt's for Windows and Android, at the lowest priority on four cores.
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
import test_phys_rounds as rounds                        # noqa: E402
from test_break_native import WHY, function, here, program, returns    # noqa: E402
from test_lock_native import CXX, DEPS, IDLE, PORT       # noqa: E402

LIFTED = ('011DD1D8', '011DD538', '011E3DE8', '011E7EC0', '0121CBE0', '0121CCF8', '0121CEC8', '0121D0A0')
TABLES = {'011DD1D8': (0x011DD2B8, 'LOOP_JUMPS'), '0121D0A0': (0x0121D1D4, 'CUT_JUMPS')}     # the jump tables the test program puts into the memory
NATIVE = os.path.join(ROOT, 'project', 'ds_phys_native.cpp')
ROUNDS = int(os.environ.get('DES_TEST_ROUNDS', '1500'))
FAULTS = {                                                # in the native part: what is taken out or changed
    'every task has number 0': ('vm_write16(task + 0x10, (uint16_t)index);', 'vm_write16(task + 0x10, 0);'),
    'the split does not fill in + 4': ('vm_write32(task + 4, vm_read32(worlds + 4u * vm_read16(task + 2)));', ''),
    'the last task has too many pairs': ('left > per ? per : left', 'per'),
    'a task is finished in the queue': ('if (!d.job || d.job != job) return 0;', 'return 0;'),
    'nobody waits for the SPUs': ('return done && !spu && !vm_read32(control) &&', 'return done; return !spu && !vm_read32(control) &&'),
    'entries left over are not looked for': ('return done && !spu &&', 'return done && !spu; return'),
    'the thread context is not given back': ('vm_write32(memory + 0x90, block);', ''),
    'another place on the stack': ('ctx->gpr[1] = sp - 0x130;\n    const', 'ctx->gpr[1] = sp - 0x1B0;\n    const'),
    'the kind of thread is wrong': ('ctx->gpr[6] = 2;', 'ctx->gpr[6] = 1;'),
    'no block: r0 and r4 are lost': (' ctx->gpr[0] = r0; ctx->gpr[4] = r4; return 0;', ' return 0;'),
    'tasks in work are not looked for': ('!spu && !vm_read32(control) &&', '!spu &&'),
    'the note of the round is not taken back': ('d.done = false;', ''),
    'a round inside a task': ('if (d.job || !left', 'if (!left'),
    'no back chain': ('vm_write64(sp - 0x130, sp);', ''),
    'the end of the job is not copied': ('i < 128; i += 8', 'i < 0x60; i += 8'),
    'the free blocks are not counted down': ('vm_write32(memory + 0x94, vm_read32(memory + 0x94) - 1u);', ''),
    'the free blocks are not counted up': ('vm_write32(memory + 0x94, kept + 1u);', ''),
    'r1 is not put back': ('ctx->gpr[1] = sp; ctx->gpr[2] = toc;\n    d.done', 'ctx->gpr[2] = toc;\n    d.done'),
    'r2 is not put back after the memory call': ('run(ctx, get, DS.direct_get_lr);\n        ctx->gpr[2] = toc;', 'run(ctx, get, DS.direct_get_lr);'),
}


def lifted():
    returns('011DD1D8', '011DD288', '011DD4C8', '011DD4DC', '011DD520')
    with open(os.path.join(HERE, 'test_phys_direct.cpp'), encoding='ascii') as h:
        test = h.read()
    for a, (at, name) in TABLES.items():
        text, at = function(a)[0], int(here('0x%08X' % at), 16)
        words = [int(w, 16) for w in re.findall(r'\.word 0x([0-9A-F]{8})', text)]
        cases = {int(c, 16) for c in re.findall(r'case 0x([0-9A-F]{8})u', text)}
        mine = [int(w, 16) for w in re.search(name + r'\[16\] = \{ (.*?) \}', test)[1].split(', ')]
        assert words == mine and {at + w & 0xFFFFFFFF for w in words} == cases, 'jump table of ' + a
    return rounds.lifted(rounds.LIFTED + LIFTED)


def hooked():
    return rounds.hooked() and 'ds_phys_direct' in function('011DD538')[0]


@unittest.skipUnless(hooked(), 'needs a C++ compiler and a build folder with the hooks of fix 460' if PORT else WHY)
class Direct(unittest.TestCase):
    PASSES = None
    FLAGS = []

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = t = cls.tmp.name
        src, cls.define = os.path.join(t, 'src'), ['-DLIFTED']
        os.mkdir(src)
        shutil.copy(os.path.join(PORT, 'ppu_recomp.h'), src)
        with open(os.path.join(src, 'ppu_recomp_900.cpp'), 'w', encoding='latin-1') as f:
            f.write(lifted())
        if cls.PASSES:
            opt = os.path.join(t, 'opt')
            cls.check([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), src, opt, '--passes', cls.PASSES, '-j', '1'])
            src = opt
            cls.define.append('-DLIFT_OPT')
        unit = os.path.join(src, 'ppu_recomp_900.cpp')
        with open(unit, encoding='latin-1') as h:
            text = h.read()
        assert text.count('if (ds_phys_direct(') == text.count('if (ds_phys_direct_task(') == text.count('if (ds_phys_direct_alone(') == 1, 'the hooks'
        for n in ('test_lock_native.cpp', 'test_phys_rounds.cpp'):         # the test program has these in it
            program(n, t)
        cls.inc = ['-I' + src, '-I' + HERE, '-I' + os.path.join(ROOT, 'project')] + ['-I' + os.path.join(DEPS, *p) for p in (('include',), ('runtime', 'ppu'), ('runtime', 'spu'), ('runtime', 'memory'), ('libs', 'sync'))]
        cls.obj = [cls.compile(os.path.join(DEPS, 'libs', 'sync', 'cellSync.c'), 'sync', c=True), cls.compile(program('test_phys_direct.cpp', t), 'test'),
                   cls.compile(unit, 'unit', level='-O1')]
        cls.exe = cls.link(cls.compile(NATIVE, 'native'), 'test_direct')

    @classmethod
    def compile(cls, path, name, c=False, level='-O2'):
        o = os.path.join(cls.dir, name + '.o')
        if 'clang-cl' in os.path.basename(CXX):
            cmd = [CXX, '/nologo', '-w'] + (['-std:c11'] if c else ['/EHsc', '-std:c++20', '-fno-strict-aliasing', '-fwrapv']) + ['/Fo' + o]
        elif c:
            cmd = [CXX.replace('clang++', 'clang').replace('g++', 'gcc'), '-w', '-std=c11', '-D_GNU_SOURCE', '-o', o]
        else:
            cmd = [CXX, '-w', '-std=c++20', '-fno-strict-aliasing', '-fwrapv', '-o', o]
        cls.check(cmd + ([] if c else cls.FLAGS + cls.define) + cls.inc + [level, '-c', path])
        return o

    @classmethod
    def link(cls, native, name):
        exe = os.path.join(cls.dir, name + '.exe')
        cls.check([CXX, '/nologo'] + cls.obj + [native, '/Fe' + exe] if 'clang-cl' in os.path.basename(CXX) else [CXX] + cls.obj + [native, '-pthread', '-o', exe])
        return exe

    check = staticmethod(rounds.Rounds.check)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    @staticmethod
    def run_one(exe, *args, **env):
        e = {k: v for k, v in os.environ.items() if not k.startswith(('DES_LOCK', 'DES_JOBS', 'DES_PHYS', 'PS3_FTRACE'))}
        e.update({k: str(v) for k, v in env.items()})
        return subprocess.run([exe] + [str(a) for a in args], capture_output=True, text=True, env=e, timeout=100, **IDLE)

    def go(self, *args, **env):
        r = self.run_one(self.exe, *args, **env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-3000:])
        return r.stdout, r.stderr

    def test_cases(self):
        self.go('cases', DES_PHYS_DIRECT=3)

    def test_same(self):
        """The same pairs, results, orders, memory and stack with the switch at 0, 2, 1000, with and without helpers."""
        for per, seed in ((1, 11), (4, 12)):
            want = None
            for ppus, spus in ((1, 0), (1, 2), (3, 2)):
                same = {}
                for direct in (0, 2, 1000):
                    out, err = self.go(ppus, spus, per, ROUNDS, seed, 2, DES_PHYS_DIRECT=direct, DES_PHYS_PAIRS_LOG=1)
                    print('direct=%-4d %s' % (direct, out), end='')
                    m = re.search(r'(\d+) tasks, (\d+) finished in the queue, entries for the PPU (\d+), for the SPUs (\d+), pairs by the first thread (\d+), by helpers (\d+)', out)
                    same[direct] = dict(re.findall(r'([\w-]+) ([0-9A-F]+)', out.split('same: ')[1]))
                    if direct == 1000:
                        self.assertEqual((m[2], m[3], m[6]), ('0', '0', '0'))     # nothing of the PPU's went through the queue
                    elif not direct:
                        self.assertGreater(int(m[2]), 0)
                        self.assertGreater(int(m[3]), ROUNDS // 2)
                    else:
                        self.assertGreater(int(m[3]), 0)
                        self.assertNotIn('time of impact: up to', out)
                    self.assertEqual('without the job queue' in err, bool(direct))
                for direct, v in same.items():
                    keep = [k for k in v if k != 'stack' and (k not in ('order', 'memory') or ppus == 1)]       # with helpers it was open who does what: the
                    # order of new times of impact, and whether the first thread needs a block for its context at all
                    self.assertEqual({k: v[k] for k in keep}, {k: same[0][k] for k in keep}, 'direct=%d' % direct)
                    self.assertLessEqual(int(v['stack'], 16), int(same[0]['stack'], 16))         # not deeper than before
                if not spus:
                    continue
                want = want or same[0]                                                         # with 1 and 3 threads the same too
                for k in ('pairs', 'applied', 'events', 'spu-queue'):
                    self.assertEqual(same[0][k], want[k])

    def test_faults(self):
        """Every fault put into the native part has to be noticed."""
        with open(NATIVE, encoding='ascii') as h:
            text = h.read()
        good = {per: self.go(1, 2, per, 300, 11, 2, DES_PHYS_DIRECT=0)[0].split('same: ')[1] for per in (1, 4)}
        good = {per: re.sub(r' stack .*', '', v) for per, v in good.items()}
        for name, (a, b) in FAULTS.items():
            self.assertEqual(text.count(a), 1, name)
            path = os.path.join(self.dir, 'fault.cpp')
            with open(path, 'w', encoding='ascii') as f:
                f.write(text.replace(a, b))
            exe, found = self.link(self.compile(path, 'fault'), 'fault'), ''
            for args in ((1, 2, 4, 300, 11, 2), (1, 2, 1, 300, 11, 2), ('cases',)):
                r = self.run_one(exe, *args, DES_PHYS_DIRECT=3 if args == ('cases',) else 1000, DES_TEST_HANG=6)
                if r.returncode:
                    found = (re.findall(r'(?m)^(?:FAILED|HANG).*', r.stderr) or ['ended with %d' % r.returncode])[0]
                elif args != ('cases',) and re.sub(r' stack .*', '', r.stdout.split('same: ')[1]) != good[args[2]]:
                    found = 'other results'
                if found:
                    break
            print('fault "%s": %s' % (name, found or 'NOT FOUND'))
            self.assertTrue(found, name)


class DirectLiftOpt(Direct):
    PASSES = 'drain,mem,so,cs,cr'                   # project/CMakeLists.txt's for Windows
    FLAGS = rounds.RoundsLiftOpt.FLAGS


class DirectAndroid(DirectLiftOpt):
    PASSES = 'drain,mem,so,cs,cr,noalias,vscr,vbyte,nan,tail'       # Android's without the vector pass, built for this machine


if __name__ == '__main__':
    unittest.main()
