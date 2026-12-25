package org.realgamers.ut99;

import android.content.Context;
import android.os.Build;
import android.os.Environment;
import java.io.*;
import java.util.*;

/**
 * Checks the data folder: the player's own Unreal Tournament folder, copied to the device as it is (retail or GOTY; file names in any
 * case; maps as .unr or .unr.uz). The check looks for the folders the game cannot run without and a few files in each; it is not a
 * list of the whole game, so custom content and trimmed installs pass.
 */
public final class DataCheck {
    /** folder, then files of which each must be there (a map also as .unr.uz) */
    static final String[][] NEED = {
        {"Maps", "Entry.unr", "UT-Logo-Map.unr", "CityIntro.unr", "DM-Deck16][.unr"},
        {"Textures", "GenFX.utx", "Skaarj.utx", "UTtech1.utx"},
        {"Sounds", "Announcer.uax"},
        {"Music", "Run.umx", "utmenu23.umx"},
        {"System"},
    };
    public int maps, compressed;
    public String apkCommit;
    public final List<String> missing = new ArrayList<>();
    public boolean dataRootExists, accessOk;

    public boolean required() { return dataRootExists && accessOk && missing.isEmpty(); }

    /** True if `root` is outside the app's own storage and the app does not (yet) hold "All files access". */
    public static boolean needsAllFilesAccess(Context c, File root) {
        String p = root.getAbsolutePath();
        boolean own = p.startsWith(c.getFilesDir().getAbsolutePath()) || p.contains("/Android/data/" + c.getPackageName());
        return !own && Build.VERSION.SDK_INT >= 30 && !Environment.isExternalStorageManager();
    }

    static String apkCommit(Context c) {
        try (BufferedReader in = new BufferedReader(new InputStreamReader(c.getAssets().open("build.txt")))) {
            String l; while ((l = in.readLine()) != null) if (l.startsWith("commit ")) return l.substring(7).trim();
        } catch (IOException e) { }
        return null;
    }

    public static DataCheck run(Context c, File root) {
        DataCheck r = new DataCheck();
        r.apkCommit = apkCommit(c);
        r.dataRootExists = root.isDirectory(); r.accessOk = !needsAllFilesAccess(c, root);
        if (!r.dataRootExists || !r.accessOk) return r;
        for (String[] need : NEED) {
            List<File> ds = GameLayout.dirs(root, need[0]);
            if (ds.isEmpty()) { r.missing.add(need[0] + "/"); continue; }
            Set<String> names = new HashSet<>();
            for (File d : ds) { String[] fs = d.list(); if (fs != null) for (String f : fs) names.add(f.toLowerCase(Locale.ROOT)); }
            for (int i = 1; i < need.length; i++) { String n = need[i].toLowerCase(Locale.ROOT); if (!names.contains(n) && !names.contains(n + ".uz")) r.missing.add(need[0] + "/" + need[i]); }
            if (need[0].equals("Maps")) for (String n : names) { if (n.endsWith(".unr")) r.maps++; else if (n.endsWith(".unr.uz") && !names.contains(n.substring(0, n.length() - 3))) r.compressed++; }
        }
        return r;
    }

    public String summary() {
        if (!dataRootExists) return "Data folder does not exist.";
        if (!accessOk) return "The app needs \"All files access\" to read this folder.";
        StringBuilder b = new StringBuilder("Unreal Tournament folder: " + maps + " maps" + (compressed > 0 ? " and " + compressed + " compressed maps" : ""));
        if (!missing.isEmpty()) { b.append(". Missing ").append(missing.size()).append(": "); for (int i = 0; i < Math.min(8, missing.size()); i++) b.append(i > 0 ? ", " : "").append(missing.get(i)); }
        return b.toString();
    }
}
