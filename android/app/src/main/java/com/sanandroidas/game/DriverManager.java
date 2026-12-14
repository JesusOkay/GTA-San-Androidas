package com.sanandroidas.game;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.system.Os;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

import org.json.JSONObject;

/**
 * Custom Vulkan driver packages (task DRV, docs/modern/11-vulkan-drivers.md).
 *
 * <p>Packages live under {@code files/vkdrivers/<pkg>/} with ADPKG-style
 * {@code meta.json} ({@code name, description, author, packageVersion, vendor,
 * driverVersion, minApi, libraryName}) plus the driver {@code .so}. Applies
 * ONLY to the native Vulkan backend ({@code MA_RENDERER=vulkan}); ANGLE (the
 * default GLES path) cannot use custom drivers (audit 11 V2).
 *
 * <p>Import flow (menu owner wires the picker): {@code IMPORT DRIVER} launches
 * {@link #openImportPicker(Activity, int)} ({@code ACTION_OPEN_DOCUMENT} for a
 * {@code .zip}); the result goes to {@link #importZip(Activity, Uri)} which
 * validates (zip-slip safe, aarch64 ELF, library from {@code meta.json}
 * exists, size limits) and rejects with a reason string otherwise. Selection
 * ({@code vulkan.driver = system | <pkg>}) applies at NEXT start (label it in
 * the menu); REMOVE deletes a non-selected package; INFO shows
 * {@code infoString()}. A marker file written before a custom driver loads is
 * cleared after 300 good frames; when the marker exists at startup the app
 * falls back to the system driver and logs why (crash-loop guard; the native
 * side mirrors this in {@code driver_manager.cpp}).
 *
 * <p>GameActivity hook (2-3 lines, menu owner adds): call
 * {@link #earlyInit(Activity)} before the game thread starts (it sets
 * {@code MA_VK_DRIVER} / {@code MA_VK_DRIVER_ROOT} / {@code MA_VK_HOOK_DIR} env from the saved
 * selection and checks the crash marker); after each present the host calls
 * the native frame-note (see JNI names in the DRV report).
 */
public final class DriverManager {
    private static final String TAG = "SanAndroidas";
    private static final String ROOT_NAME = "vkdrivers";
    private static final String SELECTED = "selected";
    private static final String ATTEMPT = "attempt.json";
    private static final int GOOD_FRAMES_TO_CLEAR = 300;

    // Validation limits (mirror driver_manager.hpp).
    private static final long MAX_ZIP_BYTES = 250L << 20;
    private static final long MAX_SO_BYTES = 120L << 20;
    private static final long MAX_PACKAGE_BYTES = 300L << 20;
    private static final int MAX_ZIP_ENTRIES = 64;

    private DriverManager() {}

    // ---- paths ----

    public static File root(Activity a) {
        return new File(a.getFilesDir(), ROOT_NAME);
    }

    // ---- selection (vulkan.driver = system | <pkg>, next-start) ----

