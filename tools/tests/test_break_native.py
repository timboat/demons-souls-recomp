"""Tests for the native code of a big break (project/ds_break_native.cpp, NOTES fix 373): made-up data only, no game runs.

  python3 tools/tests/test_break_native.py
  python3 tools/tests/test_break_native.py --names <folder>       checks NAMES below with the six decrypted programs, us.elf eu.elf asia.elf
                                                                  japan.elf asia104.elf japan104.elf (needs numpy)

Needs a C++ compiler (clang++, clang-cl or g++, or $CXX) and a build folder: the lifted functions the native code must match are
taken from port/recompiled, or from the folder in DS_RECOMP_DIR or DES_TEST_PORT. Without either it is skipped. Everything runs twice: with
the lifter's own text, and with what tools/lift_opt.py makes of it, which is what Windows, Mac and Android build (another ppu_recomp.h).

The lifted code may be that of any disc (NOTES fix 486). The tests here and in test_phys_*.py, test_lock_native.py and test_mopp_native.py
are written with the names of the US program; here(), function() and program() below put in those of the disc whose code it is.
"""
import functools
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
# the functions under test and what they call; the test itself has stand-ins for the rest
LIFTED = ('01242970', '01238160', '015C1CD0', '001CAD70', '001CAD78', '001DCE40', '001E19F8', '001DCFD0',
          '0102F478', '0102F480', '0131A590', '011A6D00', '011A6C50')

