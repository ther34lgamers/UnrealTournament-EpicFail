/*=============================================================================
	SoftTarget.h: the frame the software renderer draws into.
=============================================================================*/

#pragma once
#include <stdint.h>

// Which original the drawing code follows where the two differ: OldUnreal UT 469e's SoftDrv.dll or Unreal 227k's (docs/RENDERERS.md,
// "Unreal 227"). Both descend from the same source; the differences are small (DrawTile's rules, the surface set-up, floor in place of
// round(x - 0.5) for screen coordinates).
enum ESoftEngine { SOFT_ENGINE_469 = 469, SOFT_ENGINE_227 = 227 };

// A frame (the viewport, or a sub-rectangle of it). Width and Height are the frame's size; drawing outside them is clipped (the original
// has no clipping in several places and overruns its buffer there).
struct FSoftTarget
{
	void* Pixels;				// pixel (0,0) of the frame
	int32_t StridePixels;
	int32_t Width, Height;
	int32_t ColorBits = 32;		// 32: 0x00RRGGBB; 16: 5-6-5; 15: 5-5-5 (the original's ColorBytes 4 or 2 and Caps & CC_RGB565)
	ESoftEngine Engine = SOFT_ENGINE_469;

	int32_t BytesPerPixel() const { return ColorBits == 32 ? 4 : 2; }
	uint8_t* RowBytes(int32_t Y) const { return (uint8_t*)Pixels + (int64_t)Y * StridePixels * BytesPerPixel(); }
	uint32_t* Row32(int32_t Y) const { return (uint32_t*)Pixels + (int64_t)Y * StridePixels; }
	uint16_t* Row16(int32_t Y) const { return (uint16_t*)Pixels + (int64_t)Y * StridePixels; }
};
