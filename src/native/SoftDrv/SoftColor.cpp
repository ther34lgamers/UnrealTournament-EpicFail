/*=============================================================================
	SoftColor.cpp: tiles with a true colour texture (see SoftColor.h).
=============================================================================*/

#include "SoftColor.h"
#include "SoftMath.h"
#include "SoftPixel.h"

namespace
{
	// The texel through the tile's colour: one table per channel, or none when the colour leaves the texture as it is.
	struct FTint { bool Identity; uint8_t R[256], G[256], B[256]; };

	inline uint32_t Tinted(uint32_t T, const FTint& C)
	{
		return (uint32_t)C.R[T >> 16 & 0xFF] << 16 | (uint32_t)C.G[T >> 8 & 0xFF] << 8 | C.B[T & 0xFF];
	}

	template <int Bits> struct TPixel { typedef uint16_t Type; static inline Type Pack(uint32_t C) { return SoftPack16<Bits>(C); } static inline uint32_t Unpack(Type P) { return SoftScreenBytes<Bits>(P); } };
	template <> struct TPixel<32> { typedef uint32_t Type; static inline Type Pack(uint32_t C) { return C & 0xFFFFFF; } static inline uint32_t Unpack(Type P) { return P & 0xFFFFFF; } };

	enum EMode { MODE_Opaque, MODE_Masked, MODE_Add, MODE_Modulate };

	inline uint32_t Add(uint32_t A, uint32_t B)
	{
		const uint32_t RB = (A & 0xFF00FF) + (B & 0xFF00FF), G = (A & 0xFF00) + (B & 0xFF00);
		const uint32_t CRB = RB & 0x1000100, CG = G & 0x10000;
		return ((RB | (CRB - (CRB >> 8))) & 0xFF00FF) | ((G | (CG - (CG >> 8))) & 0xFF00);
	}
	inline uint32_t Channel(uint32_t A, uint32_t B, int Shift)
	{
		const uint32_t P = (A >> Shift & 0xFF) * (B >> Shift & 0xFF) >> 7;
		return (P < 255 ? P : 255) << Shift;
	}

	struct FRows
	{
		const FSoftColorTexture* Tex;
		const FTint* Tint;
		int32_t U, V, DU, DV;			// 14.18
		int32_t X0, X1, Y0, Y1, Width;
		uint8_t* Dest; int32_t StrideBytes;
	};

	template <int Bits, int Mode, bool Tint>
	inline void Run(const FRows& R, const uint32_t* Row, typename TPixel<Bits>::Type* Dest, int32_t From, int32_t To)
	{
		typedef TPixel<Bits> P;
		const uint32_t UMask = R.Tex->USize - 1, DU = (uint32_t)R.DU;
		uint32_t Pos = (uint32_t)R.U + (uint32_t)(From - R.X0) * DU;
		for (int32_t x = From; x < To; x++, Pos += DU)
		{
			const uint32_t T = Row[(uint32_t)((int32_t)Pos >> 18) & UMask];
			if (Mode == MODE_Masked && !(T & 0x80000000u)) continue;
			const uint32_t C = Tint ? Tinted(T, *R.Tint) : T & 0xFFFFFF;
			if (Mode == MODE_Add) Dest[x] = P::Pack(Add(P::Unpack(Dest[x]), C));
			else if (Mode == MODE_Modulate)
			{
				const uint32_t S = P::Unpack(Dest[x]);
				Dest[x] = P::Pack(Channel(S, C, 0) | Channel(S, C, 8) | Channel(S, C, 16));
			}
			else Dest[x] = P::Pack(C);
		}
	}

	template <int Bits, int Mode, bool Tint>
	void Rows(const FRows& R, const FSoftSpanRows* Spans)
	{
		const uint32_t VMask = R.Tex->VSize - 1;
		for (int32_t y = R.Y0; y < R.Y1; y++)
		{
			const uint32_t V = (uint32_t)R.V + (uint32_t)(y - R.Y0) * (uint32_t)R.DV;
			const uint32_t* Row = R.Tex->Texels + (size_t)((uint32_t)((int32_t)V >> 18) & VMask) * R.Tex->Pitch;
			typename TPixel<Bits>::Type* Dest = (typename TPixel<Bits>::Type*)(R.Dest + (int64_t)(y - R.Y0) * R.StrideBytes);
			if (!Spans)
			{
				const int32_t From = R.X0 > 0 ? R.X0 : 0, To = R.X1 < R.Width ? R.X1 : R.Width;
				Run<Bits, Mode, Tint>(R, Row, Dest, From, To);
				continue;
			}
			for (const FSoftSpan* S = Spans->Index[y - Spans->StartY]; S; S = S->Next)
			{
				const int32_t From = R.X0 > S->Start ? R.X0 : S->Start, To = R.X1 < S->End ? R.X1 : S->End;
				Run<Bits, Mode, Tint>(R, Row, Dest, From, To);
			}
		}
	}

