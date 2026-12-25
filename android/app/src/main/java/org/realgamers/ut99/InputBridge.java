package org.realgamers.ut99;

import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;

/** Appends physical keyboard and mouse events to files/input/events.log, one per line; the engine-side shim (android/shim/nabexe.c, NAB_INPUT_FILE) turns them into SDL events. */
final class InputBridge {
    private final File file; private FileOutputStream out; private double relX, relY;

    InputBridge(File f) { file = f; }

    private synchronized void write(String line) {
        try { if (out == null) out = new FileOutputStream(file, true); out.write((line + "\n").getBytes(StandardCharsets.ISO_8859_1)); }
        catch (Exception e) { Log.w("UTINPUT", "input write failed: " + e); out = null; }
    }

    void key(boolean down, int scancode, int keycode, int mod, int repeat) { write("K " + (down ? 1 : 0) + " " + scancode + " " + keycode + " " + mod + " " + repeat); }

    void text(String s) {
        StringBuilder h = new StringBuilder("T ");
        for (byte b : s.getBytes(StandardCharsets.UTF_8)) h.append(String.format("%02x", b & 255));
        write(h.toString());
    }

    /** Relative motion in pixels; fractions carry over. */
    synchronized void relative(float dx, float dy) {
        relX += dx; relY += dy; int ix = (int) relX, iy = (int) relY; if (ix == 0 && iy == 0) return;
        relX -= ix; relY -= iy; write("R " + ix + " " + iy);
    }

    void absolute(int x, int y) { write("P " + x + " " + y); }
    void button(int sdlButton, boolean down) { write("B " + sdlButton + " " + (down ? 1 : 0)); }
    void wheel(int dy) { write("W " + dy); }
}
