/*=============================================================================
	SoftDraw.cpp: DrawTile (see SoftDraw.h).
=============================================================================*/

#include "SoftDraw.h"
#include "SoftMath.h"
#include <math.h>
#include <string.h>

FSoftLighting SoftLighting(const float FlashScale[3], const float FlashFog[3], float Brightness, int32_t ColorBits)
{
	FSoftLighting L;
	L.Bright = Brightness + 0.5f;
	for (int i = 0; i < 3; i++)
	{
		// The largest channel value of the pixel format, as a fraction (R, G, B).
		const float Limit = ColorBits == 32 ? 1.f : (ColorBits == 16 && i == 1) ? 0.984375f : 0.96875f;
		L.Limit[i] = Limit;
		L.FlashFog[i] = FlashFog[i] < Limit ? FlashFog[i] : Limit;
		L.Headroom[i] = Limit - L.FlashFog[i];
		L.Tint[i] = L.Bright * 0.0078125f * (FlashScale[i] * 255.f);
	}
	return L;
}

// The per-channel scale and offset that turn a tile's palette into screen colour.
void SoftTileColor(const FSoftLighting& L, const FSoftTile& T, float Scale[3], float Offset[3])
{
	for (int i = 0; i < 3; i++)
	{
		const float C = T.Color[i], F = T.Fog[i];
		float Off, Sc;
		if (T.Z < 2.f)                          // heads-up display: brightness only, no flash
		{
			Sc = L.Bright * C; if (Sc > L.Limit[i]) Sc = L.Limit[i];
			Off = 0.f;
		}
		else if (!(T.PolyFlags & SOFT_PF_RenderFog))
		{
			Off = L.FlashFog[i];
			Sc = C * L.Tint[i]; if (Sc > L.Headroom[i]) Sc = L.Headroom[i];
		}
		else                                    // the tile's own fog on top of the flash
		{
			Off = L.Tint[i] * F + L.FlashFog[i]; if (Off > L.Limit[i]) Off = L.Limit[i];
			Sc = C * L.Tint[i]; if (Sc > L.Limit[i] - Off) Sc = L.Limit[i] - Off;
		}
		Scale[i] = Sc;
		// Translucent and modulated tiles and the head-up display take no fog. Offsets become 0..255 for the palette.
		Offset[i] = (T.PolyFlags & (SOFT_PF_Translucent | SOFT_PF_Modulated)) || T.Z < 2.f ? 0.f : (float)((double)Off * 255.0);
	}
}

// The palette as screen pixels. Format 0x2c (opaque / masked): scaled and offset. 0x2d (alpha, translucent): the same but some channels
// lose their lowest kept bit, which the blending code uses for the carry (32-bit: green and red; 5-5-5: green and red; 5-6-5: red and
// the 6-bit green, which then keeps 5). 0x2f (modulated): the palette untouched, as 0x00RRGGBB at every depth.
const uint32_t* FSoftPaletteCache::Get(const FSoftTexture& Tex, uint8_t Format, int32_t ColorBits, const float Scale[3], const float Offset[3])
{
	// Keyed by texture, format, depth and colour, so that a font drawn in several colours keeps one palette per colour.
	uint64_t Key = Tex.CacheID ^ ((uint64_t)Format << 56) ^ ((uint64_t)ColorBits << 48);
	for (int i = 0; i < 3; i++)
	{
		uint32_t S, O; memcpy(&S, &Scale[i], 4); memcpy(&O, &Offset[i], 4);
		Key = (Key ^ S) * 0x100000001B3ull; Key = (Key ^ O) * 0x100000001B3ull;
	}
	if (Entries.size() > 4096) Clear();
	FEntry*& E = Entries[Key];
	if (E && !memcmp(E->Scale, Scale, sizeof E->Scale) && !memcmp(E->Offset, Offset, sizeof E->Offset)) return E->Pixel;
	if (!E) E = new FEntry;
	memcpy(E->Scale, Scale, sizeof E->Scale); memcpy(E->Offset, Offset, sizeof E->Offset);
	for (int i = 0; i < 256; i++)
	{
		const uint8_t* S = Tex.Palette + i * 4;		// R, G, B, A
		if (Format == 0x2f) { E->Pixel[i] = ((uint32_t)S[0] << 16) | ((uint32_t)S[1] << 8) | S[2]; continue; }
		int32_t R = SoftRound((float)S[0] * Scale[0] + Offset[0]), G = SoftRound((float)S[1] * Scale[1] + Offset[1]), B = SoftRound((float)S[2] * Scale[2] + Offset[2]);
		R = R < 255 ? R : 255; G = G < 255 ? G : 255; B = B < 255 ? B : 255;
		const bool A = Format == 0x2d;
		if (ColorBits == 15)
			E->Pixel[i] = ((uint32_t)B >> 3 & 0x1F) + (((uint32_t)R & (A ? 0xF0 : 0xF8)) << 7) + (((uint32_t)G & (A ? 0xF0 : 0xF8)) << 2);
		else if (ColorBits == 16)
			E->Pixel[i] = (((uint32_t)B >> 3 & 0x1F) + (((uint32_t)R & (A ? 0xF0 : 0xF8)) << 8) + (((uint32_t)G & (A ? 0xF8 : 0xFC)) << 3)) & 0xFFFF;
		else
			E->Pixel[i] = A ? (((uint32_t)(R & 0xFE) << 16) | ((uint32_t)(G & 0xFE) << 8) | (uint32_t)B)
			                : (((uint32_t)R << 16) | ((uint32_t)G << 8) | (uint32_t)B);
	}
	return E->Pixel;
}