    /** Saved selection, or {@code "system"} when unset/invalid. */
    public static String selected(Activity a) {
        File f = new File(root(a), SELECTED);
        if (!f.isFile()) {
            return "system";
        }
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            String s = r.readLine();
            if (s == null) {
                return "system";
            }
            s = s.trim();
            if (s.isEmpty() || s.equals("system")) {
                return "system";
            }
            return sanitizeId(s).isEmpty() ? "system" : s;
        } catch (IOException e) {
            return "system";
        }
    }

    /** Persists the selection; only a validated package (or system) sticks. */
    public static boolean setSelected(Activity a, String id) {
        File root = root(a);
        //noinspection ResultOfMethodCallIgnored
        root.mkdirs();
        if (id == null || id.equals("system")) {
            return writeText(new File(root, SELECTED), "system\n");
        }
        if (!sanitizeId(id).equals(id)) {
            return false;
        }
        if (validatePackage(new File(root, id)) != null) {
            return false;  // reason string ignored here; menu shows validatePackage()
        }
        return writeText(new File(root, SELECTED), id + "\n");
    }

    // ---- package metadata ----

    public static final class Pkg {
        public String id, name, description, author, packageVersion, vendor, driverVersion, libraryName;
        public int minApi;
    }

    /** Null when valid; otherwise a human-readable rejection reason. */
    public static String validatePackage(File dir) {
        if (dir == null || !dir.isDirectory()) {
            return "package directory missing";
        }
        if (sanitizeId(dir.getName()).isEmpty()) {
            return "bad package id";
        }
        if (dirSize(dir) > MAX_PACKAGE_BYTES) {
            return "package larger than 300 MB";
        }
        File meta = new File(dir, "meta.json");
        if (!meta.isFile() || meta.length() > 64 * 1024) {
            return "meta.json missing or larger than 64 KiB";
        }
        Pkg p;
        try {
            p = readMeta(meta, dir.getName());
        } catch (Exception e) {
            return "meta.json: " + e.getMessage();
        }
        if (p.minApi > Build.VERSION.SDK_INT) {
            return "package needs API " + p.minApi + " (device " + Build.VERSION.SDK_INT + ")";
        }
        File so = new File(dir, p.libraryName);
        String elfWhy = elfCheckAarch64(so);
        if (elfWhy != null) {
            return elfWhy + ": " + p.libraryName;
        }
        return null;
    }

    public static List<Pkg> list(Activity a) {
        List<Pkg> out = new ArrayList<>();
        File root = root(a);
        File[] dirs = root.listFiles();
        if (dirs == null) {
            return out;
        }
        for (File d : dirs) {
            if (!d.isDirectory()) {
                continue;
            }
            if (validatePackage(d) == null) {
                try {
                    out.add(readMeta(new File(d, "meta.json"), d.getName()));
                } catch (Exception ignored) {
                }
            }
        }
        return out;
    }

    public static boolean remove(Activity a, String id) {
        if (sanitizeId(id).isEmpty() || selected(a).equals(id)) {
            return false;  // never delete the selected package under the loader
        }
        File dir = new File(root(a), id);
        return dir.isDirectory() && deleteTree(dir);
    }

    public static String infoString(Pkg p) {
        return p.name + " " + p.packageVersion + " (" + p.vendor + " " + p.driverVersion
                + ", minApi " + p.minApi + ", by " + p.author + ")";
    }

    // ---- import (SAF picker + zip) ----

    /** Menu action IMPORT DRIVER: launches the zip picker. */
    public static void openImportPicker(Activity a, int requestCode) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("application/zip");
        i.putExtra(Intent.EXTRA_MIME_TYPES, new String[]{"application/zip", "application/octet-stream"});
        a.startActivityForResult(i, requestCode);
    }

    /**
     * Validates + extracts the picked zip into {@code files/vkdrivers/<pkg>/}.
     * Returns null on success, else a rejection reason for the menu INFO line.
     * The top-level folder (or the zip root) must contain meta.json; the
     * package id is the folder name (sanitized) or meta name slug.
     */
    public static String importZip(Activity a, Uri uri) {
        File root = root(a);
        //noinspection ResultOfMethodCallIgnored
        root.mkdirs();
        File staging = new File(root, ".staging-" + System.currentTimeMillis());
        if (!staging.mkdirs()) {
            return "cannot create staging dir";
        }
        try {
            long total = 0;
            int entries = 0;
            try (InputStream in = new BufferedInputStream(a.getContentResolver().openInputStream(uri));
                 ZipInputStream z = new ZipInputStream(in)) {
                ZipEntry e;
                while ((e = z.getNextEntry()) != null) {
                    if (++entries > MAX_ZIP_ENTRIES) {
                        return fail(staging, "zip has too many entries (max 64)");
                    }
                    String name = e.getName();
                    if (!zipEntrySafe(name)) {
                        return fail(staging, "unsafe zip entry: " + name);
                    }
                    File out = new File(staging, name);
                    if (!out.getCanonicalPath().startsWith(staging.getCanonicalPath() + File.separator)
                            && !out.getCanonicalPath().equals(staging.getCanonicalPath())) {
                        return fail(staging, "zip entry escapes its directory: " + name);
                    }
                    if (e.isDirectory()) {
                        //noinspection ResultOfMethodCallIgnored
                        out.mkdirs();
                        continue;
                    }
                    //noinspection ResultOfMethodCallIgnored
                    out.getParentFile().mkdirs();
                    try (OutputStream o = new BufferedOutputStream(new FileOutputStream(out))) {
                        byte[] buf = new byte[65536];
                        int n;
                        while ((n = z.read(buf)) > 0) {
                            total += n;
                            if (total > MAX_PACKAGE_BYTES + (10L << 20)) {
                                return fail(staging, "zip payload too large");
                            }
                            o.write(buf, 0, n);
                        }
                    }
                    z.closeEntry();
                }
            }
            // Locate meta.json: staging/meta.json or staging/<single-dir>/meta.json.
            File pkgDir = new File(staging, "meta.json").isFile() ? staging : null;
            if (pkgDir == null) {
                File[] kids = staging.listFiles();
                if (kids != null) {
                    for (File k : kids) {
                        if (k.isDirectory() && new File(k, "meta.json").isFile()) {
                            if (pkgDir != null) {
                                return fail(staging, "zip must contain one package (found several)");
                            }
                            pkgDir = k;
                        }
                    }
                }
            }
            if (pkgDir == null) {
                return fail(staging, "zip has no meta.json (top level or single folder)");
            }
            Pkg p;
            try {
                p = readMeta(new File(pkgDir, "meta.json"), pkgDir.getName());
            } catch (Exception ex) {
                return fail(staging, "meta.json: " + ex.getMessage());
            }
            String id = sanitizeId(pkgDir == staging ? slug(p.name) : pkgDir.getName());
            if (id.isEmpty()) {
                id = slug(p.name);
            }
            if (id.isEmpty()) {
                return fail(staging, "cannot derive a package id");
            }
            File dest = new File(root, id);
            if (dest.exists()) {
                return fail(staging, "package '" + id + "' already installed (remove it first)");
            }
            if (!pkgDir.renameTo(dest)) {
                return fail(staging, "cannot move package into place");
            }
            //noinspection ResultOfMethodCallIgnored
            staging.delete();  // staging is now empty (or is dest's old parent)
            String why = validatePackage(dest);
            if (why != null) {
                deleteTree(dest);
                return why;
            }
            if (p.minApi > Build.VERSION.SDK_INT) {
                deleteTree(dest);
                return "package needs API " + p.minApi;
            }
            Log.i(TAG, "[VKDRIVER] imported '" + id + "': " + p.name);
            return null;
        } catch (IOException e) {
            return fail(staging, "import failed: " + e.getMessage());
        }
    }

    // ---- crash-loop guard + early init (called before the game thread) ----

    /**
     * Call from GameActivity before starting the game thread (the 2-3 line
     * hook): checks the crash marker, falls back to system with a log line
     * when the last custom-driver boot died, and exports the selection as
     * {@code MA_VK_DRIVER} / {@code MA_VK_DRIVER_ROOT} / {@code MA_VK_HOOK_DIR} for the native loader.
     */
    public static void earlyInit(Activity a) {
        File root = root(a);
        String sel = selected(a);
        // Exported for the native menu (VULKAN DRIVERS page) on every path
        // below: MA_VK_DRIVER_ROOT is also the package root when no custom
        // driver is selected (the menu lists SYSTEM only then).
        setEnv("MA_VK_DRIVER_ROOT", root.getAbsolutePath());
        File marker = new File(root, ATTEMPT);
        if (marker.isFile() && markerPid(marker) == android.os.Process.myPid()) {
            // Written by this process (activity recreated by rotation/fold while
            // the game keeps running): not evidence of a crash.
            return;
        }
        if (marker.isFile()) {
            String bad = markerPkg(marker);
            Log.w(TAG, "[VKDRIVER] previous boot with '" + bad + "' did not clear its marker; "
                    + "falling back to the system driver");
            // Quarantine: rename so it cannot be picked again without reinstall.
            if (bad != null && !bad.isEmpty() && !bad.equals("system")) {
                File pkg = new File(root, bad);
                if (pkg.isDirectory()) {
                    //noinspection ResultOfMethodCallIgnored
                    pkg.renameTo(new File(root, bad + ".bad"));
                }
            }
            //noinspection ResultOfMethodCallIgnored
            marker.delete();
            setEnv("MA_VK_DRIVER", "system");
            if (sel.equals("system") == false) {
                setSelected(a, "system");
            }
            return;
        }
        if (sel.equals("system")) {
            setEnv("MA_VK_DRIVER", "system");
            return;
        }
        File pkg = new File(root, sel);
        if (validatePackage(pkg) != null) {
            Log.w(TAG, "[VKDRIVER] selected '" + sel + "' is invalid; using system driver");
            setEnv("MA_VK_DRIVER", "system");
            return;
        }
        setEnv("MA_VK_DRIVER", sel);
        setEnv("MA_VK_DRIVER_ROOT", root.getAbsolutePath());
        setEnv("MA_VK_HOOK_DIR", a.getApplicationInfo().nativeLibraryDir);
        // The native loader writes its own attempt marker before
        // adrenotools_open_libvulkan (driver_manager::mark_attempt); the Java
        // marker below covers deaths before native init runs.
        writeText(marker, "{\"pkgId\":\"" + sel + "\",\"pid\":\"" + android.os.Process.myPid() + "\"}\n");
    }

    /** Clears the crash marker after {@link #GOOD_FRAMES_TO_CLEAR} good frames. */
    public static void noteGoodFrames(Activity a, int framesSinceLoad) {
        if (framesSinceLoad >= GOOD_FRAMES_TO_CLEAR) {
            //noinspection ResultOfMethodCallIgnored
            new File(root(a), ATTEMPT).delete();
        }
    }

    // ---- helpers ----

    private static String markerField(File marker, String key) {
        String line = readFirstLine(marker);
        if (line == null) {
            return null;
        }
        String k = "\"" + key + "\":\"";
        int i = line.indexOf(k);
        if (i < 0) {
            return null;
        }
        int j = line.indexOf('"', i + k.length());
        return j < 0 ? null : line.substring(i + k.length(), j);
    }

    private static String markerPkg(File marker) {
        String id = markerField(marker, "pkgId");
        return id != null ? id : readFirstLine(marker);
    }

    private static int markerPid(File marker) {
        try {
            String p = markerField(marker, "pid");
            return p == null ? -1 : Integer.parseInt(p);
        } catch (NumberFormatException e) {
            return -1;
        }
    }

    static String sanitizeId(String raw) {
        if (raw == null || raw.isEmpty() || raw.length() > 64) {
            return "";
        }
        for (int i = 0; i < raw.length(); i++) {
            char c = raw.charAt(i);
            if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9')
                    && c != '_' && c != '-' && c != '.') {
                return "";
            }
        }
        return raw.equals(".") || raw.equals("..") ? "" : raw;
    }

    private static String slug(String name) {
        if (name == null) {
            return "";
        }
        String s = name.toLowerCase(java.util.Locale.ROOT).replaceAll("[^a-z0-9]+", "-")
                .replaceAll("^-+|-+$", "");
        return s.length() > 64 ? s.substring(0, 64) : s;
    }

    static boolean zipEntrySafe(String name) {
        if (name == null || name.isEmpty() || name.length() > 256) {
            return false;
        }
        if (name.startsWith("/") || name.startsWith("\\") || name.contains("\\")) {
            return false;
        }
        if (name.length() >= 2 && name.charAt(1) == ':' && Character.isLetter(name.charAt(0))) {
            return false;
        }
        String[] parts = name.split("/", -1);
        for (int i = 0; i < parts.length; i++) {
            String p = parts[i];
            // A directory entry ends in '/' (e.g. "Grand Theft Auto San Andreas/"),
            // so its last part is empty: allowed there only, never mid-path ("a//b").
            boolean dirTail = i == parts.length - 1 && i > 0;
            if ((p.isEmpty() && !dirTail) || p.equals(".") || p.equals("..") || p.length() > 128) {
                return false;
            }
        }
        return true;
    }

    /** Minimal aarch64 ELF check (magic + class64 + LE + EM_AARCH64). Null = ok. */
    static String elfCheckAarch64(File so) {
        if (so == null || !so.isFile()) {
            return "driver library missing";
        }
        if (so.length() < 64 || so.length() > MAX_SO_BYTES) {
            return "driver library size out of range";
        }
        try (InputStream in = new BufferedInputStream(new FileInputStream(so))) {
            byte[] e = new byte[64];
            int n = 0;
            while (n < 64) {
                int r = in.read(e, n, 64 - n);
                if (r < 0) {
                    break;
                }
                n += r;
            }
            if (n < 64 || e[0] != 0x7f || e[1] != 'E' || e[2] != 'L' || e[3] != 'F') {
                return "not an ELF file";
            }
            if (e[4] != 2) {
                return "ELF is not 64-bit";
            }
            if (e[5] != 1) {
                return "ELF is not little-endian";
            }
            int machine = (e[18] & 0xff) | ((e[19] & 0xff) << 8);
            if (machine != 183) {
                return "ELF machine is not AArch64";
            }
            return null;
        } catch (IOException ex) {
            return "cannot open driver library";
        }
    }

    private static Pkg readMeta(File meta, String idHint) throws Exception {
        StringBuilder sb = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new FileReader(meta))) {
            String l;
            while ((l = r.readLine()) != null) {
                sb.append(l).append('\n');
                if (sb.length() > 64 * 1024) {
                    throw new Exception("larger than 64 KiB");
                }
            }
        }
        JSONObject j = new JSONObject(sb.toString());
        Pkg p = new Pkg();
        p.id = sanitizeId(idHint);
        p.name = j.optString("name", "");
        p.description = j.optString("description", "");
        p.author = j.optString("author", "");
        p.packageVersion = j.optString("packageVersion", "");
        p.vendor = j.optString("vendor", "");
        p.driverVersion = j.optString("driverVersion", "");
        p.libraryName = j.optString("libraryName", "");
        p.minApi = j.optInt("minApi", -1);
        if (p.name.isEmpty() || p.author.isEmpty() || p.packageVersion.isEmpty()
                || p.driverVersion.isEmpty() || p.libraryName.isEmpty()
                || !(p.vendor.equals("Qualcomm") || p.vendor.equals("Mesa"))
                || p.minApi < 21 || p.minApi > 35 || !p.libraryName.endsWith(".so")
                || p.libraryName.contains("/") || p.libraryName.contains("\\")) {
            throw new Exception("missing/invalid required field");
        }
        return p;
    }

    private static long dirSize(File d) {
        long total = 0;
        File[] kids = d.listFiles();
        if (kids == null) {
            return 0;
        }
        for (File k : kids) {
            if (k.isDirectory()) {
                total += dirSize(k);
            } else {
                total += k.length();
            }
        }
        return total;
    }

    private static boolean deleteTree(File d) {
        File[] kids = d.listFiles();
        boolean ok = true;
        if (kids != null) {
            for (File k : kids) {
                ok &= k.isDirectory() ? deleteTree(k) : k.delete();
            }
        }
        return d.delete() && ok;
    }

    private static boolean writeText(File f, String s) {
        try (FileWriter w = new FileWriter(f, false)) {
            w.write(s);
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    private static String readFirstLine(File f) {
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            String s = r.readLine();
            if (s == null) {
                return "";
            }
            // attempt.json is {"pkgId":"<id>"}; extract without org.json.
            int i = s.indexOf("pkgId");
            if (i < 0) {
                return s.trim();
            }
            int q1 = s.indexOf('"', i + 6);
            int q2 = q1 < 0 ? -1 : s.indexOf('"', q1 + 1);
            return q1 < 0 || q2 < 0 ? "" : s.substring(q1 + 1, q2);
        } catch (IOException e) {
            return "";
        }
    }

    private static String fail(File staging, String why) {
        deleteTree(staging);
        //noinspection ResultOfMethodCallIgnored
        staging.delete();
        return why;
    }

    private static void setEnv(String k, String v) {
        try {
            Os.setenv(k, v, true);
        } catch (Exception e) {
            Log.w(TAG, "[VKDRIVER] setenv failed: " + e.getMessage());
        }
    }
}
