/*=============================================================================
	SoftTile.cpp: 32-bit colour 2D blitters (see SoftTile.h).

	The original has three code paths per blitter (a fast path for a tile that lies inside its texture, a wrapping path, and a span
	path); they all compute the same pixels, so one structure serves: visit the free runs of each row, and fill each run from the
	texture row with wrapping.
=============================================================================*/

#include "SoftTile.h"
#include "SoftMmx.h"

namespace
{
	// How a run of texels reaches the screen.
	struct TileOp  { typedef uint32_t Pixel; static inline void Put(uint32_t* Dst, uint8_t Texel, const uint32_t* Pal) { *Dst = Pal[Texel]; } };
	struct MaskOp  { typedef uint32_t Pixel; static inline void Put(uint32_t* Dst, uint8_t Texel, const uint32_t* Pal) { if (Texel) *Dst = Pal[Texel]; } };
	// 15/16-bit pixels: the palette holds the pixel in its low 16 bits.
	struct TileOp16 { typedef uint16_t Pixel; static inline void Put(uint16_t* Dst, uint8_t Texel, const uint32_t* Pal) { *Dst = (uint16_t)Pal[Texel]; } };
	struct MaskOp16 { typedef uint16_t Pixel; static inline void Put(uint16_t* Dst, uint8_t Texel, const uint32_t* Pal) { if (Texel) *Dst = (uint16_t)Pal[Texel]; } };
	// BlitAlpha15 / BlitAlpha16: each channel of the 5-5-5 or 5-6-5 pixel times (256 - a) / 256 (the original keeps fewer bits of some
	// channels), plus the palette entry; a channel that overflows into the bit above it is saturated.
	struct Alpha15Op
	{
		typedef uint16_t Pixel;
		static inline void Put(uint16_t* Dst, uint8_t Texel, const uint32_t* Pal)
		{
			if (!Texel) return;
			const uint32_t D = *Dst, K = 256u - Texel;
			const uint32_t Sum = ((D & 0x7C00) * K >> 8 & 0x7800) + ((D & 0x3E0) * K >> 8 & 0x3C0) + ((D & 0x1F) * K >> 8 & 0x1E) + Pal[Texel];
			const uint32_t Carry = Sum & 0x8420;
			*Dst = (uint16_t)(Carry ? (Sum | (uint16_t)((uint16_t)Carry - (uint16_t)(Carry >> 5))) : Sum);
		}
	};
	struct Alpha16Op
	{
		typedef uint16_t Pixel;
		static inline void Put(uint16_t* Dst, uint8_t Texel, const uint32_t* Pal)
		{
			if (!Texel) return;
			const uint32_t D = *Dst, K = 256u - Texel;
			uint32_t Sum = ((D & 0xF800) * K >> 8 & 0xF000) + ((D & 0x7E0) * K >> 8 & 0x7C0) + ((D & 0x1F) * K >> 8 & 0x1F) + Pal[Texel];
			const uint32_t Carry = Sum & 0x10820;
			if (Carry) Sum |= Carry - (Carry >> 5);
			*Dst = (uint16_t)Sum;
		}
	};
	struct AlphaOp
	{
		typedef uint32_t Pixel;
		// dest * (256 - a) / 256 + palette, per channel, saturated; the top byte of the destination stays.
		static inline void Put(uint32_t* Dst, uint8_t Texel, const uint32_t* Pal)
		{
			using namespace SoftMmx;
			if (!Texel) return;
			const uint32_t D = *Dst;
			const W4 Kept = psrlw(pmullw(Bytes(D), Splat((int16_t)(256 - Texel))), 8);
			*Dst = (D & 0xFF000000u) | (Pack(paddw(Kept, Bytes(Pal[Texel]))) & 0x00FFFFFFu);
		}
	};

	// Draw the pixels [From,To) of one row; Row is the texture row (already wrapped and shifted), Col the texture column of X0.
	template <class Op>
	inline void BlitRun(const FSoftTileJob& J, const uint8_t* TexRow, typename Op::Pixel* DstRow, int32_t From, int32_t To)
	{
		uint32_t Col = (uint32_t)(J.U + (From - J.X0)) & J.UMask;
		for (int32_t x = From; x < To; x++)
		{
			Op::Put(DstRow + x, TexRow[Col], J.Palette);
			Col = (Col + 1) & J.UMask;
		}
	}

