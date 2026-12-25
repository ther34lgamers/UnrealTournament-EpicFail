package org.realgamers.ut99;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

/** A minimal editor for the engine's ini files (ISO-8859-1, "Key=Value" lines under "[Section]" headers), keeping everything it does not touch. */
final class IniFile {
    final List<String> lines = new ArrayList<>();

    static IniFile load(File f) throws IOException {
        IniFile ini = new IniFile();
        if (f.exists()) try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f), "ISO-8859-1"))) {
            String l; while ((l = r.readLine()) != null) ini.lines.add(l);
        }
        return ini;
    }

    void save(File f) throws IOException {
        StringBuilder b = new StringBuilder(); for (String l : lines) b.append(l).append("\n");
        File tmp = new File(f.getPath() + ".tmp");
        try (OutputStream o = new FileOutputStream(tmp)) { o.write(b.toString().getBytes("ISO-8859-1")); }
        if (!tmp.renameTo(f)) throw new IOException("cannot replace " + f);
    }

    /** The line range [start, end) of a section's body, or null. */
    private int[] section(String name) {
        for (int i = 0; i < lines.size(); i++)
            if (lines.get(i).trim().equalsIgnoreCase("[" + name + "]")) {
                int e = i + 1; while (e < lines.size() && !lines.get(e).trim().startsWith("[")) e++;
                return new int[]{i + 1, e};
            }
        return null;
    }

    String get(String sec, String key) {
        int[] s = section(sec); if (s == null) return null;
        for (int i = s[0]; i < s[1]; i++) { String l = lines.get(i); int eq = l.indexOf('='); if (eq > 0 && l.substring(0, eq).trim().equalsIgnoreCase(key)) return l.substring(eq + 1).trim(); }
        return null;
    }

    /** Renames a section (keeping its keys) unless the new name already exists. */
    void renameSection(String from, String to) {
        if (section(to) != null) return;
        for (int i = 0; i < lines.size(); i++) if (lines.get(i).trim().equalsIgnoreCase("[" + from + "]")) { lines.set(i, "[" + to + "]"); return; }
    }

    /** Sets Key in every section that has it. */
    void setAll(String key, String value) {
        for (int i = 0; i < lines.size(); i++) { String l = lines.get(i); int eq = l.indexOf('='); if (eq > 0 && l.substring(0, eq).trim().equalsIgnoreCase(key)) lines.set(i, key + "=" + value); }
    }

    /** Sets Section.Key, adding the key (and the section) when missing. */
    void set(String sec, String key, String value) {
        int[] s = section(sec);
        if (s == null) { if (!lines.isEmpty() && !lines.get(lines.size() - 1).isEmpty()) lines.add(""); lines.add("[" + sec + "]"); lines.add(key + "=" + value); return; }
        for (int i = s[0]; i < s[1]; i++) { String l = lines.get(i); int eq = l.indexOf('='); if (eq > 0 && l.substring(0, eq).trim().equalsIgnoreCase(key)) { lines.set(i, key + "=" + value); return; } }
        int at = s[1]; while (at > s[0] && lines.get(at - 1).trim().isEmpty()) at--;
        lines.add(at, key + "=" + value);
    }
}
