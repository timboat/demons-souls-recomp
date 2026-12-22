"""A custom graphics driver on Android (docs/NOTES.md fix 365): what the app accepts as a driver package
(DriverPackage.java, run here with a small command line around it when a JDK is there), and that the pinned
libadrenotools, the APK and the release check name the same files.

Run: python -m unittest mac.tests.test_android_gpu_driver   (from the repository root), or from mac/tests.
"""
import json, os, re, shutil, struct, subprocess, tempfile, unittest, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
JAVA = 'android/app/src/main/java/io/github/timboat/desrecomp/'
LIBS = ['libadrenotools.so', 'libhook_impl.so', 'libmain_hook.so']

CLI = r'''package io.github.timboat.desrecomp;
import java.io.File;
import java.util.*;
import java.util.regex.*;
public class Cli {
    public static void main(String[] a) throws Exception {
        for (int i = 0; i + 1 < a.length; i += 2) {
            try {
                DriverPackage p = DriverPackage.unpack(new File(a[i]), new File(a[i + 1]), Cli::meta, 33);
                System.out.println("OK|" + p.library + "|" + p.name + "|" + p.version);
            } catch (DriverPackage.Bad e) { System.out.println("BAD|" + e.getMessage()); }
        }
    }
    // org.json is Android's: a flat object of strings and numbers is enough here
    static Map<String, String> meta(String s) throws Exception {
        if (!s.trim().startsWith("{")) throw new Exception("not JSON");
        Map<String, String> m = new HashMap<>();
        Matcher k = Pattern.compile("\"(\\w+)\"\\s*:\\s*(?:\"([^\"]*)\"|(-?\\d+))").matcher(s);
        while (k.find()) m.put(k.group(1), k.group(2) != null ? k.group(2).replace("\\n", "\n") : k.group(3));
        return m;
    }
}
'''


def read(rel):
    with open(os.path.join(REPO, *rel.split('/')), encoding='utf-8') as f:
        return f.read()


def elf(machine=183, kind=3, cls=2, tail=b'\0HMI\0vk\0'):
    return (b'\x7fELF' + bytes([cls, 1, 1]) + bytes(9) + struct.pack('<HHI', kind, machine, 1)).ljust(64, b'\0') + tail


META = {'schemaVersion': 1, 'name': 'Test driver', 'description': 'd', 'author': 'a', 'packageVersion': '1',
        'vendor': 'Mesa', 'driverVersion': 'Vulkan 1.4.1', 'minApi': 28, 'libraryName': 'vulkan.test.so'}


def meta(**kw):
    m = dict(META, **kw)
    return json.dumps({k: v for k, v in m.items() if v is not None})


def package(files=None, **kw):
    return {'meta.json': meta(**kw), 'vulkan.test.so': elf(), **(files or {})}