	template <class Op>
	void Blit(const FSoftTileJob& J, const FSoftSpanRows* Spans)
	{
		const int32_t Rows = J.Y1 - J.Y0;
		for (int32_t r = 0; r < Rows; r++)
		{
			const uint8_t* TexRow = J.Texels + ((((uint32_t)(J.V + r)) & J.VMask) << J.VShift);
			typename Op::Pixel* DstRow = (typename Op::Pixel*)(J.Dest + (int64_t)r * J.StrideBytes);
			if (!Spans)
			{
				const int32_t From = J.ClipX0 > J.X0 ? J.ClipX0 : J.X0, To = J.ClipX1 < J.X1 ? J.ClipX1 : J.X1;
				if (From < To) BlitRun<Op>(J, TexRow, DstRow, From, To);
				continue;
			}
			for (const FSoftSpan* S = Spans->Index[J.Y0 + r - Spans->StartY]; S; S = S->Next)
			{
				const int32_t From = S->Start > J.X0 ? S->Start : J.X0, To = S->End < J.X1 ? S->End : J.X1;
				if (From < To) BlitRun<Op>(J, TexRow, DstRow, From, To);
			}
		}
	}
}

void SoftClear32(uint32_t* Dest, int32_t StridePixels, int32_t Width, int32_t Height, uint32_t Color)
{
	for (int32_t y = 0; y < Height; y++, Dest += StridePixels)
		for (int32_t x = 0; x < Width; x++)
			Dest[x] = Color;
}

void SoftBlitTile32(const FSoftTileJob& Job, const FSoftSpanRows* Spans)  { Blit<TileOp>(Job, Spans); }
void SoftBlitMask32(const FSoftTileJob& Job, const FSoftSpanRows* Spans)  { Blit<MaskOp>(Job, Spans); }
void SoftBlitAlpha32(const FSoftTileJob& Job, const FSoftSpanRows* Spans) { Blit<AlphaOp>(Job, Spans); }

void SoftClear16(uint16_t* Dest, int32_t StridePixels, int32_t Width, int32_t Height, uint16_t Color, bool Mmx)
{
	for (int32_t y = 0; y < Height; y++, Dest += StridePixels)
	{
		// The original's MMX fill aligns each row to 8 bytes first; for a row 2 bytes past an 8-byte boundary it fills the 3 leading
		// pixels and then (a slip in its loop) leaves the rest of the row alone. Kept, keyed on the row's real address.
		int32_t Count = Width;
		if (Mmx && ((uintptr_t)Dest & 6) == 2 && Width > 3) Count = 3;
		for (int32_t x = 0; x < Count; x++)
			Dest[x] = Color;
	}
}

void SoftBlitTile16(const FSoftTileJob& Job, const FSoftSpanRows* Spans)  { Blit<TileOp16>(Job, Spans); }
void SoftBlitMask16(const FSoftTileJob& Job, const FSoftSpanRows* Spans)  { Blit<MaskOp16>(Job, Spans); }
void SoftBlitAlpha15(const FSoftTileJob& Job, const FSoftSpanRows* Spans) { Blit<Alpha15Op>(Job, Spans); }
void SoftBlitAlpha16(const FSoftTileJob& Job, const FSoftSpanRows* Spans) { Blit<Alpha16Op>(Job, Spans); }

/*-----------------------------------------------------------------------------
	Scaled tiles.
-----------------------------------------------------------------------------*/

namespace
{
	struct ScaledOpaqueOp { typedef uint32_t Pixel; static inline void Put(uint32_t* D, uint8_t T, const uint32_t* P) { *D = P[T]; } };
	struct ScaledMaskOp   { typedef uint32_t Pixel; static inline void Put(uint32_t* D, uint8_t T, const uint32_t* P) { if (T) *D = P[T]; } };
	struct ScaledAddOp { typedef uint32_t Pixel; static inline void Put(uint32_t* D, uint8_t T, const uint32_t* P) { if (T) *D = SoftMmx::AddSat(*D, P[T]); } };

	// 15/16-bit translucent (0x1001d3b0, 0x1001d760): the destination loses the top bit of each channel, the palette (format 0x2d) was
	// built without them, so a channel's sum overflows into the cleared bit, which then saturates that channel.
	template <uint32_t KEEP, uint32_t CARRY>
	struct ScaledAdd1516Op
	{
		typedef uint16_t Pixel;
		static inline void Put(uint16_t* D, uint8_t T, const uint32_t* P)
		{
			if (!T) return;
			const uint32_t Sum = P[T] + (*D & KEEP), Carry = Sum & CARRY;
			*D = (uint16_t)(Carry ? Sum | (Carry - (Carry >> 5)) : Sum);
		}
	};
	typedef ScaledAdd1516Op<0x7BDF, 0x8420> ScaledAdd15Op;
	typedef ScaledAdd1516Op<0xF7DF, 0x10820> ScaledAdd16Op;