# The program's own functions the tests name, by disc; those the native code itself needs are in project/ds_disc.h and are taken from there.
DISCS = ('US', 'Europe', 'Asia', 'Japan', 'Asia 1.04', 'Japan 1.04')
FILES = ('us', 'eu', 'asia', 'japan', 'asia104', 'japan104')
#   US       Europe   Asia     Japan    Asia104  Japan104
NAMES = """
00010DF0 00010DF0 00010DF0 00010DF0 00010DF0 00010DF0
00011720 00011720 00011720 00011720 00011720 00011720
00011FD0 00011FD0 00011FD0 00011FD0 00011FD0 00011FD0
001CAD78 001CBC00 001D5118 001D4AD8 001C8E50 001C8DD8
001DCE40 001DDCC8 001E7238 001E6BF8 001DAF18 001DAEA0
001DCFD0 001DDE58 001E73C8 001E6D88 001DB0A8 001DB030
001E19F8 001E2880 001EBEB8 001EB878 001DFAD0 001DFA58
0102F480 01030EF8 01060B90 0105D128 010308B8 01030840
0103D810 0103F288 0106EF20 0106B4B8 0103EC48 0103EBD0
0109BE18 0109D890 010CD528 010C9AC0 0109D250 0109D1D8
010A6900 010A8378 010D8010 010D45A8 010A7D38 010A7CC0
010A7648 010A90C0 010D8D58 010D52F0 010A8A80 010A8A08
010A7A50 010A94C8 010D9160 010D56F8 010A8E88 010A8E10
010CE568 010CFFE0 010FFC78 010FC210 010CF9A0 010CF928
010CE738 010D01B0 010FFE48 010FC3E0 010CFB70 010CFAF8
010CE848 010D02C0 010FFF58 010FC4F0 010CFC80 010CFC08
010CF7A8 010D1220 01100EB8 010FD450 010D0BE0 010D0B68
010D0EB8 010D2930 011025C8 010FEB60 010D22F0 010D2278
010D3A78 010D54F0 01105188 01101720 010D4EB0 010D4E38
010D43E8 010D5E60 01105AF8 01102090 010D5820 010D57A8
010D4808 010D6280 01105F18 011024B0 010D5C40 010D5BC8
010D49D0 010D6448 011060E0 01102678 010D5E08 010D5D90
0117F548 01181EA0 011B1F78 011AE580 01181E60 01181DE8
0117F598 01181990 011B12E8 011AE1B0 01180D40 01180CC8
0117F668 01181D00 011B20D8 011AD520 01180DD0 01180D58
0117F6D8 01182320 011B1FA8 011ADDA0 011812D0 01181258
0117F768 01181460 011B1C08 011AE1A0 01180FD0 01180F58
0117F948 01181310 011B1008 011ADF60 011819E0 01181968
0117FA98 011824D0 011B1ED8 011ADA80 011818C0 01181848
0117FAB8 01181360 011B1F88 011AE1E0 011814B0 01181438
0117FBE8 01181140 011B0E48 011AD870 01181070 01180FF8
0117FC38 01181FE0 011B16E8 011AE520 01180D00 01180C88
0117FCB8 01182340 011B1848 011AE190 01181EC0 01181E48
0117FFD8 011812E0 011B0D98 011AE1D0 01180FE0 01180F68
01180188 01181BA0 011B1268 011AD630 01181D20 01181CA8
01180518 01181150 011B12D8 011AD700 01181BC0 01181B48
01180558 01181A10 011B12A8 011AD470 01181BE0 01181B68
011805B8 01181780 011B1238 011AD9C0 01180D50 01180CD8
01180748 01181280 011B2118 011AD730 01181E70 01181DF8
011808E8 01181160 011B1778 011AE6B0 01181950 011818D8
01180A68 01181550 011B1538 011AD9B0 01181340 011812C8
01180AB8 01181EC0 011B1E58 011AD4B0 01180AC0 01180A48
011A6C50 011A86C8 011D8370 011D4908 011A8088 011A8010
011A6D00 011A8778 011D8420 011D49B8 011A8138 011A80C0
011BE1C0 011BFC38 011EF8E0 011EBE78 011BF5F8 011BF580
011BE2B0 011BFD28 011EF9D0 011EBF68 011BF6E8 011BF670
011C0A40 011C24B8 011F2160 011EE6F8 011C1E78 011C1E00
011DC480 011DDEF8 0120DBA0 0120A138 011DD8B8 011DD840
011DD1D8 011DEC50 0120E8F8 0120AE90 011DE610 011DE598
011DD538 011DEFB0 0120EC58 0120B1F0 011DE970 011DE8F8
011DE908 011E0380 01210028 0120C5C0 011DFD40 011DFCC8
011E3DE8 011E5860 01215508 01211AA0 011E5220 011E51A8
011E49E0 011E6458 01216100 01212698 011E5E18 011E5DA0
011E49F8 011E6470 01216118 012126B0 011E5E30 011E5DB8
011E53C0 011E6E38 01216AE0 01213078 011E67F8 011E6780
011E54E8 011E6F60 01216C08 012131A0 011E6920 011E68A8
011E5828 011E72A0 01216F48 012134E0 011E6C60 011E6BE8
011E5A98 011E7510 012171B8 01213750 011E6ED0 011E6E58
011E7D58 011E97D0 01219478 01215A10 011E9190 011E9118
011E7EC0 011E9938 012195E0 01215B78 011E92F8 011E9280
011E8168 011E9BE0 01219888 01215E20 011E95A0 011E9528
011E8278 011E9CF0 01219998 01215F30 011E96B0 011E9638
011E8390 011E9E08 01219AB0 01216048 011E97C8 011E9750
011E8538 011E9FB0 01219C58 012161F0 011E9970 011E98F8
011E8638 011EA0B0 01219D58 012162F0 011E9A70 011E99F8
011E8918 011EA390 0121A038 012165D0 011E9D50 011E9CD8
01216780 012181F8 01247EA0 01244438 01217BB8 01217B40
0121C940 0121E3B8 0124E060 0124A5F8 0121DD78 0121DD00
0121CBE0 0121E658 0124E300 0124A898 0121E018 0121DFA0
0121CCF8 0121E770 0124E418 0124A9B0 0121E130 0121E0B8
0121CEC8 0121E940 0124E5E8 0124AB80 0121E300 0121E288
0121D0A0 0121EB18 0124E7C0 0124AD58 0121E4D8 0121E460
0121D698 0121F110 0124EDB8 0124B350 0121EAD0 0121EA58
0121E680 012200F8 0124FDA0 0124C338 0121FAB8 0121FA40
0122B770 0122D1E8 0125CE90 01259428 0122CBA8 0122CB30
0122EFE8 01230A60 01260708 0125CCA0 01230420 012303A8
01238160 01239BD8 01269880 01265E18 01239598 01239520
0123DB40 0123F5B8 0126F260 0126B7F8 0123EF78 0123EF00
01242970 012443E8 01274090 01270628 01243DA8 01243D30
01285458 01286ED0 012B6B78 012B3110 01286890 01286818
01286120 01287B98 012B7840 012B3DD8 01287558 012874E0
0128EE10 01290888 012C0530 012BCAC8 01290248 012901D0
0128FD68 012917E0 012C1488 012BDA20 012911A0 01291128
012905B8 01292030 012C1CD8 012BE270 012919F0 01291978
012991C0 0129AC38 012CA8E0 012C6E78 0129A5F8 0129A580
0129CB38 0129E5B0 012CE258 012CA7F0 0129DF70 0129DEF8
0129CBD8 0129E650 012CE2F8 012CA890 0129E010 0129DF98
015C1CD0 015C3748 015FA440 015F69D8 015C3108 015C3090
015EFA30 015F14A8 016281A0 01624738 015F0E68 015F0DF0
016B8884 016BA31C 016F1814 016EDD6C 016B9CBC 016B9C44
016B88A4 016BA33C 016F1834 016EDD8C 016B9CDC 016B9C64
016BB244 016BCCBC 016F4194 016F06EC 016BC67C 016BC604
016BB264 016BCCDC 016F41B4 016F070C 016BC69C 016BC624
"""
# addresses within a function: as far behind its start on every disc (the code is the same, word for word)
INSIDE = {'010CF834': '010CF7A8', '010CF9D8': '010CF7A8', '010CFA04': '010CF7A8', '010D000C': '010CFEE0', '011DD2B8': '011DD1D8', '011DF228': '011DE908',
          '011DF3FC': '011DE908', '011E403C': '011E3DE8', '0121D1D4': '0121D0A0', '012854D4': '01285458', '0128631C': '01286120'}