CASES = {   # name: (files, or raw bytes, or a list with repeated names; what the answer starts with)
    'good': (package(), 'OK|gpu_driver.vulkan.test.so|Test driver|Vulkan 1.4.1'),
    'good_extras': (package({'README.md': 'x', 'docs/a.txt': 'x', 'libdep.so': elf(tail=b'')}), 'OK|'),
    'min_api_text': (package(minApi='28'), 'OK|'),
    'name_lines': (package(name='A\nlibrary=evil.so'), 'OK|gpu_driver.vulkan.test.so|A library=evil.so|'),
    # The device's own driver has this name and is loaded already: Android's linker would hand that one out
    'device_name': ({'meta.json': meta(libraryName='vulkan.adreno.so'), 'vulkan.adreno.so': elf()}, 'OK|gpu_driver.vulkan.adreno.so|'),
    'own_name_taken': (package({'gpu_driver.vulkan.test.so': elf()}), 'BAD|it holds a library with a name'),
    'not_zip': (b'hello', 'BAD|it is not a .zip'),
    'empty': (b'', 'BAD|it is not a .zip'),
    'no_meta': ({'vulkan.test.so': elf()}, 'BAD|it has no meta.json'),
    'nested_meta': ({'d/meta.json': meta(), 'd/vulkan.test.so': elf()}, 'BAD|its meta.json is inside a folder'),
    'bad_json': ({'meta.json': 'nope', 'vulkan.test.so': elf()}, 'BAD|its meta.json cannot be read'),
    'huge_meta': (package({'meta.json': meta(description='x' * 70000)}), 'BAD|its meta.json is too large'),
    'schema': (package(schemaVersion=2), 'BAD|its meta.json is of a kind'),
    'no_schema': (package(schemaVersion=None), 'BAD|its meta.json is of a kind'),
    'no_name': (package(name=None), 'BAD|its meta.json has no name'),
    'no_library': (package(libraryName=None), 'BAD|its meta.json does not name'),
    'library_path': (package(libraryName='../vulkan.test.so'), 'BAD|its meta.json does not name'),
    'library_missing': (package(libraryName='vulkan.other.so'), 'BAD|it does not hold the library'),
    'no_min_api': (package(minApi=None), 'BAD|its meta.json does not say which Android'),
    'newer_android': (package(minApi=34), 'BAD|it needs a newer Android (API 34, this device has 33)'),
    'dotdot': (package({'../evil.so': elf()}), 'BAD|it holds a file with an unsafe path'),
    'dotdot_inside': (package({'a/../../evil.so': elf()}), 'BAD|it holds a file with an unsafe path'),
    'absolute': (package({'/data/evil.so': elf()}), 'BAD|it holds a file with an unsafe path'),
    'drive': (package({'c:evil.so': elf()}), 'BAD|it holds a file with an unsafe path'),
    'backslash': (package({'a\\evil.so': elf()}), 'BAD|it holds a file with an unsafe path'),
    'hook_name': (package({'libhook_impl.so': elf()}), 'BAD|it holds a library with a name'),
    'many': (package({'f%d' % i: 'x' for i in range(300)}), 'BAD|it holds too many files'),
    'x86': (package({'vulkan.test.so': elf(machine=62)}), 'BAD|vulkan.test.so in it is not a library for 64-bit ARM'),
    'arm32': (package({'vulkan.test.so': elf(machine=40, cls=1)}), 'BAD|vulkan.test.so in it is not a library'),
    'executable': (package({'vulkan.test.so': elf(kind=2)}), 'BAD|vulkan.test.so in it is not a library'),
    'short': (package({'vulkan.test.so': b'\x7fELF'}), 'BAD|vulkan.test.so in it is not a library'),
    'bad_dep': (package({'libdep.so': b'x' * 100}), 'BAD|libdep.so in it is not a library'),
    'linux_mesa': (package({'vulkan.test.so': elf(tail=b'\0vk_icdGetInstanceProcAddr\0')}), 'BAD|its library is not an Android'),
}


