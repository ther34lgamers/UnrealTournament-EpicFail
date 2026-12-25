// SDL2 GameController backend for NabPadPoll. SDL is already initialised and pumped by the engine's SDL
// driver; this file only initialises the gamecontroller subsystem (reference counted) and polls state.
//
// Test hook: if the environment variable NAB_GAMEPAD_TEST_FILE names a file containing
//   "<lx> <ly> <rx> <ry> <lt> <rt> <buttons>"
// the state is read from it instead of from hardware (used by the automated tests).
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <errno.h>
#include "GamepadBackend.h"
#ifdef __linux__
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#endif

static SDL_GameController* GPad = NULL;
static bool  GInit = false;
static Uint32 GLastScan = 0;
static char  GName[128] = "";

static float Norm(Sint16 v) { return v < 0 ? v / 32768.0f : v / 32767.0f; }

#ifdef __linux__
// ---- hidraw rumble fallback --------------------------------------------------------------------------------------
// SDL has no HIDAPI driver for some pads (e.g. 8BitDo Ultimate 2 Wireless over Bluetooth, 2dc8:6012) and the kernel exposes them as
// plain evdev joysticks without force feedback, so SDL_GameControllerRumble fails with "not supported". Those pads declare a standard
// HID output report on the Physical Interface Device page (0x0F): N 8-bit magnitudes, 0..LogMax (commonly 4 values: left trigger,
// right trigger, strong motor, weak motor). We find the pad's /dev/hidrawN by vendor/product, parse its report descriptor for that
// report and write it directly. Needs read/write access to the node (tools/udev/70-nab-gamepads.rules). NAB_HID_RUMBLE_MAP="s,w"
// overrides which report fields drive the strong and weak motor.
struct HidRumble { int fd; int id; int count; int maxv; int strong; int weak; Uint32 stopAt; bool tried; };
static HidRumble GHid = { -1, 0, 0, 100, 2, 3, 0, false };

static bool ParseRumbleReport(const unsigned char* d, int n, int* id, int* count, int* maxv)
{
	long page = 0, rid = 0, size = 0, cnt = 0, lmax = 0;
	for (int i = 0; i < n; )
	{
		unsigned char b = d[i];
		if (b == 0xFE) { i += 3 + (i + 1 < n ? d[i + 1] : 0); continue; }          // long item: skip
		int sz = b & 3; if (sz == 3) sz = 4;
		long v = 0; for (int k = 0; k < sz && i + 1 + k < n; k++) v |= (long)d[i + 1 + k] << (8 * k);
		switch (b & 0xFC)
		{
		case 0x04: page = v; break;     // Usage Page
		case 0x84: rid = v; break;      // Report ID
		case 0x74: size = v; break;     // Report Size
		case 0x94: cnt = v; break;      // Report Count
		case 0x24: lmax = v; break;     // Logical Maximum
		case 0x90:                      // Output
			if (page == 0x0F && size == 8 && cnt >= 2) { *id = (int)rid; *count = (int)cnt; *maxv = lmax > 0 ? (int)lmax : 100; return true; }
			break;
		}
		i += 1 + sz;
	}
	return false;
}

static void HidStop() { if (GHid.fd >= 0) { unsigned char r[65] = {0}; r[0] = (unsigned char)GHid.id; if (write(GHid.fd, GHid.id ? r : r + 1, GHid.id ? 1 + GHid.count : GHid.count) < 0) {} GHid.stopAt = 0; } }
static void HidClose() { if (GHid.fd >= 0) { HidStop(); close(GHid.fd); } GHid.fd = -1; GHid.tried = false; GHid.stopAt = 0; }

