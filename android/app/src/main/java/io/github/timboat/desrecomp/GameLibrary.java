package io.github.timboat.desrecomp;

import android.content.Context;
import android.os.Build;
import android.os.Environment;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.ZipFile;

/** The "shell" APK (android/build_apk.sh shell) holds no game library: libmain.so is built from the player's
 *  own disc and put in shared storage. This finds it there and copies it into the app's private storage,
 *  from where it is loaded. A normal APK has libmain.so inside and none of this runs. */
final class GameLibrary {
    /** Read in this order; libc++_shared.so only when the library's compiler linked it (Termux does). */
    static final String CXX = "libc++_shared.so", MAIN = "libmain.so";
    /** android/library_version of the source the library was built from (termux_build.sh puts it there). */
    static final String VERSION = "library_version";

    /** Beside the app's files (adb can write there, other apps cannot on Android 11+) ... */
    static File ownDir(Context c) {
        File ext = c.getExternalFilesDir(null);
        return ext == null ? null : new File(ext, "lib");
    }

    /** ... or in a folder any app can write (Termux), which needs "All files access" to read. */
    static File sharedDir() {
        return new File(Environment.getExternalStorageDirectory(), "DemonsSoulsRecomp/lib");
    }

    /** The game files: the app's own folder (adb push), else the ones android/termux_build.sh put in shared
     *  storage (android_main.cpp looks in the same order). */
    static File gameDir(Context c) {
        final String eboot = "PS3_GAME/USRDIR/EBOOT.elf";
        File own = new File(c.getExternalFilesDir(null), "game");
        if (new File(own, eboot).isFile()) return own;
        File shared = new File(Environment.getExternalStorageDirectory(), "DemonsSoulsRecomp/game");
        // Without "All files access" Android still says such a file is there, but the game could not read it.
        return canReadShared() && new File(shared, eboot).isFile() ? shared : own;
    }

    /** Whether there is a library to run: inside the APK, in private storage already, or one to copy. */
    static boolean haveLibrary(Context c) {
        if (isBundled(c) || new File(c.getFilesDir(), "lib/" + MAIN).isFile()) return true;
        File own = ownDir(c);
        return (own != null && new File(own, MAIN).isFile()) || (canReadShared() && new File(sharedDir(), MAIN).isFile());
    }

    /** Where the library comes from: a folder to copy it out of, else the private copy. */
    private static File source(Context c) {
        File own = ownDir(c);
        if (own != null && new File(own, MAIN).isFile()) return own;
        if (canReadShared() && new File(sharedDir(), MAIN).isFile()) return sharedDir();
        return new File(c.getFilesDir(), "lib");
    }

    /** A library built elsewhere from an older source than this app: it plays, without what is new since. */
    static boolean isOld(Context c) {
        if (isBundled(c) || !haveLibrary(c)) return false;
        try (BufferedReader r = new BufferedReader(new FileReader(new File(source(c), VERSION)))) {
            return Integer.parseInt(r.readLine().trim()) < BuildConfig.LIBRARY;
        } catch (IOException | RuntimeException e) {
            return true;   // the first releases wrote no such file
        }
    }

    static boolean canReadShared() {
        return Build.VERSION.SDK_INT >= 30 && Environment.isExternalStorageManager();
    }

    static boolean isBundled(Context c) {
        try (ZipFile apk = new ZipFile(c.getApplicationInfo().sourceDir)) {
            return apk.getEntry("lib/arm64-v8a/" + MAIN) != null;
        } catch (IOException e) {
            return true;   // not expected; let SDL's own loading report what is wrong
        }
    }

    /** Brings the private copy up to date and returns its folder; libmain.so is in it afterwards. */
    static File install(Context c) {
        File to = new File(c.getFilesDir(), "lib");
        File from = source(c);
        if (!from.equals(to)) {
            try {
                if (!to.isDirectory() && !to.mkdirs()) throw new IOException("cannot make " + to);
                for (String name : new String[] { CXX, VERSION, MAIN }) copy(new File(from, name), new File(to, name));
            } catch (IOException e) {
                throw new UnsatisfiedLinkError("Copying the game library from " + from + " failed: " + e.getMessage());
            }
        }
        if (!new File(to, MAIN).isFile())
            throw new UnsatisfiedLinkError("No game library yet. This app holds no game code: put " + MAIN
                    + " (built from your own disc) into " + ownDir(c) + " or " + sharedDir()
                    + (canReadShared() ? "." : " (for the second, allow this app \"All files access\")."));
        return to;
    }

    /** Copies when the source differs in size or time from the copy; a source that is gone removes the copy. */
    private static void copy(File from, File to) throws IOException {
        if (!from.isFile()) {
            if (to.exists() && !to.delete()) throw new IOException("cannot remove " + to);
            return;
        }
        if (to.isFile() && to.length() == from.length() && to.lastModified() == from.lastModified()) return;
        long time = from.lastModified();
        File tmp = new File(to.getPath() + ".tmp");
        tmp.delete();
        try (InputStream in = new FileInputStream(from); OutputStream out = new FileOutputStream(tmp)) {
            byte[] buf = new byte[1 << 20];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        }
        if (!tmp.setReadOnly() || !tmp.setLastModified(time) || !tmp.renameTo(to))
            throw new IOException("cannot write " + to);
        Log.i("DeS", "game library: copied " + from + " (" + to.length() + " bytes)");
    }
}
