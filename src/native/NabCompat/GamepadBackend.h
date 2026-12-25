// Platform gamepad backend interface (plain C types only: no Unreal or SDL headers, so each backend
// can include whatever its platform needs). Implemented by GamepadSDL.cpp (Linux, macOS, Windows via
// SDL2); Windows XInput / HID(DirectInput) backends can implement the same three functions.
#pragma once

#define NABPAD_BUTTON_A      0
#define NABPAD_BUTTON_B      1
#define NABPAD_BUTTON_X      2
#define NABPAD_BUTTON_Y      3
#define NABPAD_BUTTON_BACK   4
#define NABPAD_BUTTON_GUIDE  5
#define NABPAD_BUTTON_START  6
#define NABPAD_BUTTON_LSTICK 7
#define NABPAD_BUTTON_RSTICK 8
#define NABPAD_BUTTON_LB     9
#define NABPAD_BUTTON_RB     10
#define NABPAD_BUTTON_DUP    11
#define NABPAD_BUTTON_DDOWN  12
#define NABPAD_BUTTON_DLEFT  13
#define NABPAD_BUTTON_DRIGHT 14
#define NABPAD_BUTTON_COUNT  15

struct NabPadState
{
	float Axis[6];        // LX, LY, RX, RY in -1..1 (Y up = +1), LT, RT in 0..1
	int   Buttons;        // bit n = NABPAD_BUTTON_n pressed
	int   Connected;      // 0 = no pad
};

// Poll the first available pad. Cheap; safe to call every frame. Handles hot-plugging.
void NabPadPoll(NabPadState* Out);
// Rumble (0..1 motors) for Seconds; no-op without rumble support.
void NabPadRumble(float Low, float High, float Seconds);
// Name of the active pad ("" when none).
const char* NabPadName();
