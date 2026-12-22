package io.github.timboat.desrecomp;

import android.content.Context;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.HashMap;
import java.util.Iterator;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** The first screen's "Graphics driver" on Adreno devices: the player's own Vulkan driver (Mesa's Turnip, for
 *  instance) instead of the device's (NOTES fix 365). Off by default, and no driver comes with the app. This side
 *  takes the package the player picks, checks it (DriverPackage) and keeps it in private storage, the only place
 *  Android lets an app load code from; android/gpu_driver.cpp loads it, falls back to the system's, and keeps
 *  state.txt (gpu_driver_rules.h). Under getFilesDir()/gpu_driver: driver/ (the unpacked package), hooks/
 *  (libadrenotools' two hook libraries, which must be files on their own: the APK's are loaded in place), state.txt. */
final class GpuDriver {
    static final String KEY = "DES_GPU_DRIVER", CUSTOM = "custom";
    static final int PICK = 4712;
    private static final int FIRST_BAD_API = 37;   // as kFirstBadApi in gpu_driver_rules.h
    private static final String LIBS = "lib/arm64-v8a/";
    private static final String[] HOOKS = { "libhook_impl.so", "libmain_hook.so" };

    private static boolean sBusy, sFresh;       // main thread only
    private static String sNote;
    /** Called on the main thread when an import ends (the screen may be another one than the one that started it). */
    static Runnable sOnChange;

    private static File dir(Context c) { return new File(c.getFilesDir(), "gpu_driver"); }

    /** The Adreno kernel driver's device file: there on every Adreno device and on no other. */
    static boolean adreno() { return new File("/dev/kgsl-3d0").exists(); }

    /** Why a custom driver cannot be used on this Adreno device at all; null when it can. */
    static String blocked(Context c) {
        if (Build.VERSION.SDK_INT >= FIRST_BAD_API) return "A custom one cannot be loaded on Android 17 or newer.";
        try (ZipFile apk = new ZipFile(c.getApplicationInfo().sourceDir)) {
            if (apk.getEntry(LIBS + "libadrenotools.so") != null) return null;
        } catch (IOException e) { /* the same answer */ }
        return "This app was built without the parts that load a custom one.";
    }

    /** The installed driver's name and version; null without one. */
    static String installed(Context c) {
        Map<String, String> m = LauncherActivity.readIni(new File(dir(c), "driver/" + DriverPackage.INFO));
        String lib = m.get("library");
        if (lib == null || !new File(dir(c), "driver/" + lib).isFile()) return null;
        String v = m.get("version");
        return m.get("name") + (v == null || v.isEmpty() ? "" : " " + v);
    }

    /** What went wrong at the last start with the custom driver; null when nothing did. */
    static String lastFailure(Context c) {
        String s = "";
        try (BufferedReader r = new BufferedReader(new FileReader(new File(dir(c), "state.txt")))) {
            String line = r.readLine();
            if (line != null) s = line;
        } catch (IOException e) { return null; }
        if (s.startsWith("starting")) return "The last start with the custom graphics driver did not get as far as the picture.";
        if (s.startsWith("failed")) return "The custom graphics driver was not used" + s.substring("failed".length()) + ".";
        return null;
    }

    /** The player chose Custom (again): the next start tries it, whatever happened before. */
    static void allow(Context c) { new File(dir(c), "state.txt").delete(); }

    static boolean busy() { return sBusy; }
    /** The last import's result in words, or null. */
    static String note() { return sBusy ? "Checking the graphics driver package." : sNote; }
    static void note(String s) { sNote = s; }
    /** True once after an import that worked: the choice goes to Custom. */
    static boolean takeFresh() { boolean f = sFresh; sFresh = false; return f; }

    /** From the file picker: checks and installs the package on a thread of its own. */
    static void importFrom(Context any, Uri uri) {
        if (sBusy || uri == null) return;
        final Context c = any.getApplicationContext();
        sBusy = true;
        sNote = null;
        if (sOnChange != null) sOnChange.run();
        new Thread(() -> {
            String err = null, name = null;
            try { name = install(c, uri); }
            catch (DriverPackage.Bad e) { err = "That file is not a graphics driver this app can use: " + e.getMessage() + "."; }
            catch (Exception e) {
                Log.w("DeS", "graphics driver import", e);
                err = "The graphics driver could not be installed: " + e.getMessage();
            }
            final String failed = err, done = name;
            new Handler(Looper.getMainLooper()).post(() -> {
                sBusy = false;
                sFresh = failed == null;
                sNote = failed != null ? failed : "Installed: " + done + ".";
                if (sOnChange != null) sOnChange.run();
            });
        }, "gpu-driver-import").start();
    }

