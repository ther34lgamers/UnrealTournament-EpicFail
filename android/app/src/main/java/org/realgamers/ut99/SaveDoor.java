package org.realgamers.ut99;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.io.FileNotFoundException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Cloud saves in RecompLauncher. Android keeps files/ from every other app, so the launcher asks this provider for the saves
 * ("save door", version 1: https://github.com/elripalda/RecompLauncher/blob/main/docs/DEVELOPERS.md). Written for this app
 * against that interface: RecompLauncher's own RecompSaveDoor.java is GPL-3, which this app's license and OldUnreal's engine in the APK
 * do not go with.
 *
 * Only RecompLauncher is answered (package name, vouched for by Android, and signing certificate). It sees two places, in the
 * order of "saves" in recomplauncher.json; backups match them by number, so the order stays:
 *   0/<name>      files/game/Save/<name>       saved games
 *   1/User.ini    files/config/User.ini        ladder progress, name and controls (the other files there are this device's settings)
 * A file is written as <name>.rl-part and then moved over the old one, so the game never reads half a save.
 */
public final class SaveDoor extends ContentProvider {
    static final String LAUNCHER = "com.recomplauncher.app", PART = ".rl-part";
    /** SHA-256 of the certificate RecompLauncher's releases are signed with (from its docs/android). */
    static final String CERT = "d8da33070e8d7a714ec7fc5af25bec00656410276c8b9b9d7d13e7996cace3c5";
    static final int MOST = 4000;                                   // more files than this is an error, not a short list

    private void check() {
        String who = getCallingPackage(); byte[] cert = new byte[32];
        for (int i = 0; i < 32; i++) cert[i] = (byte) Integer.parseInt(CERT.substring(2 * i, 2 * i + 2), 16);
        if (!LAUNCHER.equals(who) || !getContext().getPackageManager().hasSigningCertificate(who, cert, PackageManager.CERT_INPUT_SHA256))
            throw new SecurityException("for RecompLauncher only");
    }
    private File saves() { return new File(GameLayout.game(getContext()), "Save"); }
    private File user() { return GameLayout.userIni(getContext()); }

    static boolean isSave(File f) { return !f.getName().endsWith(PART) && Files.isRegularFile(f.toPath(), LinkOption.NOFOLLOW_LINKS); }

    /** The file a path of the launcher's means ({"0", "Save1.usa"}), or null when it is not one of ours. */
    static File resolve(File saves, File user, List<String> path) {
        if (path.size() != 2) return null;
        String name = path.get(1);
        if (name.isEmpty() || name.equals(".") || name.equals("..") || name.indexOf('/') >= 0 || name.indexOf('\\') >= 0 || name.indexOf('\0') >= 0) return null;
        File f;
        if (path.get(0).equals("0")) f = new File(saves, name);
        else if (path.get(0).equals("1") && (name.equals(user.getName()) || name.equals(user.getName() + PART))) f = new File(user.getParentFile(), name);
        else return null;
        return Files.isSymbolicLink(f.toPath()) ? null : f;
    }
    private File resolve(String path) { return path == null ? null : resolve(saves(), user(), Arrays.asList(path.split("/", -1))); }

    @Override public Bundle call(String method, String arg, Bundle extras) {
        check();
        Bundle out = new Bundle(); File f = resolve(arg);
        switch (method) {
            case "info": out.putInt("version", 1); out.putInt("places", 2); return out;
            case "list": return list(out);
            case "move": {
                File to = resolve(extras == null ? null : extras.getString("to"));
                out.putBoolean("ok", f != null && to != null && f.getName().endsWith(PART) && !to.getName().endsWith(PART) && f.isFile() && f.renameTo(to));
                return out;
            }
            case "delete": out.putBoolean("ok", f != null && f.isFile() && f.delete()); return out;
            default: return null;
        }
    }

    private Bundle list(Bundle out) {
        List<String> names = new ArrayList<>(); List<File> files = new ArrayList<>();
        File[] fs = saves().listFiles();
        if (fs != null) for (File f : fs) if (isSave(f)) { names.add("0/" + f.getName()); files.add(f); }
        if (isSave(user())) { names.add("1/" + user().getName()); files.add(user()); }
        if (files.size() > MOST) { out.putString("error", "Too many saved games"); return out; }
        long[] sizes = new long[files.size()], times = new long[files.size()];
        for (int i = 0; i < sizes.length; i++) { sizes[i] = files.get(i).length(); times[i] = files.get(i).lastModified(); }
        out.putStringArray("files", names.toArray(new String[0])); out.putLongArray("sizes", sizes); out.putLongArray("times", times);
        return out;
    }

    @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        check();
        File f = resolve(saves(), user(), uri.getPathSegments());
        if (f == null) throw new FileNotFoundException("not a save");
        if (mode.equals("r")) return ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_READ_ONLY);
        if (!f.getName().endsWith(PART)) throw new FileNotFoundException("written as " + PART + " first");
        f.getParentFile().mkdirs();
        return ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_WRITE_ONLY | ParcelFileDescriptor.MODE_CREATE | ParcelFileDescriptor.MODE_TRUNCATE);
    }

    // the rest of a ContentProvider: nothing here
    @Override public boolean onCreate() { return true; }
    @Override public String getType(Uri uri) { return null; }
    @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) { check(); return null; }
    @Override public Uri insert(Uri uri, ContentValues values) { check(); return null; }
    @Override public int update(Uri uri, ContentValues values, String selection, String[] args) { check(); return 0; }
    @Override public int delete(Uri uri, String selection, String[] args) { check(); return 0; }
}
