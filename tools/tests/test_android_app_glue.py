"""The seams between the Android app's Java, its native side and the runtime patch that no compiler checks
(NOTES fix 364): every native method has its function, the recorder hooks in without weak functions, and the first
screen's rows are the ones docs/ANDROID.md lists.
Run: python3 tools/tests/test_android_app_glue.py
"""
import os
import re
import unittest

REPO = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
JAVA = 'android/app/src/main/java/io/github/timboat/desrecomp'


def read(rel):
    with open(os.path.join(REPO, rel), encoding='utf-8', errors='replace') as f:
        return f.read()


class Glue(unittest.TestCase):
    def test_native_methods(self):
        cpp = read('android/android_main.cpp') + read('android/perf_recorder.cpp')
        have = set(re.findall(r'JNICALL\s+Java_io_github_timboat_desrecomp_(\w+)\s*\(', cpp))
        want = {}
        for f in os.listdir(os.path.join(REPO, JAVA)):
            for ret, name, args in re.findall(r'static native (\w+) (\w+)\(([^)]*)\)', read(JAVA + '/' + f)):
                want[f[:-5] + '_' + name] = (ret, len([a for a in args.split(',') if a.strip()]))
        self.assertEqual(have, set(want))
        for name, (ret, n) in want.items():
            m = re.search(r'JNIEXPORT\s+(\w+)\s+JNICALL\s+Java_io_github_timboat_desrecomp_%s\s*\(([^)]*)\)' % name, cpp)
            self.assertEqual(m.group(1), {'void': 'void', 'int': 'jint', 'boolean': 'jboolean'}[ret], name)
            self.assertEqual(len(m.group(2).split(',')), n + 2, name)      # JNIEnv*, jclass

    def test_no_weak_hooks(self):
        patch = read('patches/ps3recomp-local.patch')
        for rel, text in (('the patch', patch), ('perf_recorder.cpp', read('android/perf_recorder.cpp'))):
            self.assertNotIn('ds_perf_', text, rel)
        self.assertIn('+++ b/include/ps3emu/perf_hooks.h', patch)
        self.assertIn('selectany', patch)
        for call in ('ps3_perf_present(d);', 'ps3_perf_add(PS3_PERF_SPU_WAIT', 'ps3_perf_add(PS3_PERF_GPU_WAIT', 'h->note_v(fmt, ap)'):
            self.assertIn(call, patch)

    def test_off_by_default(self):
        self.assertNotRegex(read('android/android_main.cpp'), r'def\("DES_(PERF_REC|MODMENU)"')
        java = read(JAVA + '/LauncherActivity.java')
        for key in ('DES_PERF_REC', 'DES_MODMENU'):
            self.assertRegex(java, r'"%s",\s*new String\[\] \{ "Off", "On" \}, new String\[\] \{ "", "1" \}' % key)

    def test_test_level_needs_its_own_saves(self):
        """The level saves in a map the normal game lacks (fix 366). The check for a save folder of its own must see what
        des.ini named, so it stands after des.ini is read and before any default for the folder."""
        cpp = read('android/android_main.cpp')
        ini = cpp.index('apply_ini(F + "/des.ini");')
        guard = cpp.index('if (getenv("DES_TEST_LEVEL") && !getenv("PS3_GAMEDATA_ROOT")) {')
        self.assertIn('unsetenv("DES_TEST_LEVEL");', cpp[guard:cpp.index('}', guard)])
        self.assertTrue(ini < guard < cpp.index('def("PS3_GAMEDATA_ROOT"'))
        self.assertNotIn('PS3_GAMEDATA_ROOT', read(JAVA + '/LauncherActivity.java'))      # launcher.ini never names it

    def test_rows_are_documented(self):
        rows = re.findall(r'new Opt\("([^"]+)", "(\w+)"', read(JAVA + '/LauncherActivity.java'))
        doc = read('docs/ANDROID.md')
        self.assertGreater(len(rows), 7)
        for title, key in rows:
            self.assertRegex(doc, r'\| %s \|.*%s' % (re.escape(title), key))

    def test_font_is_in_the_app(self):
        self.assertIn("assets.srcDirs += ['../../fonts']", read('android/app/build.gradle'))
        self.assertIn('getAssets().open("modmenu/Oswald-Variable.ttf")', read(JAVA + '/DeSActivity.java'))
        self.assertTrue(os.path.isfile(os.path.join(REPO, 'fonts/modmenu/Oswald-Variable.ttf')))
        self.assertTrue(os.path.isfile(os.path.join(REPO, 'fonts/modmenu/OFL.txt')))


if __name__ == '__main__':
    unittest.main()
