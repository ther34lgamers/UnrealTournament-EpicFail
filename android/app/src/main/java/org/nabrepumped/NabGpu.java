package org.nabrepumped;

import android.view.Surface;

/** The GPU path's executor, which replays the engine's command stream with GLES 3 on the given surface, on its own native thread:
 *  libnabgpu.so (src/native/NabGpuExec, for NabGpuDrv) or libaxopengl.so (src/native/AXOpenGLExec, for AXOpenGLDrv, NabGpuDrv's fork
 *  with per-pixel lighting: docs/RENDERERS.md). Both have these entry points; each reads its own driver's stream. A process can load
 *  only one of them: use() says when the process has the other one, and NabGpuRestart then starts the game in a new process. */
public final class NabGpu {
    public static final String NABGPU = "nabgpu", AXOPENGL = "axopengl";
    private static String loaded;

    /** Loads the executor for the render device (AXOpenGLDrv's for an "AXOpenGLDrv." device, else NabGpuDrv's) unless one is loaded:
     *  false when the process already has the other one. */
    public static synchronized boolean use(String device) {
        String lib = device != null && device.regionMatches(true, 0, "AXOpenGLDrv.", 0, 12) ? AXOPENGL : NABGPU;
        if (loaded == null) { System.loadLibrary(lib); loaded = lib; }
        return loaded.equals(lib);
    }

    public static native void nativeStart(Surface surface, String shmPath);
    public static native void nativeStop();
    /** 0 starting, 1 running, -1 no EGL config, -2 EGL surface/context failed, -3 executor (command stream or shaders) failed. */
    public static native int nativeState();
    /** The engine's frame size from the command stream's header (in memory, NabGpuStream.h) as width << 32 | height; 0 until the engine has set it. */
    public static native long nativeFrameSize();
    private NabGpu() { }
}
