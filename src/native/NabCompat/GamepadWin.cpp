// Windows gamepad backend for NabPadPoll: XInput first (Xbox-class pads and everything that speaks XInput),
// then DirectInput 8 for generic HID pads (DualShock/DualSense, 8BitDo in D-input mode, arcade sticks, ...).
// Implements GamepadBackend.h with no Unreal or SDL dependency.
//
//  * XInput is loaded dynamically (xinput1_4 -> 1_3 -> 9_1_0), so the module still loads on systems without it.
//    XInputGetStateEx (ordinal 100) is used when exported, to get the Guide button.
//  * DirectInput is only asked about devices XInput did not claim (devices whose HID path contains "IG_" are
//    XInput devices and are skipped, the documented way to avoid a double listing).
//  * Test hooks identical to the SDL backend: NAB_GAMEPAD_TEST_FILE feeds state from a file,
//    NAB_GAMEPAD_RUMBLE_LOG records rumble requests.
//
// Build: part of NabCompat.dll (link dinput8.lib ole32.lib user32.lib).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#define DIRECTINPUT_VERSION 0x0800
#include <initguid.h>
#include <dinput.h>
#include "GamepadBackend.h"

// ---- XInput (declared here: avoids the SDK header/lib dependency) -------------------------------------------
struct XIGamepad { WORD wButtons; BYTE bLeftTrigger, bRightTrigger; SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY; };
struct XIState   { DWORD dwPacketNumber; XIGamepad Gamepad; };
struct XIVibration { WORD wLeftMotorSpeed, wRightMotorSpeed; };
typedef DWORD (WINAPI *PFN_XIGetState)(DWORD, XIState*);
typedef DWORD (WINAPI *PFN_XISetState)(DWORD, XIVibration*);

static PFN_XIGetState XIGet = NULL;
static PFN_XISetState XISet = NULL;
static bool  XILoaded = false;
static int   XIUser = -1;                       // active XInput slot, -1 = none
static DWORD XIScan = 0;                        // tick of the last slot scan (XInputGetState on an empty slot is slow)
static DWORD XIRumbleEnd = 0;                   // GetTickCount deadline of the current rumble (0 = none)

static void LoadXInput()
{
	XILoaded = true;
	static const char* dlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
	for (int i = 0; i < 3 && !XIGet; i++)
	{
		HMODULE m = LoadLibraryA(dlls[i]);
		if (!m) continue;
		XIGet = (PFN_XIGetState)GetProcAddress(m, (LPCSTR)100);     // XInputGetStateEx: includes the Guide button
		if (!XIGet) XIGet = (PFN_XIGetState)GetProcAddress(m, "XInputGetState");
		XISet = (PFN_XISetState)GetProcAddress(m, "XInputSetState");
		if (!XIGet) { FreeLibrary(m); XISet = NULL; }
	}
}

static float NormS(SHORT v) { return v < 0 ? v / 32768.0f : v / 32767.0f; }

static bool PollXInput(NabPadState* Out, char* name, size_t namesz)
{
	if (!XIGet) return false;
	XIState st; memset(&st, 0, sizeof st);
	if (XIUser >= 0 && XIGet((DWORD)XIUser, &st) != ERROR_SUCCESS) XIUser = -1;           // unplugged
	if (XIUser < 0)
	{
		DWORD now = GetTickCount();
		if (now - XIScan < 1000) return false;
		XIScan = now;
		for (int i = 0; i < 4; i++)
			if (XIGet((DWORD)i, &st) == ERROR_SUCCESS) { XIUser = i; break; }
		if (XIUser < 0) return false;
	}
	const XIGamepad& g = st.Gamepad;
	Out->Connected = 1;
	Out->Axis[0] = NormS(g.sThumbLX);  Out->Axis[1] = NormS(g.sThumbLY);
	Out->Axis[2] = NormS(g.sThumbRX);  Out->Axis[3] = NormS(g.sThumbRY);
	Out->Axis[4] = g.bLeftTrigger / 255.0f; Out->Axis[5] = g.bRightTrigger / 255.0f;
	static const struct { WORD mask; int bit; } map[] = {
		{0x1000, NABPAD_BUTTON_A}, {0x2000, NABPAD_BUTTON_B}, {0x4000, NABPAD_BUTTON_X}, {0x8000, NABPAD_BUTTON_Y},
		{0x0020, NABPAD_BUTTON_BACK}, {0x0400, NABPAD_BUTTON_GUIDE}, {0x0010, NABPAD_BUTTON_START},
		{0x0040, NABPAD_BUTTON_LSTICK}, {0x0080, NABPAD_BUTTON_RSTICK}, {0x0100, NABPAD_BUTTON_LB}, {0x0200, NABPAD_BUTTON_RB},
		{0x0001, NABPAD_BUTTON_DUP}, {0x0002, NABPAD_BUTTON_DDOWN}, {0x0004, NABPAD_BUTTON_DLEFT}, {0x0008, NABPAD_BUTTON_DRIGHT} };
	for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (g.wButtons & map[i].mask) Out->Buttons |= 1 << map[i].bit;
	_snprintf(name, namesz, "XInput controller %d", XIUser + 1); name[namesz - 1] = 0;
	// stop a finished rumble (the engine only asks for a duration, XInput has no timer)
	if (XIRumbleEnd && (LONG)(GetTickCount() - XIRumbleEnd) >= 0 && XISet) { XIVibration z = {0, 0}; XISet((DWORD)XIUser, &z); XIRumbleEnd = 0; }
	return true;
}

