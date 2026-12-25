// Desktop test harness for AXOpenGLExec, the fork of NabGpuExec (docs/RENDERERS.md): an EGL context without a window (surfaceless / render node), replays the engine's stream and writes the latest frame
// as a PPM once a second (NAB_GPU_KEEP=1: every second's frame as gpu-<second>.ppm too; NAB_GPU_PRESENT=1: also presents each frame to
// the pbuffer as the Android executor does to the screen, and writes the presented picture as presented.ppm):   nabgpu_harness <shm path> <out dir> <surface width> <surface height> [seconds]
#include "AXOpenGLExec.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vector>

static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(int argc, char** argv)
{
	if (argc < 5) { fprintf(stderr, "usage: %s shm outdir width height [seconds]\n", argv[0]); return 2; }
	const char* shm = argv[1]; const char* out = argv[2]; const int W = atoi(argv[3]), H = atoi(argv[4]); const double secs = argc > 5 ? atof(argv[5]) : 0;
	auto getDisplay = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dpy = EGL_NO_DISPLAY;
	if (getDisplay) dpy = getDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
	if (dpy == EGL_NO_DISPLAY) dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint maj, min; if (!eglInitialize(dpy, &maj, &min)) { fprintf(stderr, "eglInitialize failed\n"); return 1; }
	eglBindAPI(EGL_OPENGL_ES_API);
	const EGLint cfgAttr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	EGLConfig cfg; EGLint n = 0; if (!eglChooseConfig(dpy, cfgAttr, &cfg, 1, &n) || n < 1) { fprintf(stderr, "no config\n"); return 1; }
	const EGLint ctxAttr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr); if (ctx == EGL_NO_CONTEXT) { fprintf(stderr, "no context\n"); return 1; }
	const EGLint pbAttr[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
	EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbAttr);
	if (!eglMakeCurrent(dpy, surf, surf, ctx)) { fprintf(stderr, "make current failed\n"); return 1; }
	NabGpuExec* ex = nabgpu_exec_create(shm); if (!ex) return 1;
	if (!nabgpu_exec_init_gl(ex)) return 1;
	std::vector<unsigned char> px((size_t)W * H * 4), flip, shown((size_t)W * H * 4); double start = now(), last = 0, lastShown = 0; long frames = 0;
	const bool presentOn = getenv("NAB_GPU_PRESENT") != nullptr;
	fprintf(stderr, "harness: attached to %s\n", shm);
	while (secs <= 0 || now() - start < secs)
	{
		if (nabgpu_exec_step(ex, W, H, presentOn ? 1 : 0))
		{
			frames++; nabgpu_exec_mark_presented(ex);
			static long k0 = -1, k1 = -1; static const char* kd = getenv("NAB_GPU_KEEP_DIR");     // NAB_GPU_KEEP_FRAMES=a-b: frames a..b as <NAB_GPU_KEEP_DIR>/frame-<n>.ppm
			if (k0 < 0) { k0 = 0; if (const char* kf = getenv("NAB_GPU_KEEP_FRAMES")) sscanf(kf, "%ld-%ld", &k0, &k1); }
			int kw = 0, kh = 0;
			if (kd && frames >= k0 && frames <= k1 && nabgpu_exec_read_pixels(ex, px.data(), (int)px.size(), &kw, &kh))
			{
				char k[1024]; snprintf(k, sizeof k, "%s/frame-%05ld.ppm", kd, frames);
				if (FILE* f = fopen(k, "wb")) { fprintf(f, "P6\n%d %d\n255\n", kw, kh); for (int y = kh - 1; y >= 0; y--) for (int x = 0; x < kw; x++) fwrite(&px[((size_t)y * kw + x) * 4], 1, 3, f); fclose(f); }
			}
			if (presentOn && now() - lastShown >= 1.0)      // the presented picture (the pbuffer), at most once a second
			{
				lastShown = now(); glBindFramebuffer(GL_READ_FRAMEBUFFER, 0); glPixelStorei(GL_PACK_ALIGNMENT, 1);
				glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, shown.data());
				char tmp[1024], dst[1024]; snprintf(tmp, sizeof tmp, "%s/presented.ppm.tmp", out); snprintf(dst, sizeof dst, "%s/presented.ppm", out);
				if (FILE* f = fopen(tmp, "wb")) { fprintf(f, "P6\n%d %d\n255\n", W, H); for (int y = H - 1; y >= 0; y--) for (int x = 0; x < W; x++) fwrite(&shown[((size_t)y * W + x) * 4], 1, 3, f); fclose(f); rename(tmp, dst); }
			}
		}
		else usleep(500);
		if (now() - last >= 1.0)
		{
			int w = 0, h = 0;
			if (nabgpu_exec_read_pixels(ex, px.data(), (int)px.size(), &w, &h))       // fails mid-frame: retried on the next step
			{
				last = now();
				char tmp[1024], dst[1024]; snprintf(tmp, sizeof tmp, "%s/gpu.ppm.tmp", out); snprintf(dst, sizeof dst, "%s/gpu.ppm", out);
				if (FILE* f = fopen(tmp, "wb")) { fprintf(f, "P6\n%d %d\n255\n", w, h); for (int y = h - 1; y >= 0; y--) for (int x = 0; x < w; x++) fwrite(&px[((size_t)y * w + x) * 4], 1, 3, f); fclose(f); rename(tmp, dst); }
				static const bool keep = getenv("NAB_GPU_KEEP") != nullptr;          // also keep every second's frame (gpu-<second>.ppm), e.g. for paused A/B comparisons
				if (keep) { char k[1024]; snprintf(k, sizeof k, "%s/gpu-%03d.ppm", out, (int)(now() - start)); if (FILE* f = fopen(k, "wb")) { fprintf(f, "P6\n%d %d\n255\n", w, h); for (int y = h - 1; y >= 0; y--) for (int x = 0; x < w; x++) fwrite(&px[((size_t)y * w + x) * 4], 1, 3, f); fclose(f); } }
				fprintf(stderr, "harness: %ld frames\n", frames);
			}
		}
	}
	nabgpu_exec_destroy(ex); return 0;
}
