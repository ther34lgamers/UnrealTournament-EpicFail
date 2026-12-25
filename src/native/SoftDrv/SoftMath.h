/*=============================================================================
	SoftMath.h: the number conversions of the original software renderer (SoftDrv.dll).

	The original converts with cvtss2si / cvtsd2si (round to nearest, ties to even). Out of range or NaN, those give 0x80000000, which
	the original's helpers then turn into 0x7FFFFFFF when the value was positive. These do the same on every CPU (lrint alone returns a
	64-bit long on 64-bit Linux, and its overflow behaviour differs between x86-64 and ARM64). Tested against the original
	(tests/native/softdrv_blit_test.py).
=============================================================================*/

#pragma once
#include <math.h>
#include <stdint.h>

// FUN_10023aa0: a double, rounded to nearest (ties to even), saturated as the original does.
static inline int32_t SoftRoundD(double D)
{
	if (D >= 2147483647.5) return INT32_MAX;			// cvtsd2si gives 0x80000000; the original makes a positive overflow INT_MAX
	if (!(D >= -2147483648.5)) return INT32_MIN;		// negative overflow and NaN
	// Round to nearest, ties to even, without a library call: adding and removing 1.5 * 2^52 leaves the double rounded to an integer
	// (exact for |D| < 2^51 in IEEE double arithmetic, which SSE2 and ARM64 use; the build keeps the two operations separate).
	const double R = (D + 6755399441055744.0) - 6755399441055744.0;
	return R >= 2147483648.0 ? INT32_MAX : (int32_t)R;
}

// FUN_10006e80: a float, rounded to nearest (ties to even), saturated.
static inline int32_t SoftRound(float F) { return SoftRoundD((double)F); }

// FUN_10006e50: round(F - 0.5). This is not floor: whole numbers round to the even neighbour below (2.0 -> 2, 3.0 -> 2, 4.0 -> 4).
static inline int32_t SoftFloorish(float F) { return SoftRoundD((double)F - 0.5); }

// Unreal 227k's floor (FUN_10006c90 in its SoftDrv.dll), which takes the place of SoftFloorish there: above 2147483520 INT_MAX, else
// floor in double, converted with cvttsd2si (out of range or NaN: INT_MIN).
static inline int32_t SoftFloor227(float F)
{
	if (F > 2147483520.f) return INT32_MAX;
	const double D = floor((double)F);
	return (D >= -2147483648.0 && D < 2147483648.0) ? (int32_t)D : INT32_MIN;
}

// cvttss2si: truncate toward zero; out of range or NaN gives INT_MIN.
static inline int32_t SoftTrunc(float F) { return (F >= -2147483648.f && F < 2147483648.f) ? (int32_t)F : INT32_MIN; }

// The screen-coordinate conversion of each original: 469e's round(F - 0.5), 227's floor.
static inline int32_t SoftFloorFor(bool E227, float F) { return E227 ? SoftFloor227(F) : SoftFloorish(F); }
