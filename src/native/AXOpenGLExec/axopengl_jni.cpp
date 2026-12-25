// AXOpenGLDrv's executor, the fork of NabGpuExec (docs/RENDERERS.md). The JNI entry points are NabGpuExec's, so an app's
// org.nabrepumped.NabGpu works with either library.
// JNI entry points for the Android app: org.nabrepumped.NabGpu. A native render thread owns an EGL context on the SurfaceView's window and replays the
// engine's command stream (NabGpuExec) at the display's pace.
#include "AXOpenGLExec.h"
#include <EGL/egl.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <atomic>
#include <thread>
#include <unistd.h>
#include <stdlib.h>
#include <sys/system_properties.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "AXOPENGL", __VA_ARGS__)

static std::thread g_thread;
static std::atomic<bool> g_stop{false};
static ANativeWindow* g_window = nullptr;
// For NabGpu.nativeState(): 0 starting, 1 running, -1 no EGL config, -2 EGL surface/context failed, -3 executor (stream or shaders) failed
static std::atomic<int> g_state{0};

static void render_loop(ANativeWindow* win, std::string shm)
{
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY); eglInitialize(dpy, nullptr, nullptr);
	const EGLint cfgAttr[] = { EGL_RENDERABLE_TYPE, 0x40 /* EGL_OPENGL_ES3_BIT_KHR */, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	EGLConfig cfg; EGLint n = 0; if (!eglChooseConfig(dpy, cfgAttr, &cfg, 1, &n) || n < 1) { LOGI("no EGL config"); g_state = -1; return; }
	const EGLint ctxAttr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr); EGLSurface surf = eglCreateWindowSurface(dpy, cfg, win, nullptr);
	if (ctx == EGL_NO_CONTEXT || surf == EGL_NO_SURFACE || !eglMakeCurrent(dpy, surf, surf, ctx)) { LOGI("EGL setup failed (0x%x)", eglGetError()); g_state = -2; return; }
	// at the display's pace; for benchmarks "adb shell setprop debug.nabgpu.swap 0" (gone with a reboot) presents without waiting for it
	char prop[PROP_VALUE_MAX] = ""; const int interval = __system_property_get("debug.nabgpu.swap", prop) > 0 ? atoi(prop) : 1;
	eglSwapInterval(dpy, interval); if (interval != 1) LOGI("swap interval %d", interval);
	LOGI("EGL ready, attaching to %s", shm.c_str());
	NabGpuExec* ex = nabgpu_exec_create(shm.c_str());
	if (!ex || !nabgpu_exec_init_gl(ex)) { LOGI("executor init failed"); g_state = -3; return; }
	LOGI("executor running on %s", shm.c_str()); g_state = 1;
	long frames = 0; double t0 = 0;
	while (!g_stop.load())
	{
		EGLint w = 0, h = 0; eglQuerySurface(dpy, surf, EGL_WIDTH, &w); eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
		if (nabgpu_exec_step(ex, w, h, 1)) { eglSwapBuffers(dpy, surf); nabgpu_exec_mark_presented(ex); frames++; }
		else usleep(500);
		if (frames && frames % 300 == 0) LOGI("presented %ld frames", frames);
	}
	nabgpu_exec_destroy(ex);
	eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroySurface(dpy, surf); eglDestroyContext(dpy, ctx); eglTerminate(dpy);
	LOGI("executor stopped");
}

extern "C" JNIEXPORT void JNICALL Java_org_nabrepumped_NabGpu_nativeStart(JNIEnv* env, jclass, jobject surface, jstring shmPath)
{
	if (g_thread.joinable()) return;
	const char* p = env->GetStringUTFChars(shmPath, nullptr); std::string shm = p; env->ReleaseStringUTFChars(shmPath, p);
	g_window = ANativeWindow_fromSurface(env, surface); g_stop = false; g_state = 0;
	g_thread = std::thread(render_loop, g_window, shm);
}

extern "C" JNIEXPORT void JNICALL Java_org_nabrepumped_NabGpu_nativeStop(JNIEnv*, jclass)
{
	g_stop = true; if (g_thread.joinable()) g_thread.join();
	if (g_window) { ANativeWindow_release(g_window); g_window = nullptr; }
}

extern "C" JNIEXPORT jint JNICALL Java_org_nabrepumped_NabGpu_nativeState(JNIEnv*, jclass) { return g_state.load(); }

// The engine's frame size (for the touch mapping) from the stream's header, as width << 32 | height; 0 before there is one.
extern "C" JNIEXPORT jlong JNICALL Java_org_nabrepumped_NabGpu_nativeFrameSize(JNIEnv*, jclass)
{
	int w = 0, h = 0; if (!nabgpu_stream_frame_size(&w, &h)) return 0;
	return (jlong)(((uint64_t)(uint32_t)w << 32) | (uint32_t)h);
}
