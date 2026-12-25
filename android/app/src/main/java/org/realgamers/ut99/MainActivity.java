package org.realgamers.ut99;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.util.Log;
import android.view.View;
import android.widget.*;
import java.io.File;

/**
 * The launcher (NAB RePumped's). Normally it starts the game at once. The setup screen (the player's own Unreal Tournament folder, "All files access", the data check, Play with a chosen renderer) comes up instead, like the stock games' first-run and
 * post-crash screens, when:
 *   - this is the first start (setup never completed with Play),
 *   - the last session crashed, or the app recorded a device problem (LaunchState),
 *   - the app cannot read the data folder (missing folder, "All files access" not granted),
 *   - files are missing from the data folder and the player has not started the game with this data state before,
 *   - or it was asked for: the "Setup" shortcut (long-press on the icon), the game's Options > Game > Setup screen (EngineActivity), or adb
 *     extras: --ez setup true, --es data <path>, --ez check true.
 * Pressing Play there also unpacks the install's compressed maps, once (MapUnpack).
 */
public class MainActivity extends Activity {
    static final String TAG = "UTDATA";
    EditText path; TextView status;
    volatile boolean busy;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        LaunchState.installCrashHandler(this);
        Intent in = getIntent();
        final boolean asked = in.getBooleanExtra("setup", false) || "true".equals(in.getStringExtra("setup")) || in.hasExtra("data") || in.hasExtra("check");
        if (asked) { showSetup(null, null); return; }
        new Thread(() -> {                                                        // the data check reads ~1900 file sizes: off the UI thread
            final String[] why = reasonForSetup();
            runOnUiThread(() -> { if (isFinishing() || isDestroyed()) return; if (why == null) play(null, false); else showSetup(why[0], why[1]); });
        }, "ut-launch-check").start();
    }

    /** Null when the game can start at once, else {reason, details} for the setup screen. */
    String[] reasonForSetup() {
        String problem = LaunchState.pendingProblem(this);
        if (problem != null) { int nl = problem.indexOf("\n\n"); return new String[] { nl < 0 ? problem.trim() : problem.substring(0, nl), nl < 0 ? "" : problem.substring(nl + 2) }; }
        if (!LaunchState.setupDone(this)) return new String[] { "Welcome! Copy your Unreal Tournament folder to the device, set its location and press Play.", null };
        File root = GameLayout.dataRoot(this);
        DataCheck r = DataCheck.run(this, root);
        if (!r.dataRootExists) return new String[] { "The game data folder " + root + " was not found.", null };
        if (!r.accessOk) return new String[] { "The app no longer has \"All files access\", which it needs to read " + root + ".", null };
        if (!r.missing.isEmpty() && !dataState(root, r).equals(LaunchState.acceptedData(this))) return new String[] { "Some game files are missing in " + root + ".", null };
        if (!MapUnpack.pending(this, root).isEmpty()) return new String[] { "The game's compressed maps have to be unpacked once: press Play.", null };
        Log.i(TAG, "starting the game: " + r.summary());
        return null;
    }

    /** What the player accepted by pressing Play: the folder and which files were missing then. */
    static String dataState(File root, DataCheck r) { return root.getAbsolutePath() + "|" + r.missing.size() + "|" + r.missing.hashCode(); }

    /** Starts the game (renderer null: the one chosen in the game's menu) and leaves the launcher: quitting the game closes the app. */
    void play(String renderer, boolean fromSetup) {
        if (fromSetup) {
            if (busy) return;
            final File root = new File(path.getText().toString().trim()); GameLayout.setDataRoot(this, root.getPath());
            DataCheck r = DataCheck.run(this, root); LaunchState.accepted(this, dataState(root, r));
            if (r.dataRootExists && r.accessOk && !MapUnpack.pending(this, root).isEmpty()) {      // once: the compressed maps
                busy = true; say("Unpacking the compressed maps (once; a few minutes) ...");
                new Thread(() -> {
                    try {
                        GameLayout.prepare(this, root, false);
                        int bad = MapUnpack.run(this, MapUnpack.pending(this, root), (done, total, name) -> { if (done % 5 == 0 || done == total) say("  " + done + " of " + total + " " + name); });
                        say(bad == 0 ? "Maps unpacked." : bad + " maps could not be unpacked (they will be missing in the game).");
                    } catch (Exception e) { say("Unpacking failed: " + e); }
                    busy = false; runOnUiThread(() -> start(renderer));
                }, "ut-unpack").start();
                return;
            }
        }
        start(renderer);
    }

    void start(String renderer) {
        Intent i = new Intent(this, GameActivity.class);
        if (resetPending) { i.putExtra("reset_ini", true); resetPending = false; }
        if (renderer != null) i.putExtra("renderer", renderer);
        if (getIntent().getStringExtra("map") != null) i.putExtra("map", getIntent().getStringExtra("map"));
        startActivity(i); overridePendingTransition(0, 0); finish();
    }

    void showSetup(String reason, String details) {
        LinearLayout root = new LinearLayout(this); root.setOrientation(LinearLayout.VERTICAL); root.setPadding(24, 24, 24, 24);
        TextView title = new TextView(this); title.setText(getString(R.string.app_name)); title.setTextSize(22); root.addView(title);
        if (reason != null) {
            TextView r = new TextView(this); r.setText(reason); r.setTextSize(16); r.setTextColor(0xFFFFD83A); r.setPadding(0, 12, 0, 12); root.addView(r);
        }
        TextView help = new TextView(this); help.setText("Copy your own Unreal Tournament folder (System, Maps, Textures, Sounds, Music) to the device as it is. "
            + "An HD texture pack goes into a folder HDTextures inside it. Set its location:"); root.addView(help);
        path = new EditText(this); path.setSingleLine(true); path.setText(GameLayout.dataRoot(this).getPath()); root.addView(path);
        root.addView(button("Choose folder...", v -> browse())); // the folders of the device's storage
        root.addView(button("Grant \"All files access\"", v -> grantAccess()));
        root.addView(button("Save location and check data", v -> check()));
        root.addView(button("Reset settings to defaults", v -> resetDefaults()));
        root.addView(button("Play", v -> play(null, true)));                    // the renderer and resolution chosen in the game's menu
        root.addView(button("Play (GPU renderer)", v -> play("gpu", true)));
        root.addView(button("Play (GPU renderer with pixel lighting)", v -> play("ax", true)));     // AXOpenGLDrv (docs/RENDERERS.md): 469 has no driver list here
        root.addView(button("Play (software renderer)", v -> play("soft", true)));
        status = new TextView(this); status.setTextSize(12); status.setTypeface(android.graphics.Typeface.MONOSPACE); status.setTextIsSelectable(true); root.addView(status);
        ScrollView sv = new ScrollView(this); sv.addView(root); setContentView(sv);   // one scrolling page: the details stay reachable on small screens
        if (details != null && !details.trim().isEmpty()) status.setText(details.trim() + "\n\n");
        Intent in = getIntent();                                                  // headless driving over adb: --es data <path> --ez check true --ez start true
        if (in.getStringExtra("data") != null) { path.setText(in.getStringExtra("data")); GameLayout.setDataRoot(this, in.getStringExtra("data")); }
        check();                                                             // show the data folder's state right away
    }

    /** The next Play starts with the game's settings (video, audio, controls, the gamepad, player setup) as a fresh install has them. */
    boolean resetPending;
    void resetDefaults() {
        new android.app.AlertDialog.Builder(this).setTitle("Reset settings to defaults")
            .setMessage("All game settings go back to their defaults at the next Play: video, audio, controls, gamepad and player setup. The game data is not touched.")
            .setPositiveButton("Reset", (d, w) -> { resetPending = true; say("Settings will be reset to their defaults at the next Play."); })
            .setNegativeButton("Cancel", null).show();
    }

    // ---- the data folder: a folder browser (FolderBrowser) over the device's storage ----

    boolean browseWhenBack;
    boolean hasAccess() {
        return Build.VERSION.SDK_INT >= 30 ? android.os.Environment.isExternalStorageManager()
            : checkSelfPermission(android.Manifest.permission.READ_EXTERNAL_STORAGE) == android.content.pm.PackageManager.PERMISSION_GRANTED;
    }
    static boolean hasDir(File f, String name) { File[] l = f.listFiles(); if (l != null) for (File x : l) if (x.isDirectory() && x.getName().equalsIgnoreCase(name)) return true; return false; }

    void browse() {
        if (!hasAccess()) { browseWhenBack = true; say("Browsing needs \"All files access\": grant it, then the folders come up."); grantAccess(); return; }
        new FolderBrowser(this, "holding System, Maps, Textures and Sounds (your Unreal Tournament).", f -> hasDir(f, "System") && hasDir(f, "Maps"), folder -> {
            File up = folder.getParentFile();                                 // a System folder chosen: use the folder holding it
            if (folder.getName().equalsIgnoreCase("System") && up != null && !hasDir(folder, "System")) folder = up;
            path.setText(folder.getAbsolutePath());
            check();                                                          // saves the location and shows what is in it
        }).show(new File(path.getText().toString().trim()));
    }

    Button button(String t, View.OnClickListener l) { Button b = new Button(this); b.setText(t); b.setOnClickListener(l); return b; }
    void say(String s) { Log.i(TAG, s); runOnUiThread(() -> status.append(s + "\n")); }

    @Override protected void onResume() { super.onResume(); if (status != null && accessAsked) { accessAsked = false; check(); if (browseWhenBack && hasAccess()) { browseWhenBack = false; browse(); } } }   // back from the permission screen
    boolean accessAsked;

    void grantAccess() {
        accessAsked = true;
        if (Build.VERSION.SDK_INT >= 30) {
            Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName()));
            try { startActivity(i); } catch (Exception e) { startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)); }
        } else requestPermissions(new String[]{android.Manifest.permission.READ_EXTERNAL_STORAGE, android.Manifest.permission.WRITE_EXTERNAL_STORAGE}, 1);
    }

    void check() {
        String p = path.getText().toString().trim(); GameLayout.setDataRoot(this, p);
        say("data folder: " + p);
        new Thread(() -> {
            File root = new File(p); DataCheck r = DataCheck.run(this, root);
            say(r.summary());
            for (int i = 0; i < Math.min(15, r.missing.size()); i++) say("  missing: " + r.missing.get(i));
            say(r.required() ? "READY." : "NOT READY.");
        }).start();
    }
}
