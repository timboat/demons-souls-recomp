#!/usr/bin/env python3
"""The SIMD float compares of runtime/ppu/ppu_vmx.h give the bits of the scalar ones (NOTES fix 372).

    python3 tools/tests/test_vmx_cmp.py            (about 5 s, one core)

Builds vmx_cmp_check.cpp with the runtime's header (deps/ps3recomp, patched; or PS3RECOMP_DIR) at -O1 as the lifted
code is built, and at -O2. Skipped when there is no clang or no patched runtime.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PPU = os.path.join(os.environ.get('PS3RECOMP_DIR') or os.path.join(ROOT, 'deps', 'ps3recomp'), 'runtime', 'ppu')


def clang():
    for c in (os.environ.get('CXX'), 'clang++', r'C:\Program Files\LLVM\bin\clang++.exe'):
        p = c and shutil.which(c)
        if p:
            return p
    return None


class VmxCompare(unittest.TestCase):
    def run_one(self, flags, millions):
        cxx = clang()
        if not cxx:
            self.skipTest('no clang++')
        header = os.path.join(PPU, 'ppu_vmx.h')
        if not os.path.exists(header):
            self.skipTest('no runtime in ' + PPU)
        with open(header, encoding='utf-8') as f:
            if 'VMX_FASTC' not in f.read():
                self.skipTest('the runtime is not patched: ' + PPU)
        with tempfile.TemporaryDirectory() as t:
            exe = os.path.join(t, 'vmx_cmp_check.exe')
            subprocess.run([cxx, '-std=c++17', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off', *flags, '-I', PPU,
                            os.path.join(HERE, 'vmx_cmp_check.cpp'), '-o', exe], check=True)
            r = subprocess.run([exe, str(millions)], stdout=subprocess.PIPE, text=True)
        sys.stderr.write(' '.join(flags) + ': ' + r.stdout)
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_o1(self):
        self.run_one(['-O1'], 10)

    def test_o2(self):
        self.run_one(['-O2'], 3)


if __name__ == '__main__':
    unittest.main()
