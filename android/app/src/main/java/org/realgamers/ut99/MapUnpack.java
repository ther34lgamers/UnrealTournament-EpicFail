package org.realgamers.ut99;

import android.content.Context;
import android.util.Log;
import java.io.*;
import java.util.*;

/**
 * The install's compressed maps (.unr.uz, as the CDs and the GOTY bonus packs ship them) decompressed with the engine's own
 * "ucc decompress" into files/maps, once. A map that is in the install as a plain .unr too is left alone.
 */
public final class MapUnpack {
    public interface Progress { void at(int done, int total, String name); }

    /** The compressed maps of the data folder that have no .unr yet, in the install or in files/maps. */
    public static List<File> pending(Context c, File data) {
        Set<String> have = new HashSet<>(); List<File> uz = new ArrayList<>();
        String[] done = GameLayout.maps(c).list(); if (done != null) for (String f : done) have.add(f.toLowerCase(Locale.ROOT));
        for (File d : GameLayout.dirs(data, "Maps")) { File[] fs = d.listFiles(); if (fs == null) continue; Arrays.sort(fs);
            for (File f : fs) { String n = f.getName().toLowerCase(Locale.ROOT); if (n.endsWith(".unr")) have.add(n); else if (n.endsWith(".unr.uz")) uz.add(f); } }
        List<File> out = new ArrayList<>(); Set<String> seen = new HashSet<>();
        for (File f : uz) { String n = f.getName().toLowerCase(Locale.ROOT); n = n.substring(0, n.length() - 3); if (!have.contains(n) && seen.add(n)) out.add(f); }
        return out;
    }

    /** Decompresses them (GameLayout.prepare must have run). Returns the number that failed. */
    public static int run(Context c, List<File> todo, Progress progress) throws Exception {
        File nat = new File(c.getApplicationInfo().nativeLibraryDir), files = c.getFilesDir(), sys64 = GameLayout.sys64(c), out = GameLayout.maps(c);
        File exe = new File(sys64, GameLayout.exe(c, "ucc-bin")); int failed = 0, i = 0;
        for (File f : todo) {
            String name = f.getName().substring(0, f.getName().length() - 3);
            if (progress != null) progress.at(i++, todo.size(), name);
            List<String> cmd = Arrays.asList(new File(nat, "libld_so.so").getPath(), "--preload", new File(nat, "libnabexe.so").getPath(),
                "--library-path", new File(files, "glibc").getPath() + ":" + sys64.getPath(), exe.getPath(), "decompress", f.getPath(), "-nohomedir");
            ProcessBuilder pb = new ProcessBuilder(cmd).directory(sys64).redirectErrorStream(true);
            Map<String, String> env = pb.environment();
            env.put("HOME", new File(files, "home").getPath()); env.put("NAB_EXE_PATH", exe.getPath()); env.put("GCONV_PATH", new File(files, "gconv").getPath());
            env.put("GLIBC_TUNABLES", "glibc.pthread.rseq=0");
            Process p = pb.start(); StringBuilder log = new StringBuilder();
            try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()))) { String l; while ((l = r.readLine()) != null) if (log.length() < 2000) log.append(l).append('\n'); }
            int code = p.waitFor(); File made = new File(sys64, name), dst = new File(out, name);
            if (made.isFile() && made.length() > 0 && (made.renameTo(dst) || copyOver(made, dst))) continue;
            made.delete(); failed++; Log.w("UTDATA", "could not decompress " + f + " (exit " + code + "): " + log);
        }
        if (progress != null) progress.at(todo.size(), todo.size(), "");
        return failed;
    }

    static boolean copyOver(File a, File b) { try { GameLayout.copy(new FileInputStream(a), b); a.delete(); return true; } catch (IOException e) { return false; } }
}