ANEW = {('001E19F8', 2), ('001E19F8', 3)}                        # written otherwise by the compiler of the two 1.00 discs
TOKEN = r'\b(func_|loc_|0x|NEVER\()([0-9A-F]{8})(?![0-9A-Fa-f])'


def compiler():
    c = os.environ.get('CXX')
    if c:
        return c
    for n in ('clang++', 'clang-cl', 'g++'):
        if shutil.which(n):
            return n
    for g in (os.path.join(ROOT, 'deps/llvm*/bin/clang-cl*'), os.path.join(ROOT, 'deps/llvm*/*/bin/clang++*'),
              'C:/Program Files/LLVM/bin/clang-cl.exe'):
        for p in glob.glob(g):
            return p
    return None


def port():
    d = os.environ.get('DS_RECOMP_DIR') or os.environ.get('DES_TEST_PORT') or os.path.join(ROOT, 'port', 'recompiled')
    return d if os.path.isfile(os.path.join(d, 'ppu_recomp_105.cpp')) else None


def disc():
    """The number of the disc whose code it is: what the patches of the others define in ppu_recomp.h (project/ds_disc.h). None if that
    cannot be: the functions of that disc are not there."""
    if not PORT:
        return 0
    head = read(os.path.join(PORT, 'ppu_recomp.h'))
    m = re.search(r'(?m)^#define DS_DISC (\d+)', head[:4096])
    k = int(m[1]) if m else 0
    return k if k < len(DISCS) and all('void func_%s(' % names(k)[a] in head for a in ('001E19F8', '010CF7A8', '01242970')) else None


@functools.lru_cache(None)
def names(k):
    """{US name: the name on disc k}"""
    with open(os.path.join(ROOT, 'project', 'ds_disc.h'), encoding='utf-8') as h:
        t = h.read()
    t = re.sub(r'(?s)/\*.*?\*/', '', t[t.index('DS_DISCS[] = {'):])
    rows = [re.findall(r'-?\b(?:0x[0-9A-F]+|\d+)\b', r) for r in re.findall(r'(?s)\n    \{ .*?\n    \},', t)]
    assert len(rows) == len(DISCS) and len({len(r) for r in rows}) == 1, 'project/ds_disc.h'
    out = {a[2:]: '%08X' % int(b, 0) for a, b in zip(rows[0], rows[k]) if len(a) == 10 and int(b, 0) > 0}
    for r in NAMES.split('\n')[1:-1]:
        r = r.split()
        assert len(r) == 6 and r[0] not in out, r
        out[r[0]] = r[k]
    out.update({a: '%08X' % (int(out[f], 16) + int(a, 16) - int(f, 16)) for a, f in INSIDE.items() if f in out})
    return out


def here(text):
    """The text of a test, or a piece of code, with this disc's names in the place of the US ones. A name that is not known is an error."""
    if not DISC:
        return text
    known = names(DISC)
    for m in re.finditer(TOKEN, re.sub(r'(?s)/\*.*?\*/|//[^\n]*', '', text)):
        assert m[1] == '0x' or m[2][:4] == '0FFF' or m[2] in known, '%s%s: not known on the disc %s' % (m[1], m[2], DISCS[DISC])
    return re.sub(TOKEN, lambda m: m[1] + known.get(m[2], m[2]), text)


def read(path):
    with open(path, encoding='latin-1') as h:
        return h.read()


