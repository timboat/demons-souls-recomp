package io.github.timboat.desrecomp;

import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.Map;
import java.util.Set;

/**
 * files/menu_settings.ini: what the player changed in the game's own Settings menu (NOTES 497), taken over by the first
 * screen. The game writes "VARIABLE=value;was[;mark;prev][;direct]", "was" being what launcher.ini had said then. The rules
 * are project/ds_settings_model.h's (sections 3 and 5), as in the computer launcher's menu_changes.rs. No Android
 * classes in here: setup/tests/test_android_menu.py runs it on a computer.
 */
final class MenuSettings {
    static final String FILE = "menu_settings.ini";

    /** The first screen's rows. set: false = the row has no such choice, or des.ini decides it (value null: only asks that). */
    interface Rows { String get(String var); boolean set(String var, String value); }

    private MenuSettings() { }

    /** One spelling per value, "" = not set. */
    static String canon(String var, String raw) {
        final String s = raw == null ? "" : raw.trim().toLowerCase(java.util.Locale.ROOT);
        switch (var) {
            case "DES_FPS": {
                if (s.equals("unlimited")) return s;
                final double v = number(s, 0);
                return v == Math.floor(v) && v >= 30 && v <= 240 ? String.valueOf((int) v) : "30";
            }
            case "DES_RES_SCALE": {
                final int q = twelfths(s);
                return q == 12 ? "" : q == 6 ? "0.5" : q == 8 ? "0.6667" : q == 18 ? "1.5" : q % 12 == 0 ? String.valueOf(q / 12)
                        : String.valueOf(Math.round(q / 12.0 * 1000) / 1000.0);
            }
            case "PS3_AA": return s.equals("fxaa") || s.equals("smaa") ? s : "";
            case "PS3_SHARPEN": {
                final double v = Math.max(0, Math.min(1, number(s, 0)));
                if (v < 0.005) return "";
                for (String listed : new String[] { "0.3", "0.6" }) if (Math.abs(v - Double.parseDouble(listed)) < 0.005) return listed;
                return String.format(java.util.Locale.ROOT, "%.2f", v);
            }
            case "PS3_ANISO": {
                final int n = (int) number(s.replaceFirst("[^0-9].*", ""), 0);
                return n <= 1 ? "" : String.valueOf(Math.min(16, n));
            }
            default: return s;
        }
    }

    /** The internal resolution in twelfths of 1280 x 720, as the game reads it (res_twelfths); no number = 1x. */
    private static int twelfths(String s) {
        double v;
        if (s.endsWith("p")) v = number(s.substring(0, s.length() - 1), 0) / 720;
        else { v = number(s.endsWith("x") ? s.substring(0, s.length() - 1) : s, 0); if (v >= 100) v /= 720; }
        return v <= 0 ? 12 : Math.max(6, Math.min(48, (int) (v * 12 + 0.5)));
    }

    private static double number(String s, double def) {
        try { final double v = Double.parseDouble(s); return Double.isNaN(v) || Double.isInfinite(v) ? def : v; }
        catch (NumberFormatException e) { return def; }
    }

    /** The variable of a menu row's line, null for any other line; its fields in f[0]. */
    private static String line(String l, String[][] f) {
        if (l.startsWith("\uFEFF")) l = l.substring(1);
        final int eq = l.indexOf('=');
        if (eq <= 0) return null;
        final String var = l.substring(0, eq);
        f[0] = l.substring(eq + 1).trim().split(";", -1);
        return var.equals("pid") || !var.matches("\\w+") || f[0].length < 2 ? null : var;
    }

    /** The process that wrote the file and may still run; 0 = none. */
    static int pid(String text) {
        for (String l : text.split("\r?\n")) if (l.startsWith("pid=")) return (int) number(l.substring(4).trim(), 0);
        return 0;
    }

    /** The lines into the rows. Returns the file's new text, "" = no line is left, null = nothing to do. A line with a
     *  mark (a value on trial) and one the rows have no choice for stay; one whose "was" is not the row's any more goes,
     *  but "direct" (no launcher's start, never written on Android) is taken whatever it was. */
    static String absorb(String text, Rows rows) {
        final Map<String, String[]> last = new LinkedHashMap<>();   // of a variable's lines the last one counts
        final String[] lines = text.split("\r?\n");
        final String[][] f = new String[1][];
        for (String l : lines) { final String var = line(l, f); if (var != null) last.put(var, f[0]); }
        final Set<String> gone = new LinkedHashSet<>();
        for (Map.Entry<String, String[]> e : last.entrySet()) {
            final String var = e.getKey();
            final String[] p = e.getValue();
            if (p.length > 2 && (p[2].equals("new") || p[2].equals("started"))) continue;
            if (!rows.set(var, null)) continue;
            final boolean direct = p.length > 2 && p[p.length - 1].equals("direct");
            if (!direct && !canon(var, rows.get(var)).equals(canon(var, p[1])) || rows.set(var, canon(var, p[0]))) gone.add(var);
        }
        if (gone.isEmpty()) return null;
        final StringBuilder keep = new StringBuilder();
        boolean any = false;
        for (String l : lines) {
            final String var = line(l, f);
            if (var != null && gone.contains(var)) continue;
            any |= var != null;
            keep.append(l).append('\n');
        }
        return any ? keep.toString() : "";
    }
}