	template <int Bits, int Mode> void Pick(const FRows& R, const FSoftSpanRows* Spans)
	{
		if (Mode == MODE_Modulate || R.Tint->Identity) Rows<Bits, Mode, false>(R, Spans); else Rows<Bits, Mode, true>(R, Spans);
	}
	template <int Bits> void Pick(EMode Mode, const FRows& R, const FSoftSpanRows* Spans)
	{
		switch (Mode)
		{
		case MODE_Masked: Pick<Bits, MODE_Masked>(R, Spans); break;
		case MODE_Add: Pick<Bits, MODE_Add>(R, Spans); break;
		case MODE_Modulate: Pick<Bits, MODE_Modulate>(R, Spans); break;
		default: Pick<Bits, MODE_Opaque>(R, Spans); break;
		}
	}
}

void SoftDrawColorTile(const FSoftTarget& Target, const FSoftLighting& Light, const FSoftColorTexture& Tex, const FSoftTile& Tile,
                       const FSoftSpanRows* Spans)
{
	// (as SoftDrawTile for 227; unlike there the texture's origin moves with a clamped edge)
	if (!Tex.Texels || Tex.USize < 1 || Tex.VSize < 1 || (Tex.USize & (Tex.USize - 1)) || (Tex.VSize & (Tex.VSize - 1)) || Tex.Pitch < Tex.USize) return;
	if (!(Tile.XL > 0.f) || !(Tile.YL > 0.f)) return;
	const int32_t Left = SoftRound(Tile.X), Right = SoftRound(Tile.X + Tile.XL), Top = SoftRound(Tile.Y), Bottom = SoftRound(Tile.Y + Tile.YL);
	int32_t Y0 = Spans ? Spans->StartY : 0, Y1 = Spans ? Spans->EndY : Target.Height;
	if (Y0 < 0) Y0 = 0;
	if (Y1 > Target.Height) Y1 = Target.Height;
	if (Top > Y0) Y0 = Top;
	if (Bottom < Y1) Y1 = Bottom;
	const int32_t X0 = Left > 0 ? Left : 0, X1 = Right < Target.Width ? Right : Target.Width;
	if (X1 - X0 < 1 || Y1 - Y0 < 1) return;

	float U = Tile.U, V = Tile.V, UL = Tile.UL, VL = Tile.VL;
	if (Tex.UScale != 1.f || Tex.VScale != 1.f)
	{
		const float IU = 1.f / Tex.UScale, IV = 1.f / Tex.VScale;
		U *= IU; UL *= IU; V *= IV; VL *= IV;
	}
	const float DU = UL / Tile.XL, DV = VL / Tile.YL, One = (float)(1 << 18);

	float Scale[3], Offset[3];
	SoftTileColor(Light, Tile, Scale, Offset);
	FTint Tint; Tint.Identity = true;
	for (int i = 0; i < 3; i++) if (Scale[i] != 1.f || Offset[i] != 0.f) Tint.Identity = false;
	if (!Tint.Identity)
	{
		uint8_t* const Table[3] = { Tint.R, Tint.G, Tint.B };
		for (int i = 0; i < 3; i++)
			for (int c = 0; c < 256; c++)
			{
				const int32_t S = SoftRound((float)c * Scale[i] + Offset[i]);
				Table[i][c] = (uint8_t)(S < 0 ? 0 : S < 255 ? S : 255);
			}
	}

	FRows R;
	R.Tex = &Tex; R.Tint = &Tint;
	R.DU = SoftRound(One * DU); R.DV = SoftRound(One * DV);
	// (the texel under the pixel's centre)
	R.U = SoftRound(((float)(X0 - Left) * DU + U) * One) + R.DU / 2; R.V = SoftRound(((float)(Y0 - Top) * DV + V) * One) + R.DV / 2;
	R.X0 = X0; R.X1 = X1; R.Y0 = Y0; R.Y1 = Y1; R.Width = Target.Width;
	R.Dest = Target.RowBytes(Y0); R.StrideBytes = Target.StridePixels * Target.BytesPerPixel();

	const uint32_t F = Tile.PolyFlags;
	const EMode Mode = (F & SOFT_PF_Translucent) ? MODE_Add : (F & SOFT_PF_Modulated) ? MODE_Modulate
		: (F & (SOFT_PF_Masked | SOFT_PF_AlphaBlend | SOFT_PF_Highlighted)) ? MODE_Masked : MODE_Opaque;
	if (Target.ColorBits == 32) Pick<32>(Mode, R, Spans);
	else if (Target.ColorBits == 16) Pick<16>(Mode, R, Spans);
	else Pick<15>(Mode, R, Spans);
}
