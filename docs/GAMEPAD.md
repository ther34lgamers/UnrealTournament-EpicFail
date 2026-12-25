# The gamepad in Unreal Tournament (UTPad)

Stock UT reads a pad only as raw joystick axes. `UTPad` adds pad play as the other games of this repository have it, without changing a game package (network play stays compatible): a native module (`src/native/UTPad`, NAB RePumped's SDL2 GameController backend) and a script package (`src/scripts/UTPad`).

* `UTPad.UTPadConsole` extends `UTMenu.UTConsole`; the port's ini names it (`[Engine.Engine] Console=UTPad.UTPadConsole`). Each frame it calls `UTPad.Process` while playing and runs the menu cursor while a window is open. If `UTPad.so`/`.dll` is missing the engine falls back to its own console.
* Sticks: four layouts (default, southpaw, legacy, legacy southpaw), radial dead zones, response curve, look speed, invert, look ramp at full tilt.
* Buttons: 17 slots (A B X Y Back Guide Start LS RS LB RB, D-pad, LT RT), each bound to a command. Held commands press the game's input buttons (Fire, AltFire, Jump, Duck, Walking, Strafe, ShowScores); the others run once per press (weapons, translocator, taunts, voice menu, menu, any console command typed into `User.ini`).
* Aim assist: off, low, standard, high, or strength / slowdown / pull one by one. Targets are live pawns not on the player's team, in view (`FastTrace`), within `AimRange` and `AimCone`.
* Rumble on firing and on damage.
* Menus: left stick moves the cursor, A clicks, B and Start act as Escape, the D-pad sends the arrow keys.
* Settings: Mod > Gamepad (`UTPadClientWindow`), saved at once in `User.ini` `[UTPad.UTPad]`; "Defaults" resets them.

Build: `scripts/build-native.sh` (`PLATFORM=linux-amd64|linux-arm64`), then `scripts/build-scripts.sh` (469e's ucc; `UTPadNatives` is `native noexport`, its natives are found by name).

Built for Linux x86-64, Linux ARM64 and Windows (32-bit, `PLATFORM=windows-x86`; the pad through NabCompat's `GamepadWin.cpp`, the menu cursor with `SetCursorPos`).

Checked: the Windows 469e `UCC.exe` under Wine binds `UTPad.dll` when it loads `UTPad.u` (2026-12-03).

**Stick scale (2026-12-13).** UTPad sets the player's axes from the console's Tick, before the engine reads the frame's input; the engine then multiplies every input axis by 20 / frame time. Until 2026-12-13 UTPad's stick values were the ones PlayerInput should see, so they came out several hundred times too large (half tilt: 2.8 turns a frame; the view swung wildly and the pitch stuck at straight up or down; reported by the player on macOS, measured on Linux and macOS with `NAB_GAMEPAD_TEST_FILE` and `DebugInterval=0`). Every axis UTPad adds is now scaled by frame time / 20 (`InputScale`); half tilt turns about 48 degrees a second, as `DEG_TO_AXIS` intends. This affected every platform, Android's on-screen sticks too. `[UTPad.UTPad] DebugInterval` (seconds, 0 = every frame) sets how often `bDebug` logs; the line has aLookUp, the mouse axes, the view and the frame time.

Not done: `UTPad.dll` in the running Windows game; a hands-on test of the sticks with a physical controller (only injected button presses were tested on the Retroid).
