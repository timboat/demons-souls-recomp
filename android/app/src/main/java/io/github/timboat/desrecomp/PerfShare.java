package io.github.timboat.desrecomp;

import android.app.Activity;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.MediaStore;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** The first screen's SHARE RECORDING: the newest run of the performance recorder (files/logs/perf/date-time/,
 *  perf_recorder.cpp) as one zip in the Download folder, handed to the system's share sheet. The zip goes through
 *  MediaStore, which needs no permission and gives a link other apps can read. Everything here runs on the main thread
 *  but the packing itself. */
final class PerfShare {
    static final class Run {
        final File dir;
        final String label;       // "12-21 22:14, 14 min, 3 marks"
        Run(File dir, String label) { this.dir = dir; this.label = label; }
    }

    static boolean busy;
    static String message;        // what came of it, for the screen; null before the first press
    static Runnable onChange;     // redraws the screen that is up now
    private static Uri made;      // the zip of madeFor, for a second press
    private static String madeFor;

    private PerfShare() { }

    /** The newest run with frames in it, or null. */
    static Run newest(File files) {
        File[] all = new File(files, "logs/perf").listFiles((d, n) -> n.matches("\\d{8}-\\d{6}"));
        if (all == null) return null;
        Arrays.sort(all, (a, b) -> b.getName().compareTo(a.getName()));
        for (File d : all) {
            final double ms = lastTime(new File(d, "frames.csv"));
            if (ms <= 0) continue;
            final String n = d.getName();
            final int marks = lines(new File(d, "marks.jsonl"));
            final long min = Math.round(ms / 60000.0);
            return new Run(d, n.substring(4, 6) + "-" + n.substring(6, 8) + " " + n.substring(9, 11) + ":" + n.substring(11, 13) + ", "
                    + (min < 1 ? "under a minute" : min + " min") + ", " + marks + (marks == 1 ? " mark" : " marks"));
        }
        return null;
    }