namespace
{
	// 227's 1:1 test: |A - B| (in float) at most 0.0005 of the larger magnitude, compared in double as the original does.
	bool NearlyEqual227(float A, float B)
	{
		const double M = fabs((double)B) > fabs((double)A) ? fabs((double)B) : fabs((double)A);
		return fabs((double)(A - B)) <= M * (double)0.0005f;
	}
}

void SoftDrawTile(const FSoftTarget& Target, const FSoftLighting& Light, const FSoftTexture& Tex, const FSoftTile& Tile,
                  const FSoftSpanRows* Spans, FSoftPaletteCache& Palettes, bool Mmx)
{
	const int32_t Bits = Target.ColorBits;
	const bool E227 = Target.Engine == SOFT_ENGINE_227;
	// The tile rectangle [X0,X1) x [Y0,Y1), clipped to the span buffer's rows (the frame's, without one). 227 clamps it to the frame
	// first; the texture's origin stays where the unclamped tile had it (its rows are counted from the clamped top).
	int32_t X0 = SoftRound(Tile.X), X1 = SoftRound(Tile.X + Tile.XL), Top = SoftRound(Tile.Y), Bottom = SoftRound(Tile.Y + Tile.YL);
	if (E227)
	{
		if (X0 < 0) X0 = 0;
		if (X1 > Target.Width) X1 = Target.Width;
		if (Top < 0) Top = 0;
		if (Bottom > Target.Height) Bottom = Target.Height;
	}
	const int32_t StartY = Spans ? Spans->StartY : 0, EndY = Spans ? Spans->EndY : Target.Height;
	const int32_t Y0 = Top > StartY ? Top : StartY, Y1 = Bottom < EndY ? Bottom : EndY;
	if (X1 - X0 < 1 || Y1 - Y0 < 1 || !Tex.Palette) return;

	// Texture coordinates in texels (a texture can be drawn at a different scale from its stored one).
	float U = Tile.U, V = Tile.V, UL = Tile.UL, VL = Tile.VL;
	if (Tex.UScale != 1.f || Tex.VScale != 1.f)
	{
		const float IU = 1.f / Tex.UScale, IV = 1.f / Tex.VScale;
		U *= IU; UL *= IU; V *= IV; VL *= IV;
	}
	const uint32_t Flags = Tile.PolyFlags;
	const bool Unscaled = E227 ? ((Flags & SOFT_PF_RenderHint) || (NearlyEqual227(Tile.XL, UL) && NearlyEqual227(Tile.YL, VL)))
	                           : (Tile.XL == UL && Tile.YL == VL);
	const bool Blended = (Flags & (SOFT_PF_Translucent | SOFT_PF_Modulated)) != 0;

	// The format of the screen palette.
	uint8_t Format = 0x2c;
	bool Alpha = false;
	if (Blended)
		Format = (uint8_t)((~(Flags >> 1) & 2) | 0x2d);
	else if (E227 ? (Flags & (SOFT_PF_Highlighted | SOFT_PF_AlphaBlend)) != 0
	              : (Unscaled && (Flags & SOFT_PF_Masked) && Tex.Palette[128 * 4 + 3] != 0xFF))
		Format = 0x2d, Alpha = true;

	float Scale[3], Offset[3];
	SoftTileColor(Light, Tile, Scale, Offset);
	const uint32_t* Palette = Palettes.Get(Tex, Format, Bits, Scale, Offset);
	uint8_t* Dest = Target.RowBytes(Y0);
	const int32_t StrideBytes = Target.StridePixels * Target.BytesPerPixel();

	if (Unscaled && !Blended)
	{
		// One texel per pixel.
		FSoftTileJob Job;
		const FSoftMip& Mip = Tex.Mips[0];
		Job.Texels = Mip.Data; Job.Palette = Palette;
		Job.U = SoftRound(U); Job.V = SoftRound(V);
		Job.UMask = Mip.USize - 1; Job.VMask = Mip.VSize - 1; Job.VShift = Mip.UBits;
		Job.Dest = Dest; Job.StrideBytes = StrideBytes; Job.X0 = X0; Job.X1 = X1; Job.Y0 = Y0; Job.Y1 = Y1;
		Job.ClipX0 = 0; Job.ClipX1 = Target.Width;
		// (469e's alpha tiles are always masked ones, so this order serves both originals.)
		if (Alpha) (Bits == 32 ? SoftBlitAlpha32 : Bits == 16 ? SoftBlitAlpha16 : SoftBlitAlpha15)(Job, Spans);
		else if (Flags & SOFT_PF_Masked) (Bits == 32 ? SoftBlitMask32 : SoftBlitMask16)(Job, Spans);
		else (Bits == 32 ? SoftBlitTile32 : SoftBlitTile16)(Job, Spans);
		return;
	}

	// Stretched, shrunk or blended: texture steps per pixel and per row, in 14.18 fixed point at the mip level that suits them.
	const float DU = UL / Tile.XL, DV = VL / Tile.YL;
	int32_t Mip = 0;
	if (Tex.NumMips > 1)
	{
		// The larger step's binary exponent, rounded (a mantissa from 1.25 up counts as the next exponent).
		union { float F; uint32_t D; } AU, AV; AU.F = DU; AV.F = DV;
		const uint32_t EU = ((AU.D & 0x7FFFFFFFu) + 0x600000u) >> 23, EV = ((AV.D & 0x7FFFFFFFu) + 0x600000u) >> 23;
		const int32_t Exponent = (int32_t)(EU > EV ? EU : EV) - 0x7F;
		Mip = Exponent < 0 ? 0 : (Exponent < Tex.NumMips - 1 ? Exponent : Tex.NumMips - 1);
	}
	const double FixedOne = (double)(1 << (18 - Mip));
	const FSoftMip& M = Tex.Mips[Mip];
	if (!M.Data) return;		// (227 checks for a missing mip)
	FSoftScaledJob Job;
	Job.Texels = M.Data; Job.Palette = Palette;
	Job.DU = SoftRound((float)(FixedOne * DU)); Job.DV = SoftRound((float)(FixedOne * DV));
	Job.U = SoftRound((float)(FixedOne * U));
	Job.V = SoftRound(((float)(Y0 - Top) * DV + V) * (float)FixedOne);
	Job.UMask = M.USize - 1; Job.VMask = M.VSize - 1; Job.VShift = M.UBits;
	Job.Dest = Dest; Job.StrideBytes = StrideBytes; Job.X0 = X0; Job.X1 = X1; Job.Y0 = Y0; Job.Y1 = Y1;
	Job.ClipX0 = 0; Job.ClipX1 = Target.Width;
	typedef void (*FBlit)(const FSoftScaledJob&, const FSoftSpanRows*);
	FBlit Blit;
	if (!(Flags & (SOFT_PF_Translucent | SOFT_PF_Modulated | SOFT_PF_Masked | (E227 ? SOFT_PF_AlphaBlend : 0))))
		Blit = Bits == 32 ? SoftBlitScaledTile32 : SoftBlitScaledTile16;
	else if (!Blended) Blit = Bits == 32 ? SoftBlitScaledMask32 : SoftBlitScaledMask16;
	else if (Flags & SOFT_PF_Translucent)
		Blit = Bits == 15 ? SoftBlitScaledTranslucent15 : Bits == 16 ? SoftBlitScaledTranslucent16 : Mmx ? SoftBlitScaledTranslucent32 : SoftBlitScaledTranslucent32NoMmx;
	else
		Blit = Bits == 15 ? SoftBlitScaledModulated15 : Bits == 16 ? SoftBlitScaledModulated16 : Mmx ? SoftBlitScaledModulated32 : SoftBlitScaledModulated32NoMmx;
	Blit(Job, Spans);
}
