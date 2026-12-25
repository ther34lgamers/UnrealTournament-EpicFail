package org.realgamers.ut99;

import android.content.Intent;
import android.hardware.input.InputManager;
import android.util.SparseArray;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.os.Bundle;
import android.system.Os;
import android.util.Log;
import android.view.InputDevice;
import android.view.PointerIcon;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;
import android.widget.FrameLayout;
import java.io.File;
import java.io.FileOutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.MappedByteBuffer;
import java.nio.channels.FileChannel;
import org.nabrepumped.NabGpu;
import org.nabrepumped.NabGpuRestart;

/**
 * The game screen (NAB RePumped's, android): starts the engine (EngineActivity) and shows its frames. GPU renderer: NabGpuDrv writes
 * a command stream into shared memory from the executor (no file; frames/gpu.shm.sock hands it over) and the GLES 3 executor (libnabgpu.so, org.nabrepumped.NabGpu) replays it on this SurfaceView.
 * Software renderer (SoftDrv): each finished frame goes into files/frames/fb.shm (header + RGBA pixels, src/native/common/NabFrameSink.h),
 * which this activity maps and draws letter-boxed on a hardware canvas. Input: controllers and the on-screen pad go to files/input/pad.txt
 * (the gamepad backend in DS9Layout.so reads it), keyboard and mouse to files/input/events.log, menu touches to files/input/touch.log (the shim).
 * Extras: as EngineActivity.
 */
public class GameActivity extends EngineActivity implements SurfaceHolder.Callback {
    static final String DTAG = "UTDISP";
    static final int HEADER = 4096;
    SurfaceView view; volatile boolean running;
    Thread presenter; boolean gpu;
    InputBridge input; int mouseButtons, lastMx = -1, lastMy = -1; boolean pointerCaptured, mouseSeen;

    // ---- Input: Android controller state -> files/input/pad.txt, read by NabCompat's gamepad backend (NAB_GAMEPAD_TEST_FILE) ----
    // File format: "lx ly rx ry lt rt buttons" (sticks -1..1 with up = +1, triggers 0..1, buttons = bit mask in the backend's order below).
    static final int B_A = 0, B_B = 1, B_X = 2, B_Y = 3, B_BACK = 4, B_GUIDE = 5, B_START = 6, B_LS = 7, B_RS = 8, B_LB = 9, B_RB = 10, B_UP = 11, B_DOWN = 12, B_LEFT = 13, B_RIGHT = 14;
    final float[] axis = new float[6]; int buttons, hatBits; boolean l2Key, r2Key;
    File padFile, padTmp;
    // touch overlay state (merged with the physical pad: larger stick deflection wins, triggers and buttons are OR-ed)
    final float[] tAxis = new float[6]; int tButtons; TouchControls touch; RumbleBridge rumble;