static bool HidOpen()
{
	if (GHid.fd >= 0) return true;
	if (GHid.tried || !GPad) return false;
	GHid.tried = true;
	unsigned vid = SDL_GameControllerGetVendor(GPad), pid = SDL_GameControllerGetProduct(GPad);
	DIR* dir = opendir("/sys/class/hidraw"); if (!dir) return false;
	char node[300] = ""; struct dirent* e;
	while ((e = readdir(dir)))
	{
		if (strncmp(e->d_name, "hidraw", 6)) continue;
		char path[300]; snprintf(path, sizeof path, "/sys/class/hidraw/%s/device/uevent", e->d_name);
		FILE* f = fopen(path, "r"); if (!f) continue;
		char line[256]; bool match = false;
		while (fgets(line, sizeof line, f)) { unsigned bus, v, p; if (sscanf(line, "HID_ID=%x:%x:%x", &bus, &v, &p) == 3 && v == vid && p == pid) match = true; }
		fclose(f);
		if (match) { snprintf(node, sizeof node, "%s", e->d_name); break; }
	}
	closedir(dir);
	if (!node[0]) return false;
	char dpath[300]; snprintf(dpath, sizeof dpath, "/sys/class/hidraw/%s/device/report_descriptor", node);
	unsigned char desc[4096]; FILE* f = fopen(dpath, "rb"); if (!f) return false;
	int n = (int)fread(desc, 1, sizeof desc, f); fclose(f);
	int id, count, maxv; if (!ParseRumbleReport(desc, n, &id, &count, &maxv)) return false;
	char dev[320]; snprintf(dev, sizeof dev, "/dev/%s", node);
	int fd = open(dev, O_WRONLY | O_NONBLOCK);
	if (fd < 0) { fprintf(stderr, "NabCompat: cannot open %s for rumble (%s); see tools/udev/70-nab-gamepads.rules\n", dev, strerror(errno)); return false; }
	GHid.fd = fd; GHid.id = id; GHid.count = count; GHid.maxv = maxv;
	GHid.strong = count >= 4 ? 2 : 0; GHid.weak = count >= 4 ? 3 : 1;
	const char* m = getenv("NAB_HID_RUMBLE_MAP"); if (m) sscanf(m, "%d,%d", &GHid.strong, &GHid.weak);
	if (GHid.strong >= count) GHid.strong = 0; if (GHid.weak >= count) GHid.weak = count > 1 ? 1 : 0;
	fprintf(stderr, "NabCompat: rumble via %s (report %d, %d x 0..%d, strong=%d weak=%d)\n", dev, id, count, maxv, GHid.strong, GHid.weak);
	return true;
}

static void HidRumbleSet(float Low, float High, float Seconds)
{
	unsigned char r[65] = {0}; int off = GHid.id ? 1 : 0; r[0] = (unsigned char)GHid.id;
	r[off + GHid.strong] = (unsigned char)(Low * GHid.maxv + 0.5f); r[off + GHid.weak] = (unsigned char)(High * GHid.maxv + 0.5f);
	if (write(GHid.fd, r, off + GHid.count) < 0) {}
	GHid.stopAt = (Low > 0 || High > 0) ? SDL_GetTicks() + (Uint32)(Seconds * 1000) + 1 : 0;
}
#endif

static void CloseIfGone()
{
	if (GPad && !SDL_GameControllerGetAttached(GPad)) { SDL_GameControllerClose(GPad); GPad = NULL; GName[0] = 0;
#ifdef __linux__
		HidClose();
#endif
	}
}

static void ScanForPad()
{
	Uint32 now = SDL_GetTicks();
	if (GPad || now - GLastScan < 1000) return;        // look for a new pad once per second
	GLastScan = now;
	for (int i = 0; i < SDL_NumJoysticks(); i++)
		if (SDL_IsGameController(i))
		{
			GPad = SDL_GameControllerOpen(i);
			if (GPad) { const char* n = SDL_GameControllerName(GPad); snprintf(GName, sizeof GName, "%s", n ? n : "Gamepad"); return; }
		}
}

