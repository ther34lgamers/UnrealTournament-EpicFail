package org.realgamers.ut99;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.util.Log;
import android.view.WindowManager;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.*;
import java.util.*;

/**
 * Runs Unreal Tournament (OldUnreal 469e arm64, unmodified) inside the app. Everything executable is an extracted native library
 * (tools/android_payload.py); GameLayout lays out the directory tree the engine expects, and this starts the engine through
 * the bundled glibc loader with the preloaded /proc/self/exe and input shim (android/shim/nabexe.c, shared with NAB
 * RePumped: the same engine and SDL2). GameActivity is the screen; output goes to logcat, tag UTENG.
 *
 *   adb shell am start -n org.realgamers.ut99/.GameActivity [--es map "DM-Deck16]["] [--ei seconds 60] [--es renderer soft|gpu]
 *       [--ez reset_ini true] [--ez nosound true] [--es env "K=V;K=V"] [--es data /sdcard/UnrealTournament] [--es size 1280x720]
 */
public class EngineActivity extends Activity {
    static final String TAG = "UTENG";
    final StringBuilder shown = new StringBuilder();
    TextView tv; ScrollView sv;
    volatile Process engine;
    AudioBridge audio;
    volatile boolean stopping;                          // the app stopped the engine (screen closed, test timer): not a crash
    volatile String critical, signal;                   // the engine's first "Critical:" error line and its crash signal line
    volatile String crashContext;                       // the engine output leading up to the first of them
    volatile int gpuWaitingSeconds;
    boolean appError;
    volatile boolean wantSetup;                         // the engine asked for the setup screen (it quits next)
    volatile boolean background;                        // the game screen is in the background (GameActivity): the engine keeps running

    // Script warnings can come by the thousand a second (CM06_SW_Capture: a generator whose spawn fails warns six times a tick):
    // each went to logcat, which took this reader thread to 75% of a core and the game to 56 fps on the tablet. The first 200
    // are logged, then one count every 10000; the crash watch (watch) still sees every line.
    private int scriptWarnings;
    private static boolean scriptWarning(String s) { return s.contains("Accessed None") || s.contains("ScriptWarning") || s.contains(" not found in Mesh"); }