@functools.lru_cache(None)
def units():
    """[(first function, file)]; the functions stand in the units in the order of their addresses."""
    out = []
    for f in sorted(glob.glob(os.path.join(PORT, 'ppu_recomp_[0-9]*.cpp'))):
        with open(f, encoding='latin-1') as h:
            m = re.search(r'(?m)^void func_([0-9A-F]{8})\(ppu_context\* ctx\) \{', h.read(1 << 18))
        out.append((m[1] if m else '', f))
    return out


@functools.lru_cache(6)
def unit(path):
    return read(path)


def function(name):
    """The text of the function with this US name in the lifted code, and the text and the name of its unit."""
    a = here('func_' + name)[5:]
    last = max([i for i, (first, _) in enumerate(units()) if first and first <= a], default=0)
    for i in sorted(range(len(units())), key=lambda i: abs(i - last)):
        text = unit(units()[i][1])
        p = text.find('\nvoid func_%s(ppu_context* ctx) {' % a)
        if p >= 0:
            return text[p:text.index('\n}\n', p) + 3], text, os.path.basename(units()[i][1])
    raise AssertionError('func_%s (US func_%s) is not in %s' % (a, name, PORT))


def returns(name, *addresses):
    """The return addresses the native code gives (project/ds_disc.h) have to stand behind calls in this lifted function: a test program gets
    them from the same table, so it does not see a wrong one."""
    text = function(name)[0]
    for a in addresses:
        assert 'ctx->lr = %s; ' % here('0x' + a) in text, 'project/ds_disc.h: %s is no return address in %s' % (here('0x' + a), here('func_' + name))


def opening(text):
    """The lines of a unit in front of its first function."""
    return text[:re.search(r'(?m)^(extern "C" .*\n)?void func_', text).start()]


def program(name, to):
    """A test program with this disc's names, in the folder `to`. What it includes is found with -I HERE, from the folder it comes from."""
    path = os.path.join(to, name)
    with open(os.path.join(HERE, name), encoding='utf-8') as h, open(path, 'w', encoding='utf-8') as f:
        f.write(here(h.read()))
    return path


def patch():
    """The patch of the disc whose code it is, or the one in DES_TEST_PATCH."""
    path = os.environ.get('DES_TEST_PATCH') or os.path.join(ROOT, 'patches', 'lifted-code%s.patch' % ('-' + FILES[DISC] if DISC else ''))
    with open(path, encoding='utf-8') as h:
        return h.read()


def lifted():
    """The text of our functions, without the hooks that lead to the native code, behind the opening lines of a unit."""
    returns('015C1CD0', '015C1DF0')
    out = ''.join(re.sub(r'(?m)^.*\bds_brk_\w+\(.*\n', '', function(a)[0]) for a in LIFTED)
    rest = here('\nvoid func_011BE2B0(ppu_context* ctx) {}\nvoid func_00011FD0(ppu_context* ctx) {}\n')       # a phantom's update: never reached
    return opening(function(LIFTED[0])[1]) + out + rest


WHY = 'needs a C++ compiler and a build folder (DS_RECOMP_DIR=<port/recompiled>)'
CXX, PORT = compiler(), port()
DISC = disc()
if DISC is None:
    WHY = 'whose code is this? The US functions are not in it, or not those of the disc DS_DISC in ppu_recomp.h names (that disc\'s patch is missing?): ' + PORT
    print(WHY, file=sys.stderr)
    PORT, DISC = None, 0
if DISC:
    print('the lifted code is that of the disc %s (%s)' % (DISCS[DISC], PORT), file=sys.stderr)


