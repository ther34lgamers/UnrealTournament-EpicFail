/*=============================================================================
	NabFrameSink.h: where the software render devices (NabSoftDrv, SoftDrv) put finished frames.

	A device renders into its own 0x00RRGGBB buffer and hands each finished frame to the sink, which shows it
	  - on Android: through a memory-mapped file the app maps (NAB_SOFT_SHM=<path>), with the mouse pointer drawn in (the engine
	    expects the OS to draw it, and the app has none);
	  - in a viewport that has a frame buffer of its own (Viewport->ScreenPointer: WinDrv's DIB section or DirectDraw surface, which is
	    how the original software renderer presents): copied there, and the viewport shows it;
	  - in an SDLDrv viewport (no frame buffer): drawn into the SDL2 window's surface, scaled to the window. SDL is looked up at run time
	    in the copy SDLDrv loaded, so a device has no link-time SDL dependency. (UT 469's SDLDrv; Unreal 227's SDLDrv, SDL3, hands out a
	    frame buffer like WinDrv, so a 227 device always takes the path above.)
	For development it logs the frame rate once a second (NABFPS) and writes the latest frame as frame.ppm into NAB_SOFT_FRAME_DIR (both
	only on Android or with NAB_SOFT_FRAME_DIR set); without a window (a headless run) the pointer is drawn into the frame as well.

	Shared-memory layout (little endian): a 4096-byte header, then RGBA8888 pixels (R,G,B,A byte order = Android's ARGB_8888 Bitmap
	layout), tightly packed.
	  0 u32 magic 'NABF' (0x4642414E)   4 u32 version (1)   8 u32 width   12 u32 height   16 u32 stride in bytes   20 u32 frame counter
	  (incremented after the pixels are written, release order)   24 u32 capacity width   28 u32 capacity height
	The app (GameActivity) maps the same file and draws a frame whenever the counter changes.
=============================================================================*/

#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <chrono>
#else
#include <sys/time.h>
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <sys/mman.h>
#endif

class FNabFrameSink
{
public:
	FNabFrameSink() : Shm(NULL), ShmBytes(0), ShmHdr(NULL), ShmFrame(0), FramesThisSecond(0), TotalFrames(0), LastReport(0), FrameDir(NULL) {}

	// Name prefixes the log lines. Call once from the device's Init.
	void Open(const char* InName)
	{
		Name = InName;
		const char* Dir = getenv("NAB_SOFT_FRAME_DIR");
		FrameDir = (Dir && *Dir) ? Dir : NULL;
		LastReport = Now();
		OpenShm();
	}

	void Close()
	{
#ifndef _WIN32
		if (Shm) { munmap(Shm, ShmBytes); Shm = NULL; ShmHdr = NULL; }
		if (SdlFrame) { Sdl.FreeSurface(SdlFrame); SdlFrame = NULL; }
#endif
	}

	// A finished frame of W x H pixels, 0x00RRGGBB (stride W). On Android (and without a window) the pointer is drawn into it.
	void Present(DWORD* Color, INT W, INT H, UViewport* Viewport)
	{
		const bool OnScreen = !Shm && (ToViewportBuffer(Color, W, H, Viewport) || ToSdlWindow(Color, W, H, Viewport));
		if (!OnScreen) DrawPointer(Color, W, H, Viewport);
		Publish(Color, W, H);
		if (!Shm && !FrameDir) return;
		FramesThisSecond++; TotalFrames++;
		const double t = Now();
		if (t - LastReport < 1.0) return;
		debugf(TEXT("NABFPS: %.1f fps (%dx%d, %d frames total)"), FramesThisSecond / (t - LastReport), W, H, TotalFrames);
		if (FrameDir) DumpPpm(Color, W, H);
		FramesThisSecond = 0; LastReport = t;
	}

