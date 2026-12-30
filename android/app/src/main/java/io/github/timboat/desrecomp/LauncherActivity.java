package io.github.timboat.desrecomp;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.os.Bundle;
import android.provider.Settings;
import android.os.Environment;
import android.os.Build;
import android.net.Uri;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.FileWriter;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The first screen: the choices the desktop launchers offer that make sense on a phone or a handheld (the game
 * mode, the frame rate, a few picture filters, the graphics driver on Adreno), then Play. The choices are kept in
 * files/launcher.ini, KEY=VALUE lines that android_main.cpp applies before files/des.ini -- so a des.ini still
 * overrides any of them, and the screen says so when it does. Drawn by hand like TouchControls (no layout files); a
 * D-pad or stick moves, A or Enter chooses, Start plays; touch works on every choice.
 *
 * The game cannot be started twice in one process (SDL's native side), so once DeSActivity runs this screen
 * hands over to it at once. To change a choice, close the game from the recent-apps list and open it again.
 */
public class LauncherActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (DeSActivity.sStarted) { play(); return; }
        // The whole screen, under the system bars and into a cutout's edge, with the bars hidden.
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS);
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(lp);
        // The shell APK with no game yet: the guided first run (SetupScreen), until the library is there.
        if (!GameLibrary.isBundled(this) && !(new File(GameLibrary.gameDir(this), "PS3_GAME/USRDIR/EBOOT.elf").isFile()
                && GameLibrary.haveLibrary(this))) {
            setup = new SetupScreen(this);
            setContentView(setup);
            setup.requestFocus();
        } else setContentView(new Screen(this));
        hideBars();
    }

    private SetupScreen setup;
    private Runnable driverListener;   // GpuDriver.sOnChange while it is this screen's
    private Runnable shareListener;    // PerfShare.onChange, the same

    @Override
    protected void onDestroy() {
        if (driverListener != null && GpuDriver.sOnChange == driverListener) GpuDriver.sOnChange = null;
        if (shareListener != null && PerfShare.onChange == shareListener) PerfShare.onChange = null;
        super.onDestroy();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == SetupScreen.PICK && setup != null)
            setup.picked(result == RESULT_OK && data != null ? data.getData() : null);
        if (request == GpuDriver.PICK && result == RESULT_OK && data != null) GpuDriver.importFrom(this, data.getData());
    }

    private void hideBars() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideBars();
    }

    /** Back from the system's "All files access" page: the screen looks again. */
    @Override
    protected void onRestart() {
        super.onRestart();
        if (!DeSActivity.sStarted) recreate();
    }

    void play() {
        startActivity(new Intent(this, DeSActivity.class));
        finish();
    }

    /** One row of the screen: a setting and its choices. A choice's value "" writes no line (the game's default). */
    static final class Opt {
        final String title, key;
        final String[] labels, values, hints;
        final boolean[] off;          // a choice that cannot be taken now (boss rush without its files)
        int sel;
        int action = -1, kept;        // a chip that is a button, not a choice; the choice it leaves as it is
        int choice() { return sel == action ? kept : sel; }
        final RectF[] chip;
        Opt(String title, String key, String[] labels, String[] values, String[] hints) {
            this.title = title; this.key = key; this.labels = labels; this.values = values; this.hints = hints;
            off = new boolean[labels.length];
            chip = new RectF[labels.length];
            for (int i = 0; i < chip.length; i++) chip[i] = new RectF();
            sel = Math.max(0, java.util.Arrays.asList(values).indexOf(""));   // the default need not be the first (Resolution)
        }
    }

    static Map<String, String> readIni(File f) {
        Map<String, String> m = new HashMap<>();
        if (f == null || !f.isFile()) return m;
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            String line;
            while ((line = r.readLine()) != null) {
                line = line.trim();
                int eq = line.indexOf('=');
                if (line.isEmpty() || line.startsWith("#") || eq <= 0) continue;
                m.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
            }
        } catch (Exception e) { /* an unreadable file is an empty one */ }
        return m;
    }

    final class Screen extends View {
        // Bone on near-black with one muted gold: the game's own menu colours, nothing brighter.
        static final int BG = 0xFF0A0B0D, INK = 0xFFD9D3C5, DIM = 0xFF8A857A, GOLD = 0xFFC9A961, LINE = 0xFF34322D,
                WARN = 0xFFD08A5A;

        private final List<Opt> opts = new ArrayList<>();
        private final File dir;
        private final boolean haveGame, haveBossRush;
        private final boolean haveLib, needAccess;   // the shell APK (GameLibrary): no game code of its own
        private final List<String> overridden = new ArrayList<>();
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Typeface serif = Typeface.create(Typeface.SERIF, Typeface.NORMAL);
        private final Typeface sans = Typeface.create("sans-serif-medium", Typeface.NORMAL);
        private final RectF playBtn = new RectF();
        private Bitmap art;
        private Opt rebuild;          // the game was built elsewhere from an older source; null when it was not
        private Opt driver;           // the graphics driver row; null when the device is not an Adreno one
        private int focus;            // a row of opts, then SHARE RECORDING when there is one, then Play
        private final PerfShare.Run rec;   // the newest performance recording, null when there is none
        private final RectF shareBtn = new RectF();
        private int playAt() { return opts.size() + (rec != null ? 1 : 0); }
        private boolean onShare() { return rec != null && focus == opts.size(); }
        private float u = 40;         // a twentieth of the height, in pixels

        Screen(Context ctx) {
            super(ctx);
            setFocusable(true);
            setFocusableInTouchMode(true);
            setDefaultFocusHighlightEnabled(false);   // the screen marks its own focused row
            dir = getExternalFilesDir(null);
            final File gameDir = GameLibrary.gameDir(ctx);
            haveGame = new File(gameDir, "PS3_GAME/USRDIR/EBOOT.elf").isFile();
            haveLib = GameLibrary.haveLibrary(ctx);
            needAccess = (!haveGame || !haveLib) && !GameLibrary.isBundled(ctx)
                    && Build.VERSION.SDK_INT >= 30 && !Environment.isExternalStorageManager();
            haveBossRush = new File(dir, "game_bossrush/PS3_GAME/USRDIR/PARAM/GAMEPARAM/gameparamna.parambnd.dcx").isFile()
                    && new File(dir, "bossrush/timer_font.bin").isFile();

            Opt game = new Opt("Game", "DES_BOSS_RUSH",
                    new String[] { "Normal", "Boss rush" }, new String[] { "", "1" },
                    new String[] { "The game as it is, with your normal saves.",
                            haveBossRush ? "Every boss in a row against the clock. It keeps saves of its own: your normal ones are not used."
                                         : "Not on this device yet: run android/push_bossrush.sh on the computer that built the app." });
            game.off[1] = !haveBossRush;
            if (haveGame && GameLibrary.isOld(ctx)) {   // built in Termux before this app was updated
                rebuild = new Opt("Game build", "",
                        new String[] { "Keep", "Build again" }, new String[] { "", "" },
                        new String[] { "The game on this device was built for an older version of this app. It plays, but without this version's fixes.",
                                "Copies the build command and opens Termux: press and hold there, tap Paste, press Enter. Your saves stay." });
                rebuild.action = 1;
                opts.add(rebuild);
            }
            opts.add(game);
            opts.add(new Opt("Frame rate", "DES_FPS",
                    new String[] { "30", "40", "60" }, new String[] { "30", "40", "60" },
                    new String[] { "The console's own rate. The least heat and battery use.",
                            "Even on a 120 Hz screen, and most handhelds hold it everywhere. A good first choice.",
                            "Holds in quiet places; busy areas drop below it on today's phones." }));
            opts.add(new Opt("Resolution", "DES_RES_SCALE",
                    new String[] { "360p", "480p", "1x", "1.5x", "2x" }, new String[] { "0.5", "0.6667", "", "1.5", "2" },
                    new String[] { "640 x 360. For a device that is too slow at everything else.",
                            "854 x 480. Softer, and easier on the graphics chip.",
                            "1280 x 720, as on the console.",
                            "1920 x 1080. Sharper, and more heat. Needs a fast graphics chip.",
                            "2560 x 1440. The sharpest. Only for the fastest devices." }));
            opts.add(new Opt("Anti-aliasing", "PS3_AA",
                    new String[] { "Off", "FXAA", "SMAA" }, new String[] { "", "fxaa", "smaa" },
                    new String[] { "The picture as the game draws it.",
                            "Smooths jagged edges for very little GPU time.",
                            "Smooths edges and keeps more detail than FXAA. Costs a little more." }));
            opts.add(new Opt("Sharpen", "PS3_SHARPEN",
                    new String[] { "Off", "Light", "Strong" }, new String[] { "", "0.3", "0.6" },
                    new String[] { "No sharpening.",
                            "A little crispness on a small screen.",
                            "More crispness. Can make fine texture look gritty." }));
            opts.add(new Opt("Texture filtering", "PS3_ANISO",
                    new String[] { "Game's", "4x", "16x" }, new String[] { "", "4", "16" },
                    new String[] { "The game's own filtering.",
                            "Floors and walls stay sharp at a distance.",
                            "The sharpest ground. Usually free on a recent GPU." }));
            opts.add(new Opt("Screen", "DES_DISPLAY_HZ",
                    new String[] { "120 Hz", "System" }, new String[] { "", "0" },
                    new String[] { "Asks for the screen's 120 Hz mode when it has one: a late frame is shown sooner.",
                            "Leaves the screen at the rate the system picks." }));
            opts.add(new Opt("Touch controls", "DES_TOUCH",
                    new String[] { "Auto", "On" }, new String[] { "", "1" },
                    new String[] { "Shown when no controller is connected. A handheld's own buttons count as one.",
                            "Always shown. A controller works beside them." }));
            opts.add(new Opt("Mod menu", "DES_MODMENU",
                    new String[] { "Off", "On" }, new String[] { "", "1" },
                    new String[] { "The game without it.",
                            "SELECT + L3 opens it in the game, or the MOD button with the touch controls. US disc only, not in boss rush." }));
            opts.add(new Opt("Performance recording", "DES_PERF_REC",
                    new String[] { "Off", "On" }, new String[] { "", "1" },
                    new String[] { "Nothing is recorded.",
                            "Records frame times to report a stutter. L3 + R3 or MARK marks one; held for 3 seconds it stops. "
                                    + "Close and reopen the app to share it." }));
            rec = PerfShare.newest(dir);

            if (GpuDriver.adreno()) {
                driver = new Opt("Graphics driver", GpuDriver.KEY,
                        new String[] { "System", "Custom", "Choose file" }, new String[] { "", GpuDriver.CUSTOM, "" },
                        new String[] { "", "", "A or a tap opens the file picker. Takes a driver package for Adreno (a .zip with a "
                                + "meta.json), such as Mesa Turnip. It runs inside this app: use one from a source you trust." });
                driver.action = 2;
                driverInstalled();
                opts.add(driver);
            }

            Map<String, String> ini = readIni(new File(dir, "launcher.ini"));
            for (Opt o : opts) {
                String v = ini.get(o.key);
                if (v == null) continue;
                for (int i = 0; i < o.values.length; i++) if (o.values[i].equals(v) && !o.off[i]) o.sel = i;
            }
            Map<String, String> des = readIni(new File(dir, "des.ini"));
            for (Opt o : opts) if (des.containsKey(o.key)) overridden.add(o.title);
            for (Opt o : opts) o.kept = o.sel;
            takeMenuChanges(des);
            if (driver != null) {
                String failed = driver.sel == 1 || GpuDriver.CUSTOM.equals(des.get(GpuDriver.KEY)) ? GpuDriver.lastFailure(ctx) : null;
                if (failed != null) {   // back to the system's until the player chooses it again
                    GpuDriver.note(failed + " The system driver is chosen again. Custom tries it once more.");
                    driver.sel = driver.kept = 0;
                    save();
                }
                GpuDriver.sOnChange = driverListener = this::driverChanged;
                driverChanged();
            }

            try {
                File pic = new File(gameDir, "PS3_GAME/PIC1.PNG");   // the disc's own picture, read from your game files
                if (pic.isFile()) {
                    BitmapFactory.Options bo = new BitmapFactory.Options();
                    bo.inSampleSize = 2;
                    art = BitmapFactory.decodeFile(pic.getPath(), bo);
                }
            } catch (Throwable t) { art = null; }
            focus = needAccess || (haveGame && haveLib) ? playAt() : 0;
            PerfShare.onChange = shareListener = this::postInvalidate;
        }

        /** The driver row's texts and what can be chosen in it, by what is installed. */
        private void driverInstalled() {
            final String no = GpuDriver.blocked(getContext()), name = GpuDriver.installed(getContext());
            driver.off[1] = no != null || name == null;
            driver.off[2] = no != null;
            driver.hints[0] = "The device's own graphics driver." + (no != null ? " " + no : "");
            driver.hints[1] = name + ". If a start with it fails, the app goes back to the system driver.";
        }

        /** An import has ended, or this screen is new. */
        private void driverChanged() {
            driverInstalled();
            if (!GpuDriver.busy() && GpuDriver.takeFresh()) {
                String done = GpuDriver.note();
                choose(driver, 1);
                GpuDriver.note(done);
            }
            invalidate();
        }

        private void act(Opt o) {
            if (o == rebuild) SetupScreen.build(LauncherActivity.this);
            else pickDriver();
        }

        private void pickDriver() {
            if (GpuDriver.busy()) return;
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
            try { startActivityForResult(i, GpuDriver.PICK); }
            catch (ActivityNotFoundException e) { GpuDriver.note("This device has no file picker."); invalidate(); }
        }

        /** What the player changed in the game's Settings menu (files/menu_settings.ini) becomes the rows' choice, unless the
         *  row was changed here since. Not while the game that wrote the file still runs. */
        private void takeMenuChanges(Map<String, String> des) {
            final File file = new File(dir, MenuSettings.FILE);
            if (!file.isFile()) return;
            try {
                final String text = new String(java.nio.file.Files.readAllBytes(file.toPath()), java.nio.charset.StandardCharsets.UTF_8);
                final int pid = MenuSettings.pid(text);
                if (pid > 0 && pid != android.os.Process.myPid() && new File("/proc/" + pid).exists()) return;
                final String left = MenuSettings.absorb(text, new MenuSettings.Rows() {
                    private Opt row(String var) {
                        for (Opt o : opts) if (o.key.equals(var) && !des.containsKey(var)) return o;
                        return null;
                    }
                    @Override public String get(String var) { final Opt o = row(var); return o.values[o.choice()]; }
                    @Override public boolean set(String var, String value) {
                        final Opt o = row(var);
                        if (o == null || value == null) return o != null;
                        for (int i = 0; i < o.values.length; i++)
                            if (o.values[i].equals(value) && !o.off[i]) { o.sel = o.kept = i; return true; }
                        return false;
                    }
                });
                if (left == null || !save()) return;
                if (left.isEmpty()) { file.delete(); return; }
                final File tmp = new File(dir, MenuSettings.FILE + ".tmp");
                try (FileWriter w = new FileWriter(tmp)) { w.write(left); }
                if (!tmp.renameTo(file)) tmp.delete();
            } catch (Exception e) { /* the game applies the lines itself */ }
        }

        private boolean save() {
            try (FileWriter w = new FileWriter(new File(dir, "launcher.ini"))) {
                w.write("# Written by the app's first screen. des.ini beside it overrides these lines.\n");
                for (Opt o : opts) if (!o.values[o.choice()].isEmpty()) w.write(o.key + "=" + o.values[o.choice()] + "\n");
                return true;
            } catch (Exception e) { return false; /* the game then starts with its defaults */ }
        }

        private void choose(Opt o, int i) {
            if (i < 0 || i >= o.labels.length || o.off[i]) return;
            o.sel = i;
            if (i != o.action) o.kept = i;
            if (o == driver) GpuDriver.note(null);
            if (o == driver && i == 1) GpuDriver.allow(getContext());
            save();
            invalidate();
        }

        private void step(Opt o, int d) {
            int i = o.sel + d;
            while (i >= 0 && i < o.labels.length && o.off[i]) i += d;
            choose(o, i);
        }

        private void go() {
            if (needAccess) {
                startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
                return;
            }
            if (!haveGame || !haveLib || GpuDriver.busy()) return;
            save();
            play();
        }

        @Override
        public boolean onKeyDown(int code, KeyEvent e) {
            final int n = opts.size(), last = playAt();
            switch (code) {
                case KeyEvent.KEYCODE_DPAD_UP:    focus = Math.max(0, focus - 1); invalidate(); return true;
                case KeyEvent.KEYCODE_DPAD_DOWN:  focus = Math.min(last, focus + 1); invalidate(); return true;
                case KeyEvent.KEYCODE_DPAD_LEFT:  if (focus < n) step(opts.get(focus), -1); return true;
                case KeyEvent.KEYCODE_DPAD_RIGHT: if (focus < n) step(opts.get(focus), 1); return true;
                case KeyEvent.KEYCODE_BUTTON_START: go(); return true;
                case KeyEvent.KEYCODE_BUTTON_A:
                case KeyEvent.KEYCODE_DPAD_CENTER:
                case KeyEvent.KEYCODE_ENTER:
                case KeyEvent.KEYCODE_NUMPAD_ENTER:
                case KeyEvent.KEYCODE_SPACE:
                    if (e.getRepeatCount() > 0) return true;
                    if (focus == last) go();
                    else if (onShare()) PerfShare.share(LauncherActivity.this, rec);
                    else if (opts.get(focus).sel == opts.get(focus).action) act(opts.get(focus));
                    else { Opt o = opts.get(focus); int i = o.sel; do { i = (i + 1) % o.labels.length; } while (o.off[i] && i != o.sel); choose(o, i); }
                    return true;
                default: return super.onKeyDown(code, e);
            }
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (e.getActionMasked() != MotionEvent.ACTION_UP) return true;
            final float x = e.getX(), y = e.getY();
            if (playBtn.contains(x, y)) { focus = playAt(); go(); return true; }
            if (rec != null && shareBtn.contains(x, y)) {
                focus = opts.size(); invalidate();
                PerfShare.share(LauncherActivity.this, rec);
                return true;
            }
            final float gap = 0.14f * u;   // a finger in the gap between two chips counts for the nearer one
            for (int r = 0; r < opts.size(); r++) {
                Opt o = opts.get(r);
                for (int i = 0; i < o.chip.length; i++)
                    if (x >= o.chip[i].left - gap && x <= o.chip[i].right + gap && y >= o.chip[i].top - gap && y <= o.chip[i].bottom + gap) {
                        focus = r;
                        choose(o, i);
                        if (i == o.action && !o.off[i]) act(o);
                        return true;
                    }
            }
            return true;
        }

        private void text(Canvas c, String s, float x, float y, float size, int color, Typeface tf, float spacing) {
            p.setShader(null); p.setStyle(Paint.Style.FILL); p.setTypeface(tf); p.setTextSize(size);
            p.setColor(color); p.setLetterSpacing(spacing); p.setTextAlign(Paint.Align.LEFT);
            c.drawText(s, x, y, p);
        }

        /** Words wrapped to a width; returns the y after the last line. */
        private float para(Canvas c, String s, float x, float y, float w, float size, int color) {
            p.setTypeface(sans); p.setTextSize(size); p.setLetterSpacing(0f);
            StringBuilder line = new StringBuilder();
            for (String word : s.split(" ")) {
                String t = line.length() == 0 ? word : line + " " + word;
                if (p.measureText(t) > w && line.length() > 0) {
                    text(c, line.toString(), x, y, size, color, sans, 0f);
                    y += size * 1.35f;
                    line = new StringBuilder(word);
                } else line = new StringBuilder(t);
            }
            if (line.length() > 0) { text(c, line.toString(), x, y, size, color, sans, 0f); y += size * 1.35f; }
            return y;
        }

        @Override
        protected void onDraw(Canvas c) {
            final float W = getWidth(), H = getHeight();
            u = H / 20f;
            c.drawColor(BG);
            if (art != null) {   // the disc's picture, cropped to fill, under a wash that keeps the text readable
                float s = Math.max(W / art.getWidth(), H / art.getHeight());
                float bw = art.getWidth() * s, bh = art.getHeight() * s;
                p.setShader(null); p.setAlpha(255); p.setFilterBitmap(true);
                c.drawBitmap(art, null, new RectF((W - bw) / 2, (H - bh) / 2, (W + bw) / 2, (H + bh) / 2), p);
                p.setShader(new LinearGradient(0, 0, W, 0, new int[] { 0xE60A0B0D, 0xA60A0B0D, 0xF70A0B0D },
                        new float[] { 0f, 0.26f, 0.44f }, Shader.TileMode.CLAMP));
                p.setStyle(Paint.Style.FILL);
                c.drawRect(0, 0, W, H, p);
                p.setShader(null);
            }

            // Left: the name, what state the files are in, Play.
            final float lx = 1.6f * u;
            final float colW = W * 0.44f - lx - 1.4f * u;       // the left column: everything here fits in it
            float ts = 1.55f * u;
            p.setTypeface(serif); p.setLetterSpacing(0.14f); p.setTextSize(ts);
            final float tw = p.measureText("DEMON'S SOULS");
            if (tw > colW) ts *= colW / tw;
            text(c, "DEMON'S SOULS", lx, 3.4f * u, ts, INK, serif, 0.14f);
            text(c, "ps3recomp for Android", lx, 4.5f * u, 0.62f * u, DIM, sans, 0.06f);
            float y = 6.6f * u;
            if (needAccess)
                y = para(c, "This app holds no game. Build it from your own disc with termux_build.sh in Termux, then "
                        + "allow this app file access so it can read the result.", lx, y, colW, 0.66f * u, WARN);
            else if (!GameLibrary.isBundled(getContext()) && (!haveGame || !haveLib))
                y = para(c, "The game is not built on this device yet. Run termux_build.sh in Termux with your own "
                        + "disc image, then open this app again.", lx, y, colW, 0.66f * u, WARN);
            else if (!haveGame)
                y = para(c, "The game files are not on this device yet. On the computer that built the app, run "
                        + "android/push_game.sh with this device connected.", lx, y, colW, 0.66f * u, WARN);
            if (rebuild != null)
                y = para(c, "The game was built for an older version of this app. To get this version's fixes, build it again: "
                        + "Game build, on the right.", lx, y, colW, 0.6f * u, WARN) + 0.3f * u;
            if (GpuDriver.note() != null) y = para(c, GpuDriver.note(), lx, y, colW, 0.6f * u, WARN) + 0.3f * u;
            if (!overridden.isEmpty())
                para(c, "des.ini on this device sets " + String.join(", ", overridden)
                        + " itself: its values win over the choices here.", lx, y, colW, 0.6f * u, WARN);

            final boolean pf = focus == playAt();
            final boolean can = needAccess || (haveGame && haveLib);
            playBtn.set(lx, H - 5.0f * u, lx + 7.4f * u, H - 2.6f * u);
            p.setStyle(Paint.Style.FILL); p.setColor(!can ? 0xFF1A1A1C : pf ? GOLD : 0xFF1D1B17);
            c.drawRoundRect(playBtn, 0.18f * u, 0.18f * u, p);
            p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(Math.max(2f, u * 0.05f)); p.setColor(can ? GOLD : LINE);
            c.drawRoundRect(playBtn, 0.18f * u, 0.18f * u, p);
            p.setStyle(Paint.Style.FILL); p.setTypeface(serif); p.setTextSize(1.05f * u); p.setLetterSpacing(0.2f);
            p.setTextAlign(Paint.Align.CENTER); p.setColor(!can ? DIM : pf ? BG : GOLD);
            if (needAccess) p.setTextSize(0.72f * u);
            c.drawText(needAccess ? "ALLOW ACCESS" : "PLAY", playBtn.centerX(), playBtn.centerY() + 0.36f * u, p);
            text(c, "Start plays from anywhere", lx, H - 1.5f * u, 0.52f * u, DIM, sans, 0.02f);
            if (rec != null) {
                final boolean sf = onShare();
                shareBtn.set(lx, H - 7.4f * u, lx + 7.4f * u, H - 5.8f * u);
                final String last = "Last recording: " + rec.label;
                float ls = 0.52f * u;
                p.setTypeface(sans); p.setTextSize(ls); p.setLetterSpacing(0.02f);
                final float lw = p.measureText(last);
                if (lw > colW) ls *= colW / lw;
                text(c, last, lx, H - 7.8f * u, ls, DIM, sans, 0.02f);
                p.setStyle(Paint.Style.FILL); p.setColor(sf ? GOLD : 0xFF1D1B17);
                c.drawRoundRect(shareBtn, 0.18f * u, 0.18f * u, p);
                p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(Math.max(1.5f, u * 0.035f)); p.setColor(sf ? GOLD : LINE);
                c.drawRoundRect(shareBtn, 0.18f * u, 0.18f * u, p);
                p.setStyle(Paint.Style.FILL); p.setTypeface(sans); p.setTextSize(0.62f * u); p.setLetterSpacing(0.06f);
                p.setTextAlign(Paint.Align.CENTER); p.setColor(sf ? BG : INK);
                c.drawText(PerfShare.busy ? "PACKING" : "SHARE RECORDING", shareBtn.centerX(), shareBtn.centerY() + 0.22f * u, p);
            }

            // Right: the settings, one row each; the focused one is marked and explained underneath.
            final float rx = W * 0.44f, rw = W - rx - 1.6f * u;
            final float top = 1.7f * u, labelW = 6.3f * u;
            // Every row fits above the explanation; with few of them they keep their distance.
            final float rowH = Math.min(2.05f * u, (H - 4.2f * u - top) / opts.size());
            final float chipH = Math.min(1.4f * u, rowH - 0.3f * u);
            for (int r = 0; r < opts.size(); r++) {
                Opt o = opts.get(r);
                final float ry = top + r * rowH;
                final boolean f = focus == r;
                if (f) { p.setStyle(Paint.Style.FILL); p.setColor(GOLD); c.drawRect(rx - 0.5f * u, ry + 0.2f * u, rx - 0.38f * u, ry + 0.1f * u + chipH, p); }
                float tsz = 0.74f * u;   // a long title shrinks to the label column
                p.setTypeface(sans); p.setTextSize(tsz); p.setLetterSpacing(0.02f);
                final float tww = p.measureText(o.title);
                if (tww > labelW - 0.3f * u) tsz *= (labelW - 0.3f * u) / tww;
                text(c, o.title, rx, ry + 0.15f * u + chipH / 2 + 0.26f * u, tsz, f ? INK : DIM, sans, 0.02f);
                final float cw = (rw - labelW) / Math.max(3, o.labels.length) - 0.3f * u;
                for (int i = 0; i < o.labels.length; i++) {
                    RectF b = o.chip[i];
                    b.set(rx + labelW + i * (cw + 0.3f * u), ry + 0.15f * u, rx + labelW + i * (cw + 0.3f * u) + cw, ry + 0.15f * u + chipH);
                    final boolean on = o.sel == i, kept = o.choice() == i;
                    p.setStyle(Paint.Style.FILL); p.setColor(on ? (f ? GOLD : 0xFF4A4334) : 0x66101012);
                    c.drawRoundRect(b, 0.14f * u, 0.14f * u, p);
                    p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(Math.max(1.5f, u * 0.035f)); p.setColor(on || kept ? GOLD : LINE);
                    c.drawRoundRect(b, 0.14f * u, 0.14f * u, p);
                    p.setStyle(Paint.Style.FILL); p.setTypeface(sans); p.setTextSize(0.68f * u); p.setLetterSpacing(0.02f);
                    p.setTextAlign(Paint.Align.CENTER);
                    p.setColor(o.off[i] ? 0xFF55524B : on ? (f ? BG : INK) : DIM);
                    c.drawText(o.labels[i], b.centerX(), b.centerY() + 0.24f * u, p);
                }
            }
            final float hy = top + opts.size() * rowH + 0.5f * u;
            p.setStyle(Paint.Style.FILL); p.setColor(LINE);
            c.drawRect(rx, hy - 0.55f * u, rx + rw, hy - 0.55f * u + Math.max(1f, u * 0.03f), p);
            if (focus < opts.size()) {
                Opt o = opts.get(focus);
                para(c, o.hints[o.sel], rx, hy + 0.5f * u, rw, 0.62f * u, INK);
            } else if (onShare()) {
                para(c, PerfShare.message != null ? PerfShare.message
                        : "Makes a zip in the Download folder and opens the share menu. It holds frame times, the device's model, the app's "
                        + "settings and the game's log.", rx, hy + 0.5f * u, rw, 0.62f * u, INK);
            } else {
                StringBuilder s = new StringBuilder();
                for (Opt o : opts) { if (s.length() > 0) s.append("  ·  "); s.append(o.title).append(": ").append(o.labels[o.choice()]); }
                para(c, s.toString(), rx, hy + 0.5f * u, rw, 0.58f * u, DIM);
            }
        }
    }
}