@unittest.skipUnless(CXX and PORT, WHY)
class BreakNative(unittest.TestCase):
    PASSES = None

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = os.path.join(cls.tmp.name, 'test_break.exe')
        src = os.path.join(cls.tmp.name, 'src')
        os.mkdir(src)
        shutil.copy(os.path.join(PORT, 'ppu_recomp.h'), src)
        with open(os.path.join(src, 'ppu_recomp_900.cpp'), 'w', encoding='utf-8') as f:
            f.write(lifted())
        define = []
        if cls.PASSES:
            opt = os.path.join(cls.tmp.name, 'opt')
            r = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'lift_opt.py'), src, opt, '--passes', cls.PASSES, '-j', '1'],
                               capture_output=True, text=True, errors='replace')
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])
            src, define = opt, ['-DLIFT_OPT']
        unit, test = os.path.join(src, 'ppu_recomp_900.cpp'), program('test_break_native.cpp', cls.tmp.name)
        deps = os.environ.get('DES_TEST_DEPS') or next(
            d for d in (os.path.join(ROOT, 'deps', 'ps3recomp'), os.path.join(PORT, '..', '..', 'deps', 'ps3recomp')) if os.path.isdir(d))
        inc = ['-I' + src, '-I' + HERE] + ['-I' + os.path.join(deps, *p) for p in (('include',), ('runtime', 'ppu'), ('runtime', 'spu'), ('runtime', 'memory'))]
        x86 = sys.platform == 'win32' or os.uname().machine in ('x86_64', 'i686')
        simd = ['-msse4.1', '-mavx2', '-mfma'] if x86 else []
        if 'clang-cl' in os.path.basename(CXX):
            base = [CXX, '/nologo', '/EHsc', '-std:c++20', '-w', '-fno-strict-aliasing', '-fwrapv', '/clang:-ffp-contract=off'] + inc + define
            objs = [os.path.join(cls.tmp.name, 'a.obj'), os.path.join(cls.tmp.name, 'b.obj')]
            jobs = [base + ['-O1'] + simd + ['/c', unit, '/Fo' + objs[0]], base + ['-O2', '/c', test, '/Fo' + objs[1]],
                    [CXX, '/nologo'] + objs + ['/Fe' + cls.exe]]
        else:
            base = [CXX, '-std=c++20', '-w', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off'] + inc + define
            objs = [os.path.join(cls.tmp.name, 'a.o'), os.path.join(cls.tmp.name, 'b.o')]
            jobs = [base + ['-O1'] + simd + ['-c', unit, '-o', objs[0]], base + ['-O2', '-c', test, '-o', objs[1]],
                    [CXX] + objs + ['-pthread', '-o', cls.exe]]
        for j in jobs:
            r = subprocess.run(j, capture_output=True, text=True, errors='replace')
            if r.returncode:
                raise AssertionError((r.stdout + r.stderr)[-4000:])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def go(self, what, **env):
        e = {k: v for k, v in os.environ.items() if not k.startswith('DES_BREAK')}
        r = subprocess.run([self.exe, str(what)], capture_output=True, text=True, env=dict(e, **env), timeout=300)
        print(r.stdout, end='')
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        return r.stderr

    def test_native_is_the_same(self):
        self.go(1, DES_BREAK_NATIVE='1')

    def test_compare_finds_faults(self):
        self.assertIn('compare broadphase batch add:', self.go(2, DES_BREAK_NATIVE='2'))

    def test_queue(self):
        self.go(3, DES_BREAK_SPREAD='200')


class BreakNativeLiftOpt(BreakNative):
    PASSES = 'drain,mem,so,cs,cr'                   # project/CMakeLists.txt's for Windows


def check_names(folder):
    """NAMES against the programs: the same machine code but for branch targets and offsets from r2, and the module jumps lead to partners."""
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    from disc_check import Program, same_code
    us, bad = Program(os.path.join(folder, 'us.elf')), 0
    for k in range(1, len(DISCS)):
        p, known, n = Program(os.path.join(folder, FILES[k] + '.elf')), names(k), 0
        for r in NAMES.split('\n')[1:-1]:
            a, b = int(r.split()[0], 16), int(r.split()[k], 16)
            i, j = us.i(a), p.i(b)
            if a >= 0x016B0000:                                      # an import: only the place of its number differs
                ok = bool((us.w[i:i + 8] >> 26 == p.w[j:j + 8] >> 26).all())
            else:
                ok = bool((us.m[i:i + 3] == p.m[j:j + 3]).all()) and (us.w[i + 3] >> 26 == 18 or same_code(us, p, a, b))
            if (r.split()[0], k) in ANEW:
                print('%s: %08X for %08X has other machine code%s' % (DISCS[k], b, a, ', as it should' if not ok else ': NO, the same'))
                bad, n = bad + ok, n + 1
                continue
            for q in range(24):                                      # what it calls or jumps to
                s, t = int(us.target[i + q]), int(p.target[j + q])
                ok &= '%08X' % s not in known or known['%08X' % s] == '%08X' % t
                if us.w[i + q] == 0x4E800020 or us.w[i + q] >> 26 == 18 and not us.w[i + q] & 1:
                    break
            n += 1
            if not ok:
                bad += 1
                print('%s: %08X is not the partner of %08X' % (DISCS[k], b, a))
        print('%s: %d names looked at' % (DISCS[k], n))
    return 1 if bad else 0


if __name__ == '__main__':
    if '--names' in sys.argv:
        sys.exit(check_names(sys.argv[sys.argv.index('--names') + 1]))
    unittest.main()
