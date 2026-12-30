"""android/termux_build.sh unpacks an update over the copy on the device: only what changed gets a new date (the build goes
by dates), and finished work stays."""
import io, os, re, shutil, subprocess, tarfile, tempfile, time, unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BASH = shutil.which('bash')
if os.name == 'nt':
    git = r'C:\Program Files\Git\bin\bash.exe'      # not WSL's in System32
    BASH = git if os.path.isfile(git) else None


def posix(p):      # tar takes the colon of C:/ for a host's name
    p = os.path.abspath(p).replace('\\', '/')
    return '/' + p[0].lower() + p[2:] if os.name == 'nt' else p


def archive(path, files, date):
    with tarfile.open(path, 'w:gz') as t:
        for name, text in files.items():
            i = tarfile.TarInfo('repo-1/' + name)
            i.size, i.mtime, i.mode = len(text), date, 0o755
            t.addfile(i, io.BytesIO(text.encode()))


@unittest.skipUnless(BASH, 'needs bash')
class Unpack(unittest.TestCase):
    def test_dates(self):
        stub = '#!/bin/bash\necho started\n'
        with tempfile.TemporaryDirectory() as t:
            root, script = os.path.join(t, 'my root'), os.path.join(t, 'termux_build.sh')
            with open(os.path.join(ROOT, 'android/termux_build.sh'), 'rb') as f:
                text = f.read().decode()
            block = re.search(r'(?ms)^  # Unpacked over what is there.*?^  rm -rf "\$fresh"\n', text).group(0)
            with open(script, 'w', newline='\n') as f:
                f.write('set -eo pipefail\nfail() { echo "$*"; exit 1; }\nroot=$1 archive=$2\nmkdir -p "$root"\n' + block)

            def run(files, date):
                a = os.path.join(t, 'a.tar.gz')
                archive(a, files, date)
                r = subprocess.run([BASH, script, posix(root), posix(a)], capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertFalse(os.path.exists(os.path.join(root, '.source-new')))

            old = time.time() - 9e6
            run({'android/termux_build.sh': stub, 'project/a b.c': 'one', 'project/c.c': 'two'}, old)
            built = time.time() - 5000                       # the game was built here
            for n in ('project/a b.c', 'project/c.c'):
                os.utime(os.path.join(root, n), (built - 100, built - 100))
            os.makedirs(os.path.join(root, 'port'))
            with open(os.path.join(root, 'port/done'), 'w') as f:
                f.write('x')
            # the release is made before that build, and changes one file
            run({'android/termux_build.sh': stub, 'project/a b.c': 'one', 'project/c.c': 'TWO', 'project/new.c': 'n'}, built - 900)
            m = lambda n: os.path.getmtime(os.path.join(root, n))
            self.assertAlmostEqual(m('project/a b.c'), built - 100, delta=2)
            self.assertGreater(m('project/c.c'), built)
            self.assertGreater(m('project/new.c'), built)
            with open(os.path.join(root, 'project/c.c')) as f:
                self.assertEqual(f.read(), 'TWO')
            self.assertTrue(os.path.isfile(os.path.join(root, 'port/done')))


if __name__ == '__main__':
    unittest.main()