// ---- DirectInput 8 -----------------------------------------------------------------------------------------
static IDirectInput8W*       DI = NULL;
static IDirectInputDevice8W* DIPad = NULL;
static DWORD DIScan = 0;
static bool  DIFailed = false;
static WCHAR DIName[128] = L"";

static bool IsXInputDevice(const GUID* product)
{
	// Raw Input lists every HID device; XInput devices carry "IG_" in their path and a VID/PID that matches the product GUID.
	UINT n = 0;
	if (GetRawInputDeviceList(NULL, &n, sizeof(RAWINPUTDEVICELIST)) != 0 || n == 0) return false;
	RAWINPUTDEVICELIST* list = (RAWINPUTDEVICELIST*)HeapAlloc(GetProcessHeap(), 0, n * sizeof(RAWINPUTDEVICELIST));
	if (!list) return false;
	bool found = false;
	if (GetRawInputDeviceList(list, &n, sizeof(RAWINPUTDEVICELIST)) != (UINT)-1)
		for (UINT i = 0; i < n && !found; i++)
		{
			if (list[i].dwType != RIM_TYPEHID) continue;
			RID_DEVICE_INFO info; info.cbSize = sizeof info; UINT sz = sizeof info;
			if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICEINFO, &info, &sz) == (UINT)-1) continue;
			if (MAKELONG(info.hid.dwVendorId, info.hid.dwProductId) != (LONG)product->Data1) continue;
			char path[256]; sz = sizeof path;
			if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICENAME, path, &sz) != (UINT)-1 && strstr(path, "IG_")) found = true;
		}
	HeapFree(GetProcessHeap(), 0, list);
	return found;
}

struct EnumCtx { GUID inst; bool have; WCHAR name[128]; };
static BOOL CALLBACK EnumPads(const DIDEVICEINSTANCEW* d, void* user)
{
	EnumCtx* c = (EnumCtx*)user;
	if (IsXInputDevice(&d->guidProduct)) return DIENUM_CONTINUE;
	c->inst = d->guidInstance; c->have = true; wcsncpy(c->name, d->tszProductName, 127); c->name[127] = 0;
	return DIENUM_STOP;
}

static void CloseDI() { if (DIPad) { DIPad->Unacquire(); DIPad->Release(); DIPad = NULL; } DIName[0] = 0; }

static void ScanDI()
{
	DWORD now = GetTickCount();
	if (DIPad || DIFailed || now - DIScan < 1000) return;
	DIScan = now;
	if (!DI)
	{
		typedef HRESULT (WINAPI *PFN_Create)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
		HMODULE m = LoadLibraryA("dinput8.dll");
		PFN_Create create = m ? (PFN_Create)GetProcAddress(m, "DirectInput8Create") : NULL;
		if (!create || FAILED(create(GetModuleHandleA(NULL), DIRECTINPUT_VERSION, IID_IDirectInput8W, (void**)&DI, NULL))) { DIFailed = true; return; }
	}
	EnumCtx c; memset(&c, 0, sizeof c);
	DI->EnumDevices(DI8DEVCLASS_GAMECTRL, EnumPads, &c, DIEDFL_ATTACHEDONLY);
	if (!c.have) return;
	if (FAILED(DI->CreateDevice(c.inst, &DIPad, NULL))) { DIPad = NULL; return; }
	DIPad->SetDataFormat(&c_dfDIJoystick2);
	DIPad->SetCooperativeLevel(GetDesktopWindow(), DISCL_BACKGROUND | DISCL_NONEXCLUSIVE);
	// scale every axis to -32768..32767 so the mapping below does not depend on the device's native range
	DIPROPRANGE r; memset(&r, 0, sizeof r); r.diph.dwSize = sizeof r; r.diph.dwHeaderSize = sizeof(DIPROPHEADER);
	r.diph.dwHow = DIPH_DEVICE; r.lMin = -32768; r.lMax = 32767;
	DIPad->SetProperty(DIPROP_RANGE, &r.diph);
	DIPad->Acquire();
	wcsncpy(DIName, c.name, 127); DIName[127] = 0;
}

