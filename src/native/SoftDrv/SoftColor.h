/*=============================================================================
	SoftColor.h: tiles with a true colour texture (32-bit B, G, R, A bytes), an addition of this port.

	The original software renderers know 8-bit palettised textures only and draw nothing for others; the 227 ports draw videos
	(Klingon Honor Guard's KhgVideo) as tiles with a TEXF_BGRA8 texture. Where things can be as in DrawTile (SoftDraw.h) they are: the rectangle's
	rounding and clamping, the 14.18 fixed-point steps, one nearest texel per pixel, the brightness / flash arithmetic. The palettised code
	is not touched by it.
=============================================================================*/

#pragma once
#include "SoftDraw.h"

// A true colour texture. USize and VSize are powers of two (it wraps); Pitch is the row length in pixels.
struct FSoftColorTexture
{
	const uint32_t* Texels;		// 0xAARRGGBB
	int32_t USize, VSize, Pitch;
	float UScale, VScale;
};

// Draws the tile. Opaque; masked and alpha blended tiles leave out pixels with an alpha below 128; translucent tiles add (saturated),
// modulated ones multiply the screen (128 = unchanged). Target.Engine is taken as 227.
void SoftDrawColorTile(const FSoftTarget& Target, const FSoftLighting& Light, const FSoftColorTexture& Tex, const FSoftTile& Tile,
                       const FSoftSpanRows* Spans);
