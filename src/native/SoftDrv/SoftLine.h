/*=============================================================================
	SoftLine.h: 2D lines of the Unreal software renderer (SoftDrv), 32-bit colour.

	Ported from USoftwareRenderDevice::Draw2DLine (SoftDrv.dll 0x1001e9a0). Lines are drawn in 16.16 fixed point along their major axis,
	solid or dotted (every other pixel), in one colour or depth-cued (the colour comes from a 256-entry brightness ramp indexed by
	the interpolated depth). Portable C++, no engine dependency; tested against the original (tests/native/softdrv_line_test.py).
=============================================================================*/

#pragma once
#include "SoftTarget.h"
#include "SoftPixel.h"

// The brightness ramp of a depth-cued line: Table[i] is the colour (R, G, B in 0..1) scaled by (i/256)^0.56, as a pixel of the format.
// (Engine: which original's rounding, see SoftTarget.h; the target's Engine decides for SoftDrawLine.)
void SoftLineRamp(uint32_t Table[256], float R, float G, float B, int32_t ColorBits = 32, ESoftEngine Engine = SOFT_ENGINE_469);

// Draw the line (X1,Y1,Z1)-(X2,Y2,Z2) in the target's pixel format (Pixel and Ramp in that format). Z only matters for a depth-cued line (Cued != 0), which takes its colour from Ramp.
// The coordinates must lie in [0,Width] x [0,Height]; otherwise nothing is drawn and false is returned (the original logs and stops).
// Pixels that would fall outside the frame (the original overruns its buffer there) are skipped.
bool SoftDrawLine(const FSoftTarget& Target, bool Dotted, bool Cued, uint32_t Pixel, const uint32_t* Ramp,
                    float X1, float Y1, float Z1, float X2, float Y2, float Z2);
