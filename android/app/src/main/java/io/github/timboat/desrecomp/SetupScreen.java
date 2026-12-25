package io.github.timboat.desrecomp;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * The first-run guide of the "shell" APK (the app that holds no game): five steps, one at a time, each ticking
 * itself. The player types nothing.
 *
 *   1  All files access     (Settings page; ticks when granted)
 *   2  The disc image       (found by looking in the usual folders, or picked with Android's file picker)
 *   3  Termux               (the build runs there; a button opens its download page when it is missing)
 *   4  Build the game       (puts the one command on the clipboard and opens Termux: hold, Paste, Enter)
 *   5  Play                 (libmain.so appears in /sdcard/DemonsSoulsRecomp/lib: LauncherActivity shows PLAY)
 *
 * android/termux_build.sh reads /sdcard/DemonsSoulsRecomp/disc_path.txt (written here) and writes progress.txt
 * there ("step|steps|words|minutes left"), which step 4 shows. Drawn by hand like the launcher; a D-pad or stick
 * moves, A or Enter presses, touch works.
 */
final class SetupScreen extends View {
    static final String TERMUX = "com.termux";
    static final String TERMUX_PAGE = "https://f-droid.org/packages/com.termux/";
    static final String SCRIPT_URL = "https://github.com/timboat/demons-souls-recomp/releases/latest/download/termux_build.sh";
    static final int PICK = 4711;

    static final int BG = 0xFF0A0B0D, INK = 0xFFD9D3C5, DIM = 0xFF8A857A, GOLD = 0xFFC9A961, LINE = 0xFF34322D,
            WARN = 0xFFD08A5A, OK = 0xFF8FB07A;

    private final Activity act;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Typeface serif = Typeface.create(Typeface.SERIF, Typeface.NORMAL);
    private final Typeface sans = Typeface.create("sans-serif-medium", Typeface.NORMAL);

    // State, refreshed by tick().
    private boolean access, haveGame, haveLib, termux;
    private volatile List<File> discs = new ArrayList<>();   // what the scan found, best first
    private volatile boolean scanned, scanning;
    private int discIdx;
    private File disc;                                       // the one chosen (found or picked)
    private String pickNote;                                 // why a picked file could not be used
    private String[] progress;                               // progress.txt of the build, if any
    private long progressAge = Long.MAX_VALUE;               // seconds since it was written
    private boolean commandCopied;

    // Buttons drawn this frame, in order; focus is an index into them.
    private final List<RectF> btn = new ArrayList<>();
    private final List<Runnable> btnAct = new ArrayList<>();
    private int focus;
    private boolean alive = true;

    private final Runnable poll = new Runnable() {
        @Override public void run() {
            if (!alive) return;
            tick();
            ui.postDelayed(this, 1500);
        }
    };

    SetupScreen(Activity a) {
        super(a);
        act = a;
        setFocusable(true);
        setFocusableInTouchMode(true);
        setDefaultFocusHighlightEnabled(false);
        tick();
    }

    @Override protected void onAttachedToWindow() { super.onAttachedToWindow(); alive = true; ui.post(poll); }
    @Override protected void onDetachedFromWindow() { super.onDetachedFromWindow(); alive = false; ui.removeCallbacks(poll); }

    // ---- where things are -------------------------------------------------------------------------------

    static File sharedRoot() { return new File(Environment.getExternalStorageDirectory(), "DemonsSoulsRecomp"); }

    /** The script's command: one line, no path (it finds the disc through disc_path.txt). DES_SETUP_URL in des.ini
     *  points it at another copy of the script (tests). */
    static String command(Activity act) {
        String url = SCRIPT_URL;
        Map<String, String> des = LauncherActivity.readIni(new File(act.getExternalFilesDir(null), "des.ini"));
        if (des.containsKey("DES_SETUP_URL")) url = des.get("DES_SETUP_URL");
        String id = act.getPackageName();
        return "DES_GUIDED=1 DES_APP_ID=" + id + " bash <(curl -fsSL " + url + ")";
    }

    // ---- state ------------------------------------------------------------------------------------------

    private void tick() {
        access = Build.VERSION.SDK_INT < 30 || GameLibrary.canReadShared();
        haveGame = new File(GameLibrary.gameDir(act), "PS3_GAME/USRDIR/EBOOT.elf").isFile();
        haveLib = GameLibrary.haveLibrary(act);
        if (haveGame && haveLib) {   // done: the launcher screen with PLAY takes over
            alive = false;
            act.recreate();
            return;
        }
        try { act.getPackageManager().getPackageInfo(TERMUX, 0); termux = true; }
        catch (PackageManager.NameNotFoundException e) { termux = false; }
        if (access) {
            if (disc == null) {
                File saved = savedDisc();
                if (saved != null) disc = saved;
            }
            if (disc == null && !scanned && !scanning) scan();
            if (disc == null && scanned && !discs.isEmpty()) { discIdx = 0; remember(discs.get(0)); }
            progress = null; progressAge = Long.MAX_VALUE;
            File pf = new File(sharedRoot(), "progress.txt");
            if (pf.isFile()) {
                try (BufferedReader r = new BufferedReader(new FileReader(pf))) {
                    String line = r.readLine();
                    if (line != null) { progress = line.split("\\|", -1); progressAge = ageOf(progress, pf); }
                } catch (Exception e) { progress = null; }
            }
        }
        invalidate();
    }

    /** Seconds since Termux last wrote the progress: by the time written inside it (shared storage can leave the
     *  file's own date stale), else by the file's date. */
    private static long ageOf(String[] f, File file) {
        try { if (f.length > 4) return Math.max(0, System.currentTimeMillis() / 1000 - Long.parseLong(f[4].trim())); }
        catch (NumberFormatException e) { /* old format */ }
        return (System.currentTimeMillis() - file.lastModified()) / 1000;
    }

    private File savedDisc() {
        try (BufferedReader r = new BufferedReader(new FileReader(new File(sharedRoot(), "disc_path.txt")))) {
            String s = r.readLine();
            if (s != null && !s.trim().isEmpty() && new File(s.trim()).exists()) return new File(s.trim());
        } catch (Exception e) { /* none yet */ }
        return null;
    }

    private void remember(File f) {
        disc = f;
        try {
            File root = sharedRoot();
            if (!root.isDirectory()) root.mkdirs();
            try (FileWriter w = new FileWriter(new File(root, "disc_path.txt"))) { w.write(f.getPath() + "\n"); }
        } catch (Exception e) { /* the script then looks by itself */ }
    }

    // ---- finding the disc image -------------------------------------------------------------------------

    private void scan() {
        scanning = true;
        new Thread(() -> {
            List<File> found = new ArrayList<>();
            try { look(Environment.getExternalStorageDirectory(), 0, found); } catch (Throwable t) { /* what was found */ }
            // A folder or file of the usual names first: ROMs/ps3 and Download before the rest.
            found.sort((a, b) -> rank(a) - rank(b));
            discs = found; scanned = true; scanning = false;
            ui.post(this::tick);
        }, "scan").start();
    }

    private static int rank(File f) {
        String s = f.getPath().toLowerCase(Locale.ROOT);
        return (s.contains("/rom") ? 0 : s.contains("/download") ? 1 : 2) * 2 + (s.endsWith(".iso") ? 0 : 1);
    }

    /** Down to three levels below shared storage; Android's own folders are left alone. */
    private void look(File dir, int depth, List<File> out) {
        File[] list = dir.listFiles();
        if (list == null) return;
        for (File f : list) {
            String n = f.getName();
            if (n.startsWith(".")) continue;
            if (f.isDirectory()) {
                if (depth < 3 && !n.equals("Android") && !n.equals("DemonsSoulsRecomp")) {
                    if (looksLikeDeS(n) && new File(f, "PS3_GAME/USRDIR/EBOOT.BIN").isFile()) out.add(f);   // a dumped disc folder
                    else look(f, depth + 1, out);
                }
            } else if (looksLikeDeS(n) && isImage(f)) out.add(f);
        }
    }

    static boolean looksLikeDeS(String n) {
        String s = n.toLowerCase(Locale.ROOT).replace("’", "'");
        if (s.matches(".*demon.{0,2}s.?soul.*")) return true;
        for (String id : new String[] { "blus30443", "bles00932", "bces00644", "bcas20071", "bcjs30022", "bcus98" })
            if (s.contains(id)) return true;
        return false;
    }

    /** A .iso that is an ISO 9660 image (CD001 at 0x8001) or a .zip (PK); big enough to be a disc. */
    static boolean isImage(File f) {
        String n = f.getName().toLowerCase(Locale.ROOT);
        if (!n.endsWith(".iso") && !n.endsWith(".zip")) return false;
        if (f.length() < (1L << 30)) return false;
        try (FileInputStream in = new FileInputStream(f)) {
            byte[] b = new byte[0x8006];
            int got = 0;
            for (int r; got < b.length && (r = in.read(b, got, b.length - got)) > 0; ) got += r;
            if (n.endsWith(".zip")) return got > 4 && b[0] == 'P' && b[1] == 'K';
            return got >= 0x8006 && b[0x8001] == 'C' && b[0x8002] == 'D' && b[0x8003] == '0' && b[0x8004] == '0' && b[0x8005] == '1';
        } catch (Exception e) { return false; }
    }

    private String keyNote(File image) {
        if (image.isDirectory()) return "A dumped disc folder: no key needed.";
        File dir = image.getParentFile();
        String stem = image.getName().replaceFirst("\\.[^.]*$", "");
        for (String ext : new String[] { ".dkey", ".key", ".txt" })
            if (new File(dir, stem + ext).isFile()) return "Key file found beside it: " + stem + ext;
        String[] any = dir == null ? null : dir.list((d, n) -> n.toLowerCase(Locale.ROOT).endsWith(".dkey"));
        if (any != null && any.length > 0) return "Key file found in the same folder: " + any[0];
        return "No .dkey key file beside it (needed only if the image is encrypted, as Redump images are).";
    }

    // ---- the picker -------------------------------------------------------------------------------------

    private void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try { act.startActivityForResult(i, PICK); }
        catch (ActivityNotFoundException e) { pickNote = "This device has no file picker."; invalidate(); }
    }

    /** From LauncherActivity.onActivityResult. Nothing is copied: the document is turned into the path it is. */
    void picked(Uri uri) {
        pickNote = null;
        File f = uri == null ? null : pathOf(uri);
        if (uri != null && (f == null || !f.exists()))
            pickNote = "That file cannot be used from there. Choose it again and open \"Internal storage\" in the menu at the top left.";
        else if (f != null) remember(f);
        tick();
    }

    private static File pathOf(Uri uri) {
        try {
            if (!"com.android.externalstorage.documents".equals(uri.getAuthority())) return null;
            String id = DocumentsContract.getDocumentId(uri);
            if (id.startsWith("raw:")) return new File(id.substring(4));
            int c = id.indexOf(':');
            if (c < 0) return null;
            String vol = id.substring(0, c), rel = id.substring(c + 1);
            if (vol.equals("primary")) return new File(Environment.getExternalStorageDirectory(), rel);
            return new File("/storage/" + vol, rel);
        } catch (Exception e) { return null; }
    }

    // ---- the buttons ------------------------------------------------------------------------------------

    private void askAccess() {
        try {
            act.startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + act.getPackageName())));
        } catch (ActivityNotFoundException e) {
            act.startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    private void getTermux() { getTermux(act); }

    private static void getTermux(Activity act) {
        try { act.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(TERMUX_PAGE))); }
        catch (ActivityNotFoundException e) { Toast.makeText(act, "Open " + TERMUX_PAGE + " in a browser.", Toast.LENGTH_LONG).show(); }
    }

    private void build() {
        commandCopied = true;
        build(act);
        invalidate();
    }

    /** The build command into the clipboard, and Termux to paste it into (its page when it is not there). */
    static void build(Activity act) {
        ClipboardManager cm = (ClipboardManager) act.getSystemService(Context.CLIPBOARD_SERVICE);
        cm.setPrimaryClip(ClipData.newPlainText("Demon's Souls build command", command(act)));
        Intent i = act.getPackageManager().getLaunchIntentForPackage(TERMUX);
        if (i == null) { getTermux(act); return; }
        Toast.makeText(act, "In Termux: press and hold on the screen, tap Paste, then press Enter.", Toast.LENGTH_LONG).show();
        act.startActivity(i);
    }

    private void nextDisc() {
        List<File> d = discs;
        if (d.size() < 2) return;
        discIdx = (discIdx + 1) % d.size();
        remember(d.get(discIdx));
        invalidate();
    }

    // ---- input ------------------------------------------------------------------------------------------

    @Override public boolean onKeyDown(int code, KeyEvent e) {
        switch (code) {
            case KeyEvent.KEYCODE_DPAD_UP: case KeyEvent.KEYCODE_DPAD_LEFT:
                focus = Math.max(0, focus - 1); invalidate(); return true;
            case KeyEvent.KEYCODE_DPAD_DOWN: case KeyEvent.KEYCODE_DPAD_RIGHT:
                focus = Math.min(Math.max(0, btn.size() - 1), focus + 1); invalidate(); return true;
            case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_BUTTON_START: case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_ENTER: case KeyEvent.KEYCODE_NUMPAD_ENTER: case KeyEvent.KEYCODE_SPACE:
                if (e.getRepeatCount() == 0 && focus < btnAct.size()) btnAct.get(focus).run();
                return true;
            default: return super.onKeyDown(code, e);
        }
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (e.getActionMasked() != MotionEvent.ACTION_UP) return true;
        for (int i = 0; i < btn.size(); i++)
            if (btn.get(i).contains(e.getX(), e.getY())) { focus = i; btnAct.get(i).run(); break; }
        return true;
    }

    // ---- drawing ----------------------------------------------------------------------------------------

    private void text(Canvas c, String s, float x, float y, float size, int color, Typeface tf, float spacing) {
        p.setShader(null); p.setStyle(Paint.Style.FILL); p.setTypeface(tf); p.setTextSize(size);
        p.setColor(color); p.setLetterSpacing(spacing); p.setTextAlign(Paint.Align.LEFT);
        c.drawText(s, x, y, p);
    }

    private float para(Canvas c, String s, float x, float y, float w, float size, int color) {
        p.setTypeface(sans); p.setTextSize(size); p.setLetterSpacing(0f);
        StringBuilder line = new StringBuilder();
        for (String word : s.split(" ")) {
            String t = line.length() == 0 ? word : line + " " + word;
            if (p.measureText(t) > w && line.length() > 0) {
                text(c, line.toString(), x, y, size, color, sans, 0f);
                y += size * 1.4f;
                line = new StringBuilder(word);
            } else line = new StringBuilder(t);
        }
        if (line.length() > 0) { text(c, line.toString(), x, y, size, color, sans, 0f); y += size * 1.4f; }
        return y;
    }

    /** A button at (x, y), sized to its words; returns its bottom. primary: filled gold. */
    private float button(Canvas c, String label, float x, float y, float h, boolean primary, Runnable action) {
        p.setTypeface(sans); p.setTextSize(h * 0.42f); p.setLetterSpacing(0.04f);
        float w = p.measureText(label) + h * 1.1f;
        RectF b = new RectF(x, y, x + w, y + h);
        boolean f = btn.size() == focus;
        p.setStyle(Paint.Style.FILL);
        p.setColor(primary ? (f ? GOLD : 0xFF3A3322) : (f ? 0xFF4A4334 : 0xFF141416));
        c.drawRoundRect(b, h * 0.18f, h * 0.18f, p);
        p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(Math.max(2f, h * 0.04f)); p.setColor(f || primary ? GOLD : LINE);
        c.drawRoundRect(b, h * 0.18f, h * 0.18f, p);
        p.setStyle(Paint.Style.FILL); p.setTextAlign(Paint.Align.CENTER);
        p.setColor(primary && f ? BG : primary ? GOLD : INK);
        c.drawText(label, b.centerX(), b.centerY() + h * 0.15f, p);
        if (primary) this.primary = btn.size();
        btn.add(b); btnAct.add(action);
        return y + h;
    }

    /** A small button at the right edge of the column, level with a row's title. */
    private void buttonRight(Canvas c, String label, float right, float y, float h, Runnable action) {
        p.setTypeface(sans); p.setTextSize(h * 0.42f); p.setLetterSpacing(0.04f);
        float w = p.measureText(label) + h * 1.1f;
        button(c, label, right - w, y, h, false, action);
    }

    private void marker(Canvas c, float cx, float cy, float r, int n, boolean done, boolean active) {
        p.setStyle(Paint.Style.FILL); p.setColor(done ? 0xFF1F2A1A : active ? 0xFF2A2415 : 0xFF121214);
        c.drawCircle(cx, cy, r, p);
        p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(Math.max(2f, r * 0.1f)); p.setColor(done ? OK : active ? GOLD : LINE);
        c.drawCircle(cx, cy, r, p);
        if (done) {
            Path t = new Path();
            t.moveTo(cx - r * 0.45f, cy + r * 0.02f); t.lineTo(cx - r * 0.1f, cy + r * 0.38f); t.lineTo(cx + r * 0.5f, cy - r * 0.36f);
            p.setStrokeWidth(Math.max(3f, r * 0.17f)); p.setStrokeCap(Paint.Cap.ROUND); p.setStrokeJoin(Paint.Join.ROUND);
            c.drawPath(t, p);
            p.setStrokeCap(Paint.Cap.BUTT);
        } else {
            p.setStyle(Paint.Style.FILL); p.setTypeface(sans); p.setTextSize(r * 1.1f); p.setTextAlign(Paint.Align.CENTER);
            p.setColor(active ? GOLD : DIM); p.setLetterSpacing(0f);
            c.drawText(String.valueOf(n), cx, cy + r * 0.38f, p);
        }
    }

    @Override protected void onDraw(Canvas c) {
        final float W = getWidth(), H = getHeight();
        final float u = Math.min(H / 21f, W / 26f);
        c.drawColor(BG);
        btn.clear(); btnAct.clear(); primary = 0;
        final float cw = Math.min(W - 2.4f * u, 40f * u), x0 = (W - cw) / 2f;
        float ts = 1.3f * u;
        text(c, "DEMON'S SOULS", x0, 1.9f * u, ts, INK, serif, 0.14f);

        // Which step is the current one: the first that is not done.
        final boolean d1 = access;
        final boolean d2 = haveGame || disc != null;
        final boolean d3 = termux;
        final boolean d4 = false;   // the app flips to PLAY when the library is there (tick)
        final boolean[] done = { d1, d2, d3, d4, false };
        int cur = 0;
        while (cur < 4 && done[cur]) cur++;

        float y = 3.0f * u;
        final float tx = x0 + 2.3f * u, tw = cw - 2.3f * u;
        final String[] titles = { "Allow access to your files", "Your disc image", "Get Termux", "Build the game", "Play" };
        for (int i = 0; i < 5; i++) {
            final boolean active = i == cur, dn = done[i];
            final float top = y;
            float yy = y + 0.85f * u;
            text(c, titles[i], tx, yy, 0.85f * u, dn ? OK : active ? INK : DIM, sans, 0.02f);
            yy += 0.3f * u;
            final float sz = 0.6f * u;
            switch (i) {
                case 0:
                    if (dn) { yy = para(c, "Done: this app can see your files.", tx, yy + 0.4f * u, tw, sz, DIM); }
                    else if (active) {
                        yy = para(c, "So this app can find your disc and read the game once it is built. Tap the button, switch on "
                                + "\"Allow access to manage all files\", then come back.", tx, yy + 0.5f * u, tw, sz, INK);
                        yy = button(c, "Allow access", tx, yy + 0.2f * u, 1.9f * u, true, this::askAccess);
                    }
                    break;
                case 1:
                    if (dn && disc != null) {
                        yy = para(c, disc.getName() + "  (" + sizeText(disc) + ")", tx, yy + 0.45f * u, tw, sz, OK);
                        yy = para(c, keyNote(disc), tx, yy, tw, 0.52f * u, DIM);
                        if (pickNote != null) yy = para(c, pickNote, tx, yy, tw, 0.52f * u, WARN);
                        final int n = discs.size();
                        buttonRight(c, n > 1 ? "Use another (" + (discIdx + 1) + " of " + n + ")" : "Not this one: choose a file",
                                x0 + cw, top + 0.05f * u, 1.3f * u, n > 1 ? this::nextDisc : this::pick);
                    } else if (dn) {
                        yy = para(c, "The game files are already on this device.", tx, yy + 0.45f * u, tw, sz, DIM);
                    } else if (active && access) {
                        if (scanning || !scanned) yy = para(c, "Looking for it in Download, ROMs and the other usual places...", tx, yy + 0.5f * u, tw, sz, INK);
                        else {
                            yy = para(c, "I could not find a Demon's Souls disc image (.iso, or a .zip) in the usual places. Choose it yourself.",
                                    tx, yy + 0.5f * u, tw, sz, INK);
                            if (pickNote != null) yy = para(c, pickNote, tx, yy, tw, 0.54f * u, WARN);
                            yy = button(c, "Choose the disc image", tx, yy + 0.2f * u, 1.9f * u, true, this::pick);
                        }
                    }
                    break;
                case 2:
                    if (dn) yy = para(c, "Termux is installed.", tx, yy + 0.4f * u, tw, sz, DIM);
                    else if (active) {
                        yy = para(c, "Termux is a free app that does the building. Tap the button, then \"Download APK\" on the page, "
                                + "open the file to install it, and come back here.", tx, yy + 0.5f * u, tw, sz, INK);
                        yy = button(c, "Get Termux", tx, yy + 0.2f * u, 1.9f * u, true, this::getTermux);
                    }
                    break;
                case 3:
                    if (active) {
                        yy = buildBody(c, tx, tw, yy, sz, u);
                    } else if (!dn) yy = para(c, "About 20 minutes.", tx, yy + 0.4f * u, tw, 0.54f * u, DIM);
                    break;
                case 4:
                    if (!active) yy = para(c, "This screen turns into the PLAY button when the game is built.", tx, yy + 0.4f * u, tw, 0.54f * u, DIM);
                    break;
            }
            // A button of the active step is where the player starts from.
            marker(c, x0 + 0.95f * u, top + 0.6f * u, 0.62f * u, i + 1, dn, active);
            y = Math.max(yy, top + 1.6f * u) + 0.3f * u;
        }
        // The player starts from the step's own big button, not from a small one above it.
        final int sig = cur * 8 + (disc != null ? 1 : 0) + (progress != null ? 2 : 0) + (commandCopied ? 4 : 0);
        if (sig != lastSig) { lastSig = sig; focus = primary; postInvalidate(); }
        if (focus >= btn.size()) focus = Math.max(0, btn.size() - 1);
    }
    private int lastSig = -1, primary;

    private float buildBody(Canvas c, float tx, float tw, float yy, float sz, float u) {
        boolean numeric = progress != null && progress.length >= 3 && progress[0].matches("\\d+");
        boolean running = numeric && progressAge < 150;
        if (running) {
            String what = "Building: step " + progress[0] + " of " + progress[1] + ", " + progress[2];
            yy = para(c, what, tx, yy + 0.5f * u, tw, sz, GOLD);
            if (progress.length > 3 && !progress[3].isEmpty())
                yy = para(c, "About " + progress[3] + " minutes left. You can leave Termux open and the screen off.", tx, yy, tw, sz, INK);
            else yy = para(c, "You can leave Termux open and the screen off.", tx, yy, tw, sz, INK);
            // a bar
            try {
                float frac = Math.min(1f, Math.max(0f, (Float.parseFloat(progress[0]) - 1f) / Float.parseFloat(progress[1])));
                p.setStyle(Paint.Style.FILL); p.setColor(LINE);
                c.drawRoundRect(new RectF(tx, yy + 0.1f * u, tx + tw, yy + 0.4f * u), 0.15f * u, 0.15f * u, p);
                p.setColor(GOLD);
                c.drawRoundRect(new RectF(tx, yy + 0.1f * u, tx + Math.max(0.3f * u, tw * frac), yy + 0.4f * u), 0.15f * u, 0.15f * u, p);
                yy += 0.8f * u;
            } catch (Exception e) { /* no bar */ }
            float bottom = button(c, "Open Termux", tx, yy, 1.5f * u, false, this::openTermux);
            primary = btn.size() - 1;
            return bottom;
        }
        if (progress != null && progress.length >= 3 && "failed".equals(progress[0])) {
            yy = para(c, "The build stopped: " + progress[2] + " Press the button, paste again and press Enter: it goes on where it stopped.",
                    tx, yy + 0.5f * u, tw, sz, WARN);
        } else if (numeric && progressAge >= 150) {
            yy = para(c, "No news from Termux for " + (progressAge / 60) + " minutes (last: step " + progress[0] + " of " + progress[1]
                    + "). Open Termux: if lines are still scrolling, the build is working. If not, press the button below, paste and press Enter: "
                    + "it goes on where it stopped.", tx, yy + 0.5f * u, tw, sz, WARN);
        } else if (commandCopied) {
            yy = para(c, "The command is copied. In Termux wait for the $ sign, then press and hold on the screen, tap Paste, and "
                    + "press Enter. Keep the charger plugged in.", tx, yy + 0.5f * u, tw, sz, INK);
        } else {
            yy = para(c, "About 20 minutes and 14 GB of free space. It downloads its tools and the game's decryption keys from "
                    + "the internet. Tap the button, then in Termux press and hold, tap Paste, press Enter. Keep the charger plugged in.",
                    tx, yy + 0.5f * u, tw, sz, INK);
        }
        return button(c, commandCopied ? "Copy the command again and open Termux" : "Build the game", tx, yy + 0.2f * u, 1.9f * u, true, this::build);
    }

    private void openTermux() {
        Intent i = act.getPackageManager().getLaunchIntentForPackage(TERMUX);
        if (i != null) act.startActivity(i);
    }

    private static String sizeText(File f) {
        if (f.isDirectory()) return "folder";
        return String.format(Locale.US, "%.1f GB", f.length() / 1e9);
    }
}