    private static String install(Context c, Uri uri) throws IOException {
        final File base = dir(c), fresh = new File(base, "new"), now = new File(base, "driver"), old = new File(base, "old");
        final File zip = new File(c.getCacheDir(), "gpu_driver.zip");
        try {
            try (InputStream in = c.getContentResolver().openInputStream(uri); OutputStream out = new FileOutputStream(zip)) {
                if (in == null) throw new IOException("the file cannot be read");
                byte[] b = new byte[1 << 16];
                long n = 0;
                for (int r; (r = in.read(b)) > 0; ) {
                    if ((n += r) > DriverPackage.MAX_BYTES) throw new DriverPackage.Bad("it is too large for a driver");
                    out.write(b, 0, r);
                }
            }
            remove(fresh);
            if (!fresh.mkdirs()) throw new IOException("cannot make " + fresh);
            DriverPackage p = DriverPackage.unpack(zip, fresh, GpuDriver::readMeta, Build.VERSION.SDK_INT);
            // Whole and good: in the old one's place
            remove(old);
            if (now.exists() && !now.renameTo(old)) throw new IOException("cannot replace the installed driver");
            if (!fresh.renameTo(now)) { old.renameTo(now); throw new IOException("cannot install the driver"); }
            remove(old);
            allow(c);
            Log.i("DeS", "graphics driver installed: " + p.name + " " + p.version + " (" + p.library + ")");
            return (p.name + " " + p.version).trim();
        } finally {
            zip.delete();
            remove(fresh);
        }
    }

    private static Map<String, String> readMeta(String json) throws Exception {
        JSONObject o = new JSONObject(json);
        Map<String, String> m = new HashMap<>();
        for (Iterator<String> it = o.keys(); it.hasNext(); ) { String k = it.next(); m.put(k, o.optString(k)); }
        return m;
    }

    /** One of this class's own folders: files only, no folders in it. */
    private static void remove(File d) {
        File[] in = d.listFiles();
        if (in != null) for (File f : in) f.delete();
        d.delete();
    }

    /** Before the game's library runs: with Custom chosen, the hook libraries out of the APK into hooks/. When that
     *  fails gpu_driver.cpp finds them missing, says so and uses the system's driver. */
    static void prepare(Context c) {
        try {
            File ext = c.getExternalFilesDir(null);
            String v = LauncherActivity.readIni(new File(ext, "launcher.ini")).get(KEY);
            Map<String, String> des = LauncherActivity.readIni(new File(ext, "des.ini"));
            if (des.containsKey(KEY)) v = des.get(KEY);
            if (!CUSTOM.equals(v) || !adreno() || Build.VERSION.SDK_INT >= FIRST_BAD_API) return;
            File to = new File(dir(c), "hooks");
            remove(to);        // always this APK's own
            if (!to.mkdirs()) throw new IOException("cannot make " + to);
            try (ZipFile apk = new ZipFile(c.getApplicationInfo().sourceDir)) {
                for (String n : HOOKS) {
                    ZipEntry e = apk.getEntry(LIBS + n);
                    if (e == null) throw new IOException("no " + n + " in the APK");
                    File f = new File(to, n), tmp = new File(to, n + ".tmp");
                    try (InputStream in = apk.getInputStream(e); OutputStream out = new FileOutputStream(tmp)) {
                        byte[] b = new byte[1 << 16];
                        for (int r; (r = in.read(b)) > 0; ) out.write(b, 0, r);
                    }
                    if (!tmp.setReadOnly() || !tmp.renameTo(f)) throw new IOException("cannot write " + f);
                }
            }
        } catch (Exception e) { Log.w("DeS", "graphics driver: the hook libraries", e); }
    }

    private GpuDriver() {}
}
