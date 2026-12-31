package org.realgamers.ut99;

import android.content.Context;
import android.content.SharedPreferences;
import android.system.Os;
import java.io.*;
import java.nio.file.Files;
import java.util.*;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Builds the directory tree OldUnreal 469e expects, inside the app's private storage, from (a) the APK payload (engine modules, glibc
 * and libraries as extracted native libraries; 469e's own packages, fonts and ini files as assets) and (b) the player's own Unreal
 * Tournament folder, copied to the device as it is. Nothing of the game is inside the APK.
 *
 *   files/glibc            symlinks: libc.so.6 ... -> native library dir     (the loader's --library-path)
 *   files/gconv            glibc charset converters                          (GCONV_PATH)
 *   files/patch            469e's System, Textures, SystemLocalized, Help, Web (unpacked from assets/patch.zip when the build changes)
 *   files/maps             the install's compressed maps (.unr.uz), decompressed by the engine's own ucc (MapUnpack)
 *   files/game/System64    engine modules and the executables (symlinks), 469e's ini files and Fonts (copies)
 *   files/game/System      469e's packages, then the install's that 469e does not replace (symlinks; names compared without case)
 *   files/game/Textures    the HD pack (<data>/HDTextures) first, then 469e's, then the install's (symlinks)
 *   files/game/Maps        the install's .unr files (Maps and maps) and files/maps (symlinks)
 *   files/game/{Sounds,Music}   symlinks to the install's folders
 *   files/game/Save        saved games (a real folder; RecompLauncher backs it up with User.ini: SaveDoor)
 *   files/config/UnrealTournament.ini, User.ini   the settings (from 469e's Default.ini / DefUser.ini once; the menus change them)
 */
public final class GameLayout {
    public static final String PREFS = "ut99", KEY_DATA = "dataDir", KEY_PATCH = "patchBuild", DEFAULT_SHARED = "/sdcard/UnrealTournament";

    public static File dataRoot(Context c) {
        SharedPreferences p = c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        return new File(p.getString(KEY_DATA, DEFAULT_SHARED));
    }
    public static void setDataRoot(Context c, String path) { c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY_DATA, path).apply(); }

    static void clearDir(File d) { File[] fs = d.listFiles(); if (fs != null) for (File f : fs) { if (f.isDirectory() && !Files.isSymbolicLink(f.toPath())) { clearDir(f); } f.delete(); } }
    static void link(File target, File link) throws Exception {
        if (link.exists() || Files.isSymbolicLink(link.toPath())) link.delete();
        Os.symlink(target.getPath(), link.getPath());
    }
    static void copy(InputStream in, File d) throws IOException {
        try (InputStream i = in; OutputStream out = new FileOutputStream(d)) { byte[] buf = new byte[65536]; int k; while ((k = i.read(buf)) > 0) out.write(buf, 0, k); }
    }
    static String[] assetList(Context c, String dir) { try { return c.getAssets().list(dir); } catch (IOException e) { return new String[0]; } }

    public static File game(Context c) { return new File(c.getFilesDir(), "game"); }
    public static File sys64(Context c) { return new File(game(c), "System64"); }

    /** The installer extracted the x86_64 libraries (ChromeOS on Intel/AMD, the x86_64 emulator), not the arm64 ones. */
    public static boolean x86(Context c) { return c.getApplicationInfo().nativeLibraryDir.endsWith("x86_64"); }
    /** An engine executable's name for this ABI: ut-bin -> ut-bin-arm64 or ut-bin-amd64. */
    public static String exe(Context c, String base) { return base + (x86(c) ? "-amd64" : "-arm64"); }
    public static File patch(Context c) { return new File(c.getFilesDir(), "patch"); }
    public static File maps(Context c) { File d = new File(c.getFilesDir(), "maps"); d.mkdirs(); return d; }
    public static File config(Context c) { File d = new File(c.getFilesDir(), "config"); d.mkdirs(); return d; }
    public static File systemIni(Context c) { return new File(config(c), "UnrealTournament.ini"); }
    public static File userIni(Context c) { return new File(config(c), "User.ini"); }

    /** The install's folder `name` whatever its case ("Maps" and "maps" are two folders in a GOTY install: all matches). */
    public static List<File> dirs(File data, String name) {
        List<File> out = new ArrayList<>(); File[] fs = data.listFiles();
        if (fs != null) { Arrays.sort(fs); for (File f : fs) if (f.isDirectory() && f.getName().equalsIgnoreCase(name)) out.add(f); }
        return out;
    }

    /** The player's own System folder in the data folder (where 469e on Windows writes demos and screenshots), made when missing. */
    static File playerSystem(File data) { List<File> s = dirs(data, "System"); File d = s.isEmpty() ? new File(data, "System") : s.get(0); d.mkdirs(); return d; }

    /**
     * Files the game writes into System64 (its working folder) that belong to the player: recorded demos (*.dem) move to the player's
     * System folder (screenshots go there directly: System64/Screenshots is a link to its Screenshots folder; a real folder left by an
     * older build is moved without overwriting), the Demo Manager's udemo.ini is kept in files/config. System64 is emptied at
     * every start, so this runs before that and after each session. Only real files are moved (demos linked in from the data folder
     * are links). Returns the number of files kept.
     */
    public static int keepPlayerFiles(Context c, File data) {
        File sys64 = sys64(c); int n = 0;
        File[] fs = sys64.listFiles(); if (fs == null) return 0;
        File dest = null;
        for (File f : fs) {
            if (Files.isSymbolicLink(f.toPath())) continue;
            try {
                if (f.isFile() && f.getName().toLowerCase(Locale.ROOT).endsWith(".dem")) {
                    if (dest == null) dest = playerSystem(data);
                    moveFile(f, new File(dest, f.getName())); n++;
                } else if (f.isDirectory() && f.getName().equalsIgnoreCase("Screenshots")) {
                    if (dest == null) dest = playerSystem(data);
                    File shots = new File(dest, "Screenshots"); shots.mkdirs();
                    File[] ss = f.listFiles(); if (ss != null) for (File s : ss) if (s.isFile()) { moveFile(s, freeName(shots, s.getName())); n++; }
                } else if (f.isFile() && f.getName().equalsIgnoreCase("udemo.ini")) {
                    copy(new FileInputStream(f), new File(config(c), "udemo.ini")); n++;
                }
            } catch (IOException e) { android.util.Log.w("UTLAYOUT", "keeping " + f + ": " + e); }
        }
        return n;
    }
    /** dir/name, or dir/name-1.ext, -2 ... when taken (screenshot numbers start again in an empty folder). */
    static File freeName(File dir, String name) {
        File f = new File(dir, name); int dot = name.lastIndexOf('.'); String b = dot > 0 ? name.substring(0, dot) : name, e = dot > 0 ? name.substring(dot) : "";
        for (int i = 1; f.exists(); i++) f = new File(dir, b + "-" + i + e);
        return f;
    }
    static void moveFile(File from, File to) throws IOException {
        Files.move(from.toPath(), to.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);   // another file system: copied, then deleted
    }

    /** The map whose name matches `name` (with or without .unr) ignoring case, in the laid-out Maps folder, or null. */
    public static String findMap(Context c, String name) {
        String n = name.toLowerCase(Locale.ROOT); if (!n.endsWith(".unr")) n += ".unr";
        String[] fs = new File(game(c), "Maps").list(); if (fs == null) return null;
        for (String f : fs) if (f.toLowerCase(Locale.ROOT).equals(n)) return f.substring(0, f.length() - 4);
        return null;
    }

    /** Unpacks assets/patch.zip into files/patch when the APK's build differs from the one unpacked. */
    static void unpackPatch(Context c, List<String> notes) throws Exception {
        String build = DataCheck.apkCommit(c) + "/" + c.getPackageManager().getPackageInfo(c.getPackageName(), 0).lastUpdateTime;
        SharedPreferences p = c.getSharedPreferences(PREFS, Context.MODE_PRIVATE); File dir = patch(c);
        if (build.equals(p.getString(KEY_PATCH, null)) && new File(dir, "System").isDirectory()) return;
        clearDir(dir); dir.mkdirs(); int n = 0; String root = dir.getCanonicalPath() + File.separator;
        try (ZipInputStream z = new ZipInputStream(new BufferedInputStream(c.getAssets().open("patch.zip"), 1 << 16))) {
            ZipEntry e; byte[] buf = new byte[65536];
            while ((e = z.getNextEntry()) != null) {
                File f = new File(dir, e.getName());
                if (!f.getCanonicalPath().startsWith(root)) throw new IOException("bad entry " + e.getName());
                if (e.isDirectory()) { f.mkdirs(); continue; }
                f.getParentFile().mkdirs();
                try (OutputStream out = new FileOutputStream(f)) { int k; while ((k = z.read(buf)) > 0) out.write(buf, 0, k); }
                n++;
            }
        }
        p.edit().putString(KEY_PATCH, build).apply(); notes.add("469e packages: " + n + " files unpacked");
    }

    /** Links every file of `from` whose name ends with one of `ext` into `to`, unless a file of that name (any case) is there. */
    static int addMissing(File from, File to, Set<String> have, String... ext) throws Exception {
        File[] fs = from.listFiles(); int n = 0; if (fs == null) return 0;
        Arrays.sort(fs);
        for (File f : fs) {
            String low = f.getName().toLowerCase(Locale.ROOT); boolean ok = ext.length == 0;
            for (String e : ext) if (low.endsWith(e)) ok = true;
            if (!ok || !f.isFile() || !have.add(low)) continue;
            link(f, new File(to, f.getName())); n++;
        }
        return n;
    }

    /** Returns human-readable notes; throws only for hard errors. */
    public static List<String> prepare(Context c, File data, boolean resetIni) throws Exception {
        List<String> notes = new ArrayList<>();
        File nat = new File(c.getApplicationInfo().nativeLibraryDir), files = c.getFilesDir();
        File glibc = new File(files, "glibc"), gconv = new File(files, "gconv"), game = game(c), sys64 = sys64(c), home = new File(files, "home");
        File sys = new File(game, "System"), tex = new File(game, "Textures"), maps = new File(game, "Maps");
        for (File d : new File[]{glibc, gconv, sys64, sys, tex, maps, home}) d.mkdirs();
        int kept = keepPlayerFiles(c, data); if (kept > 0) notes.add("kept " + kept + " demo, screenshot and Demo Manager files from the last session");
        for (File d : new File[]{glibc, gconv, sys64, sys, tex, maps}) clearDir(d);
        try (BufferedReader r = new BufferedReader(new InputStreamReader(c.getAssets().open(x86(c) ? "ut-payload-x86_64.txt" : "ut-payload.txt")))) {       // 1. payload manifest
            String l; int n = 0;
            while ((l = r.readLine()) != null) {
                String[] p = l.trim().split("\\s+"); if (p.length != 3) continue;
                link(new File(nat, p[1]), new File(p[0].equals("lib") ? glibc : p[0].equals("mod") ? sys64 : gconv, p[2])); n++;
            }
            notes.add("payload: " + n + " files linked");
        }
        copy(c.getAssets().open("gconv-modules"), new File(gconv, "gconv-modules"));
        for (String f : assetList(c, "engine")) copy(c.getAssets().open("engine/" + f), new File(sys64, f));          // 469e's ini files
        File fonts = new File(sys64, "Fonts"); fonts.mkdirs();
        for (String f : assetList(c, "fonts")) copy(c.getAssets().open("fonts/" + f), new File(fonts, f));
        // 2. 469e's packages, then the player's install
        unpackPatch(c, notes); File patch = patch(c);
        Set<String> have = new HashSet<>();
        int n = addMissing(new File(patch, "System"), sys, have);
        for (File d : dirs(data, "System")) n += addMissing(d, sys, have, ".u", ".int", ".det", ".est", ".frt", ".itt", ".rut", ".txt", ".uxx");
        notes.add("System: " + n + " files linked");
        n = 0;                                                                     // the player's demos, where demoplay and the Demo Manager look
        for (File d : dirs(data, "System")) { File[] ds = d.listFiles(); if (ds != null) for (File f : ds) {
            File l = new File(sys64, f.getName());
            if (f.isFile() && f.getName().toLowerCase(Locale.ROOT).endsWith(".dem") && !l.exists()) { link(f, l); n++; } } }
        if (n > 0) notes.add("demos: " + n + " linked");
        { File shots = new File(playerSystem(data), "Screenshots"); shots.mkdirs(); link(shots, new File(sys64, "Screenshots")); }   // the game numbers new shots after the player's
        File udemo = new File(config(c), "udemo.ini"); if (udemo.isFile()) copy(new FileInputStream(udemo), new File(sys64, "udemo.ini"));
        have.clear(); n = 0;
        for (File d : dirs(data, "HDTextures")) n += addMissing(d, tex, have, ".utx");                                // an HD pack takes the place of the packages it holds
        for (File d : dirs(data, "HDTextures")) for (File k : dirs(d, "Skins")) n += addMissing(k, tex, have, ".utx");   // its HD mesh skins (put on at run time by UTPad)
        int hd = n;
        for (File d : dirs(data, "HDTextures")) addMissing(d, sys, new HashSet<>(Arrays.asList(sys.list())), ".u", ".int");   // its normal maps and tables
        n += addMissing(new File(patch, "Textures"), tex, have, ".utx");
        for (File d : dirs(data, "Textures")) n += addMissing(d, tex, have, ".utx");
        notes.add("Textures: " + n + " packages linked" + (hd > 0 ? " (" + hd + " from HDTextures)" : ""));
        have.clear(); n = 0;
        for (File d : dirs(data, "Maps")) n += addMissing(d, maps, have, ".unr");
        n += addMissing(maps(c), maps, have, ".unr");
        notes.add("Maps: " + n + " linked");
        for (String d : new String[]{"Sounds", "Music"}) {
            List<File> src = dirs(data, d); File dst = new File(game, d);
            if (dst.isDirectory() && !Files.isSymbolicLink(dst.toPath())) { clearDir(dst); dst.delete(); }
            if (!src.isEmpty()) link(src.get(0), dst); else { dst.delete(); notes.add("missing data folder: " + new File(data, d)); }
        }
        for (String d : new String[]{"SystemLocalized", "Help", "Web"}) { File s = new File(patch, d); if (s.isDirectory()) link(s, new File(game, d)); }
        new File(game, "Cache").mkdirs(); new File(game, "Save").mkdirs();
        // 3. the settings: from 469e's templates once (or on reset); the game's menus change them afterwards
        File ini = systemIni(c), user = userIni(c);
        if (resetIni || !ini.exists()) { copy(new FileInputStream(new File(sys64, "Default.ini")), ini); notes.add("settings: new UnrealTournament.ini"); }
        if (resetIni || !user.exists()) copy(new FileInputStream(new File(sys64, "DefUser.ini")), user);
        return notes;
    }
}