	// The largest frame the shared-memory file holds (the Android app maps the whole file).
	enum { HEADER_BYTES = 4096, CAP_W = 3200, CAP_H = 1800 };
private:
	struct FShmHeader { volatile DWORD Magic, Version, Width, Height, Stride, Frame, CapW, CapH; };

#ifdef _WIN32
	static double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#else
	static double Now() { timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec * 1e-6; }		// the engine's own clock source
#endif

	// The viewport's own frame buffer, when it has one. It is valid between the viewport's Lock and Unlock, and the device presents
	// from its own Unlock, which the viewport calls before it shows the buffer. A 32-bit buffer gets the pixels as they are, a 16-bit
	// one 5-6-5 or 5-5-5 pixels.
	static bool ToViewportBuffer(const DWORD* Color, INT W, INT H, UViewport* Viewport)
	{
		BYTE* Dst = Viewport ? Viewport->ScreenPointer : NULL;
		if (!Dst || (Viewport->ColorBytes != 4 && Viewport->ColorBytes != 2)) return false;
		const INT CW = Min(W, Viewport->SizeX), CH = Min(H, Viewport->SizeY), Stride = Viewport->Stride > 0 ? Viewport->Stride : Viewport->SizeX;
		const bool Is565 = (Viewport->Caps & CC_RGB565) != 0;
		for (INT y = 0; y < CH; y++)
		{
			const DWORD* S = Color + (size_t)y * W;
			if (Viewport->ColorBytes == 4) { memcpy(Dst + (size_t)y * Stride * 4, S, (size_t)CW * 4); continue; }
			_WORD* D = (_WORD*)(Dst + (size_t)y * Stride * 2);
			for (INT x = 0; x < CW; x++)
			{
				const DWORD c = S[x];
				D[x] = Is565 ? (_WORD)((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x001F))
				             : (_WORD)((c >> 9 & 0x7C00) | (c >> 6 & 0x03E0) | (c >> 3 & 0x001F));
			}
		}
		return true;
	}

#ifdef _WIN32
	bool ToSdlWindow(const DWORD*, INT, INT, UViewport*) { return false; }
	void OpenShm() {}
	void Publish(const DWORD*, INT, INT) {}
#else
	// SDL2 from the copy the viewport's SDLDrv loaded: functions only, no SDL structure is touched (so no SDL headers are needed).
	struct FSdl
	{
		void* (*CreateRGBSurfaceWithFormatFrom)(void*, int, int, int, int, unsigned) = NULL;
		void (*FreeSurface)(void*) = NULL;
		void* (*GetWindowSurface)(void*) = NULL;
		int (*UpperBlitScaled)(void*, const void*, void*, void*) = NULL;
		int (*UpdateWindowSurface)(void*) = NULL;
		const char* (*GetError)() = NULL;
		int State = 0;		// 0: not looked up yet, 1: ready, -1: unavailable
	};
	enum : unsigned { SDL_PIXELFORMAT_XRGB8888 = 0x16161804u };		// SDL2's SDL_PIXELFORMAT_RGB888: 0x00RRGGBB in a 32-bit word

	bool LoadSdl()
	{
		if (Sdl.State) return Sdl.State > 0;
		Sdl.State = -1;
		static const char* Names[] = { "libSDL2-2.0.so.0", "libSDL2.so", "libSDL2-2.0.0.dylib" };
		void* Lib = NULL;
		for (const char* N : Names) if ((Lib = dlopen(N, RTLD_LAZY | RTLD_NOLOAD)) != NULL) break;
		if (!Lib) Lib = RTLD_DEFAULT;
		bool Ok = true;
		auto Get = [&](auto& Fn, const char* Sym) { *(void**)&Fn = dlsym(Lib, Sym); Ok = Ok && Fn != NULL; };
		Get(Sdl.CreateRGBSurfaceWithFormatFrom, "SDL_CreateRGBSurfaceWithFormatFrom"); Get(Sdl.FreeSurface, "SDL_FreeSurface");
		Get(Sdl.GetWindowSurface, "SDL_GetWindowSurface"); Get(Sdl.UpperBlitScaled, "SDL_UpperBlitScaled");
		Get(Sdl.UpdateWindowSurface, "SDL_UpdateWindowSurface"); Get(Sdl.GetError, "SDL_GetError");
		if (!Ok) { debugf(TEXT("%s: SDL2 not found in the process: frames cannot be shown in the SDL window"), ANSI_TO_TCHAR(Name)); return false; }
		Sdl.State = 1;
		debugf(TEXT("%s: presenting to the SDL window"), ANSI_TO_TCHAR(Name));
		return true;
	}

