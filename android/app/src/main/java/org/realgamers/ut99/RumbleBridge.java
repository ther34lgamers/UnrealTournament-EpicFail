package org.realgamers.ut99;

import android.content.Context;
import android.media.AudioAttributes;
import android.os.Build;
import android.os.CombinedVibration;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.util.Log;
import android.view.InputDevice;

import java.io.File;
import java.io.RandomAccessFile;
import java.util.ArrayList;
import java.util.List;

/**
 * Rumble for the glibc engine process. The game's pad code calls NabPadRumble(low, high, seconds); with NAB_GAMEPAD_RUMBLE_LOG set the engine appends
 * "ticks low high seconds" per request. This class follows that file and vibrates: a connected game controller's motors if it has any (two motors
 * on Android 12+ get the low/high values separately), otherwise the phone's own vibrator.
 */
final class RumbleBridge {
    private static final String TAG = "UTRUMBLE";
    private final Context ctx; private final File file; private final boolean deviceOnly; private volatile boolean running = true; private Thread thread;
    private long nextScan; private Target target; private int logged;

    RumbleBridge(Context c, File f, boolean deviceOnly) { ctx = c; file = f; this.deviceOnly = deviceOnly; }

    void start() { thread = new Thread(this::run, "ut-rumble"); thread.setDaemon(true); thread.start(); }
    void stop() { running = false; Target t = target; if (t != null) t.cancel(); }

    /** One vibration destination: a vibrator (or a manager with several motors). */
    private static final class Target {
        final String name; final Vibrator single; final VibratorManager manager; final int[] ids;
        Target(String name, Vibrator v, VibratorManager m, int[] ids) { this.name = name; single = v; manager = m; this.ids = ids; }

        @SuppressWarnings("deprecation")
        void vibrate(float low, float high, long ms) {
            if (manager != null && ids.length >= 2 && Build.VERSION.SDK_INT >= 31) {
                CombinedVibration.ParallelCombination p = CombinedVibration.startParallel();
                p.addVibrator(ids[0], effect(manager.getVibrator(ids[0]), low, ms)); p.addVibrator(ids[1], effect(manager.getVibrator(ids[1]), high, ms));
                manager.vibrate(p.combine()); return;
            }
            Vibrator v = single != null ? single : manager.getVibrator(ids[0]);
            v.vibrate(effect(v, Math.max(low, high), ms), new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).build());
        }

        void cancel() { if (manager != null && Build.VERSION.SDK_INT >= 31) manager.cancel(); else if (single != null) single.cancel(); }

        static VibrationEffect effect(Vibrator v, float strength, long ms) {
            int amp = Math.max(1, Math.min(255, Math.round(strength * 255f)));
            return VibrationEffect.createOneShot(ms, v.hasAmplitudeControl() ? amp : VibrationEffect.DEFAULT_AMPLITUDE);
        }
    }

    @SuppressWarnings("deprecation")
    private Target findTarget() {
        if (!deviceOnly) for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id); if (d == null) continue;
            if ((d.getSources() & (InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_JOYSTICK)) == 0) continue;
            if (Build.VERSION.SDK_INT >= 31) {
                VibratorManager m = d.getVibratorManager(); int[] ids = m.getVibratorIds();
                if (ids.length > 0) return new Target("controller '" + d.getName() + "' (" + ids.length + " motors)", null, m, ids);
            } else {
                Vibrator v = d.getVibrator(); if (v != null && v.hasVibrator()) return new Target("controller '" + d.getName() + "'", v, null, null);
            }
        }
        if (Build.VERSION.SDK_INT >= 31) {
            VibratorManager m = (VibratorManager) ctx.getSystemService(Context.VIBRATOR_MANAGER_SERVICE);
            if (m != null && m.getDefaultVibrator().hasVibrator()) return new Target("device vibrator", null, m, m.getVibratorIds().length > 0 ? new int[] { m.getVibratorIds()[0] } : new int[0]);
        } else {
            Vibrator v = (Vibrator) ctx.getSystemService(Context.VIBRATOR_SERVICE);
            if (v != null && v.hasVibrator()) return new Target("device vibrator", v, null, null);
        }
        return null;
    }

    private void run() {
        long off = 0; StringBuilder pending = new StringBuilder();
        while (running) {
            try {
                if (file.exists()) {
                    try (RandomAccessFile f = new RandomAccessFile(file, "r")) {
                        long len = f.length(); if (len < off) off = 0;
                        if (len > off) {
                            byte[] b = new byte[(int) Math.min(len - off, 65536)]; f.seek(off); f.readFully(b); off += b.length; pending.append(new String(b, "ISO-8859-1"));
                            int nl; String last = null;
                            while ((nl = pending.indexOf("\n")) >= 0) { last = pending.substring(0, nl); pending.delete(0, nl + 1); }
                            if (last != null) handle(last);                  // only the newest request matters; older pulses are already over or replaced
                        }
                    }
                }
                Thread.sleep(15);
            } catch (InterruptedException e) { return; } catch (Throwable t) { Log.w(TAG, "rumble: " + t); try { Thread.sleep(500); } catch (InterruptedException e) { return; } }
        }
    }

    private void handle(String line) {
        String[] p = line.trim().split("\\s+"); if (p.length < 4) return;
        float low = Float.parseFloat(p[1]), high = Float.parseFloat(p[2]), sec = Float.parseFloat(p[3]);
        long now = System.currentTimeMillis();
        if (target == null || now > nextScan) { Target t = findTarget(); if (t == null || target == null || !t.name.equals(target.name)) Log.i(TAG, "target: " + (t == null ? "none" : t.name)); target = t; nextScan = now + 3000; }
        if (target == null) return;
        if (logged++ < 20) Log.i(TAG, String.format(java.util.Locale.US, "request low %.2f high %.2f %.3f s -> %s", low, high, sec, target.name));
        if (low <= 0f && high <= 0f) { target.cancel(); return; }
        target.vibrate(low, high, Math.max(20L, Math.min(3000L, (long) (sec * 1000f))));
    }
}
