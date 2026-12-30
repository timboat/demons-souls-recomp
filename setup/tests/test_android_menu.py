"""The Android first screen's take-over of menu_settings.ini (MenuSettings.java), run on this computer: the class has no
Android parts. Skipped without a JDK."""
import glob, os, shutil, subprocess, sys, tempfile, unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, 'android/app/src/main/java/io/github/timboat/desrecomp/MenuSettings.java')


def jdk(name):
    exe = name + ('.exe' if os.name == 'nt' else '')
    homes = [os.environ.get('JAVA_HOME', '')] + sorted(glob.glob('C:/Program Files/Eclipse Adoptium/jdk*'), reverse=True)
    for h in homes:
        if h and os.path.isfile(os.path.join(h, 'bin', exe)):
            return os.path.join(h, 'bin', exe)
    return shutil.which(name) if sys.platform != 'darwin' else None      # macOS has stand-ins that open a window


MAIN = r'''
package io.github.timboat.desrecomp;
import java.util.*;
public class Check {
    static int bad = 0;
    static void eq(Object got, Object want) { if (!Objects.equals(got, want)) { bad++; System.out.println("got <" + got + ">, want <" + want + ">"); } }
    static final Map<String, List<String>> CHOICES = Map.of("DES_FPS", List.of("30", "40", "60"), "PS3_AA", List.of("", "fxaa", "smaa"),
            "PS3_SHARPEN", List.of("", "0.3", "0.6"), "PS3_ANISO", List.of("", "4", "16"),
            "DES_RES_SCALE", List.of("0.5", "0.6667", "", "1.5", "2"));
    static String[] go(String text, String... own) {
        final Map<String, String> m = new TreeMap<>(Map.of("DES_FPS", "30", "PS3_AA", "", "PS3_SHARPEN", "", "PS3_ANISO", "", "DES_RES_SCALE", ""));
        for (int i = 0; i < own.length; i += 2) m.put(own[i], own[i + 1]);
        String left = MenuSettings.absorb(text, new MenuSettings.Rows() {
            public String get(String var) { return m.get(var); }
            public boolean set(String var, String v) {
                if (v == null || !m.containsKey(var)) return m.containsKey(var);
                if (!CHOICES.get(var).contains(v)) return false;
                m.put(var, v);
                return true;
            }
        });
        return new String[] { left, m.get("DES_FPS") + "," + m.get("PS3_AA") + "," + m.get("PS3_SHARPEN") + "," + m.get("PS3_ANISO"), m.get("DES_RES_SCALE") };
    }
    /** settings_start_cases.txt, the table the game's start rule is tested with too (test_settings_model.cpp). */
    static void table(String file) throws Exception {
        int n = 0;
        for (String row : java.nio.file.Files.readAllLines(java.nio.file.Paths.get(file))) {
            if (row.isEmpty() || row.startsWith("#")) continue;
            final String[] c = row.split("\\|");
            for (int i = 0; i < c.length; i++) c[i] = c[i].trim();
            final String text = "PS3_AA=" + c[0] + "\n", own = c[1].equals("off") ? "" : c[1], taken = c[7].equals("off") ? "" : c[7];
            final String[] r = go(text, "PS3_AA", own);
            eq(row + ": " + r[0], row + ": " + (c[8].equals("=") ? null : ""));
            eq(row + ": " + r[1], row + ": 30," + taken + ",,");
            if (r[0] == null) eq(go(text, "PS3_AA", taken)[0], null);      // and again
            n++;
        }
        eq(n >= 20, true);
    }
    public static void main(String[] a) throws Exception {
        table(a[0]);
        String[] r = go("# c\npid=5\nDES_FPS=60;30\r\nPS3_AA=smaa;fxaa\nPS3_SHARPEN=0.3;\nPS3_ANISO=;16\n", "PS3_AA", "fxaa", "PS3_ANISO", "16");
        eq(r[0], ""); eq(r[1], "60,smaa,0.3,");
        r = go("PS3_AA=smaa;fxaa\n");                                    // changed on the first screen since
        eq(r[0], ""); eq(r[1], "30,,,");
        r = go("PS3_AA=smaa;;direct\n", "PS3_AA", "fxaa");
        eq(r[0], ""); eq(r[1], "30,smaa,,");
        r = go("DES_FPS=60;30;new;40;direct\n");
        eq(r[0], null); eq(r[1], "30,,,");
        String stay = "pid=5\nDES_FPS=60;30;new;\nPS3_SHARPEN=0.45;\nPS3_ANISO=8;\nAUDIO_MUTE=1;\n";
        r = go(stay);
        eq(r[0], null); eq(r[1], "30,,,");
        r = go(stay + "PS3_AA=fxaa;\nPS3_AA=smaa;\n");                   // the last line of a variable counts, both go
        eq(r[0], stay); eq(r[1], "30,smaa,,");
        eq(MenuSettings.pid(stay), 5); eq(MenuSettings.pid("PS3_AA=;\n"), 0);
        eq(MenuSettings.canon("DES_FPS", ""), "30"); eq(MenuSettings.canon("DES_FPS", "unlimited"), "unlimited"); eq(MenuSettings.canon("DES_FPS", "12"), "30");
        eq(MenuSettings.canon("PS3_SHARPEN", "0.30"), "0.3"); eq(MenuSettings.canon("PS3_SHARPEN", "0.5"), "0.50"); eq(MenuSettings.canon("PS3_SHARPEN", "0.004"), "");
        eq(MenuSettings.canon("PS3_ANISO", "16x"), "16"); eq(MenuSettings.canon("PS3_ANISO", "1"), ""); eq(MenuSettings.canon("PS3_AA", "FXAA"), "fxaa");
        for (String[] c : new String[][] { { "", "" }, { "1", "" }, { "720p", "" }, { "junk", "" }, { "0.5", "0.5" }, { "480p", "0.6667" }, { "0.6667", "0.6667" },
                { "1.5", "1.5" }, { "1.25", "1.25" }, { "2x", "2" }, { "1440", "2" }, { "9", "4" } }) eq(MenuSettings.canon("DES_RES_SCALE", c[0]), c[1]);
        for (String v : new String[] { "0.5", "0.6667", "1.5", "2" }) {   // the menu's lines, to and from 1x
            r = go("DES_RES_SCALE=" + v + ";\n"); eq(r[0], ""); eq(r[2], v);
            r = go("DES_RES_SCALE=;" + v + "\n", "DES_RES_SCALE", v); eq(r[0], ""); eq(r[2], "");
        }
        r = go("DES_RES_SCALE=2;;started;\n"); eq(r[0], null); eq(r[2], "");   // on trial: the game decides
        System.exit(bad == 0 ? 0 : 1);
    }
}
'''


@unittest.skipUnless(jdk('javac') and jdk('java'), 'needs a JDK')
class AndroidMenu(unittest.TestCase):
    def test_the_lines_are_taken_over(self):
        with tempfile.TemporaryDirectory() as t:
            main = os.path.join(t, 'Check.java')
            with open(main, 'w', encoding='utf-8') as f:
                f.write(MAIN)
            r = subprocess.run([jdk('javac'), '-encoding', 'UTF-8', '-d', t, SRC, main], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run([jdk('java'), '-cp', t, 'io.github.timboat.desrecomp.Check',
                                os.path.join(ROOT, 'mac/tests/settings_start_cases.txt')], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == '__main__':
    unittest.main()
