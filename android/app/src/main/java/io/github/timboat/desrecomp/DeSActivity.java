package io.github.timboat.desrecomp;

import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageInfo;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.view.Display;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.RelativeLayout;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.InputStream;
import java.io.OutputStream;

import org.libsdl.app.SDL;
import org.libsdl.app.SDLActivity;

/** SDL's activity (it loads libSDL2.so and libmain.so and runs SDL_main, android/android_main.cpp, on its
 *  own thread) with the on-screen controls (TouchControls) laid over SDL's surface. */
public class DeSActivity extends SDLActivity {
    /** Set once the game has been started in this process: it cannot be started again (LauncherActivity). */
    static volatile boolean sStarted;

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }

    /** The shell APK's libmain.so in private storage (GameLibrary); null with a bundled one. */
    private String mOwnMain;

    @Override
    public void loadLibraries() {
        GpuDriver.prepare(this);   // nothing unless a custom graphics driver is chosen
        if (GameLibrary.isBundled(this)) { super.loadLibraries(); return; }
        File dir = GameLibrary.install(this);
        SDL.loadLibrary("SDL2", this);
        // By path and before libmain.so, whose NEEDED entry then finds it already loaded.
        File cxx = new File(dir, GameLibrary.CXX);
        if (cxx.isFile()) System.load(cxx.getPath());
        mOwnMain = new File(dir, GameLibrary.MAIN).getPath();
        System.load(mOwnMain);
    }

    /** SDL runs SDL_main from the file named here, by default the one in the APK. */
    @Override
    protected String getMainSharedObject() {
        return mOwnMain != null ? mOwnMain : super.getMainSharedObject();
    }

    /** "Performance recording" is on (DES_PERF_REC=1 in launcher.ini / des.ini): the recorder in libmain.so runs, this
     *  side adds the chord and the MARK button, the thermal and battery readings, and the run's device info. False again
     *  once the recording has ended. */
    static volatile boolean sPerfRec;
    /** DES_MODMENU is on: the touch controls get a MOD button. */
    static volatile boolean sModMenu;
    /** The game's Settings menu is there (DES_SETTINGS_MENU is not 0): the touch controls get a MENU button. */
    static volatile boolean sSettingsMenu;
    /** DES_TOUCH=1: the touch controls stay on the screen with a controller connected. */
    static volatile boolean sTouchAlways;
    /** Returns 0 before the recorder starts, 1 while it runs, 2 when it was stopped, 3 when it could not write its files. */
    static native int nativePerfEnv(int status, float headroom, int battC10, int battPct, int plugged, int lowMem, int availMb);
    static native void nativePerfMark(int src);   // 1 chord, 2 touch button
    static native void nativePerfStop();
    static native void nativePerfFront(boolean front);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        sStarted = true;
        sInstance = this;
        sPerfRec = readIniValue("DES_PERF_REC", "").startsWith("1");
        final String mm = readIniValue("DES_MODMENU", "");
        sModMenu = !mm.isEmpty() && !mm.equals("0") && !readIniValue("DES_BOSS_RUSH", "").equals("1");
        sSettingsMenu = !readIniValue("DES_SETTINGS_MENU", "1").equals("0");
        sTouchAlways = readIniValue("DES_TOUCH", "").equals("1");
        if (sModMenu) installFont();
        super.onCreate(savedInstanceState);
        // A game: the screen stays on while it is in front (no lock in the middle of a fight or a test run).
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (mLayout != null && !mBrokenLibraries)
            mLayout.addView(mTouch = new TouchControls(this),
                    new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        applyDisplayRate();
        if (sPerfRec) startPerfRecording();
    }

    private TouchControls mTouch;

    /** The mod menu's font, from the APK to files/fonts/modmenu, where ds_modmenu.cpp looks (it has a plainer one built in). */
    private void installFont() {
        try {
            File out = new File(getExternalFilesDir(null), "fonts/modmenu/Oswald-Variable.ttf");
            if (out.isFile() && out.length() > 0) return;
            out.getParentFile().mkdirs();
            File tmp = new File(out.getPath() + ".part");
            try (InputStream in = getAssets().open("modmenu/Oswald-Variable.ttf"); OutputStream o = new FileOutputStream(tmp)) {
                byte[] b = new byte[65536];
                for (int n; (n = in.read(b)) > 0; ) o.write(b, 0, n);
            }
            if (!tmp.renameTo(out)) tmp.delete();
        } catch (Exception e) { /* the built-in font */ }
    }

    /** The last value of KEY in launcher.ini, then des.ini (which wins), as android_main.cpp reads them. */
    private String readIniValue(String key, String def) {
        final File dir = getExternalFilesDir(null);
        String val = def;
        for (String name : new String[] { "launcher.ini", "des.ini" }) {
            final String v = dir == null ? null : LauncherActivity.readIni(new File(dir, name)).get(key);
            if (v != null) val = v;
        }
        return val;
    }

    // ---- the performance recorder's Java side ----

    private final Handler mUi = new Handler(Looper.getMainLooper());
    private TextView mFlash;
    private int mMarkCount;
    private boolean mL3, mR3, mChordPending, mChordFired;

    private final Runnable mChord = new Runnable() {
        @Override public void run() {
            mChordPending = false;
            if (mL3 && mR3) { mChordFired = true; perfMark(1); }
        }
    };

    /** The mark (the chord or the button) held for 3 seconds ends the recording. */
    private final Runnable mStop = new Runnable() {
        @Override public void run() {
            if (mPerfState != 1) return;   // not recording yet
            try { nativePerfStop(); } catch (Throwable t) { return; }
            perfState(2);
        }
    };

    static void perfHold(boolean down) {
        DeSActivity a = sInstance;
        if (a == null) return;
        a.mUi.removeCallbacks(a.mStop);
        if (down && sPerfRec) a.mUi.postDelayed(a.mStop, 3000);
    }

    private int mPerfState;

    /** What the recorder says about itself, shown once each. */
    private void perfState(int s) {
        if (s == mPerfState || mPerfState >= 2) return;
        mPerfState = s;
        if (s == 1) say("Recording. L3 + R3 (or MARK) marks a stutter. Hold for 3 seconds to stop.", 6000);
        else if (s == 2) say("Recording stopped. To share it, close the app and open it again.", 6000);
        else if (s == 3) say("The recording could not be written.", 6000);
        if (s < 2) return;
        sPerfRec = false;
        mUi.removeCallbacks(mEnvPoll);
        if (mTouch != null) mTouch.removeMark();
    }

    private void say(String text, int ms) {
        if (mFlash == null) return;
        mFlash.setText(text);
        mFlash.setVisibility(android.view.View.VISIBLE);
        mUi.removeCallbacks(mHideFlash);
        mUi.postDelayed(mHideFlash, ms);
    }

    // Out of sight the recorder writes what it has and rests; the time until the next frame is not a stutter.
    @Override
    protected void onStart() {
        super.onStart();
        if (!sPerfRec) return;
        try { nativePerfFront(true); } catch (Throwable t) { /* no recorder in this library */ }
        mUi.removeCallbacks(mEnvPoll);
        mUi.post(mEnvPoll);
    }

    @Override
    protected void onStop() {
        super.onStop();
        if (!sPerfRec) return;
        perfHold(false);
        mL3 = mR3 = false;
        mUi.removeCallbacks(mEnvPoll);
        try { nativePerfFront(false); } catch (Throwable t) { /* as above */ }
    }

    private final Runnable mEnvPoll = new Runnable() {
        @Override public void run() {
            try {
                PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
                int status = Build.VERSION.SDK_INT >= 29 ? pm.getCurrentThermalStatus() : -1;
                float head = Build.VERSION.SDK_INT >= 30 ? pm.getThermalHeadroom(10) : -1f;
                if (Float.isNaN(head)) head = -1f;
                Intent b = registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
                int temp = b == null ? -1000 : b.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1000);
                int level = b == null ? -1 : b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
                int plugged = b == null ? -1 : b.getIntExtra(BatteryManager.EXTRA_PLUGGED, -1);
                ActivityManager am = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
                ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
                am.getMemoryInfo(mi);
                perfState(nativePerfEnv(status, head, temp, level, plugged, mi.lowMemory ? 1 : 0, (int) (mi.availMem >> 20)));
            } catch (UnsatisfiedLinkError e) {   // an older libmain.so without the recorder
                say("No recorder in this game build: build the game again", 5000);
                return;
            } catch (Throwable t) { return; }
            if (sPerfRec) mUi.postDelayed(this, 1000);
        }
    };

    private void startPerfRecording() {
        try {
            File dir = getExternalFilesDir(null);
            PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
            Display d = getWindowManager().getDefaultDisplay();
            Display.Mode m = d.getMode();
            StringBuilder rates = new StringBuilder();
            for (Display.Mode x : d.getSupportedModes())
                if (x.getPhysicalWidth() == m.getPhysicalWidth()) rates.append(String.format(" %.0f", x.getRefreshRate()));
            try (FileWriter w = new FileWriter(new File(dir, "perf_info_java.txt"))) {
                w.write("package: " + getPackageName() + "\n");
                w.write("versionName: " + pi.versionName + "  versionCode: " + (Build.VERSION.SDK_INT >= 28 ? pi.getLongVersionCode() : pi.versionCode) + "\n");
                w.write("lastUpdateTime: " + pi.lastUpdateTime + "\n");
                w.write("device: " + Build.MANUFACTURER + " " + Build.MODEL + " (" + Build.DEVICE + ")\n");
                w.write("android: " + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ") build " + Build.DISPLAY + "\n");
                if (Build.VERSION.SDK_INT >= 31) w.write("soc: " + Build.SOC_MANUFACTURER + " " + Build.SOC_MODEL + "\n");
                w.write("display: " + m.getPhysicalWidth() + "x" + m.getPhysicalHeight() + " at " + String.format("%.1f", m.getRefreshRate())
                        + " Hz; modes at this size (Hz):" + rates + "\n");
                android.util.DisplayMetrics dm = new android.util.DisplayMetrics();
                d.getRealMetrics(dm);
                w.write("window: " + dm.widthPixels + "x" + dm.heightPixels + " density " + dm.densityDpi + "\n");
                ActivityManager am = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
                ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
                am.getMemoryInfo(mi);
                w.write("ram_total_mb: " + (mi.totalMem >> 20) + "\n");
            }
        } catch (Throwable t) { /* the run info is then without the Java part */ }
        mFlash = new TextView(this);
        mFlash.setTextColor(Color.WHITE);
        mFlash.setBackgroundColor(0xB0A02020);
        mFlash.setTypeface(Typeface.DEFAULT_BOLD);
        mFlash.setTextSize(16f);
        mFlash.setPadding(40, 14, 40, 14);
        mFlash.setGravity(Gravity.CENTER);
        mFlash.setVisibility(android.view.View.GONE);
        if (mLayout != null && !mBrokenLibraries) {
            RelativeLayout.LayoutParams lp = new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.addRule(RelativeLayout.ALIGN_PARENT_TOP);
            lp.addRule(RelativeLayout.CENTER_HORIZONTAL);
            lp.topMargin = getResources().getDisplayMetrics().heightPixels / 9;   // under SELECT and START
            mLayout.addView(mFlash, lp);
        }
    }

    /** A mark: the player saw a stutter. src 1 = the controller chord, 2 = the touch button. Shows "MARK n" for a second. */
    static void perfMark(int src) {
        DeSActivity a = sInstance;
        if (a == null || !sPerfRec || a.mPerfState != 1) return;   // before "Recording" shows, the native side takes no mark either
        a.mUi.post(a::doMark);
        try { nativePerfMark(src); } catch (Throwable t) { /* no recorder in this library */ }
    }

    private static DeSActivity sInstance;

    private void doMark() {
        mMarkCount++;
        say("MARK " + mMarkCount, 1000);
    }

    private final Runnable mHideFlash = new Runnable() { @Override public void run() { if (mFlash != null) mFlash.setVisibility(android.view.View.GONE); } };

    /** L3 + R3 held for 0.3 s is a mark, for 3 s the end of the recording (SELECT + L3 is the mod menu's chord, so not that). The keys still reach the game. */
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (sPerfRec) {
            final int k = e.getKeyCode();
            if (k == KeyEvent.KEYCODE_BUTTON_THUMBL || k == KeyEvent.KEYCODE_BUTTON_THUMBR) {
                final boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
                if (k == KeyEvent.KEYCODE_BUTTON_THUMBL) mL3 = down; else mR3 = down;
                if (mL3 && mR3) {
                    if (!mChordPending && !mChordFired) { mChordPending = true; mUi.postDelayed(mChord, 300); perfHold(true); }
                } else {
                    mUi.removeCallbacks(mChord);
                    if (mChordPending || mChordFired) perfHold(false);
                    mChordPending = false;
                    if (!mL3 && !mR3) mChordFired = false;
                }
            }
        }
        return super.dispatchKeyEvent(e);
    }

    /** The display mode of 120 Hz (same resolution) for this window only, when the panel has one: a 30 fps game
     *  whose frame runs late is then on screen at the next 1/120 s instead of the next 1/60 s (a 40 ms frame at 41.7
     *  ms, not 50; NOTES fix 222). DES_DISPLAY_HZ=<n> in files/des.ini or the launcher screen's launcher.ini asks for
     *  another rate, 0 for the system's own choice. A panel without a 120 Hz mode gets its fastest one that every
     *  frame fits a whole number of times (30 fps: 90 or 60, not 144; NOTES fix 434). */
    private void applyDisplayRate() {
        float want = 0f, fps = 30f;
        try {
            File dir = getExternalFilesDir(null);
            // The launcher screen's file first, then des.ini, which wins (as android_main.cpp reads them).
            for (String name : new String[] { "launcher.ini", "des.ini" }) {
                File ini = dir == null ? null : new File(dir, name);
                if (ini == null || !ini.isFile()) continue;
                try (BufferedReader r = new BufferedReader(new FileReader(ini))) {
                    String line;
                    while ((line = r.readLine()) != null) {
                        line = line.trim();
                        if (line.startsWith("DES_DISPLAY_HZ=")) { want = Float.parseFloat(line.substring(15).trim()); if (want <= 0f) want = -1f; }
                        if (line.startsWith("DES_FPS=")) {
                            try { fps = Float.parseFloat(line.substring(8).trim()); } catch (NumberFormatException e) { fps = 0f; /* unlimited */ }
                        }
                    }
                }
            }
        } catch (Exception e) { return; }
        if (want < 0f) return;
        final boolean asked = want > 0f;
        if (!asked) want = 120f;
        Display d = getWindowManager().getDefaultDisplay();
        Display.Mode cur = d.getMode(), best = null;
        for (Display.Mode m : d.getSupportedModes()) {
            if (m.getPhysicalWidth() != cur.getPhysicalWidth() || m.getPhysicalHeight() != cur.getPhysicalHeight()) continue;
            if (Math.abs(m.getRefreshRate() - want) < 1.0f) best = m;
        }
        if (best == null && !asked && fps > 0f)
            for (Display.Mode m : d.getSupportedModes()) {
                if (m.getPhysicalWidth() != cur.getPhysicalWidth() || m.getPhysicalHeight() != cur.getPhysicalHeight()) continue;
                float n = m.getRefreshRate() / fps;
                if (n > 0.99f && Math.abs(n - Math.round(n)) < 0.01f * n && (best == null || m.getRefreshRate() > best.getRefreshRate())) best = m;
            }
        if (best == null) return;
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.preferredDisplayModeId = best.getModeId();
        // For the picture's own hint to the system (rsx_vulkan_backend.c, vk_android_frame_rate): both say the same rate.
        try { android.system.Os.setenv("DES_PANEL_HZ", String.valueOf(Math.round(best.getRefreshRate())), true); }
        catch (android.system.ErrnoException e) { /* the hint stays the frame rate */ }
        getWindow().setAttributes(lp);
    }
}
