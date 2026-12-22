package io.github.timboat.desrecomp;

import android.os.Bundle;
import android.view.Display;
import android.view.ViewGroup;
import android.view.WindowManager;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;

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

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        sStarted = true;
        super.onCreate(savedInstanceState);
        // A game: the screen stays on while it is in front (no lock in the middle of a fight or a test run).
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (mLayout != null && !mBrokenLibraries)
            mLayout.addView(new TouchControls(this),
                    new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        applyDisplayRate();
    }

    /** The display mode of 120 Hz (same resolution) for this window only, when the panel has one: a 30 fps game
     *  whose frame runs late is then on screen at the next 1/120 s instead of the next 1/60 s (a 40 ms frame at 41.7
     *  ms, not 50; NOTES fix 222). DES_DISPLAY_HZ=<n> in files/des.ini or the launcher screen's launcher.ini asks for
     *  another rate, 0 for the system's own choice. */
    private void applyDisplayRate() {
        float want = 120f;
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
                        if (line.startsWith("DES_DISPLAY_HZ=")) want = Float.parseFloat(line.substring(15).trim());
                    }
                }
            }
        } catch (Exception e) { return; }
        if (want <= 0f) return;
        Display d = getWindowManager().getDefaultDisplay();
        Display.Mode cur = d.getMode(), best = null;
        for (Display.Mode m : d.getSupportedModes()) {
            if (m.getPhysicalWidth() != cur.getPhysicalWidth() || m.getPhysicalHeight() != cur.getPhysicalHeight()) continue;
            if (Math.abs(m.getRefreshRate() - want) < 1.0f) best = m;
        }
        if (best == null) return;
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.preferredDisplayModeId = best.getModeId();
        getWindow().setAttributes(lp);
    }
}
