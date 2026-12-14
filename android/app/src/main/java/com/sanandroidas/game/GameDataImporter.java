package com.sanandroidas.game;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Phone-only game import: picks a .zip of the user's own PC 1.0 US game
 * folder (no PC/adb needed) and streams it into private storage
 * (files/game), the same target tools/android/import-game.sh writes to.
 *
 * <p>Flow mirrors DriverManager.importZip (SAF picker + zip, zip-slip safe,
 * staging dir + atomic publish) but with game limits and game validation:
 * the zip must contain gta_sa.exe (case-insensitive) at its root or inside
 * one single top-level folder (e.g. a full delivery zip with juego/).
 * Anything else is kept: models, audio, data. On success the activity
 * restarts and preflight() finds files/game/gta_sa.exe.
 */
public final class GameDataImporter {
    private static final String TAG = "SanAndroidas";
    private static final long MAX_ZIP_BYTES = 8L << 30;
    private static final int MAX_ZIP_ENTRIES = 15000;
    private static final int MIN_GAME_FILES = 50;

    private GameDataImporter() {}

    /** Launches the .zip picker for the game import button. */
    public static void openGamePicker(Activity a, int requestCode) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("application/zip");
        i.putExtra(Intent.EXTRA_MIME_TYPES, new String[]{"application/zip", "application/octet-stream"});
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        a.startActivityForResult(i, requestCode);
    }

    /**
     * Validates + extracts the picked zip into files/game.
     * Returns null on success, else a human-readable rejection reason.
     * Runs on a background thread (takes minutes for ~5 GB).
     */
    public static String importGameZip(Activity a, Uri uri) {
        File files = a.getFilesDir();
        File staging = new File(files, "game.partial");
        File dest = new File(files, "game");
        deleteTree(staging);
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
                        return fail(staging, "zip has too many entries (max 15000)");
                    }
                    String name = e.getName();
                    if (!zipEntrySafe(name)) {
                        return fail(staging, "unsafe zip entry: " + name);
                    }
                    File out = new File(staging, name);
                    String stagingPath = staging.getCanonicalPath();
                    String outPath = out.getCanonicalPath();
                    if (!outPath.equals(stagingPath) && !outPath.startsWith(stagingPath + File.separator)) {
                        return fail(staging, "zip entry escapes its directory: " + name);
                    }
                    if (e.isDirectory()) {
                        //noinspection ResultOfMethodCallIgnored
                        out.mkdirs();
                        continue;
                    }
                    File parent = out.getParentFile();
                    if (parent != null) {
                        //noinspection ResultOfMethodCallIgnored
                        parent.mkdirs();
                    }
                    try (OutputStream o = new BufferedOutputStream(new FileOutputStream(out))) {
                        byte[] buf = new byte[65536];
                        int n;
                        while ((n = z.read(buf)) > 0) {
                            total += n;
                            if (total > MAX_ZIP_BYTES) {
                                return fail(staging, "zip payload too large (max 8 GB)");
                            }
                            o.write(buf, 0, n);
                        }
                    }
                    z.closeEntry();
                    if ((entries % 200) == 0) {
                        Log.i(TAG, "[GAME] importing... " + entries + " entries");
                    }
                }
            }
            if (entries == 0) {
                return fail(staging, "zip is empty");
            }
            File gameRoot = findGameRoot(staging);
            if (gameRoot == null) {
                return fail(staging, "zip has no gta_sa.exe (put your PC 1.0 US game folder in the .zip)");
            }
            if (!gameRoot.equals(staging)) {
                File tmp = new File(files, "game.staged");
                deleteTree(tmp);
                if (!gameRoot.renameTo(tmp)) {
                    return fail(staging, "cannot move game folder into place");
                }
                deleteTree(staging);
                if (!tmp.renameTo(staging)) {
                    deleteTree(tmp);
                    return "cannot move game folder into place";
                }
            }
            int count = countFiles(staging);
            if (count < MIN_GAME_FILES) {
                return fail(staging, "game looks incomplete (" + count + " files)");
            }
            deleteTree(dest);
            if (!staging.renameTo(dest)) {
                return "cannot publish game (no space?)";
            }
            Log.i(TAG, "[GAME] imported " + count + " files from zip");
            return null;
        } catch (IOException e) {
            return fail(staging, "import failed: " + e.getMessage());
        }
    }

    private static File findGameRoot(File staging) {
        if (containsExe(staging)) {
            return staging;
        }
        File[] kids = staging.listFiles();
        if (kids == null) {
            return null;
        }
        File found = null;
        for (File k : kids) {
            if (k.isDirectory() && containsExe(k)) {
                if (found != null) {
                    return null;  // several candidates: ask for a cleaner zip
                }
                found = k;
            }
        }
        return found;
    }

    private static boolean containsExe(File dir) {
        File[] kids = dir.listFiles();
        if (kids == null) {
            return false;
        }
        for (File k : kids) {
            if (!k.isDirectory() && k.getName().equalsIgnoreCase("gta_sa.exe")) {
                return true;
            }
        }
        return false;
    }

    private static int countFiles(File d) {
        int n = 0;
        File[] kids = d.listFiles();
        if (kids == null) {
            return 0;
        }
        for (File k : kids) {
            n += k.isDirectory() ? countFiles(k) : 1;
        }
        return n;
    }

    static boolean zipEntrySafe(String name) {
        if (name == null || name.isEmpty() || name.length() > 512) {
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
            if ((p.isEmpty() && !dirTail) || p.equals(".") || p.equals("..") || p.length() > 256) {
                return false;
            }
        }
        return true;
    }

    private static boolean deleteTree(File d) {
        if (d == null || !d.exists()) {
            return true;
        }
        File[] kids = d.listFiles();
        boolean ok = true;
        if (kids != null) {
            for (File k : kids) {
                ok &= k.isDirectory() ? deleteTree(k) : k.delete();
            }
        }
        return d.delete() && ok;
    }

    private static String fail(File staging, String why) {
        deleteTree(staging);
        //noinspection ResultOfMethodCallIgnored
        staging.delete();
        return why;
    }
}
