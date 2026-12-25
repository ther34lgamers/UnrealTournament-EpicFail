package org.nabrepumped;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;

/** Starts the game screen again in a new process, for a switch between the GPU renderers' executors (NabGpu.use: a process can load
 *  only one). Runs in its own process (":restart" in the manifest): the game's process ends itself after starting this activity, which
 *  makes sure it is gone and starts the game screen, whose new process loads the other executor. */
public final class NabGpuRestart extends Activity {
    /** Ends this process and starts target in a new one. Does not return. */
    public static void restart(Activity from, Intent target) {
        Intent i = new Intent(from, NabGpuRestart.class).putExtra("pid", android.os.Process.myPid()).putExtra("target", new Intent(target));
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        from.startActivity(i);
        from.finishAffinity();
        Runtime.getRuntime().exit(0);
    }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        int pid = getIntent().getIntExtra("pid", -1);
        if (pid > 0) android.os.Process.killProcess(pid);
        Intent target = getIntent().getParcelableExtra("target");
        if (target != null) { target.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK); startActivity(target); }
        finish();
        Runtime.getRuntime().exit(0);
    }
}
