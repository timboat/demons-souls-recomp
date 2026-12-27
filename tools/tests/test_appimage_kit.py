"""The AppImage kit ships mods/, translations/, models/ and textures/ (docs/NOTES.md fix 307).

Offline: reads the git ls-files pathspec out of linux/appimage/build-appimage.sh, expands it with git in this
checkout and checks the files linux/play.sh (mods/), the translation installer and the texture/model tools expect.
Run: python3 tools/tests/test_appimage_kit.py
"""
import fnmatch, os, re, shlex, subprocess, sys, unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))


def script():
    with open(os.path.join(ROOT, 'linux', 'appimage', 'build-appimage.sh'), encoding='utf-8') as f:
        return f.read()


def kit_paths():
    m = re.search(r"git ls-files -z [^\n]*-- \\\n((?:[^\n]*\\\n)*[^\n]*)\) \|", script())   # a list over several lines
    assert m, 'kit file list not found in build-appimage.sh'
    return shlex.split(m.group(1).replace('\\\n', ' '))


def kit_files():
    return subprocess.run(['git', 'ls-files', '--cached', '--others', '--exclude-standard', '--'] + kit_paths(),
                          cwd=ROOT, capture_output=True, text=True, check=True).stdout.split('\n')


class KitList(unittest.TestCase):
    def test_kit_files(self):
        out = kit_files()
        for want in ('mods/README.txt', 'models/README.txt', 'textures/README.txt',
                     'translations/translations.py', 'translations/arabic/apply_ar.py',
                     'linux/play.sh', 'setup/setup.py', 'tools/make_mods.py'):
            self.assertIn(want, out)

    def test_nothing_the_payload_check_refuses(self):
        """check_payload stops the packaging at names like game data (docs/NOTES.md 487: a test's ppu_recomp.h)."""
        m = re.search(r'check_payload\(\) \{(.*?)-print\)', script(), re.S)
        refused = re.findall(r"-iname '([^']+)'", m.group(1))
        self.assertGreater(len(refused), 15)
        bad = [f for f in kit_files() for part in f.split('/')
               if any(fnmatch.fnmatchcase(part.lower(), p.lower()) for p in refused)]
        self.assertEqual(bad, [])

    def test_workflow_triggers(self):
        w = open(os.path.join(ROOT, '.github', 'workflows', 'linux-appimage.yml')).read()
        for d in ('mods/**', 'translations/**', 'models/**', 'textures/**'):
            self.assertIn(d, w)


if __name__ == '__main__':
    unittest.main()