	// 15/16-bit modulated (0x1001d1f0, 0x1001d5a0): per channel, the top 5 bits of the palette colour (0x00RRGGBB, format 0x2f) and
	// of the destination index a 32 x 32 product table.
	struct ScaledMod15Op
	{
		typedef uint16_t Pixel;
		static inline void Put(uint16_t* D, uint8_t T, const uint32_t* P)
		{
			const uint32_t* M = SoftModulateTable(15);
			const uint32_t C = P[T], X = *D;
			*D = (uint16_t)((M[(C >> 6 & 0x3E0) + (X >> 5 & 0x1F)] & 0x3E0) + (M[(C >> 14 & 0x3E0) + (X >> 10 & 0x1F)] & 0x7C00)
			              + (M[(X & 0x1F) + (C & 0xF8) * 4] & 0x1F));
		}
	};
	struct ScaledMod16Op
	{
		typedef uint16_t Pixel;
		static inline void Put(uint16_t* D, uint8_t T, const uint32_t* P)
		{
			const uint32_t* M = SoftModulateTable(16);
			const uint32_t C = P[T], X = *D;
			*D = (uint16_t)((M[(C >> 6 & 0x3E0) + (X >> 6 & 0x1F)] & 0x7E0) + (M[(C >> 14 & 0x3E0) + (X >> 11)] & 0xF800)
			              + (M[(X & 0x1F) + (C & 0xF8) * 4] & 0x1F));
		}
	};

	// 32-bit without MMX. Translucent (0x1001e1a0): as the 15/16-bit one, with 8-bit channels (the carry of red stays in the top byte).
	struct ScaledAdd32NoMmxOp
	{
		typedef uint32_t Pixel;
		static inline void Put(uint32_t* D, uint8_t T, const uint32_t* P)
		{
			if (!T) return;
			const uint32_t Sum = P[T] + (*D & 0xFEFEFF), Carry = Sum & 0x1010100;
			*D = Carry ? Sum | (Carry - (Carry >> 8)) : Sum;
		}
	};
	// Modulated (0x1001db00): the top 4 bits of the palette channel and the top 6 of the destination's index the product table.
	struct ScaledMod32NoMmxOp
	{
		typedef uint32_t Pixel;
		static inline void Put(uint32_t* D, uint8_t T, const uint32_t* P)
		{
			const uint32_t* M = SoftModulateTable(32);
			const uint32_t C = P[T], X = *D;
			*D = (M[(C >> 14 & 0x3C0) + (X >> 18 & 0x3F)] & 0xFF0000) + (M[(C >> 6 & 0x3C0) + (X >> 10 & 0x3F)] & 0xFF00)
			   + (M[(X >> 2 & 0x3F) + (C & 0xF0) * 4] & 0xFF);
		}
	};

	struct ScaledModulateOp
	{
		typedef uint32_t Pixel;
		// dest * palette / 128 per byte, saturated (the products fit 16 bits unsigned; the shift is logical).
		static inline void Put(uint32_t* D, uint8_t T, const uint32_t* P)
		{
			using namespace SoftMmx;
			*D = Pack(psrlw(pmullw(Bytes(*D), Bytes(P[T])), 7));
		}
	};

	template <class Op>
	inline void ScaledRun(const FSoftScaledJob& J, const uint8_t* TexRow, typename Op::Pixel* DstRow, int32_t From, int32_t To)
	{
		// Pixel x reads column ((U + (x - X0) * DU) >> 18) & UMask, as the original's per-tile column table does.
		uint32_t Pos = (uint32_t)J.U + (uint32_t)(From - J.X0) * (uint32_t)J.DU;
		for (int32_t x = From; x < To; x++, Pos += (uint32_t)J.DU)
			Op::Put(DstRow + x, TexRow[((int32_t)Pos >> 18) & J.UMask], J.Palette);
	}