    /** t_ms of the last whole line of frames.csv; 0 when there is none. */
    static double lastTime(File f) {
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            final int n = (int) Math.min(4096, r.length());
            byte[] b = new byte[n];
            r.seek(r.length() - n);
            r.readFully(b);
            String[] l = new String(b, StandardCharsets.UTF_8).split("\n", -1);   // the last part is after the last newline
            if (l.length < 3) return 0;                                        // at least the heading (or a cut line) and one more
            return Double.parseDouble(l[l.length - 2].substring(0, l[l.length - 2].indexOf(',')));
        } catch (Exception e) { return 0; }
    }

    private static int lines(File f) {
        int n = 0;
        try (InputStream in = new FileInputStream(f)) {
            byte[] b = new byte[65536];
            for (int k; (k = in.read(b)) > 0; ) for (int i = 0; i < k; i++) if (b[i] == '\n') n++;
        } catch (IOException e) { /* no marks */ }
        return n;
    }

    static void share(Activity act, Run run) {
        if (busy) return;
        final String id = run.dir.getName(), name = "DemonsSouls-perf-" + id + ".zip";
        if (made != null && id.equals(madeFor) && exists(act, made)) { send(act, made, nameOf(act, made, name)); changed(); return; }
        busy = true;
        message = "Packing the recording.";
        changed();
        final Context app = act.getApplicationContext();
        final File logs = new File(act.getExternalFilesDir(null), "logs");
        final Handler ui = new Handler(Looper.getMainLooper());
        new Thread(() -> {
            Uri uri = null;
            String err = null;
            try { uri = pack(app, run.dir, logs, name); }
            catch (Exception e) { err = e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName(); }
            final Uri u = uri;
            final String why = err;
            ui.post(() -> {
                busy = false;
                if (u == null) message = "The recording could not be packed (" + why + "). Its files are in " + run.dir.getPath() + ".";
                else { made = u; madeFor = id; send(act, u, nameOf(app, u, name)); }
                changed();
            });
        }, "perf-share").start();
    }

    private static void changed() { if (onChange != null) onChange.run(); }

    private static void send(Activity act, Uri uri, String name) {
        message = "Saved in Download as " + name + ". To send it later, attach that file.";
        try {
            Intent s = new Intent(Intent.ACTION_SEND).setType("application/zip")
                    .putExtra(Intent.EXTRA_STREAM, uri).putExtra(Intent.EXTRA_SUBJECT, name)
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            s.setClipData(ClipData.newRawUri(name, uri));   // the chooser passes the read permission on from here
            if (!act.isFinishing() && !act.isDestroyed()) act.startActivity(Intent.createChooser(s, null));
        } catch (Exception e) { /* nothing to send with: the file is there */ }
    }

    /** False when the player has deleted the zip since. */
    private static boolean exists(Context ctx, Uri uri) {
        try (InputStream in = ctx.getContentResolver().openInputStream(uri)) { return in != null; }
        catch (Exception e) { return false; }
    }

    /** The name the file really got: Android adds " (1)" when Download already has one of that name. */
    private static String nameOf(Context ctx, Uri uri, String def) {
        try (Cursor c = ctx.getContentResolver().query(uri, new String[] { MediaStore.Downloads.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null) return c.getString(0);
        } catch (Exception e) { /* the name asked for */ }
        return def;
    }

    private static Uri pack(Context ctx, File run, File logs, String name) throws IOException {
        ContentResolver cr = ctx.getContentResolver();
        ContentValues v = new ContentValues();
        v.put(MediaStore.Downloads.DISPLAY_NAME, name);
        v.put(MediaStore.Downloads.MIME_TYPE, "application/zip");
        v.put(MediaStore.Downloads.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
        v.put(MediaStore.Downloads.IS_PENDING, 1);
        Uri uri = cr.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
        if (uri == null) throw new IOException("the Download folder is not available");
        boolean done = false;
        try {
            OutputStream raw = cr.openOutputStream(uri);
            if (raw == null) throw new IOException("the Download folder is not available");
            try (ZipOutputStream z = new ZipOutputStream(new BufferedOutputStream(raw, 1 << 16))) { fill(z, run, logs); }
            v.clear();
            v.put(MediaStore.Downloads.IS_PENDING, 0);
            cr.update(uri, v, null, null);
            done = true;
        } finally {
            if (!done) cr.delete(uri, null, null);
        }
        return uri;
    }

    /** The run's files, and the game's log of that run when it is still there (only the last two runs' logs are kept). */
    static void fill(ZipOutputStream z, File run, File logs) throws IOException {
        File[] files = run.listFiles();
        if (files == null) throw new IOException("the recording's folder cannot be read");
        Arrays.sort(files);
        for (File f : files) if (f.isFile()) add(z, f, run.getName() + "/" + f.getName());
        for (String s : new String[] { "", "_prev" }) {
            if (!namesRun(new File(logs, "last_run_err" + s + ".txt"), run.getName())) continue;
            for (String n : new String[] { "err", "out" }) {
                File f = new File(logs, "last_run_" + n + s + ".txt");
                if (f.isFile()) add(z, f, run.getName() + "/last_run_" + n + ".txt");
            }
            break;
        }
    }

    private static void add(ZipOutputStream z, File f, String name) throws IOException {
        z.putNextEntry(new ZipEntry(name));
        try (InputStream in = new FileInputStream(f)) {
            byte[] b = new byte[65536];
            for (int n; (n = in.read(b)) > 0; ) z.write(b, 0, n);
        }
        z.closeEntry();
    }

    /** android_main.cpp's "performance recorder on: folder" line, near the top of the log. */
    private static boolean namesRun(File log, String run) {
        try (InputStream in = new FileInputStream(log)) {
            byte[] b = new byte[1 << 18];
            int n = 0;
            for (int k; n < b.length && (k = in.read(b, n, b.length - n)) > 0; ) n += k;
            final String s = new String(b, 0, n, StandardCharsets.ISO_8859_1);
            final int at = s.indexOf("performance recorder on: "), end = at < 0 ? -1 : s.indexOf('\n', at);
            return end > 0 && s.substring(at, end).trim().endsWith("/" + run);
        } catch (IOException e) { return false; }
    }
}
