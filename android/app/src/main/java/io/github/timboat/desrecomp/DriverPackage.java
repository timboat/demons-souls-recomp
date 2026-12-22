package io.github.timboat.desrecomp;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.OutputStreamWriter;
import java.nio.charset.StandardCharsets;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Checks and unpacks a graphics driver package: the .zip the emulators that use libadrenotools take, with a
 *  meta.json and the driver's .so files at its top (libadrenotools' tools/ADPKG.md). A driver is code that runs
 *  inside the app; this keeps out broken and wrong files, not hostile ones. No Android classes in here:
 *  mac/tests/test_android_gpu_driver.py runs it on a computer. */
final class DriverPackage {
    static final int MAX_ENTRIES = 256, MAX_META = 64 << 10;
    static final long MAX_BYTES = 256L << 20;      // unpacked; Mesa's Turnip is about 10 MB
    /** In front of the driver's own file name. Android's linker gives an app a library that is already loaded when
     *  only the name is the same, and the device's driver is loaded by then: a package whose file is called
     *  vulkan.adreno.so, as that one is, would never be used. */
    static final String PREFIX = "gpu_driver.";
    /** Written last: its presence says the folder is whole. gpu_driver.cpp reads library=, name= and version=. */
    static final String INFO = "driver.txt";

    /** What is wrong with the package, in words for the player. */
    static final class Bad extends IOException {
        Bad(String why) { super(why); }
    }

    /** The values of meta.json's top level as text (Android's org.json in the app). */
    interface MetaReader { Map<String, String> read(String json) throws Exception; }

    final String library, name, version;

    private DriverPackage(String library, String name, String version) {
        this.library = library; this.name = name; this.version = version;
    }

    /** Unpacks zip into the empty folder "to". Throws Bad with the reason; "to" may then hold a part of it. */
    static DriverPackage unpack(File zip, File to, MetaReader reader, int api) throws IOException {
        Map<String, String> meta = null;
        Set<String> libs = new HashSet<>();
        try (ZipFile z = open(zip)) {
            // Every name first, before anything is written
            Set<String> seen = new HashSet<>();
            boolean nested = false;
            for (Enumeration<? extends ZipEntry> en = z.entries(); en.hasMoreElements(); ) {
                String n = en.nextElement().getName();
                if (!safe(n)) throw new Bad("it holds a file with an unsafe path");
                if (!seen.add(n)) throw new Bad("it holds two files with the same name");
                if (seen.size() > MAX_ENTRIES) throw new Bad("it holds too many files for a driver");
                nested |= n.endsWith("/meta.json");
            }
            ZipEntry m = z.getEntry("meta.json");
            if (m == null) throw new Bad(nested ? "its meta.json is inside a folder; it has to be at the top of the .zip"
                                                : "it has no meta.json, so it is not a driver package");
            ByteArrayOutputStream text = new ByteArrayOutputStream();
            try (InputStream in = z.getInputStream(m)) { copy(in, text, MAX_META, "its meta.json is too large"); }
            try { meta = reader.read(new String(text.toByteArray(), StandardCharsets.UTF_8)); }
            catch (Exception e) { throw new Bad("its meta.json cannot be read"); }
            checkMeta(meta, api);

            long left = MAX_BYTES;
            for (String n : seen) {
                // A driver's files are at the top. What else is there (a readme, a licence) is not needed.
                if (!n.endsWith(".so") || n.indexOf('/') >= 0) continue;
                if (!libraryName(n)) throw new Bad("it holds a library with a name that cannot be used");
                File f = new File(to, n);
                try (InputStream in = z.getInputStream(z.getEntry(n)); OutputStream out = new FileOutputStream(f)) {
                    left -= copy(in, out, left, "it is too large for a driver");
                }
                checkElf(f, n);
                if (!f.setReadOnly()) throw new IOException("cannot write " + f);
                libs.add(n);
            }
        }
        String library = meta.get("libraryName");
        if (!libs.contains(library)) throw new Bad("it does not hold the library its meta.json names (" + line(library, 60) + ")");
        // The symbol Android's Vulkan loader looks for in a driver. A Linux build of Mesa has none.
        if (!contains(new File(to, library), "HMI\0".getBytes(StandardCharsets.US_ASCII)))
            throw new Bad("its library is not an Android graphics driver");
        final String own = PREFIX + library;
        if (libs.contains(own)) throw new Bad("it holds a library with a name that cannot be used");
        if (!new File(to, library).renameTo(new File(to, own))) throw new IOException("cannot rename " + library);
        DriverPackage p = new DriverPackage(own, line(meta.get("name"), 60), line(meta.get("driverVersion"), 40));
        try (OutputStreamWriter w = new OutputStreamWriter(new FileOutputStream(new File(to, INFO)), StandardCharsets.UTF_8)) {
            w.write("library=" + p.library + "\nname=" + p.name + "\nversion=" + p.version + "\n");
        }
        return p;
    }