	// An SDLDrv viewport: the frame goes to its window's surface, scaled to the window (fullscreen, a window resized by the player).
	bool ToSdlWindow(const DWORD* Color, INT W, INT H, UViewport* Viewport)
	{
#if ENGINE_VERSION == 227
		return false;		// 227's SDLDrv (SDL3) gives a software device a frame buffer of its own (ToViewportBuffer)
#endif
		if (!Viewport || appStricmp(Viewport->GetClass()->GetName(), TEXT("SDLViewport")) != 0) return false;
		void* Window = Viewport->GetWindow();
		if (!Window || !LoadSdl()) return false;
		if (!SdlFrame || SdlPixels != Color || SdlW != W || SdlH != H)
		{
			if (SdlFrame) Sdl.FreeSurface(SdlFrame);
			SdlFrame = Sdl.CreateRGBSurfaceWithFormatFrom((void*)Color, W, H, 32, W * 4, SDL_PIXELFORMAT_XRGB8888);
			SdlPixels = Color; SdlW = W; SdlH = H;
			if (!SdlFrame) { Fail("SDL_CreateRGBSurfaceWithFormatFrom"); return false; }
		}
		void* Screen = Sdl.GetWindowSurface(Window);		// a new surface after the window was resized
		if (!Screen) { Fail("SDL_GetWindowSurface"); return false; }
		if (Sdl.UpperBlitScaled(SdlFrame, NULL, Screen, NULL) != 0) { Fail("SDL_BlitScaled"); return false; }
		if (Sdl.UpdateWindowSurface(Window) != 0) { Fail("SDL_UpdateWindowSurface"); return false; }
		return true;
	}

	void Fail(const char* What)
	{
		if (SdlFailures++ < 3) debugf(TEXT("%s: %s failed: %s"), ANSI_TO_TCHAR(Name), ANSI_TO_TCHAR(What), ANSI_TO_TCHAR(Sdl.GetError()));
	}