static bool ReadTestFile(NabPadState* Out)
{
	const char* path = getenv("NAB_GAMEPAD_TEST_FILE");
	if (!path || !*path) return false;
	FILE* f = fopen(path, "r");
	if (!f) { Out->Connected = 0; return true; }
	float v[6] = {0}; int b = 0;
	int n = fscanf(f, "%f %f %f %f %f %f %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &b);
	fclose(f);
	if (n < 7) { memset(v, 0, sizeof v); b = 0; }
	for (int i = 0; i < 6; i++) Out->Axis[i] = v[i];
	Out->Buttons = b; Out->Connected = 1;
	snprintf(GName, sizeof GName, "Test pad");
	return true;
}

void NabPadPoll(NabPadState* Out)
{
	memset(Out, 0, sizeof *Out);
	if (ReadTestFile(Out)) return;
	if (!GInit)
	{
		SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
		SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK);
		const char* db = getenv("NAB_GAMEPAD_DB");           // optional extra mappings (gamecontrollerdb.txt)
		if (db && *db) SDL_GameControllerAddMappingsFromFile(db);
		GInit = true;
	}
	CloseIfGone();
#ifdef __linux__
	if (GHid.fd >= 0 && GHid.stopAt && (Sint32)(SDL_GetTicks() - GHid.stopAt) >= 0) HidStop();      // end of a hidraw rumble pulse
#endif
	ScanForPad();
	if (!GPad) return;
	SDL_GameControllerUpdate();
	Out->Connected = 1;
	Out->Axis[0] =  Norm(SDL_GameControllerGetAxis(GPad, SDL_CONTROLLER_AXIS_LEFTX));
	Out->Axis[1] = -Norm(SDL_GameControllerGetAxis(GPad, SDL_CONTROLLER_AXIS_LEFTY));
	Out->Axis[2] =  Norm(SDL_GameControllerGetAxis(GPad, SDL_CONTROLLER_AXIS_RIGHTX));
	Out->Axis[3] = -Norm(SDL_GameControllerGetAxis(GPad, SDL_CONTROLLER_AXIS_RIGHTY));
	Out->Axis[4] = SDL_GameControllerGetAxis(GPad, SDL_CONTROLLER_AXIS_TRIGGERLEFT)  / 32767.0f;
	Out->Axis[5] = SDL_GameControllerGetAxis(GPad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) / 32767.0f;
	static const int map[NABPAD_BUTTON_COUNT] = {
		SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
		SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_GUIDE, SDL_CONTROLLER_BUTTON_START,
		SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK,
		SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
		SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
		SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT };
	for (int i = 0; i < NABPAD_BUTTON_COUNT; i++)
		if (SDL_GameControllerGetButton(GPad, (SDL_GameControllerButton)map[i])) Out->Buttons |= 1 << i;
}

void NabPadRumble(float Low, float High, float Seconds)
{
	const char* logp = getenv("NAB_GAMEPAD_RUMBLE_LOG");     // test hook: record every rumble request
	if (logp && *logp)
	{
		FILE* f = fopen(logp, "a");
		if (f) { fprintf(f, "%u %.2f %.2f %.3f\n", (unsigned)SDL_GetTicks(), Low, High, Seconds); fclose(f); }
	}
	if (!GPad) return;
	if (Low < 0) Low = 0; if (Low > 1) Low = 1; if (High < 0) High = 0; if (High > 1) High = 1;
	static bool SdlRumbleFailed = false;
	if (!SdlRumbleFailed)
	{
		if (SDL_GameControllerRumble(GPad, (Uint16)(Low * 65535), (Uint16)(High * 65535), (Uint32)(Seconds * 1000)) == 0) return;
		SdlRumbleFailed = true;
		fprintf(stderr, "NabCompat: SDL rumble unavailable on '%s': %s\n", GName, SDL_GetError());
	}
#ifdef __linux__
	if (HidOpen()) { HidRumbleSet(Low, High, Seconds); return; }
#endif
}

const char* NabPadName() { return GName; }