static bool PollDI(NabPadState* Out, char* name, size_t namesz)
{
	ScanDI();
	if (!DIPad) return false;
	DIJOYSTATE2 s; memset(&s, 0, sizeof s);
	HRESULT hr = DIPad->Poll();
	if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED) { DIPad->Acquire(); hr = DIPad->Poll(); }
	if (FAILED(hr) && hr != DIERR_NOTACQUIRED) {}                    // some devices do not need/support Poll
	hr = DIPad->GetDeviceState(sizeof s, &s);
	if (FAILED(hr)) { CloseDI(); return false; }                     // unplugged: rescan next second
	// Generic HID layout (what Windows reports for most D-input pads): X/Y left stick, Z/RZ right stick,
	// RX/RY triggers (DualShock) -- or Z as a combined trigger axis on some pads. Sticks are -32768..32767 (Y down).
	Out->Connected = 1;
	Out->Axis[0] = NormS((SHORT)s.lX);  Out->Axis[1] = -NormS((SHORT)s.lY);
	Out->Axis[2] = NormS((SHORT)s.lZ);  Out->Axis[3] = -NormS((SHORT)s.lRz);
	Out->Axis[4] = (s.lRx + 32768) / 65535.0f; Out->Axis[5] = (s.lRy + 32768) / 65535.0f;
	if (s.lRx == 0 && s.lRy == 0) { Out->Axis[4] = Out->Axis[5] = 0; }   // axes never reported (centred = 0 here means unused)
	// buttons: DirectInput numbers them in HID order; 0..3 = A/B/X/Y-ish on DualShock (Cross, Circle, Square, Triangle)
	static const int map[NABPAD_BUTTON_COUNT] = { 1, 2, 0, 3, 8, 12, 9, 10, 11, 4, 5, -1, -1, -1, -1 };
	for (int i = 0; i < 11; i++) if (map[i] >= 0 && (s.rgbButtons[map[i]] & 0x80)) Out->Buttons |= 1 << i;
	// D-pad: first POV hat, in hundredths of degrees clockwise from north; 0xFFFF = centred
	DWORD pov = s.rgdwPOV[0];
	if ((pov & 0xFFFF) != 0xFFFF)
	{
		int a = (int)(pov / 100) % 360;
		if (a >= 315 || a <= 45)  Out->Buttons |= 1 << NABPAD_BUTTON_DUP;
		if (a >= 45  && a <= 135) Out->Buttons |= 1 << NABPAD_BUTTON_DRIGHT;
		if (a >= 135 && a <= 225) Out->Buttons |= 1 << NABPAD_BUTTON_DDOWN;
		if (a >= 225 && a <= 315) Out->Buttons |= 1 << NABPAD_BUTTON_DLEFT;
	}
	WideCharToMultiByte(CP_UTF8, 0, DIName, -1, name, (int)namesz, NULL, NULL); name[namesz - 1] = 0;
	return true;
}

// ---- test hook ---------------------------------------------------------------------------------------------
static char GName[160] = "";

static bool ReadTestFile(NabPadState* Out)
{
	char path[MAX_PATH];
	if (!GetEnvironmentVariableA("NAB_GAMEPAD_TEST_FILE", path, sizeof path)) return false;
	FILE* f = fopen(path, "r");
	if (!f) { Out->Connected = 0; return true; }
	float v[6] = {0}; int b = 0;
	int n = fscanf(f, "%f %f %f %f %f %f %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &b);
	fclose(f);
	if (n < 7) { memset(v, 0, sizeof v); b = 0; }
	for (int i = 0; i < 6; i++) Out->Axis[i] = v[i];
	Out->Buttons = b; Out->Connected = 1; strcpy(GName, "Test pad");
	return true;
}

// ---- GamepadBackend.h ---------------------------------------------------------------------------------------
void NabPadPoll(NabPadState* Out)
{
	memset(Out, 0, sizeof *Out);
	if (ReadTestFile(Out)) return;
	if (!XILoaded) LoadXInput();
	if (PollXInput(Out, GName, sizeof GName)) { CloseDI(); return; }       // an XInput pad wins; DInput is the fallback
	if (!PollDI(Out, GName, sizeof GName)) GName[0] = 0;
}

void NabPadRumble(float Low, float High, float Seconds)
{
	char logp[MAX_PATH];
	if (GetEnvironmentVariableA("NAB_GAMEPAD_RUMBLE_LOG", logp, sizeof logp))       // test hook
	{
		FILE* f = fopen(logp, "a");
		if (f) { fprintf(f, "%lu %.2f %.2f %.3f\n", (unsigned long)GetTickCount(), Low, High, Seconds); fclose(f); }
	}
	if (XIUser < 0 || !XISet) return;                                   // rumble on DirectInput pads needs force-feedback effects: not implemented
	if (Low < 0) Low = 0; if (Low > 1) Low = 1; if (High < 0) High = 0; if (High > 1) High = 1;
	XIVibration v = { (WORD)(Low * 65535), (WORD)(High * 65535) };
	XISet((DWORD)XIUser, &v);
	XIRumbleEnd = GetTickCount() + (DWORD)(Seconds * 1000); if (!XIRumbleEnd) XIRumbleEnd = 1;
}

const char* NabPadName() { return GName; }