    static int bitFor(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_A: return B_A; case KeyEvent.KEYCODE_BUTTON_B: return B_B; case KeyEvent.KEYCODE_BUTTON_X: return B_X; case KeyEvent.KEYCODE_BUTTON_Y: return B_Y;
            case KeyEvent.KEYCODE_BUTTON_SELECT: return B_BACK; case KeyEvent.KEYCODE_BUTTON_MODE: return B_GUIDE; case KeyEvent.KEYCODE_BUTTON_START: return B_START;
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return B_LS; case KeyEvent.KEYCODE_BUTTON_THUMBR: return B_RS;
            case KeyEvent.KEYCODE_BUTTON_L1: return B_LB; case KeyEvent.KEYCODE_BUTTON_R1: return B_RB;
            case KeyEvent.KEYCODE_DPAD_UP: return B_UP; case KeyEvent.KEYCODE_DPAD_DOWN: return B_DOWN; case KeyEvent.KEYCODE_DPAD_LEFT: return B_LEFT; case KeyEvent.KEYCODE_DPAD_RIGHT: return B_RIGHT;
            default: return -1;
        }
    }

    static float pick(float a, float b) { return Math.abs(a) >= Math.abs(b) ? a : b; }

    void onTouchState(float lx, float ly, float rx, float ry, float lt, float rt, int mask) {
        synchronized (this) { tAxis[0] = lx; tAxis[1] = ly; tAxis[2] = rx; tAxis[3] = ry; tAxis[4] = lt; tAxis[5] = rt; tButtons = mask; }
        writePad();
    }

    /** A physical controller was used: hide the on-screen controls (the first touch brings them back). */
    void padUsed() { if (touch != null) touch.setShown(false); }

    static boolean hasPhysicalPad() {
        for (int id : InputDevice.getDeviceIds()) { InputDevice d = InputDevice.getDevice(id); if (d != null && (d.getSources() & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) return true; }
        return false;
    }

    synchronized void writePad() {
        if (padFile == null) return;
        int b = buttons | hatBits | tButtons; float lt = Math.max(Math.max(axis[4], l2Key ? 1f : 0f), tAxis[4]), rt = Math.max(Math.max(axis[5], r2Key ? 1f : 0f), tAxis[5]);
        String t = String.format(java.util.Locale.US, "%.3f %.3f %.3f %.3f %.3f %.3f %d\n", pick(axis[0], tAxis[0]), pick(axis[1], tAxis[1]), pick(axis[2], tAxis[2]), pick(axis[3], tAxis[3]), lt, rt, b);
        Log.i("UTINPUT", "pad " + t.trim());
        try (FileOutputStream o = new FileOutputStream(padTmp)) { o.write(t.getBytes()); padTmp.renameTo(padFile); } catch (Exception e) { Log.w(DTAG, "pad write failed", e); }
    }

    // ---- Physical keyboard and mouse -> files/input/events.log (see InputBridge) ----
    /** A real keyboard key, as opposed to a controller button or an injected D-pad key (adb input keyevent): those stay on the pad path. */
    static boolean isKeyboard(KeyEvent e) {
        final int code = e.getKeyCode();
        if (KeyEvent.isGamepadButton(code)) return false;
        InputDevice d = e.getDevice();
        if (d != null && (d.getSources() & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) return false;
        final boolean alphabetic = d != null && d.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC;
        final boolean dpad = code == KeyEvent.KEYCODE_DPAD_UP || code == KeyEvent.KEYCODE_DPAD_DOWN || code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT || code == KeyEvent.KEYCODE_DPAD_CENTER;
        return alphabetic || (!dpad && SdlKeys.map(code) != null && (d == null || d.isVirtual()));
    }

    boolean handleKey(KeyEvent e) {
        final int[] m = SdlKeys.map(e.getKeyCode()); if (m == null) return false;
        final boolean down = e.getAction() == KeyEvent.ACTION_DOWN; final int mod = SdlKeys.mods(e.getMetaState());
        input.key(down, m[0], m[1], mod, down && e.getRepeatCount() > 0 ? 1 : 0);
        if (down) {                                                                   // SDL sends text input after a printable key goes down
            final int u = e.getUnicodeChar();
            if ((u & KeyCharacterMap.COMBINING_ACCENT) == 0 && u >= 32 && u != 127 && (mod & (0x00C0 | 0x0300 | 0x0C00)) == 0) input.text(new String(Character.toChars(u)));
        }
        padUsed(); return true;
    }

    static boolean isMouse(MotionEvent e) {
        return (e.getSource() & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE || (e.getSource() & InputDevice.SOURCE_MOUSE_RELATIVE) == InputDevice.SOURCE_MOUSE_RELATIVE
            || e.getToolType(0) == MotionEvent.TOOL_TYPE_MOUSE;
    }

    /** Menus: absolute pointer position. Play: relative motion (needs pointer capture, which updateCapture() manages). Buttons and the wheel either way. */
    boolean handleMouse(MotionEvent e) {
        mouseSeen = true; padUsed();
        if ((e.getSource() & InputDevice.SOURCE_MOUSE_RELATIVE) == InputDevice.SOURCE_MOUSE_RELATIVE) input.relative(e.getX(), e.getY());
        else if (touch.inMenu()) {
            final int[] g = touch.mapToGame(e.getX(), e.getY());
            if (g != null && (g[0] != lastMx || g[1] != lastMy)) { lastMx = g[0]; lastMy = g[1]; input.absolute(g[0], g[1]); }
        }
        final int act = e.getActionMasked(); int bs = e.getButtonState();
        if (act == MotionEvent.ACTION_DOWN && bs == 0) bs = MotionEvent.BUTTON_PRIMARY;              // injected taps (adb) carry no button state; a real mouse reports it with the press
        else if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) bs = 0;
        final int changed = bs ^ mouseButtons;
        final int[][] map = { { MotionEvent.BUTTON_PRIMARY, 1 }, { MotionEvent.BUTTON_TERTIARY, 2 }, { MotionEvent.BUTTON_SECONDARY, 3 }, { MotionEvent.BUTTON_BACK, 4 }, { MotionEvent.BUTTON_FORWARD, 5 } };
        for (int[] b : map) if ((changed & b[0]) != 0) input.button(b[1], (bs & b[0]) != 0);
        mouseButtons = bs;
        if (act == MotionEvent.ACTION_SCROLL) { final float v = e.getAxisValue(MotionEvent.AXIS_VSCROLL); if (v != 0f) input.wheel(v > 0f ? 1 : -1); }
        updateCapture();
        return true;
    }

    /** Captured (relative) pointer during play when a mouse is in use; released in menus, where the engine wants absolute positions. */
    void updateCapture() {
        if (view == null || touch == null) return;
        final boolean want = mouseSeen && !touch.inMenu() && hasWindowFocus();
        if (want == pointerCaptured) return;
        if (want) view.requestPointerCapture(); else view.releasePointerCapture();
        pointerCaptured = want;
    }
    @Override public void onWindowFocusChanged(boolean focus) { super.onWindowFocusChanged(focus); if (focus) updateCapture(); else { pointerCaptured = false; clearPad("focus lost"); } }

    /** Forget the physical pad's state: a button or trigger held while the screen lost focus, or while its pad went away, never sends its
     *  release here, and the game would keep it pressed (a phaser that kept firing). */
    void clearPad(String why) {
        synchronized (this) { java.util.Arrays.fill(axis, 0f); buttons = 0; hatBits = 0; l2Key = r2Key = false; }
        Log.i("UTINPUT", "pad state cleared (" + why + ")"); writePad();
    }

    /** What a controller reports, cached per device: its analog trigger axes (then those are the triggers, and its L2/R2 key events are
     *  ignored: a lost key release cannot hold a trigger down), each axis's range (triggers reporting -1..1 are rescaled to 0..1), and which
     *  axes carry the right stick. Logged once per device. */
    static final class PadInfo { int lt = -1, rt = -1, rx = MotionEvent.AXIS_Z, ry = MotionEvent.AXIS_RZ; boolean both; float ltMin, ltMax = 1f, rtMin, rtMax = 1f; }
    final SparseArray<PadInfo> padInfo = new SparseArray<>();
    PadInfo padInfo(InputDevice d) {
        if (d == null) return new PadInfo();
        PadInfo p = padInfo.get(d.getId()); if (p != null) return p;
        p = new PadInfo();
        InputDevice.MotionRange r;
        if ((r = d.getMotionRange(MotionEvent.AXIS_LTRIGGER, InputDevice.SOURCE_JOYSTICK)) != null || (r = d.getMotionRange(MotionEvent.AXIS_BRAKE, InputDevice.SOURCE_JOYSTICK)) != null) { p.lt = r.getAxis(); p.ltMin = r.getMin(); p.ltMax = r.getMax(); }
        if ((r = d.getMotionRange(MotionEvent.AXIS_RTRIGGER, InputDevice.SOURCE_JOYSTICK)) != null || (r = d.getMotionRange(MotionEvent.AXIS_GAS, InputDevice.SOURCE_JOYSTICK)) != null) { p.rt = r.getAxis(); p.rtMin = r.getMin(); p.rtMax = r.getMax(); }
        boolean z = d.getMotionRange(MotionEvent.AXIS_Z, InputDevice.SOURCE_JOYSTICK) != null, rxr = d.getMotionRange(MotionEvent.AXIS_RX, InputDevice.SOURCE_JOYSTICK) != null;
        if (!z && rxr) { p.rx = MotionEvent.AXIS_RX; p.ry = MotionEvent.AXIS_RY; }
        p.both = z && rxr;                                                         // both pairs: Z/RZ, or RX/RY while Z/RZ rest at 0 (as before)
        StringBuilder b = new StringBuilder();
        for (InputDevice.MotionRange m : d.getMotionRanges()) b.append(' ').append(MotionEvent.axisToString(m.getAxis())).append('(').append(m.getMin()).append("..").append(m.getMax()).append(')');
        Log.i("UTINPUT", "device " + d.getId() + " '" + d.getName() + "' " + String.format("%04x:%04x", d.getVendorId(), d.getProductId()) + " sources=0x" + Integer.toHexString(d.getSources())
            + " axes:" + b + " -> triggers " + (p.lt >= 0 ? MotionEvent.axisToString(p.lt) : "keys") + "/" + (p.rt >= 0 ? MotionEvent.axisToString(p.rt) : "keys") + ", right stick " + MotionEvent.axisToString(p.rx) + "/" + MotionEvent.axisToString(p.ry) + (p.both ? " (else RX/RY)" : ""));
        padInfo.put(d.getId(), p); return p;
    }
    static float trigger(MotionEvent e, int axis, float min, float max) {
        if (axis < 0) return 0f;
        float v = e.getAxisValue(axis); if (min < 0f && max > min) v = (v - min) / (max - min);
        return v < 0f ? 0f : (v > 1f ? 1f : v);
    }
    @Override public void onPointerCaptureChanged(boolean has) { super.onPointerCaptureChanged(has); pointerCaptured = has; Log.i("UTINPUT", "pointer capture " + (has ? "on" : "off")); }
    @Override public boolean dispatchTouchEvent(MotionEvent e) { if (e.getToolType(0) == MotionEvent.TOOL_TYPE_MOUSE) return handleMouse(e); return super.dispatchTouchEvent(e); }

    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        int code = e.getKeyCode(), down = e.getAction() == KeyEvent.ACTION_DOWN ? 1 : 0;
        Log.i("UTINPUT", "key " + KeyEvent.keyCodeToString(code) + (down == 1 ? " down" : " up") + " source=0x" + Integer.toHexString(e.getSource()));
        if (code == KeyEvent.KEYCODE_BACK && (e.getSource() & InputDevice.SOURCE_GAMEPAD) == 0) return super.dispatchKeyEvent(e);     // system Back leaves the game
        if (isKeyboard(e) && handleKey(e)) return true;
        if ((e.getSource() & (InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_JOYSTICK | InputDevice.SOURCE_DPAD)) != 0) padUsed();
        int bit = bitFor(code);
        if (bit >= 0) { synchronized (this) { if (down == 1) buttons |= 1 << bit; else buttons &= ~(1 << bit); } writePad(); return true; }
        if (code == KeyEvent.KEYCODE_BUTTON_L2 || code == KeyEvent.KEYCODE_BUTTON_R2) {
            PadInfo p = padInfo(e.getDevice());
            if (code == KeyEvent.KEYCODE_BUTTON_L2) { if (p.lt < 0) l2Key = down == 1; } else if (p.rt < 0) r2Key = down == 1;     // analog triggers: the axis decides
            writePad(); return true;
        }
        return super.dispatchKeyEvent(e);
    }

    static float dz(float v) { return Math.abs(v) < 0.08f ? 0f : v; }

    @Override public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (isMouse(e)) return handleMouse(e);
        if ((e.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK && e.getAction() == MotionEvent.ACTION_MOVE) {
            synchronized (this) {
                axis[0] = dz(e.getAxisValue(MotionEvent.AXIS_X)); axis[1] = -dz(e.getAxisValue(MotionEvent.AXIS_Y));
                PadInfo p = padInfo(e.getDevice());
                float rx = e.getAxisValue(p.rx), ry = e.getAxisValue(p.ry);
                if (p.both && rx == 0f && ry == 0f) { rx = e.getAxisValue(MotionEvent.AXIS_RX); ry = e.getAxisValue(MotionEvent.AXIS_RY); }
                axis[2] = dz(rx); axis[3] = -dz(ry);
                axis[4] = trigger(e, p.lt, p.ltMin, p.ltMax);
                axis[5] = trigger(e, p.rt, p.rtMin, p.rtMax);
                float hx = e.getAxisValue(MotionEvent.AXIS_HAT_X), hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
                hatBits = (hy < -0.5f ? 1 << B_UP : 0) | (hy > 0.5f ? 1 << B_DOWN : 0) | (hx < -0.5f ? 1 << B_LEFT : 0) | (hx > 0.5f ? 1 << B_RIGHT : 0);
            }
            if (axis[0] != 0f || axis[1] != 0f || axis[2] != 0f || axis[3] != 0f || axis[4] > 0.3f || axis[5] > 0.3f) padUsed();
            writePad(); return true;
        }
        return super.dispatchGenericMotionEvent(e);
    }

    @Override protected void onCreate(Bundle b) {
        // gpu (default) or soft (the SoftDrv port); without the extra, the renderer saved in the settings decides how frames are presented
        String renderer = getIntent().getStringExtra("renderer");
        // (ax: AXOpenGLDrv, the GPU renderer with per-pixel lighting; its frames need its own executor, NabGpu.use)
        String d = null;
        if (renderer != null) d = renderDevice(renderer);
        else try { d = IniFile.load(GameLayout.systemIni(this)).get("Engine.Engine", "GameRenderDevice"); } catch (Exception e) { }
        gpu = d == null || !d.startsWith("SoftDrv.");
        if (gpu && !NabGpu.use(d)) NabGpuRestart.restart(this, getIntent());     // the other GPU renderer's executor: a new process
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_FULLSCREEN);
        File dir = new File(getFilesDir(), "input"); dir.mkdirs(); padFile = new File(dir, "pad.txt"); padTmp = new File(dir, "pad.tmp"); writePad();
        super.onCreate(b);                                                           // starts the engine process
        view = new SurfaceView(this); view.getHolder().addCallback(this);
        FrameLayout root = new FrameLayout(this); root.addView(view);
        touch = new TouchControls(this, this::onTouchState, !hasPhysicalPad(), new File(getFilesDir(), "input/menu.txt"), new File(getFilesDir(), "input/touch.log")); root.addView(touch);
        touch.setBindingsFile(GameLayout.userIni(this));
        input = new InputBridge(new File(getFilesDir(), "input/events.log")); touch.setMenuListener(m -> runOnUiThread(this::updateCapture));
        view.setFocusable(true); view.setFocusableInTouchMode(true); view.requestFocus(); view.setOnCapturedPointerListener((v, ev) -> handleMouse(ev));
        root.setPointerIcon(PointerIcon.getSystemIcon(this, PointerIcon.TYPE_NULL));            // the game draws its own pointer
        rumble = new RumbleBridge(this, new File(getFilesDir(), "input/rumble.log"), "device".equals(getIntent().getStringExtra("rumble"))); rumble.start();
        ((InputManager) getSystemService(INPUT_SERVICE)).registerInputDeviceListener(new InputManager.InputDeviceListener() {
            @Override public void onInputDeviceAdded(int id) { }
            @Override public void onInputDeviceChanged(int id) { padInfo.remove(id); }
            @Override public void onInputDeviceRemoved(int id) { padInfo.remove(id); clearPad("device " + id + " removed"); }
        }, null);
        setContentView(root);
        view.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    @Override protected void onDestroy() { if (rumble != null) rumble.stop(); super.onDestroy(); }

    /** Leaving the game screen (Home, task switch, another app, screen off) keeps the session: the game's menu opens (Escape), which pauses
     *  the game. Sound is muted meanwhile. Back still quits (onBackPressed). */
    @Override protected void onStop() {
        super.onStop();
        if (isFinishing() || isChangingConfigurations()) return;
        background = true; LaunchState.sessionInBackground(this, true); if (audio != null) audio.setMuted(true);
        synchronized (this) { java.util.Arrays.fill(axis, 0f); java.util.Arrays.fill(tAxis, 0f); buttons = hatBits = tButtons = 0; l2Key = r2Key = false; }
        writePad();                                                                   // no button stays held: its release may never arrive
        if (input != null && inPlay()) { input.key(true, 41, 27, 0, 0); input.key(false, 41, 27, 0, 0); log("in the background: opening the menu"); }   // Escape
    }
    @Override protected void onStart() {
        super.onStart();
        if (!background) return;
        background = false; gpuWaitingSeconds = 0; LaunchState.sessionInBackground(this, false); if (audio != null) audio.setMuted(false);
    }
    @Override public void onBackPressed() { finish(); }                               // Android 12+ would only move a root activity to the back

    /** The engine is in play (the shim's menu file says "0"): not in a menu or the console, and not still starting up (no file yet). */
    boolean inPlay() {
        try (RandomAccessFile f = new RandomAccessFile(new File(getFilesDir(), "input/menu.txt"), "r")) { return f.length() > 0 && f.readByte() == '0'; } catch (Exception e) { return false; }
    }

    @Override public void surfaceCreated(SurfaceHolder h) {
        running = true;
        if (gpu) {                                                                    // GPU path: a native EGL thread replays the engine's command stream on this surface
            NabGpu.nativeStart(h.getSurface(), new File(getFilesDir(), "frames/gpu.shm").getPath());
            presenter = new Thread(this::followGpuFrameSize, "ut-gpu-size"); presenter.start();
            return;
        }
        presenter = new Thread(() -> present(h), "ut-present"); presenter.start();
    }
    @Override public void surfaceChanged(SurfaceHolder h, int f, int w, int hh) { }
    @Override public void surfaceDestroyed(SurfaceHolder h) { running = false; if (gpu) NabGpu.nativeStop(); if (presenter != null) try { presenter.join(500); } catch (InterruptedException e) { } }

    static long inodeOf(File f) { try { return Os.stat(f.getPath()).st_ino; } catch (Exception e) { return -1; } }

    /** GPU path: the engine's frame size (from the command stream's header, through the executor: the stream is in memory) for the touch
     *  mapping; it changes when the player picks another resolution in the menu. */
    void followGpuFrameSize() {
        try {
            while (running) {
                final int st = NabGpu.nativeState();
                if (st < 0) {                                                         // the screen side of the GPU renderer could not start: nothing will ever show
                    LaunchState.problem(this, "The GPU renderer could not start on this device (" + (st == -1 ? "no suitable OpenGL ES 3 configuration" : st == -2 ? "EGL setup failed" : "the renderer's shaders or command stream failed") + ").",
                        "Try Play (software renderer). The details are in the device log (adb logcat -s NABGPU).");
                    stopping = true; Process p = engine; if (p != null) p.destroy(); toSetup(); return;
                }
                final long size = NabGpu.nativeFrameSize(); final int w = (int) (size >>> 32), h = (int) size;
                if (w > 0 && h > 0 && touch != null) touch.setFrameSize(w, h);
                Thread.sleep(250);
            }
        } catch (Exception e) { Log.w(DTAG, "frame size watcher stopped: " + e); }
    }

    void present(SurfaceHolder holder) {
        File fb = new File(getFilesDir(), "frames/fb.shm");
        try {
            while (running) {                                                          // one pass per frame file: the engine may replace it (a new session)
                while (running && !(fb.exists() && fb.length() > HEADER)) Thread.sleep(50);
                if (!running) return;
                long ino = inodeOf(fb);
                try (RandomAccessFile raf = new RandomAccessFile(fb, "r"); FileChannel ch = raf.getChannel()) {
                    MappedByteBuffer m = ch.map(FileChannel.MapMode.READ_ONLY, 0, ch.size()); m.order(ByteOrder.LITTLE_ENDIAN);
                    while (running && m.getInt(0) != 0x4642414E) Thread.sleep(20);
                    Bitmap bmp = null; int bw = 0, bh = 0, last = 0, shown = 0, nullLocks = 0; long t0 = System.nanoTime();
                    Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG); Rect dst = new Rect();
                    while (running) {
                        int frame = m.getInt(20);
                        if (System.nanoTime() - t0 >= 1_000_000_000L) {
                            Log.i(DTAG, String.format("shown %d in the last second (engine frame %d, null locks %d, %dx%d)", shown, frame, nullLocks, bw, bh)); shown = 0; nullLocks = 0; t0 = System.nanoTime();
                            if (inodeOf(fb) != ino) { Log.i(DTAG, "frame file replaced: remapping"); break; }
                        }
                        if (frame == last) { Thread.sleep(1); continue; }
                        int w = m.getInt(8), h = m.getInt(12);
                        if (w <= 0 || h <= 0) continue;
                        if (bmp == null || w != bw || h != bh) { bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888); bw = w; bh = h;  if (touch != null) touch.setFrameSize(w, h); }
                        ByteBuffer px = m.duplicate(); px.position(HEADER); px.limit(HEADER + w * h * 4);
                        bmp.copyPixelsFromBuffer(px.slice()); last = frame;
                        long tl = System.nanoTime(); Canvas c = holder.lockHardwareCanvas(); long tlock = System.nanoTime() - tl; if (tlock > 100_000_000L) Log.w(DTAG, "lockCanvas took " + tlock / 1000000 + " ms");
                        if (c == null) nullLocks++;
                        if (c != null) {
                            int cw = c.getWidth(), ch2 = c.getHeight(); float s = Math.min(cw / (float) w, ch2 / (float) h);
                            int dw = (int) (w * s), dh = (int) (h * s); dst.set((cw - dw) / 2, (ch2 - dh) / 2, (cw + dw) / 2, (ch2 + dh) / 2);
                            c.drawColor(0xFF000000); c.drawBitmap(bmp, null, dst, paint); holder.unlockCanvasAndPost(c);
                            shown++;
                        }
                    }
                }
            }
        } catch (Exception e) {
            Log.e(DTAG, "presenter failed", e);
            if (running) { LaunchState.problem(this, "The game's picture could not be shown: " + e, Log.getStackTraceString(e)); stopping = true; Process p = engine; if (p != null) p.destroy(); toSetup(); }
        }
    }
}
