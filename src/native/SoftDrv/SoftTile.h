/*=============================================================================
	SoftTile.h: the 32-bit colour 2D blitters of the Unreal software renderer (SoftDrv).

	Ported from SoftDrv.dll (OldUnreal 469e, x86): USoftwareRenderDevice::ClearScreenFast32, BlitTile32, BlitMask32 and BlitAlpha32.
	The original passes the job to these routines through a block of globals; here it is the explicit FSoftTileJob. The routines are
	portable C++ with no engine dependency, so they build for x86-64 and ARM64 and can be tested against the original machine code
	(tools/softdrv_oracle.py, tests/native/softdrv_blit_test.py).

	Pixels are 32-bit 0x00RRGGBB (blue in the low byte), or 16-bit 5-6-5 / 5-5-5 for the 15/16-bit routines. A texture is 8-bit
	palettised; the palette holds one pixel per index (15/16 bits: in its low 16 bits).
=============================================================================*/

#pragma once
#include <stdint.h>

// One free (not yet drawn) horizontal run of a scanline, [Start,End). Same layout as the engine's FSpan.
struct FSoftSpan
{
	int32_t Start, End;
	const FSoftSpan* Next;
};

// The free scanlines of a screen region (the engine's FSpanBuffer): row y holds the list Index[y - StartY], or NULL when the whole
// row is covered. When a tile is drawn without a span buffer the whole rectangle is free.
struct FSoftSpanRows
{
	int32_t StartY, EndY;
	const FSoftSpan* const* Index;
};

// A tile blit: a rectangle of screen pixels [X0,X1) x [Y0,Y1) filled from a power-of-two sized, wrapping 8-bit texture.
struct FSoftTileJob
{
	// Texture. Pixel (x,y) of the tile reads Texels[((V + y - Y0) & VMask) << VShift | ((U + x - X0) & UMask)].
	const uint8_t* Texels;
	const uint32_t* Palette;	// 256 pixels
	int32_t U, V;				// texture coordinate of the tile's top-left pixel
	uint32_t UMask, VMask;		// texture width - 1, height - 1
	int32_t VShift;				// log2 of the texture width

	// Destination. Dest is the first pixel of row Y0 of the frame; x runs over [X0,X1), so pixel x is Dest[x] and row y is
	// Dest + (y - Y0) * StrideBytes (bytes!).
	uint8_t* Dest;
	int32_t StrideBytes;
	int32_t X0, X1, Y0, Y1;
	int32_t ClipX0, ClipX1;		// free pixels when Spans is NULL (the original has no clipping there; the device passes the frame)
};

// Fill a width x height block of 32-bit pixels (stride in pixels) with one colour.
void SoftClear32(uint32_t* Dest, int32_t StridePixels, int32_t Width, int32_t Height, uint32_t Color);

// Opaque: every texel is written as Palette[texel].
void SoftBlitTile32(const FSoftTileJob& Job, const FSoftSpanRows* Spans);

// Masked: texels with index 0 are transparent, the rest are written as Palette[texel].
void SoftBlitMask32(const FSoftTileJob& Job, const FSoftSpanRows* Spans);

// Alpha: the texel index is the coverage a (0 = transparent). dest = dest * (256 - a) / 256 + Palette[a], per channel, saturated.
// The palette is therefore premultiplied; the top byte of the destination is left alone.
void SoftBlitAlpha32(const FSoftTileJob& Job, const FSoftSpanRows* Spans);

/*-----------------------------------------------------------------------------
	15/16-bit colour (5-5-5 or 5-6-5 pixels; the palette holds each pixel in its low 16 bits). Same jobs; Dest rows of uint16_t.
-----------------------------------------------------------------------------*/
void SoftClear16(uint16_t* Dest, int32_t StridePixels, int32_t Width, int32_t Height, uint16_t Color, bool Mmx);	// ClearScreenFast16
void SoftBlitTile16(const FSoftTileJob& Job, const FSoftSpanRows* Spans);		// BlitTile1516
void SoftBlitMask16(const FSoftTileJob& Job, const FSoftSpanRows* Spans);		// BlitMask1516
void SoftBlitAlpha15(const FSoftTileJob& Job, const FSoftSpanRows* Spans);		// BlitAlpha15 (5-5-5)
void SoftBlitAlpha16(const FSoftTileJob& Job, const FSoftSpanRows* Spans);		// BlitAlpha16 (5-6-5)

/*-----------------------------------------------------------------------------
	Scaled tiles. The texture is stepped with 14.18 fixed-point coordinates (the integer part selects the texel; mip level m is selected
	by the caller, who scales U, V, DU, DV by 2^(18-m)). A tile is drawn through the free spans of the scene; without a span buffer the
	pixel range [ClipX0, ClipX1) of every row is free.
-----------------------------------------------------------------------------*/
struct FSoftScaledJob
{
	const uint8_t* Texels;
	const uint32_t* Palette;	// 256 pixels
	int32_t U, V;				// texture position of the tile's top-left pixel
	int32_t DU, DV;				// step per pixel / per row
	uint32_t UMask, VMask;		// texture width - 1, height - 1
	int32_t VShift;				// log2 of the texture width
	uint8_t* Dest;				// first pixel of row Y0 (pixel x is Dest[x])
	int32_t StrideBytes;
	int32_t X0, X1, Y0, Y1;		// tile rectangle
	int32_t ClipX0, ClipX1;		// free pixels when Spans is NULL
};

// Opaque: dest = Palette[texel].
void SoftBlitScaledTile32(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);
// Masked: texel 0 is transparent.
void SoftBlitScaledMask32(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);
// Translucent: texel 0 is transparent; the rest is added, byte by byte, with saturation (the original's MMX `paddusb`).
void SoftBlitScaledTranslucent32(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);
// Modulated: every texel multiplies the screen, byte by byte: dest = min(255, dest * Palette[texel] / 128) (the original's MMX path).
void SoftBlitScaledModulated32(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);

// 15/16-bit scaled tiles (FSoftScaledJob with uint16_t rows). Opaque / masked: 0x1001d070, 0x1001ced0. Translucent (palette format 0x2d)
// and modulated (format 0x2f, the plain colours) per pixel format: 0x1001d3b0 / 0x1001d760, 0x1001d1f0 / 0x1001d5a0.
void SoftBlitScaledTile16(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);
void SoftBlitScaledMask16(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);
void SoftBlitScaledTranslucent15(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);
void SoftBlitScaledTranslucent16(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);
void SoftBlitScaledModulated15(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);
void SoftBlitScaledModulated16(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);

// The 32-bit blended tiles of the original's non-MMX path: 0x1001e1a0, 0x1001db00.
void SoftBlitScaledTranslucent32NoMmx(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);
void SoftBlitScaledModulated32NoMmx(const FSoftScaledJob& Job, const FSoftSpanRows* Spans);

// The product tables of modulated tiles (15, 16, or 32 for the non-MMX 32-bit path): 1024 entries.
const uint32_t* SoftModulateTable(int ColorBits);
