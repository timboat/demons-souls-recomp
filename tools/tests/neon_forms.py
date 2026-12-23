"""Copies of the runtime's PPU headers and of project/ds_draw_native.cpp and ds_fx_native.cpp with their arm64 branch switched on, for a run of the
NEON forms on an x86 PC with neon_shim/arm_neon.h (NOTES fix 372). Used by test_vmx_cmp.py, test_draw_native.py and
test_fx_native.py."""
import glob
import os
import platform
import shutil

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
X86 = platform.machine().lower() in ('amd64', 'x86_64')        # elsewhere the tests run the NEON forms anyway


def _swap(src, dst, pairs):
    with open(src, encoding='utf-8') as f:
        t = f.read()
    for a, b in pairs:
        assert t.count(a) == 1, '%s: %r' % (src, a)
        t = t.replace(a, b)
    with open(dst, 'w', encoding='utf-8', newline='\n') as f:
        f.write(t)


def make(ppu, out):
    """ppu = the runtime's runtime/ppu. Returns (include flags, folder that stands for tools/tests)."""
    inc, proj, tests = (os.path.join(out, *p) for p in (('ppu',), ('project',), ('tools', 'tests')))
    for d in (inc, proj, tests):
        os.makedirs(d)
    for h in glob.glob(os.path.join(ppu, '*.h')):
        shutil.copy(h, inc)
    _swap(os.path.join(ppu, 'ppu_vmx.h'), os.path.join(inc, 'ppu_vmx.h'),
          (('#if defined(__clang__) && (defined(__x86_64__) || defined(_M_X64))', '#if 0'),
           ('#elif defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__))', '#elif 1')))
    for f in ('ds_draw_native.cpp', 'ds_fx_native.cpp'):
        _swap(os.path.join(ROOT, 'project', f), os.path.join(proj, f), (('#if defined(__aarch64__)', '#if 1'),))
    for f in ('vmx_cmp_check.cpp', 'draw_native_check.cpp', 'fx_native_check.cpp'):
        shutil.copy(os.path.join(HERE, f), tests)
    return ['-mfma', '-I', os.path.join(HERE, 'neon_shim'), '-I', inc], tests