	void OpenShm()
	{
		const char* Path = getenv("NAB_SOFT_SHM");
		if (!Path || !*Path || Shm) return;
		ShmBytes = (size_t)HEADER_BYTES + (size_t)CAP_W * CAP_H * 4;
		int fd = open(Path, O_RDWR | O_CREAT, 0600);
		if (fd < 0 || ftruncate(fd, (off_t)ShmBytes) != 0) { debugf(TEXT("%s: cannot create the frame file %s"), ANSI_TO_TCHAR(Name), ANSI_TO_TCHAR(Path)); if (fd >= 0) close(fd); return; }
		void* m = mmap(NULL, ShmBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
		if (m == MAP_FAILED) { debugf(TEXT("%s: cannot map the frame file"), ANSI_TO_TCHAR(Name)); return; }
		Shm = (BYTE*)m; ShmHdr = (FShmHeader*)m; memset((void*)ShmHdr, 0, 64);
		ShmHdr->Version = 1; ShmHdr->CapW = CAP_W; ShmHdr->CapH = CAP_H; ShmHdr->Magic = 0x4642414Eu;
		debugf(TEXT("%s: display bridge file %s (%d MB)"), ANSI_TO_TCHAR(Name), ANSI_TO_TCHAR(Path), (INT)(ShmBytes >> 20));
	}

	void Publish(const DWORD* Color, INT W, INT H)
	{
		if (!Shm || W > CAP_W || H > CAP_H) return;
		DWORD* Dst = (DWORD*)(Shm + HEADER_BYTES);
		for (INT i = 0; i < W * H; i++) { DWORD c = Color[i]; Dst[i] = (c & 0xFF00FF00u) | ((c >> 16) & 0xFFu) | ((c & 0xFFu) << 16); }     // BGRA -> RGBA
		ShmHdr->Width = W; ShmHdr->Height = H; ShmHdr->Stride = W * 4;
		__atomic_store_n(&ShmHdr->Frame, ++ShmFrame, __ATOMIC_RELEASE);
	}

	FSdl Sdl; void* SdlFrame = NULL; const DWORD* SdlPixels = NULL; INT SdlW = 0, SdlH = 0, SdlFailures = 0;
#endif

	void DumpPpm(const DWORD* Color, INT W, INT H)
	{
		char Tmp[1024], Dst[1024];
		snprintf(Tmp, sizeof Tmp, "%s/frame.ppm.tmp", FrameDir); snprintf(Dst, sizeof Dst, "%s/frame.ppm", FrameDir);
		FILE* f = fopen(Tmp, "wb");
		if (!f) return;
		fprintf(f, "P6\n%d %d\n255\n", W, H);
		for (INT i = 0; i < W * H; i++) { BYTE rgb[3] = { (BYTE)(Color[i] >> 16), (BYTE)(Color[i] >> 8), (BYTE)Color[i] }; fwrite(rgb, 1, 3, f); }
		fclose(f);
#ifdef _WIN32
		remove(Dst);		// rename does not replace an existing file on Windows
#endif
		rename(Tmp, Dst);
	}

	// The engine hands the pointer to the OS whenever it believes a system cursor exists (Viewport->bWindowsMouseAvailable; on Android the shim
	// reports placeholder cursors so that touch can place an absolute position), and then draws none itself. This draws a standard arrow at
	// the viewport's mouse position while a menu has the mouse (bShowWindowsMouse).
	void DrawPointer(DWORD* Color, INT W, INT H, UViewport* Viewport)
	{
		if (!Viewport || !Viewport->bShowWindowsMouse || !Viewport->bWindowsMouseAvailable) return;
		static const char* Arrow[17] = {
			"X               ", "XX              ", "X.X             ", "X..X            ", "X...X           ", "X....X          ", "X.....X         ", "X......X        ",
			"X.......X       ", "X........X      ", "X.....XXXXX     ", "X..X..X         ", "X.X X..X        ", "XX  X..X        ", "X    X..X       ", "     X..X       ", "      XX        " };
		const INT Scale = Max<INT>(1, H / 400), X0 = (INT)Viewport->WindowsMouseX, Y0 = (INT)Viewport->WindowsMouseY;
		static const UBOOL DebugPtr = getenv("NAB_SOFT_DEBUG_TILES") != NULL; static INT LastPX = -1, LastPY = -1;
		if (DebugPtr && (X0 != LastPX || Y0 != LastPY)) { LastPX = X0; LastPY = Y0; debugf(TEXT("NABPTR %d,%d (frame %dx%d)"), X0, Y0, W, H); }
		for (INT y = 0; y < 17 * Scale; y++) for (INT x = 0; x < 16 * Scale; x++)
		{
			const char c = Arrow[y / Scale][x / Scale]; if (c != 'X' && c != '.') continue;
			const INT px = X0 + x, py = Y0 + y; if (px < 0 || py < 0 || px >= W || py >= H) continue;
			Color[py * W + px] = c == 'X' ? 0xFF000000u : 0xFFFFFFFFu;
		}
	}

	const char* Name = "";
	BYTE* Shm; size_t ShmBytes; FShmHeader* ShmHdr; DWORD ShmFrame;
	INT FramesThisSecond, TotalFrames; double LastReport;
	const char* FrameDir;
};
