/*=============================================================================
	SoftLine.cpp: 2D lines (see SoftLine.h).

	The original has one copy of the line code per colour depth, solid/dotted and plain/depth-cued; this has one. Behaviour kept from
	the original: the endpoints are sorted top to bottom; a line steeper than 45 degrees ("Y major") puts one pixel on every row,
	a shallower one ("X major") draws a horizontal run per row; the start of the first row is where the line crosses the bottom edge
	of its first pixel row; dotted lines toggle a stipple flag per visited pixel; depth is stepped once per drawn pixel.
=============================================================================*/

#include "SoftLine.h"
#include "SoftMath.h"
#include <math.h>

void SoftLineRamp(uint32_t Table[256], float R, float G, float B, int32_t ColorBits, ESoftEngine Engine)
{
	const bool E227 = Engine == SOFT_ENGINE_227;
	const double Exponent = 0.5600000023841858;		// (double)0.56f
	for (int i = 0; i < 256; i++)
	{
		const float Scale = (float)pow((double)i * 0.00390625, Exponent);
		// 8 bits per channel, or 5 (6 for 5-6-5 green); the channels are added up unmasked, as the original does.
		const double RS = ColorBits == 32 ? 1.0 : 0.125, GS = ColorBits == 32 ? 1.0 : ColorBits == 16 ? 0.25 : 0.125, BS = RS;
		const int32_t r = SoftFloorFor(E227, (float)((double)R * 256.0 * (double)Scale * RS));
		const int32_t g = SoftFloorFor(E227, (float)((double)G * 256.0 * (double)Scale * GS));
		const int32_t b = SoftFloorFor(E227, (float)((double)B * 256.0 * (double)Scale * BS));
		if (ColorBits == 32) Table[i] = (uint32_t)((r * 0x100 + g) * 0x100 + b);
		else Table[i] = (uint16_t)((r * (ColorBits == 16 ? 0x40 : 0x20) + g) * 0x20 + b);
	}
}

namespace
{
	// Puts pixels: tracks the stipple flag and the depth, as the original's loops do.
	struct Pen
	{
		const FSoftTarget& T;
		bool Dotted, Cued;
		uint32_t Pixel; const uint32_t* Ramp;
		int32_t Z, DZ;			// 16.16 depth and its step
		uint32_t Stipple;

		void Plot(int32_t x, int32_t y)
		{
			if (Dotted)
			{
				Stipple ^= 1;
				if (!Stipple) return;
			}
			uint32_t Colour = Pixel;
			if (Cued)
			{
				Z = (int32_t)((uint32_t)Z + (uint32_t)DZ);
				Colour = Ramp[Z >> 16];
			}
			if (x >= 0 && x < T.Width && y >= 0 && y < T.Height)
			{
				if (T.ColorBits == 32) T.Row32(y)[x] = Colour;
				else T.Row16(y)[x] = (uint16_t)Colour;
			}
		}
	};

	int32_t DepthFixed(float Z)
	{
		int32_t v = SoftRoundD((double)Z * 65536.0 * 10000.0);
		return v < 0x640000 ? 0x640000 : (v > 0xFF0000 ? 0xFF0000 : v);
	}
}