    void log(String s) {
        if (scriptWarning(s) && ++scriptWarnings > 200) { if (scriptWarnings % 10000 == 0) Log.i(TAG, scriptWarnings + " script warnings so far (the first 200 are logged)"); return; }
        Log.i(TAG, s); synchronized (shown) { shown.append(s).append('\n'); if (shown.length() > 20000) shown.delete(0, shown.length() - 16000); } if (tv != null) runOnUiThread(() -> { synchronized (shown) { if (tv != null) tv.setText(shown); } if (sv != null) sv.post(() -> sv.fullScroll(ScrollView.FOCUS_DOWN)); }); }   // the newest line in view (a dedicated server's log)   // (the game screen has no log view: nothing for the UI thread)

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        LaunchState.installCrashHandler(this);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (!(this instanceof GameActivity)) { tv = new TextView(this); tv.setTextSize(9); tv.setTypeface(android.graphics.Typeface.MONOSPACE); sv = new ScrollView(this); sv.addView(tv); setContentView(sv); }
        new File(getFilesDir(), "frames").mkdirs(); new File(getFilesDir(), "input").mkdirs();   // the GPU executor serves its stream on frames/gpu.shm.sock as soon as the screen exists
        for (String f : new String[]{"input/rumble.log", "frames/gpu.shm" /* the stream file before 2026-12-03 */, "input/events.log", "input/touch.log", "input/menu.txt", "frames/fb.shm"}) new File(getFilesDir(), f).delete();   // a previous session's files must be gone before any screen maps them
        new Thread(() -> {
            try { run(); }
            catch (Throwable t) { log("EXCEPTION " + t); Log.e(TAG, "failed", t); if (!stopping) { LaunchState.sessionEnded(this); LaunchState.problem(this, "The game could not be started: " + t, Log.getStackTraceString(t) + "\n" + logTail(40)); toSetup(); } }
        }, "ut-engine").start();
    }

    /** The engine is a child process of the app: stop it when the screen goes away so no session lingers. */
    @Override protected void onDestroy() {
        stopping = true; Process p = engine; if (p != null) p.destroyForcibly(); if (audio != null) audio.stop();
        LaunchState.sessionEnded(this);                 // stopped on purpose: the next start goes straight into the game
        super.onDestroy();
    }

    /** Something went wrong: the launcher's setup screen shows what (LaunchState's recorded problem). */
    void toSetup() { runOnUiThread(() -> { if (isFinishing()) return; startActivity(new Intent(this, MainActivity.class)); finish(); }); }

    /** The last `n` lines of the engine output. */
    String logTail(int n) {
        String s; synchronized (shown) { s = shown.toString(); }
        int i = s.length(); for (int k = 0; k <= n && i > 0; k++) i = s.lastIndexOf('\n', i - 1);
        return s.substring(Math.max(0, i + 1));
    }

    /** Engine output lines that tell of trouble: fatal errors, crash signals, and the GPU renderer never reaching the screen. */
    void watch(String l) {
        if (l.contains("UTAPP: setup")) wantSetup = true;                    // the player chose Options > Game > Setup screen: the engine quits next
        if (critical == null && l.contains("Critical:") && !l.contains("appError called") && !l.contains("backtrace")) critical = l.trim();
        if (appError && critical == null && !l.trim().isEmpty()) critical = "Critical: " + l.trim();   // 469e prints the message on the line after "appError called:"
        appError = l.contains("appError called");
        if (signal == null && l.contains("Signal: SIG") && !stopping) signal = l.trim();
        if (crashContext == null && (critical != null || signal != null)) crashContext = logTail(40);
        if (l.contains("NABFPS:")) {                    // once a second (NabGpuDrv): "gpu attached" or "gpu waiting" for the screen's executor
            if (l.contains("gpu waiting")) {
                if (!background && ++gpuWaitingSeconds == 20) LaunchState.problem(this, GPU_PROBLEM + " (the GPU renderer's frames did not reach the screen for 20 s).",
                    "If the screen was off when the game started, start it again with the screen on. Otherwise try Play (software renderer).\n\n" + logTail(20));
            } else if (l.contains("gpu attached")) { if (gpuWaitingSeconds >= 20) LaunchState.clearProblemIf(this, GPU_PROBLEM); gpuWaitingSeconds = 0; }
        }
    }
    static final String GPU_PROBLEM = "The game's picture did not appear";

    void run() throws Exception {
        Intent in = getIntent();
        String d = in.getStringExtra("data");
        File data = d != null ? new File(d) : GameLayout.dataRoot(this);
        log("data folder: " + data);
        if (DataCheck.needsAllFilesAccess(this, data)) {
            LaunchState.problem(this, "The app needs \"All files access\" to read the game data in " + data + ".", ""); toSetup(); return;
        }
        boolean reset = in.getBooleanExtra("reset_ini", false);
        final boolean fresh = reset || !GameLayout.systemIni(this).exists();   // new settings: this screen's shape, not 469e's 1024x768
        for (String n : GameLayout.prepare(this, data, reset)) log(n);
        List<File> uz = MapUnpack.pending(this, data);                     // normally done from the setup screen; here for starts over adb
        if (!uz.isEmpty()) { log("decompressing " + uz.size() + " maps"); int bad = MapUnpack.run(this, uz, null); log("maps decompressed" + (bad > 0 ? ", " + bad + " failed" : "")); GameLayout.prepare(this, data, false); }
        File nat = new File(getApplicationInfo().nativeLibraryDir), files = getFilesDir();
        File glibc = new File(files, "glibc"), gconv = new File(files, "gconv"), sys64 = GameLayout.sys64(this), home = new File(files, "home");
        File sysIni = GameLayout.systemIni(this), userIni = GameLayout.userIni(this);

        // the settings this app needs (the rest is the game's own, changed by its menus)
        IniFile ini = IniFile.load(sysIni);
        String renderer = in.getStringExtra("renderer");                  // an explicit renderer (launcher button, adb) is saved as the new choice
        if (renderer != null) for (String k : new String[]{"GameRenderDevice", "WindowedRenderDevice", "RenderDevice"}) ini.set("Engine.Engine", k, renderDevice(renderer));
        String size = in.getStringExtra("size");
        if (size == null && (fresh || ini.get("SDLDrv.SDLClient", "WindowedViewportX") == null)) size = defaultSize();
        if (size != null) { String[] wh = size.split("x"); for (String k : new String[]{"Windowed", "Fullscreen"}) { ini.set("SDLDrv.SDLClient", k + "ViewportX", wh[0]); ini.set("SDLDrv.SDLClient", k + "ViewportY", wh[1]); } }
        if (ini.get("Engine.Engine", "GameRenderDevice") == null || !ini.get("Engine.Engine", "GameRenderDevice").matches("(?i)(NabGpuDrv|AXOpenGLDrv|SoftDrv)\\..*"))
            for (String k : new String[]{"GameRenderDevice", "WindowedRenderDevice", "RenderDevice"}) ini.set("Engine.Engine", k, GPU_DEVICE);   // 469e's default (OpenGL) is not in the app
        if (fresh) { ini.set("UMenu.UMenuRootWindow", "AutoGUIScale", "False"); ini.set("UMenu.UMenuRootWindow", "ConfiguredGUIScale", "1.5"); }   // the menus as on 640x480 (720 lines / 1.5): large enough for a finger; Options > Video changes it
        // the GPU renderer's display options, as it draws them when the ini has none (NabGpuDrv Init): written down so the Video page's
        // Advanced window, which reads the class defaults, shows them as they are (it showed ShinySurfaces and VolumetricLighting off)
        for (String k : new String[]{"VolumetricLighting", "ShinySurfaces", "Coronas", "HighDetailActors", "DetailTextures"})
            if (ini.get("NabGpuDrv.NabGpuRenderDevice", k) == null) ini.set("NabGpuDrv.NabGpuRenderDevice", k, "True");
        ini.set("SDLDrv.SDLClient", "StartupFullscreen", "False");
        ini.set("SDLDrv.SDLClient", "UseJoystick", "False");               // the pad goes through UTPad's backend (files/input/pad.txt)
        ini.set("Engine.Engine", "ViewportManager", "SDLDrv.SDLClient");
        ini.set("Engine.Engine", "Console", "UTPad.UTPadConsole");          // the game's console with the gamepad (src/scripts/UTPad)
        ini.save(sysIni);
        String device = ini.get("Engine.Engine", "GameRenderDevice");
        log("renderer " + device + ", " + ini.get("SDLDrv.SDLClient", "WindowedViewportX") + "x" + ini.get("SDLDrv.SDLClient", "WindowedViewportY"));

        // the map: --es map, else the game's LocalMap (the title screen); the file's own spelling (the engine looks names up as given)
        String url = in.getStringExtra("map");
        if (url == null) { url = ini.get("URL", "LocalMap"); if (url == null) url = "CityIntro.unr"; }   // the game's own start: the intro flyby, then the menu (the launcher takes a first argument without a map for one)
        {
            String mapName = url.split("\\?", 2)[0], rest = url.substring(mapName.length());
            String found = GameLayout.findMap(this, mapName.replaceAll("(?i)\\.unr$", ""));
            if (found != null) url = found + rest; else log("map " + mapName + " not found");
        }

        int seconds = in.getIntExtra("seconds", 0);
        File exe = new File(sys64, GameLayout.exe(this, "ut-bin"));
        File frames = new File(files, "frames"); frames.mkdirs();
        String preload = new File(nat, "libnabexe.so").getPath();
        List<String> cmd = new ArrayList<>(Arrays.asList(new File(nat, "libld_so.so").getPath(), "--preload", preload,
            "--library-path", glibc.getPath() + ":" + sys64.getPath(), exe.getPath()));
        // more engine arguments (a relaunch's, e.g. "-server log=server.log": a dedicated server, shown on this log screen)
        List<String> args = new ArrayList<>(); String a = in.getStringExtra("args");
        if (a != null) for (String t : a.trim().split("\\s+")) if (!t.isEmpty()) args.add(t);
        boolean server = false; for (String t : args) server |= t.equalsIgnoreCase("-server");
        final boolean sound = !in.getBooleanExtra("nosound", false) && !server;
        // -NoForceSDLDrv: the launcher would otherwise replace SoftDrv.SoftwareRenderDevice (a "legacy" name to it) with OpenGL.
        cmd.addAll(Arrays.asList(url, "ini=" + sysIni.getPath(), "userini=" + userIni.getPath(), "-nohomedir", "-NoForceSDLDrv", "-log")); if (!sound) cmd.add("-nosound");
        cmd.addAll(args);
        File relaunch = new File(files, "input/relaunch.txt"); relaunch.delete();
        ProcessBuilder pb = new ProcessBuilder(cmd).directory(sys64).redirectErrorStream(true);
        Map<String, String> env = pb.environment();
        env.put("HOME", home.getPath()); env.put("NAB_EXE_PATH", exe.getPath()); env.put("NAB_RELAUNCH_FILE", relaunch.getPath()); env.put("GCONV_PATH", gconv.getPath());
        env.put("GLIBC_TUNABLES", "glibc.pthread.rseq=0");
        env.put("NAB_SCREEN_SIZE", screenSize());                          // the render devices offer resolutions of the screen's shape (GETRES)
        env.put("SDL_VIDEODRIVER", "offscreen"); env.put("SDL_AUDIODRIVER", "dummy");
        if (sound) { audio = new AudioBridge(files); env.putAll(audio.prepare()); audio.start(); }
        env.put("NAB_SOFT_FRAME_DIR", frames.getPath()); env.put("NAB_SOFT_SHM", new File(frames, "fb.shm").getPath()); env.put("NAB_GPU_SHM", new File(frames, "gpu.shm").getPath());
        env.put("NAB_INPUT_FILE", new File(files, "input/events.log").getPath()); env.put("NAB_TOUCH_FILE", new File(files, "input/touch.log").getPath());
        env.put("NAB_MENU_FILE", new File(files, "input/menu.txt").getPath()); env.put("NAB_GAMEPAD_RUMBLE_LOG", new File(files, "input/rumble.log").getPath());
        File pad = new File(files, "input/pad.txt"); if (pad.exists()) env.put("NAB_GAMEPAD_TEST_FILE", pad.getPath());
        if (in.getBooleanExtra("touchdebug", false)) env.put("NAB_TOUCH_DEBUG", "1");
        String extra = in.getStringExtra("env");                            // test settings
        if (extra != null) for (String kv : extra.split(";")) { int e = kv.indexOf('='); if (e > 0) env.put(kv.substring(0, e).trim(), kv.substring(e + 1)); }
        log("start: " + cmd.subList(4, cmd.size()));
        LaunchState.sessionStarted(this);
        Process p = pb.start(); engine = p;
        if (seconds > 0) new Thread(() -> { try { Thread.sleep(seconds * 1000L); } catch (InterruptedException e) { } log("stopping after " + seconds + " s"); stopping = true; p.destroy(); }).start();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()))) { String l; while ((l = r.readLine()) != null) { log(l); watch(l); } } catch (IOException e) { if (!stopping) throw e; /* the app stopped the engine: its output pipe closed under the reader */ }
        int code = p.waitFor();
        log("engine exit code " + code);
        { int kept = GameLayout.keepPlayerFiles(this, data); if (kept > 0) log("kept " + kept + " demo, screenshot and Demo Manager files in " + data); }
        if (engine != p) return;                                                   // a newer session replaced this one
        if (relaunch.exists() && !stopping) { relaunch(in, relaunch); return; }   // the engine asked to be started again (RELAUNCH: the Dedicated button)
        if (wantSetup && !stopping) {                                              // Options > Game > Setup screen: the launcher's setup screen instead of closing
            LaunchState.sessionEnded(this);
            runOnUiThread(() -> { if (isFinishing()) return; Intent i = new Intent(this, MainActivity.class); i.putExtra("setup", true); startActivity(i); finish(); });
            return;
        }
        if (!stopping && (code != 0 || critical != null || signal != null)) {     // the engine crashed or gave up: tell the player on the setup screen
            LaunchState.sessionEnded(this);
            String what = critical != null ? critical.replaceFirst("^.*?Critical:\\s*", "") : signal != null ? signal.replaceFirst("^.*?Signal:\\s*", "") : "exit code " + code;
            LaunchState.problem(this, "The game stopped with an error: " + what, "Engine exit code " + code + ". The engine log up to the error:\n" + (crashContext != null ? crashContext + "\n[...]\n" + logTail(8) : logTail(60)));
            toSetup(); return;
        }
        LaunchState.sessionEnded(this); if (!isFinishing()) runOnUiThread(this::finish);     // the player quit: the app closes
    }

    /** The engine quit to be started again with the arguments the shim wrote (one per line; libnabexe.so's execvpe, NAB_RELAUNCH_FILE),
     *  split at spaces: the first that is not an option is the map URL, the rest go on the command line. With -server it is a dedicated server, which
     *  draws nothing: it runs on the log screen (EngineActivity), where Back stops it; otherwise on the game screen. The arguments this
     *  activity always gives are left out. An empty list (RELAUNCH alone) starts the same session again. */
    void relaunch(Intent old, File f) throws IOException {
        List<String> lines = java.nio.file.Files.readAllLines(f.toPath()); f.delete();
        String url = null; StringBuilder rest = new StringBuilder(); boolean server = false;
        for (String t : String.join(" ", lines).trim().split("\\s+")) {             // 469e passes the command as one argument: split as its command line is
            if (t.isEmpty()) continue;
            String l = t.toLowerCase(java.util.Locale.ROOT);
            if (l.startsWith("ini=") || l.startsWith("userini=") || l.equals("-nohomedir") || l.equals("-noforcesdldrv") || l.equals("-log") || l.equals("-nosound")) continue;
            if (url == null && !t.startsWith("-") && !l.matches("[a-z]+=.*")) { url = t; continue; }
            server |= l.equals("-server"); rest.append(rest.length() > 0 ? " " : "").append(t);
        }
        log("relaunch: " + (url != null ? url : "(same map)") + " " + rest + (server ? " (dedicated server: log screen)" : ""));
        Intent i = new Intent(this, server ? EngineActivity.class : GameActivity.class);
        for (String k : new String[]{"data", "renderer", "size", "env"}) if (old.getStringExtra(k) != null) i.putExtra(k, old.getStringExtra(k));
        i.putExtra("map", url != null ? url : old.getStringExtra("map"));
        if (rest.length() > 0) i.putExtra("args", rest.toString());
        runOnUiThread(() -> { startActivity(i); finish(); });
    }

    /** The screen in landscape, "WxH". */
    String screenSize() {
        android.util.DisplayMetrics m = new android.util.DisplayMetrics(); getWindowManager().getDefaultDisplay().getRealMetrics(m);
        return Math.max(m.widthPixels, m.heightPixels) + "x" + Math.min(m.widthPixels, m.heightPixels);
    }

    /** The screen's height in landscape in inches, "%.2f" (the panel's dpi, or the density class when a device reports an implausible one). */
    String screenHeightInches() {
        android.util.DisplayMetrics m = new android.util.DisplayMetrics(); getWindowManager().getDefaultDisplay().getRealMetrics(m);
        boolean portrait = m.heightPixels > m.widthPixels;
        float dpi = portrait ? m.xdpi : m.ydpi;
        if (!(dpi > m.densityDpi * 0.6f && dpi < m.densityDpi * 1.6f)) dpi = m.densityDpi;
        return String.format(java.util.Locale.ROOT, "%.2f", Math.min(m.widthPixels, m.heightPixels) / dpi);
    }

    /** The first start's resolution: 720 lines at the screen's aspect ratio (1152x720 on a 16:10 screen). */
    String defaultSize() {
        String[] s = screenSize().split("x"); int w = Integer.parseInt(s[0]), h = Integer.parseInt(s[1]);
        return ((int) Math.round(720.0 * w / h / 2) * 2) + "x720";
    }

    static final String GPU_DEVICE = "NabGpuDrv.NabGpuRenderDevice", AX_DEVICE = "AXOpenGLDrv.NabGpuRenderDevice", SOFT_DEVICE = "SoftDrv.SoftwareRenderDevice";
    /** The render device for the renderer extra: gpu (NabGpuDrv, the default) or soft (SoftDrv, the port of the original software renderer). */
    static String renderDevice(String renderer) { return "soft".equals(renderer) ? SOFT_DEVICE : "ax".equals(renderer) ? AX_DEVICE : GPU_DEVICE; }      // ax: AXOpenGLDrv
}