	template <class Op>
	void BlitScaled(const FSoftScaledJob& J, const FSoftSpanRows* Spans)
	{
		uint32_t V = (uint32_t)J.V;
		for (int32_t y = J.Y0; y < J.Y1; y++, V += (uint32_t)J.DV)
		{
			const uint8_t* TexRow = J.Texels + ((uint32_t)((int32_t)V >> 18) & J.VMask) * (1u << J.VShift);
			typename Op::Pixel* DstRow = (typename Op::Pixel*)(J.Dest + (int64_t)(y - J.Y0) * J.StrideBytes);
			if (!Spans)
			{
				const int32_t From = J.ClipX0 > J.X0 ? J.ClipX0 : J.X0, To = J.ClipX1 < J.X1 ? J.ClipX1 : J.X1;
				if (From < To) ScaledRun<Op>(J, TexRow, DstRow, From, To);
				continue;
			}
			for (const FSoftSpan* S = Spans->Index[y - Spans->StartY]; S; S = S->Next)
			{
				const int32_t From = S->Start > J.X0 ? S->Start : J.X0, To = S->End < J.X1 ? S->End : J.X1;
				if (From < To) ScaledRun<Op>(J, TexRow, DstRow, From, To);
			}
		}
	}
}

void SoftBlitScaledTile32(const FSoftScaledJob& J, const FSoftSpanRows* S)        { BlitScaled<ScaledOpaqueOp>(J, S); }
void SoftBlitScaledMask32(const FSoftScaledJob& J, const FSoftSpanRows* S)        { BlitScaled<ScaledMaskOp>(J, S); }
void SoftBlitScaledTranslucent32(const FSoftScaledJob& J, const FSoftSpanRows* S) { BlitScaled<ScaledAddOp>(J, S); }
void SoftBlitScaledModulated32(const FSoftScaledJob& J, const FSoftSpanRows* S)   { BlitScaled<ScaledModulateOp>(J, S); }
void SoftBlitScaledTranslucent32NoMmx(const FSoftScaledJob& J, const FSoftSpanRows* S) { BlitScaled<ScaledAdd32NoMmxOp>(J, S); }
void SoftBlitScaledModulated32NoMmx(const FSoftScaledJob& J, const FSoftSpanRows* S)   { BlitScaled<ScaledMod32NoMmxOp>(J, S); }
void SoftBlitScaledTile16(const FSoftScaledJob& J, const FSoftSpanRows* S)        { BlitScaled<TileOp16>(J, S); }
void SoftBlitScaledMask16(const FSoftScaledJob& J, const FSoftSpanRows* S)        { BlitScaled<MaskOp16>(J, S); }
void SoftBlitScaledTranslucent15(const FSoftScaledJob& J, const FSoftSpanRows* S) { BlitScaled<ScaledAdd15Op>(J, S); }
void SoftBlitScaledTranslucent16(const FSoftScaledJob& J, const FSoftSpanRows* S) { BlitScaled<ScaledAdd16Op>(J, S); }
void SoftBlitScaledModulated15(const FSoftScaledJob& J, const FSoftSpanRows* S)   { BlitScaled<ScaledMod15Op>(J, S); }
void SoftBlitScaledModulated16(const FSoftScaledJob& J, const FSoftSpanRows* S)   { BlitScaled<ScaledMod16Op>(J, S); }

// DrawTile's product tables (0x10068890), entry (a << 5 | b) for two 5-bit channels (32-bit: a 4-bit and a 6-bit one, see below).
const uint32_t* SoftModulateTable(int ColorBits)
{
	struct FTables
	{
		uint32_t T15[1024], T16[1024], T32[1024];
		FTables()
		{
			for (uint32_t i = 0; i < 1024; i++)
			{
				const uint32_t P = (i & 0x3E0) * (i & 0x1F);
				const uint32_t V5 = (P >> 9) < 32 ? (P >> 9) : 31, V6 = (P >> 8) < 64 ? (P >> 8) : 63;
				T15[i] = (V5 << 5 | V5) << 5 | V5;
				T16[i] = (V5 << 6 | V6) << 5 | V5;
				// 32-bit (non-MMX): a 4-bit and a 6-bit channel value, the product / 128 saturated, in all three bytes.
				const uint32_t Q = (i & 0x3C0) * (i & 0x3F) >> 7;
				T32[i] = (Q < 256 ? Q : 255) * 0x10101u;
			}
		}
	};
	static const FTables Tables;
	return ColorBits == 15 ? Tables.T15 : ColorBits == 16 ? Tables.T16 : Tables.T32;
}