bool SoftDrawLine(const FSoftTarget& T, bool Dotted, bool Cued, uint32_t Pixel, const uint32_t* Ramp,
                    float X1, float Y1, float Z1, float X2, float Y2, float Z2)
{
	const float FW = (float)T.Width, FH = (float)T.Height;
	const bool E227 = T.Engine == SOFT_ENGINE_227;
	auto SoftFloorish = [E227](float F) { return SoftFloorFor(E227, F); };		// 469e: round(F - 0.5); 227: floor
	if (!(X1 >= 0.f && X2 >= 0.f && Y1 >= 0.f && Y2 >= 0.f && X1 <= FW && X2 <= FW && Y1 <= FH && Y2 <= FH))
		return false;

	// Sort top to bottom (the depths travel with their endpoints).
	int32_t ZStart = DepthFixed(Z1), ZEnd = DepthFixed(Z2);
	if (Y2 < Y1)
	{
		float t;
		t = X1; X1 = X2; X2 = t;
		t = Y1; Y1 = Y2; Y2 = t;
		const int32_t tz = ZStart; ZStart = ZEnd; ZEnd = tz;
	}

	Pen P = { T, Dotted, Cued, Pixel, Ramp, ZStart, 0, 0 };
	const int32_t Y0 = SoftFloorish(Y1);
	const int32_t Rows = SoftFloorish(Y2) - Y0;
	const int32_t XEnd = SoftRound(X2);

	if (Rows == 0)
	{
		// Horizontal: from the left end to the right end, the depth running left to right.
		int32_t XS, Len, ZLeft, ZRight;
		if (X2 <= X1) { XS = SoftFloorish(X2); Len = SoftFloorish(X1) - XS; ZLeft = ZEnd; ZRight = ZStart; }
		else          { XS = SoftFloorish(X1); Len = SoftFloorish(X2) - XS; ZLeft = ZStart; ZRight = ZEnd; }
		if (Len < 1) return true;
		P.Z = ZLeft; P.DZ = (ZRight - ZLeft) / Len; P.Stipple = (uint32_t)XS & 1;
		for (int32_t i = 0; i < Len; i++) P.Plot(XS + i, Y0);
		return true;
	}

	// Slope in 16.16 per row, and where the line crosses the bottom edge of the first row.
	const float DXf = X2 - X1, DYf = Y2 - Y1;
	const float SlopeF = (float)(((double)DXf * 65536.0) / (double)DYf);
	const int32_t Slope = SoftRound(SlopeF);
	const float FirstRow = ((float)(Y0 + 1) - Y1) * SlopeF;
	int32_t E = SoftRoundD((double)FirstRow + (double)X1 * 65536.0);

	if (Slope < -0x10000)
	{
		// Shallow, going left: each row is a run of pixels from the previous row's end back to this row's.
		int32_t X0 = SoftFloorish(X1), Row = Y0;
		const int32_t Span = X0 - SoftFloorish(X2);
		P.DZ = (ZEnd - ZStart) / (Span <= Rows ? Rows : Span); P.Stipple = (uint32_t)X0 & 1;
		for (int32_t r = 0; r < Rows; r++, Row++, E = (int32_t)((uint32_t)E + (uint32_t)Slope))
		{
			const int32_t XN = E >> 16;
			for (int32_t x = X0 - 1; x >= XN; x--) P.Plot(x, Row);
			X0 = XN;
		}
		// The last row runs to the end column; 227 also draws the end column itself (469e stops short of it).
		for (int32_t x = X0 - 1; E227 ? x >= XEnd : x > XEnd; x--) P.Plot(x, Row);
	}
	else if (Slope <= 0x10000)
	{
		// Steep: one pixel per row.
		P.DZ = (ZEnd - ZStart) / Rows; P.Stipple = (uint32_t)Y0 & 1;
		for (int32_t r = 0; r < Rows; r++, E = (int32_t)((uint32_t)E + (uint32_t)Slope)) P.Plot(E >> 16, Y0 + r);
	}
	else
	{
		// Shallow, going right.
		int32_t X0 = SoftFloorish(X1), Row = Y0;
		const int32_t Span = SoftFloorish(X2) - X0;
		P.DZ = (ZEnd - ZStart) / (Span <= Rows ? Rows : Span); P.Stipple = (uint32_t)X0 & 1;
		for (int32_t r = 0; r < Rows; r++, Row++, E = (int32_t)((uint32_t)E + (uint32_t)Slope))
		{
			const int32_t XN = E >> 16;
			for (int32_t x = X0; x < XN; x++) P.Plot(x, Row);
			X0 = XN;
		}
		for (int32_t x = X0; x + 1 < XEnd; x++) P.Plot(x, Row);
	}
	return true;
}
