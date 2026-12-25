// AXOpenGLExec, the fork of NabGpuExec (docs/RENDERERS.md; the functions keep NabGpuExec's names): replays the AXOpenGLDrv command stream with OpenGL ES 3. Portable core: the caller owns the EGL context (the Android app, or the desktop harness).
#ifndef NAB_GPU_EXEC_H
#define NAB_GPU_EXEC_H
#ifdef __cplusplus
extern "C" {
#endif

typedef struct NabGpuExec NabGpuExec;

// Attach to the stream and register as the executor (bumps exec_epoch, skips anything already queued). No GL needed. The first call in a
// process creates the stream's memory and serves it to the engine on the socket named after shm_path (NabGpuShare.h); later calls reuse it.
NabGpuExec* nabgpu_exec_create(const char* shm_path);
// The engine's frame size from the stream's header; 0 when there is no stream yet or the engine has not set it.
int nabgpu_stream_frame_size(int* w, int* h);
// Create GL objects. A GLES 3.0+ context must be current.
int nabgpu_exec_init_gl(NabGpuExec* ex);
// Replay queued commands up to and including the next frame end, rendering into the executor's offscreen target (sized to fit surface_w x surface_h at the
// engine's aspect ratio), then copy it to the currently bound framebuffer (letterboxed; skipped when present_to_screen == 0). Returns 1 when a frame was
// completed (the caller should swap buffers), 0 when nothing complete was available. Also advances the heartbeat the engine watches.
int nabgpu_exec_step(NabGpuExec* ex, int surface_w, int surface_h, int present_to_screen);
// Tell the engine a completed frame reached the display (call after the buffer swap): it paces itself against this.
void nabgpu_exec_mark_presented(NabGpuExec* ex);
// Copy the offscreen target (RGBA, bottom-up as GL returns it) for tests. Returns 0 if there is none yet.
int nabgpu_exec_read_pixels(NabGpuExec* ex, unsigned char* rgba, int capacity_bytes, int* w, int* h);
void nabgpu_exec_destroy(NabGpuExec* ex);

#ifdef __cplusplus
}
#endif
#endif
