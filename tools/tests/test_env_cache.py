"""The program's getenv cache (NOTES fix 483, Windows): cuts it out of boot_main.cpp and checks that a name asked for before it is set
gives the new value afterwards. ds_pc_defaults.cpp, the co-op join code and the mod menu do exactly that."""
import os, subprocess, sys, tempfile, unittest
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from test_fx_native import DEPS, clang, read   # noqa: E402
CHECK = r'''
#include <windows.h>
#include <intrin.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include CACHE_TEXT
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); bad = 1; } } while (0)
static volatile LONG stop_;
static DWORD WINAPI reader(void* a) { while (!stop_) { const char* v = getenv("CACHE_T"); if (!v || (strcmp(v, "aaaa") && strcmp(v, "bbbbbbbb"))) *(int*)a = 1; } return 0; }
int main() {
    int bad = 0;
    CHECK(!getenv("CACHE_A"));                                      /* asked first: "not set" is kept */
    CHECK(_putenv_s("CACHE_A", "1") == 0 && getenv("CACHE_A") && !strcmp(getenv("CACHE_A"), "1"));
    CHECK(_putenv_s("CACHE_A", "words") == 0 && !strcmp(getenv("cache_a"), "words"));
    CHECK(_putenv_s("CACHE_A", "") == 0 && !getenv("CACHE_A"));     /* empty = removed */
    CHECK(_putenv_s("CACHE_B", "2") == 0 && !strcmp(getenv("CACHE_B"), "2"));   /* set first, asked later */
    CHECK(getenv("CACHE_START") && !strcmp(getenv("CACHE_START"), "x"));        /* from the start of the program */
    char os[8] = ""; GetEnvironmentVariableA("CACHE_B", os, sizeof os); CHECK(!strcmp(os, "2"));
    typedef char* (__cdecl* get_t)(const char*);
    get_t g = (get_t)GetProcAddress(GetModuleHandleA("ucrtbase.dll"), "getenv");
    CHECK(g && g("CACHE_B") && !strcmp(g("CACHE_B"), "2") && !g("CACHE_A"));    /* what other DLLs see */
    CHECK(_putenv_s("", "1") == EINVAL && _putenv_s("A=B", "1") == EINVAL);
    int seen = 0; HANDLE h[3]; _putenv_s("CACHE_T", "aaaa");
    for (auto& t : h) t = CreateThread(0, 0, reader, &seen, 0, 0);
    for (int i = 0; i < 20000; i++) _putenv_s("CACHE_T", i & 1 ? "aaaa" : "bbbbbbbb");
    stop_ = 1; WaitForMultipleObjects(3, h, TRUE, INFINITE); CHECK(!seen);
    puts(bad ? "FAILED" : "ok"); return bad;
}
'''


class EnvCache(unittest.TestCase):
    def test_set_after_asked(self):
        cxx, boot = clang(), os.path.join(DEPS, *'runtime/ppu/tests/boot_main.cpp'.split('/'))
        if os.name != 'nt' or not cxx or not os.path.exists(boot):
            self.skipTest('Windows with clang and the runtime only')
        text = read(boot)
        a, b = text.index('namespace {\nstruct EnvSlot'), text.index('/* end of the getenv cache')
        with tempfile.TemporaryDirectory() as t:
            with open(os.path.join(t, 'cache.inc'), 'w', encoding='utf-8') as f:
                f.write(text[a:b])
            src, exe = os.path.join(t, 'check.cpp'), os.path.join(t, 'check.exe')
            with open(src, 'w', encoding='utf-8') as f:
                f.write(CHECK)
            subprocess.run([cxx, '-x', 'c++', '-std=c++17', '-O2', '-w', '-D_DLL', '-D_MT', '-D_CRT_SECURE_NO_WARNINGS',
                            '-DCACHE_TEXT="%s"' % os.path.join(t, 'cache.inc').replace('\\', '/'), src, '-o', exe,
                            '-Xclang', '--dependent-lib=msvcrt', '-Xlinker', '/nodefaultlib:libcmt'], check=True)
            r = subprocess.run([exe], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=60, env={**os.environ, 'CACHE_START': 'x'})
            self.assertEqual(r.returncode, 0, r.stdout)


if __name__ == '__main__':
    unittest.main()
