package io.github.timboat.desrecomp;

import android.os.Bundle;
import android.view.Display;
import android.view.ViewGroup;
import android.view.WindowManager;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;

import org.libsdl.app.SDLActivity;

/** SDL's activity (it loads libSDL2.so and libmain.so and runs SDL_main, android/android_main.cpp, on its
 *  own thread) with the on-screen controls (TouchControls) laid over SDL's surface. */
public class DeSActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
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
     *  ms, not 50; NOTES fix 222). DES_DISPLAY_HZ=<n> in files/des.ini (the file android_main.cpp reads) asks for
     *  another rate, 0 for the system's own choice. */
    private void applyDisplayRate() {
        float want = 120f;
        try {
            File dir = getExternalFilesDir(null);
            File ini = dir == null ? null : new File(dir, "des.ini");
            if (ini != null && ini.isFile()) {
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