def write_zip(path, files):
    if isinstance(files, bytes):
        with open(path, 'wb') as f:
            f.write(files)
        return
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        for n, data in files.items():
            info = zipfile.ZipInfo('x')
            info.filename = n        # as written: ZipInfo() itself turns the system's separator into '/'
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, data)


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'needs a JDK')
class Package(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        t = cls.tmp.name
        with open(os.path.join(t, 'Cli.java'), 'w', encoding='utf-8') as f:
            f.write(CLI)
        subprocess.run([shutil.which('javac'), '-encoding', 'UTF-8', '-nowarn', '-d', os.path.join(t, 'cls'),
                        os.path.join(REPO, *JAVA.split('/'), 'DriverPackage.java'), os.path.join(t, 'Cli.java')], check=True)
        args = []
        for n, (files, _) in CASES.items():
            os.makedirs(os.path.join(t, 'out', n))
            write_zip(os.path.join(t, n + '.zip'), files)
            args += [os.path.join(t, n + '.zip'), os.path.join(t, 'out', n)]
        r = subprocess.run([shutil.which('java'), '-cp', os.path.join(t, 'cls'), 'io.github.timboat.desrecomp.Cli', *args],
                           capture_output=True, encoding='utf-8')
        cls.err, cls.answers = r.stderr, dict(zip(CASES, r.stdout.splitlines()))

    @classmethod
    def tearDownClass(cls):
        for d, _, names in os.walk(cls.tmp.name):   # Windows does not delete read-only files
            for n in names:
                os.chmod(os.path.join(d, n), 0o600)
        cls.tmp.cleanup()

    def test_answers(self):
        self.assertEqual(self.err, '')
        for n, (_, want) in CASES.items():
            with self.subTest(n):
                self.assertTrue(self.answers.get(n, '').startswith(want), f'{n}: {self.answers.get(n)!r}, not {want!r}')

    def test_nothing_outside_and_info_only_when_good(self):
        t = self.tmp.name
        self.assertEqual(sorted(os.listdir(os.path.join(t, 'out'))), sorted(CASES))
        for n, (_, want) in CASES.items():
            self.assertEqual(os.path.isfile(os.path.join(t, 'out', n, 'driver.txt')), want.startswith('OK'), n)
        self.assertEqual(sorted(os.listdir(os.path.join(t, 'out', 'good_extras'))), ['driver.txt', 'gpu_driver.vulkan.test.so', 'libdep.so'])

    def test_info_stays_one_value_a_line(self):
        with open(os.path.join(self.tmp.name, 'out', 'name_lines', 'driver.txt'), encoding='utf-8') as f:
            self.assertEqual(f.read(), 'library=gpu_driver.vulkan.test.so\nname=A library=evil.so\nversion=Vulkan 1.4.1\n')


class Wiring(unittest.TestCase):
    def test_pinned_by_commit_and_checksum(self):
        t = read('android/build_deps.sh')
        for n, size in (('ADT_C', 40), ('LNB_C', 40), ('ADT_SHA', 64), ('LNB_SHA', 64)):
            self.assertRegex(t, r'(?m)^%s=[0-9a-f]{%d}$' % (n, size))
        self.assertIn('github.com/bylaws/libadrenotools/archive/$ADT_C.tar.gz $ADT_SHA', t)
        self.assertIn('github.com/bylaws/liblinkernsbypass/archive/$LNB_C.tar.gz $LNB_SHA', t)

    def test_the_same_libraries_everywhere(self):
        apk, yml = read('android/build_apk.sh'), read('.github/workflows/release.yml')
        self.assertIn('ADT="%s"' % ' '.join(LIBS), apk)
        self.assertIn("libSDL2.so %s)" % ' '.join(LIBS), yml)
        java, cpp = read(JAVA + 'GpuDriver.java'), read('android/gpu_driver.cpp')
        for n in LIBS:
            self.assertIn('"%s"' % n, java)
            self.assertIn(n, cpp)

    def test_java_and_cpp_agree(self):
        java, rules = read(JAVA + 'GpuDriver.java'), read('android/gpu_driver_rules.h')
        self.assertEqual(re.search(r'FIRST_BAD_API = (\d+)', java).group(1), re.search(r'kFirstBadApi = (\d+)', rules).group(1))
        self.assertIn('KEY = "DES_GPU_DRIVER", CUSTOM = "custom"', java)
        self.assertIn('getenv("DES_GPU_DRIVER")', read('android/gpu_driver.cpp'))

    def test_shown_means_presented(self):
        # The game's flips are counted on a lost device too: the verdict needs the backend's own count as well
        t = read('android/gpu_driver.cpp')
        self.assertRegex(t, r'ppu_boot_frames_presented\(\) < gpu_driver::kFramesOk \|\|\s+rsx_vulkan_backend_custom_shown\(\) < gpu_driver::kFramesOk')
        self.assertIn('unsigned rsx_vulkan_backend_custom_shown(void)', read('patches/ps3recomp-local.patch'))

    def test_loaded_only_when_chosen(self):
        # Loading it runs code that crashes on Android 17: never linked, never in the libraries SDL loads at the start
        self.assertNotIn('adrenotools', read('project/CMakeLists.txt'))
        self.assertNotIn('adrenotools', read(JAVA + 'DeSActivity.java'))

    def test_licences(self):
        for n in ('libadrenotools', 'liblinkernsbypass'):
            t = read('docs/third_party/%s-LICENSE.txt' % n)
            self.assertIn('BSD 2-Clause License', t)
            self.assertIn('Copyright (c) 2021, Billy Laws', t)
            self.assertIn(n, read('docs/CREDITS.md'))
        self.assertIn('docs/third_party', read('android/app/build.gradle'))


if __name__ == '__main__':
    unittest.main()
