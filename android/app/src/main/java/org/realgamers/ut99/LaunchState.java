package org.realgamers.ut99;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.util.Log;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.List;

/**
 * Decides whether the launcher starts the game at once or shows the setup screen first, the way the stock games show their first-run
 * and "the last run crashed" screens: the setup screen comes up on the first start, after a crash or a logged device problem, and when
 * the data folder or file access is not right. Everything else goes straight into the game.
 *
 *   files/config/session-running   written when a game session starts, removed when it ends normally (or is stopped by the app);
 *                                  "background <time>" while the game screen is in the background
 *   files/config/last-problem.txt  what went wrong last time (title line, blank line, details such as the engine log's last lines)
 */
final class LaunchState {
    static final String TAG = "UTLAUNCH", KEY_SETUP_DONE = "setupDone", KEY_ACCEPTED_DATA = "acceptedData";
    /** True while this process runs a game session (a leftover marker is only stale when no session is live). */
    static volatile boolean sessionLive;

    static File dir(Context c) { File d = new File(c.getFilesDir(), "config"); d.mkdirs(); return d; }
    static File marker(Context c) { return new File(dir(c), "session-running"); }
    static File problemFile(Context c) { return new File(dir(c), "last-problem.txt"); }
    static SharedPreferences prefs(Context c) { return c.getSharedPreferences(GameLayout.PREFS, Context.MODE_PRIVATE); }

    static void write(File f, String s) { try (FileOutputStream o = new FileOutputStream(f)) { o.write(s.getBytes(StandardCharsets.UTF_8)); } catch (Exception e) { Log.w(TAG, "cannot write " + f, e); } }
    static String read(File f) { try { return new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8); } catch (Exception e) { return null; } }

    static void sessionStarted(Context c) { sessionLive = true; write(marker(c), String.valueOf(System.currentTimeMillis())); }
    static void sessionEnded(Context c) { sessionLive = false; marker(c).delete(); }
    /** The game screen went to the background (or came back). The system may end a background app at any time to free memory: that is not a problem. */
    static void sessionInBackground(Context c, boolean bg) { if (sessionLive) write(marker(c), (bg ? "background " : "") + System.currentTimeMillis()); }

    /** Records a problem for the next start's setup screen (the latest one wins). */
    static void problem(Context c, String title, String details) {
        Log.w(TAG, "problem: " + title);
        write(problemFile(c), title + "\n\n" + (details == null ? "" : details));
    }
    /** Removes the recorded problem if its title starts with `prefix` (a problem that went away by itself). */
    static void clearProblemIf(Context c, String prefix) { String p = read(problemFile(c)); if (p != null && p.startsWith(prefix)) problemFile(c).delete(); }
    static void clearProblem(Context c) { problemFile(c).delete(); }

    static boolean setupDone(Context c) { return prefs(c).getBoolean(KEY_SETUP_DONE, false); }

    /** The player started the game from the setup screen: later starts go straight into the game while this data state holds. */
    static void accepted(Context c, String dataState) {
        prefs(c).edit().putBoolean(KEY_SETUP_DONE, true).putString(KEY_ACCEPTED_DATA, dataState).apply();
        clearProblem(c);
    }
    static String acceptedData(Context c) { return prefs(c).getString(KEY_ACCEPTED_DATA, null); }

    /** The recorded problem (title, blank line, details), or null. A session marker left by a process that died counts as one. */
    static String pendingProblem(Context c) {
        File m = marker(c);
        if (m.exists() && !sessionLive) {
            long started = m.lastModified(); String state = read(m); m.delete();
            String why = state != null && state.startsWith("background") ? null : lastExit(c, started);
            if (why != null) problem(c, "The last game session did not end normally: " + why + ".", "");
        }
        String p = read(problemFile(c));
        return p == null || p.trim().isEmpty() ? null : p;
    }

    /** Why the app's last process ended, or null when the player stopped it on purpose (Force stop, the task manager). */
    static String lastExit(Context c, long after) {
        if (Build.VERSION.SDK_INT < 30) return "the app was closed while the game was running";
        try {
            List<ApplicationExitInfo> l = ((ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE)).getHistoricalProcessExitReasons(c.getPackageName(), 0, 1);
            if (l.isEmpty() || l.get(0).getTimestamp() < after) return "the app was closed while the game was running";
            ApplicationExitInfo e = l.get(0);
            switch (e.getReason()) {
                case ApplicationExitInfo.REASON_USER_REQUESTED: case ApplicationExitInfo.REASON_USER_STOPPED: case ApplicationExitInfo.REASON_PERMISSION_CHANGE: return null;
                case ApplicationExitInfo.REASON_CRASH: return "the app crashed";
                case ApplicationExitInfo.REASON_CRASH_NATIVE: return "the app crashed (native code)";
                case ApplicationExitInfo.REASON_ANR: return "the app stopped responding";
                case ApplicationExitInfo.REASON_LOW_MEMORY: return "the device ran out of memory";
                case ApplicationExitInfo.REASON_SIGNALED: return "the app was killed by signal " + e.getStatus();
                case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE: return "the system stopped the app for using too many resources";
                case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE: return "the app failed to start";
                default: return "the app's process ended (reason " + e.getReason() + (e.getDescription() != null ? ", " + e.getDescription() : "") + ")";
            }
        } catch (Exception ex) { return "the app was closed while the game was running"; }
    }

    /** An uncaught Java exception is recorded with its stack trace before the app dies. */
    static void installCrashHandler(Context c) {
        final Thread.UncaughtExceptionHandler prev = Thread.getDefaultUncaughtExceptionHandler();
        if (prev instanceof Recorder) return;
        Thread.setDefaultUncaughtExceptionHandler(new Recorder(c.getApplicationContext(), prev));
    }
    static final class Recorder implements Thread.UncaughtExceptionHandler {
        final Context c; final Thread.UncaughtExceptionHandler prev;
        Recorder(Context c, Thread.UncaughtExceptionHandler prev) { this.c = c; this.prev = prev; }
        @Override public void uncaughtException(Thread t, Throwable e) {
            try { sessionLive = false; marker(c).delete(); problem(c, "The app crashed: " + e, Log.getStackTraceString(e)); } catch (Throwable ignored) { }
            if (prev != null) prev.uncaughtException(t, e);
        }
    }

    private LaunchState() { }
}