    private static ZipFile open(File zip) throws IOException {
        try { return new ZipFile(zip); }
        catch (IOException | RuntimeException e) { throw new Bad("it is not a .zip file that can be read"); }
    }

    /** A relative path that stays inside, on any system. */
    static boolean safe(String n) {
        if (n.isEmpty() || n.length() > 512 || n.startsWith("/")) return false;
        for (int i = 0; i < n.length(); i++) {
            char c = n.charAt(i);
            if (c < 0x20 || c == 0x7f || c == '\\' || c == ':') return false;
        }
        for (String part : n.split("/", -1)) if (part.equals("..") || part.equals(".")) return false;
        return true;
    }

    /** A plain file name, and not one of libadrenotools' own (the driver's folder is searched before theirs). */
    static boolean libraryName(String n) {
        return n != null && n.matches("[A-Za-z0-9_][A-Za-z0-9._+-]{0,120}\\.so") && !n.equals("libhook_impl.so")
                && !n.equals("libmain_hook.so") && !n.equals("libadrenotools.so");
    }

    private static void checkMeta(Map<String, String> m, int api) throws Bad {
        if (!"1".equals(m.get("schemaVersion"))) throw new Bad("its meta.json is of a kind this app does not know (schemaVersion)");
        if (line(m.get("name"), 60).isEmpty()) throw new Bad("its meta.json has no name");
        if (!libraryName(m.get("libraryName"))) throw new Bad("its meta.json does not name the driver's library (libraryName)");
        int min;
        try { min = Integer.parseInt(String.valueOf(m.get("minApi")).trim()); }
        catch (NumberFormatException e) { throw new Bad("its meta.json does not say which Android it needs (minApi)"); }
        if (min > api) throw new Bad("it needs a newer Android (API " + min + ", this device has " + api + ")");
    }

    private static void checkElf(File f, String n) throws IOException {
        byte[] h = new byte[64];
        int got = 0;
        try (InputStream in = new java.io.FileInputStream(f)) {
            for (int r; got < h.length && (r = in.read(h, got, h.length - got)) > 0; ) got += r;
        }
        boolean elf = got == h.length && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F';
        // 64-bit, little-endian, a shared object (ET_DYN), for AArch64 (183)
        if (!elf || h[4] != 2 || h[5] != 1 || h[16] != 3 || h[17] != 0 || (h[18] & 0xff) != 183 || h[19] != 0)
            throw new Bad(n + " in it is not a library for 64-bit ARM");
    }

    private static boolean contains(File f, byte[] what) throws IOException {
        try (InputStream in = new java.io.BufferedInputStream(new java.io.FileInputStream(f), 1 << 16)) {
            int k = 0;   // enough for a pattern whose first byte appears only once in it
            for (int c; (c = in.read()) >= 0; ) {
                k = c == what[k] ? k + 1 : c == what[0] ? 1 : 0;
                if (k == what.length) return true;
            }
        }
        return false;
    }

    private static long copy(InputStream in, OutputStream out, long max, String tooLarge) throws IOException {
        byte[] b = new byte[1 << 16];
        long n = 0;
        for (int r; (r = in.read(b)) > 0; ) {
            if ((n += r) > max) throw new Bad(tooLarge);
            out.write(b, 0, r);
        }
        return n;
    }

    /** Text from the package, on one line and not too long. */
    static String line(String s, int max) {
        if (s == null) return "";
        s = s.replaceAll("\\p{Cntrl}", " ").trim();
        return s.length() > max ? s.substring(0, max) : s;
    }
}
