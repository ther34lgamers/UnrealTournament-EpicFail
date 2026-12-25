//=============================================================================
// UTPadNatives: the pad as the native module reads it (src/native/UTPad; NAB RePumped's backend: SDL2
// GameController, or the file the Android app writes). Y up = +1 on both sticks, triggers 0..1,
// buttons: bit 0 A, 1 B, 2 X, 3 Y, 4 Back, 5 Guide, 6 Start, 7 LS, 8 RS, 9 LB, 10 RB, 11..14 D-pad up down left right.
//=============================================================================
class UTPadNatives extends Object
	native
	noexport;

native static final function bool PadPoll( out float LX, out float LY, out float RX, out float RY, out float LT, out float RT, out int Buttons );
native static final function PadRumble( float Low, float High, float Seconds );
native static final function string PadName();
native static final function bool WarpMouse( float X, float Y );
// The HD mesh skins (HDSkinsUT99, HDSkins2) and their normal maps, in memory on this machine only: returns the references changed.
// bNewLevel: a level was loaded since the last call (its garbage collection may have freed textures the native had looked up).
native static final function int ApplyHDSkins( optional bool bNewLevel );
