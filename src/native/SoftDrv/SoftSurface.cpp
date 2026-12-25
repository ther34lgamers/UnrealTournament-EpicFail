/*=============================================================================
	SoftSurface.cpp: BSP surfaces (see SoftSurface.h).

	MMX arithmetic is reproduced with small helpers on 16-bit lanes (Mmx namespace); each keeps the instruction's name so the code can
	be read against the original's assembly.
=============================================================================*/

#include "SoftSurface.h"
#include "SoftMmx.h"
#include "SoftDraw.h"
#include "SoftMath.h"
#include "SoftPixel.h"
#include <math.h>
#include <string.h>

namespace
{
	using namespace SoftMmx;
	namespace Mmx = SoftMmx;

	enum { MARK_MIP = -1, MARK_RUN = -2, MARK_ROW = -3 };
	enum { LIGHT, LIGHT_FOG, FOGGED };		// light line kinds
}

/*-----------------------------------------------------------------------------
	Tables.
-----------------------------------------------------------------------------*/

const FSoftPaletteWords* FSoftPaletteWordsCache::Get(uint64_t Key, const uint8_t* Palette)
{
	FSoftPaletteWords*& P = Entries[Key];
	if (!P)
	{
		P = new FSoftPaletteWords;
		for (int i = 0; i < 256; i++)
		{
			const uint8_t* C = Palette + i * 4;
			P->W[i][0] = (int16_t)(C[2] << 7); P->W[i][1] = (int16_t)(C[1] << 7); P->W[i][2] = (int16_t)(C[0] << 7); P->W[i][3] = 0;
		}
	}
	return P;
}

FSoftSurfaceRenderer::FSoftSurfaceRenderer() : PaletteWords(NULL), StreamBuf(STREAM_WORDS), LightLine(4 * 4096)
{
	// InitDrawSurf: 65536 / n.
	Recip[0] = 0.f;
	for (int n = 1; n < 258; n++) Recip[n] = 65536.f / (float)n;
	// Light steps across a final block of n pixels: (next - this) * 2 * 32767 / (n - 1) / 65536.
	for (int n = 0; n < 16; n++) PartialWeight[n] = (int16_t)(n < 2 ? 0 : SoftRoundD(32767.0 / ((double)n - 1.0)));
	// The square-root table (FUN_100243c0): for each of the 256 mantissas m of [1,2): sqrt(m) with its exponent lowered by 64, times 2
	// (odd exponents) and times sqrt(2) (even exponents).
	uint32_t Bits = 0x3F800000u;
	for (int i = 0; i < 256; i++, Bits += 0x8000)
	{
		const uint32_t Root = FloatBits((float)sqrt((double)BitsFloat(Bits))) - 0x20000000u;
		SqrtTable[i] = FloatBits((float)(sqrt(2.0) * (double)BitsFloat(Root)));
		SqrtTable[256 + i] = FloatBits((float)((double)BitsFloat(Root) + (double)BitsFloat(Root)));
	}
	memset(FlashScaleWords, 0, sizeof FlashScaleWords); memset(FlashFogWords, 0, sizeof FlashFogWords); memset(UnlitLight, 0, sizeof UnlitLight);
}

// FUN_1000fa00: an approximate square root from the table (mantissa top bits and exponent parity) plus the halved exponent.
float FSoftSurfaceRenderer::SqrtApprox(uint32_t Bits) const
{
	return BitsFloat(SqrtTable[(Bits >> 15) & 0x1FF] + ((Bits & 0x7F000000u) >> 1));
}

// InitMMXFlashes: the per-frame light multiplier and offset.
void FSoftSurfaceRenderer::BeginFrame(const FSoftFlash& F)
{
	FlashState = F;
	const double K = (double)(F.Brightness + 0.5f) * 16383.0 * 0.0078125;		// in double precision, as the original
	for (int c = 0; c < 3; c++)			// lanes B, G, R
	{
		const uint32_t V = (uint32_t)SoftRoundD((double)F.Scale255[2 - c] * K);
		FlashScaleWords[c] = (int16_t)(V < 0x7FFF ? V : 0x7FFF);
		FlashFogWords[c] = (int16_t)(uint16_t)((uint32_t)(int32_t)F.Fog255[2 - c] << 4);
	}
	FlashScaleWords[3] = FlashFogWords[3] = 0;
	const float U = (F.Brightness + 0.5f) * 8064.f * 0.0078125f;
	for (int c = 0; c < 3; c++)			// R, G, B: the original fills this one in the other order
	{
		const int32_t V = SoftRound(U * F.Scale255[c]);
		UnlitLight[c] = (int16_t)(V < 0 ? 0 : (V < 0x7FFF ? V : 0x7FFF));
	}
	UnlitLight[3] = 0;
}

void FSoftSurfaceRenderer::SetupMips(const FSoftSurfaceTexture& Tex)
{
	for (int k = 0; k < 12; k++)
	{
		const int m = k < Tex.NumMips - 1 ? k : Tex.NumMips - 1;
		const FSoftSurfaceMip& M = Tex.Mips[m];
		FMipDesc& D = Mips[k];
		D.Data = M.Data;
		D.Shift = 0x20u - M.UBits;
		D.Mask = 0x3FFFFFFFu >> ((0x1Eu - M.VBits - M.UBits) & 0x1F);
		D.RotV = 0x24u - (uint32_t)m;
		D.RotU = 0x24u - M.UBits - (uint32_t)m;
		D.BumpX = Tex.BumpX[m]; D.BumpY = Tex.BumpY[m];
	}
}

/*-----------------------------------------------------------------------------
	Scanlines.
-----------------------------------------------------------------------------*/

// The light line: one bilinear light map sample per 8 pixels of every run, and one at the run's end.
//   LIGHT      (FUN_10017fd0, no fog map)   light x flash scale << 2; 4 words per sample
//   LIGHT_FOG  (FUN_10017dc0)               light x flash scale x (0x3F80 - fog alpha) << 4, then fog x flash scale + flash fog; 8 words
//   FOGGED     (FUN_10018200, translucent)   light x flash scale x (0x3F80 - fog), per channel, << 4; 4 words
// The fog map shares the light map's size and coordinates.
template <int Kind>
void FSoftSurfaceRenderer::LightSpans(const int32_t* P, const FSoftSurface& S)
{
	const FSoftSurfaceTexture& L = *S.LightMap;
	const uint8_t* Data = L.Mips[0].Data;
	const uint8_t* FogData = Kind != LIGHT ? S.FogMap->Mips[0].Data : NULL;
	const uint32_t MaskU = (uint32_t)(L.USize - 1), MaskV = (uint32_t)(L.VSize - 1), Pitch = (uint32_t)L.USize;
	const W4 Scale = *(const W4*)FlashScaleWords, FlashFog = *(const W4*)FlashFogWords, Full = Mmx::Splat(0x3F80);
	int16_t* Out = LightLine.data();
	auto Bilinear = [&](const uint8_t* T, W4 FU, W4 FV) -> W4
	{
		const W4 T00 = Mmx::Unpack(T), T01 = Mmx::Unpack(T + 4), T10 = Mmx::Unpack(T + Pitch * 4), T11 = Mmx::Unpack(T + Pitch * 4 + 4);
		const W4 Top = Mmx::paddw(Mmx::psllw(Mmx::pmulhw(Mmx::psubsw(T01, T00), FU), 1), T00);
		const W4 Bottom = Mmx::paddw(Mmx::psllw(Mmx::pmulhw(Mmx::psubsw(T11, T10), FU), 1), T10);
		return Mmx::paddw(Mmx::pmulhw(Mmx::psubsw(Bottom, Top), FV), Mmx::psrlw(Top, 1));
	};
	auto Sample = [&](Lanes C)
	{
		const uint32_t Index = ((C.Lo >> 16) & MaskU) + ((C.Hi >> 16) & MaskV) * Pitch;
		const W4 FU = Mmx::Splat((int16_t)((C.Lo & 0xFFFF) >> 1)), FV = Mmx::Splat((int16_t)((C.Hi & 0xFFFF) >> 1));
		const W4 Light = Mmx::pmulhw(Bilinear(Data + (size_t)Index * 4, FU, FV), Scale);
		if (Kind == LIGHT)
		{
			const W4 Out4 = Mmx::psllw(Light, 2);
			memcpy(Out, Out4.W, 8); Out += 4;
			return;
		}
		const W4 Fog = Bilinear(FogData + (size_t)Index * 4, FU, FV);
		const W4 Clear = Mmx::psubsw(Full, Fog);
		if (Kind == FOGGED)
		{
			const W4 Out4 = Mmx::psllw(Mmx::pmulhw(Light, Clear), 4);
			memcpy(Out, Out4.W, 8); Out += 4;
			return;
		}
		const W4 LightOut = Mmx::psllw(Mmx::pmulhw(Light, Mmx::Splat(Clear.W[3])), 4);
		const W4 FogOut = Mmx::paddw(Mmx::pmulhw(Fog, Scale), FlashFog);
		memcpy(Out, LightOut.W, 8); memcpy(Out + 4, FogOut.W, 8); Out += 8;
	};

	int32_t X = P[0];
	if (X < 0) return;
	for (;;)
	{
		Lanes C = { (uint32_t)P[4], (uint32_t)P[5] };		// a run start (or a new mip level): the light map position
		P += 6;
		int32_t Next;
		for (;;)
		{
			const Lanes Step = { (uint32_t)P[4], (uint32_t)P[5] };	// per 8 pixels
			const int32_t End = X + P[0];
			Next = P[6];
			P += 6;
			do { Sample(C); C = Add(C, Step); X += 8; } while (X < End);
			if (Next < 0) break;
		}
		P += 2;
		if (Next == MARK_MIP) continue;
		const Lanes EndPos = { (uint32_t)P[0], (uint32_t)P[1] };
		P += 2;
		Sample(EndPos);
		if (Next <= MARK_ROW) return;
		X = P[0];
	}
}

// How a lit texel reaches the screen, per surface mode. Lit = palette x light, in 16-bit lanes.
//   Opaque      (FUN_10017700, smoothed: FUN_10017230 / FUN_10016d60)   (Lit + Fog) >> 4
//               (with a fog map: FUN_10015940, smoothed FUN_10016320 / FUN_10015e00; masked FUN_100155f0, fast FUN_10016840;
//               Fog is then the fog line, interpolated like the light, instead of the flash fog)
//   Masked      (FUN_10016a20)   as Opaque; texel 0 is transparent
//   Translucent (FUN_10017c20)   screen + (Lit >> 4), saturated per byte; texel 0 is transparent
//   Modulated   (FUN_10016bd0)   (Lit x (screen << 7)) >> 16 >> 3   (with a fog map, FUN_10015780: + fog >> 4)
//   Fast        (FUN_10017a70)   as Masked, on every other pixel (the stream's runs start on the scanline's parity)
enum ESurfaceOp { OP_OPAQUE, OP_MASKED, OP_TRANSLUCENT, OP_MODULATED, OP_FAST };

template <int Op, bool Fogged>
static inline void PutSurfacePixel(uint32_t* D, W4 L, const W4& Pal, const W4& Fog)
{
	const W4 Lit = Mmx::pmulhw(L, Pal);
	if (Op == OP_TRANSLUCENT)
	{
		*D = Mmx::AddSat(Mmx::Pack(Mmx::psraw(Lit, 4)), *D);
	}
	else if (Op == OP_MODULATED)
	{
		const W4 Screen = Mmx::psrlw(Mmx::Unpack((const uint8_t*)D), 1);
		const W4 Out = Mmx::psrlw(Mmx::pmulhw(Lit, Screen), 3);
		*D = Mmx::Pack(Fogged ? Mmx::paddw(Out, Mmx::psraw(Fog, 4)) : Out);		// FUN_10015780 adds the fog
	}
	else *D = Mmx::Pack(Mmx::psraw(Mmx::paddw(Lit, Fog), 4));
}

// The scanline pass for one surface mode. The light line holds one sample per 8 pixels of every run and one at each run's end; the
// light is loaded at a segment's start and carried from block to block (each block steps towards the next sample). Smooth (opaque
// only) offsets the texture position of even and odd pixels of a block (the original's texture smoothing; of a short final block only
// the first 4 pixels of 4 to 7 are smoothed).
// Materials layer relief (Relief = true only): the light scaled by the texel's shade factor (1.0 = 16384), saturated per lane.
static inline W4 ReliefLight(const W4& L, int32_t Shade)
{
	W4 R;
	for (int c = 0; c < 4; c++) { const int32_t V = ((int32_t)L.W[c] * Shade) >> 14; R.W[c] = (int16_t)(V > 32767 ? 32767 : (V < -32768 ? -32768 : V)); }
	return R;
}

template <int Op, bool Fogged, bool Relief>
void FSoftSurfaceRenderer::CombineSpans(const int32_t*& P, uint32_t* Dest, const Lanes* Smooth)
{
	const int16_t* Light = LightLine.data();
	const int32_t Words = Fogged ? 8 : 4;				// per light sample: light, and fog when fogged
	const int32_t Stride = Op == OP_FAST ? 2 : 1;		// pixels per step
	// Which final block counts as short: fewer than 8 pixels, or also exactly 8 (this differs between the original's routines).
	const bool ShortAt8 = Fogged ? (Op == OP_MODULATED || Op == OP_FAST) : (Op != OP_OPAQUE);
	int32_t X = P[0];
	if (X < 0) { P += 4; return; }
	for (;;)
	{
		const FMipDesc& D = Mips[P[1]];
		Lanes T = { (uint32_t)P[2], (uint32_t)P[3] };
		P += 6;
		// The texel at a packed position: the high 32 bits of (Hi:Lo << 12), rotated right by 32 - UBits, masked.
		auto TexelIndex = [&](Lanes Pos) -> uint32_t
		{
			const uint32_t H = (Pos.Hi << 12) | (Pos.Lo >> 20);
			return (D.Shift ? (H >> D.Shift) | (H << (32 - D.Shift)) : H) & D.Mask;
		};
		const bool Bump = Relief && D.BumpX;
		int32_t Next;
		for (;;)
		{
			Lanes Step = { (uint32_t)P[2], (uint32_t)P[3] };
			if (Op == OP_FAST) Step = Add(Step, Step);
			const int32_t End = X + P[0];
			Next = P[6];
			P += 6;
			W4 L, F; memcpy(L.W, Light, 8);
			if (Fogged) memcpy(F.W, Light + 4, 8); else memcpy(F.W, FlashFogWords, 8);
			do
			{
				W4 Ln, Fn; memcpy(Ln.W, Light + Words, 8); if (Fogged) memcpy(Fn.W, Light + Words + 4, 8);
				Light += Words;
				W4 Delta = Mmx::psubsw(Ln, L), FogDelta = Fogged ? Mmx::psubsw(Fn, F) : Mmx::Splat(0);
				const int32_t Left = End - X;
				int32_t Limit = X + 8, Smoothed = Smooth ? 8 : 0;
				if (ShortAt8 ? Left <= 8 : Left < 8)
				{
					// A short block steps across its own length (fast: a step covers 2 pixels).
					auto Weigh = [&](W4 V) { const W4 Wt = Mmx::pmulhw(V, Mmx::Splat(PartialWeight[Left])); return Op == OP_FAST ? Mmx::psllw(Wt, 2) : Mmx::paddw(Wt, Wt); };
					Delta = Weigh(Delta); if (Fogged) FogDelta = Weigh(FogDelta);
					Limit = End; Smoothed = Smooth && Left >= 4 ? 4 : 0;
				}
				else
				{
					Delta = Mmx::psraw(Delta, Op == OP_FAST ? 2 : 3);
					if (Fogged) FogDelta = Mmx::psraw(FogDelta, Op == OP_FAST ? 2 : 3);
				}
				for (int32_t i = 0; X < Limit; i++, X += Stride)
				{
					const uint32_t Ix = TexelIndex(i < Smoothed ? Add(T, Smooth[i & 1]) : T);
					const uint8_t Tx = D.Data[Ix];
					if (Tx || Op == OP_OPAQUE || Op == OP_MODULATED)
					{
						if (Bump)
						{
							int32_t Shade = 16384 + ReliefX * D.BumpX[Ix] + ReliefY * D.BumpY[Ix];
							Shade = Shade < 6554 ? 6554 : (Shade > 26214 ? 26214 : Shade);
							PutSurfacePixel<Op, Fogged>(Dest + X, ReliefLight(L, Shade), *(const W4*)PaletteWords->W[Tx], F);
						}
						else PutSurfacePixel<Op, Fogged>(Dest + X, L, *(const W4*)PaletteWords->W[Tx], F);
					}
					L = Mmx::paddw(L, Delta);
					if (Fogged) F = Mmx::paddw(F, FogDelta);
					T = Add(T, Step);
				}
			} while (X < End);
			if (Next < 0) break;
		}
		P += 2;
		if (Next == MARK_MIP) continue;		// a new mip level: the run goes on
		P += 2; Light += Words;				// the run's end: its light map position and its light sample
		if (Next <= MARK_ROW) return;
		X = P[0];
	}
}

/*-----------------------------------------------------------------------------
	15/16-bit combiners (RenderSurfSpansMMX15 / MMX16 and their scanline routines: 5-5-5 FUN_100125f0 / 100122f0 opaque, 10011d40 /
	10011960 masked, 10012ad0 translucent, 10012130 modulated, 100128f0 fast; with a fog map 10011410 / 100110c0, 10010aa0 / 10010680,
	10010ed0, 10011760; 5-6-5 the same at 10014dc0 / 10014ab0, 10014500 / 10014120, 100152b0, 100148f0, 100150d0; 10013bc0 / 10013870,
	10013250 / 10012e20, 10013680, 10013f20).

	The colour is computed as at 32 bits, then reduced to 5-5-5 or 5-6-5. Opaque and masked pixels first get an ordered dither (added to
	the bytes, saturated) that depends on the scanline's and the pixel's parity. Opaque, masked and translucent routines walk a block as:
	an odd first pixel alone, then pairs of pixels, then an even last pixel alone; the lone first pixel has its own dither, and a block
	whose pairs are skipped entirely (one pixel after the odd one) advances the texture position by one step too many (kept). Opaque
	surfaces take the smoothing offsets on every pixel, by the pixel's own parity. Translucent and modulated routines read the screen
	pixel back; translucent ones add it to the colour as words for a lone pixel and as saturated bytes for a pair. Masked routines step
	the fog only on drawn pixels, and a pair whose first texel is transparent and second is not steps the light three times (kept).
-----------------------------------------------------------------------------*/

namespace
{
	// Dithers (bytes B, G, R, -) of the lone odd pixel, and of the even and odd pixel of a pair; [Bits == 16][scanline parity].
	const uint32_t DitherOdd[2][2]  = { { 0x01010203u, 0x06050607u }, { 0x02020102u, 0x06060306u } };
	const uint32_t DitherEven[2][2] = { { 0x04030405u, 0x00000000u }, { 0x04040204u, 0x00000000u } };
	const uint32_t DitherPair[2][2] = { { 0x01020302u, 0x05060607u }, { 0x02020202u, 0x06060306u } };
}

template <int Op, bool Fogged, int Bits>
void FSoftSurfaceRenderer::CombineSpans16(const int32_t*& P, uint16_t* Dest, const Lanes* Smooth, int32_t Parity)
{
	const int16_t* Light = LightLine.data();
	const int32_t Words = Fogged ? 8 : 4;
	const int32_t Stride = Op == OP_FAST ? 2 : 1;
	const bool ShortAt8 = Op == OP_FAST;
	const int Fmt = Bits == 16, Par = Parity & 1;
	int32_t X = P[0];
	if (X < 0) { P += 4; return; }
	for (;;)
	{
		const FMipDesc& D = Mips[P[1]];
		Lanes T = { (uint32_t)P[2], (uint32_t)P[3] };
		P += 6;
		auto Texel = [&](Lanes Pos) -> uint8_t
		{
			const uint32_t H = (Pos.Hi << 12) | (Pos.Lo >> 20);
			return D.Data[(D.Shift ? (H >> D.Shift) | (H << (32 - D.Shift)) : H) & D.Mask];
		};
		int32_t Next;
		for (;;)
		{
			Lanes Step = { (uint32_t)P[2], (uint32_t)P[3] };
			if (Op == OP_FAST) Step = Add(Step, Step);
			const int32_t End = X + P[0];
			Next = P[6];
			P += 6;
			W4 L, F; memcpy(L.W, Light, 8);
			if (Fogged) memcpy(F.W, Light + 4, 8); else memcpy(F.W, FlashFogWords, 8);
			do
			{
				W4 Ln, Fn; memcpy(Ln.W, Light + Words, 8); if (Fogged) memcpy(Fn.W, Light + Words + 4, 8);
				Light += Words;
				W4 Delta = Mmx::psubsw(Ln, L), FogDelta = Fogged ? Mmx::psubsw(Fn, F) : Mmx::Splat(0);
				const int32_t Left = End - X;
				int32_t Limit = X + 8;
				if (ShortAt8 ? Left <= 8 : Left < 8)
				{
					auto Weigh = [&](W4 V) { const W4 Wt = Mmx::pmulhw(V, Mmx::Splat(PartialWeight[Left])); return Op == OP_FAST ? Mmx::psllw(Wt, 2) : Mmx::paddw(Wt, Wt); };
					Delta = Weigh(Delta); if (Fogged) FogDelta = Weigh(FogDelta);
					Limit = End;
				}
				else
				{
					Delta = Mmx::psraw(Delta, Op == OP_FAST ? 2 : 3);
					if (Fogged) FogDelta = Mmx::psraw(FogDelta, Op == OP_FAST ? 2 : 3);
				}
				auto Advance = [&]() { L = Mmx::paddw(L, Delta); if (Fogged) F = Mmx::paddw(F, FogDelta); T = Add(T, Step); };

				if (Op == OP_MODULATED || Op == OP_FAST)
				{
					for (; X < Limit; X += Stride)
					{
						const uint8_t Tx = Texel(T);
						const W4 Lit = Mmx::pmulhw(L, *(const W4*)PaletteWords->W[Tx]);
						if (Op == OP_MODULATED)
						{
							// The original's fogged 5-6-5 routine (FUN_10013680) unpacks the screen as 5-5-5 (kept).
							const W4 Screen = Fogged ? SoftScreenLanes<15>(Dest[X], 10) : SoftScreenLanes<Bits>(Dest[X], 10);
							W4 Out = Mmx::psraw(Mmx::pmulhw(Lit, Screen), 3);
							if (Fogged) Out = Mmx::paddw(Out, Mmx::psraw(F, 4));
							Dest[X] = SoftPack16<Bits>(Mmx::Pack(Out));
						}
						else if (Tx) Dest[X] = SoftPack16<Bits>(Mmx::Pack(Mmx::psraw(Mmx::paddw(Lit, F), 4)));
						Advance();
					}
					continue;
				}

				// Opaque, masked, translucent: one pixel with the given dither (Pair: as half of a pair). Returns whether it was drawn.
				auto Pixel = [&](int32_t x, uint32_t Dither, bool Pair) -> bool
				{
					const uint8_t Tx = Texel(Op == OP_OPAQUE && Smooth ? Add(T, Smooth[x & 1]) : T);
					const W4 Lit = Mmx::pmulhw(L, *(const W4*)PaletteWords->W[Tx]);
					bool Drawn = true;
					if (Op == OP_TRANSLUCENT)
					{
						const uint32_t C = Pair ? Mmx::AddSat(Mmx::Pack(Mmx::psraw(Lit, 4)), SoftScreenBytes<Bits>(Dest[x]))
						                        : Mmx::Pack(Mmx::psraw(Mmx::paddw(Lit, SoftScreenLanes<Bits>(Dest[x], 7)), 4));
						Dest[x] = SoftPack16<Bits>(C);
					}
					else if (Op == OP_OPAQUE || Tx)
						Dest[x] = SoftPack16<Bits>(Mmx::AddSat(Mmx::Pack(Mmx::psraw(Mmx::paddw(Lit, F), 4)), Dither));
					else Drawn = false;
					// Masked surfaces step their fog only on drawn pixels.
					L = Mmx::paddw(L, Delta); if (Fogged && Drawn) F = Mmx::paddw(F, FogDelta); T = Add(T, Step);
					return Drawn;
				};
				const int32_t Last = Limit - 1;
				if (X & 1) { Pixel(X, DitherOdd[Fmt][Par], false); X++; }
				if (X == Last) { Pixel(X, DitherEven[Fmt][Par], false); X++; T = Add(T, Step); }		// the extra step
				else if (X < Last)
				{
					for (; X < Last; X += 2)
					{
						const bool First = Pixel(X, DitherEven[Fmt][Par], true);
						const bool Second = Pixel(X + 1, First ? DitherPair[Fmt][Par] : DitherOdd[Fmt][Par], true);
						if (!First && Second) L = Mmx::paddw(L, Delta);		// a transparent pixel, then a drawn one: one light step more (kept)
					}
					if (X == Last) { Pixel(X, DitherEven[Fmt][Par], false); X++; }
				}
			} while (X < End);
			if (Next < 0) break;
		}
		P += 2;
		if (Next == MARK_MIP) continue;
		P += 2; Light += Words;
		if (Next <= MARK_ROW) return;
		X = P[0];
	}
}

// One scanline at 15/16 bits: the light pass and the combiner RenderSurfSpansMMX15 / MMX16 choose.
template <int Bits>
void FSoftSurfaceRenderer::CombineRow16(int32_t Mode, bool Lit, bool FogMap, const int32_t*& Q, const FSoftSurface& S, uint16_t* Dest, int32_t Row)
{
	const Lanes* Offsets = SmoothOffsets[Row & 1];		// zero when not smoothing
	if (Lit && FogMap)
	{
		if (Mode == OP_TRANSLUCENT) { LightSpans<FOGGED>(Q, S); CombineSpans16<OP_TRANSLUCENT, false, Bits>(Q, Dest, NULL, Row); return; }
		LightSpans<LIGHT_FOG>(Q, S);
		switch (Mode)
		{
			case OP_OPAQUE: CombineSpans16<OP_OPAQUE, true, Bits>(Q, Dest, Offsets, Row); break;
			case OP_MASKED: CombineSpans16<OP_MASKED, true, Bits>(Q, Dest, NULL, Row); break;
			case OP_MODULATED: CombineSpans16<OP_MODULATED, true, Bits>(Q, Dest, NULL, Row); break;
			default: CombineSpans16<OP_FAST, true, Bits>(Q, Dest, NULL, Row); break;
		}
		return;
	}
	if (Lit) LightSpans<LIGHT>(Q, S);
	switch (Mode)
	{
		case OP_OPAQUE: CombineSpans16<OP_OPAQUE, false, Bits>(Q, Dest, Offsets, Row); break;
		case OP_MASKED: CombineSpans16<OP_MASKED, false, Bits>(Q, Dest, NULL, Row); break;
		case OP_TRANSLUCENT: CombineSpans16<OP_TRANSLUCENT, false, Bits>(Q, Dest, NULL, Row); break;
		case OP_MODULATED: CombineSpans16<OP_MODULATED, false, Bits>(Q, Dest, NULL, Row); break;
		default: CombineSpans16<OP_FAST, false, Bits>(Q, Dest, NULL, Row); break;
	}
}

/*-----------------------------------------------------------------------------
	DrawComplexSurface.
-----------------------------------------------------------------------------*/

// The editor's selection hatching (the end of DrawComplexSurface): on every other scanline, from an even one, a pixel every 8 (offset
// by 4 on alternate hatched scanlines) in a fixed colour. The original takes the span rows from the buffer's first row on, even when it
// rounds the first scanline up (kept). Its MMX fast translucency has moved odd run starts in the span buffer by then (the port leaves
// the engine's buffer alone and moves them here).
void FSoftSurfaceRenderer::DrawSelection(const FSoftTarget& Target, const FSoftSurface& S)
{
	const int32_t Bits = Target.ColorBits;
	const uint32_t Mark = Bits == 32 ? 0x7FFFu : Bits == 16 ? 0x3FFu : 0x1FFu;
	int32_t I = 0;
	for (int32_t Y = (S.Spans.StartY + 1) & ~1; Y < S.Spans.EndY; Y += 2, I += 2)
	{
		if (Y < 0 || Y >= Target.Height || I >= S.Spans.EndY - S.Spans.StartY) continue;
		const int32_t Shift = (Y & 2) * 2, RunRow = S.Spans.StartY + I;
		const bool Moved = Mmx && (S.PolyFlags & SOFT_PF_Translucent) && FastTranslucency;
		for (const FSoftSpan* Run = S.Spans.Index[I]; Run; Run = Run->Next)
		{
			int32_t Start = Run->Start;
			if (Moved && ((RunRow ^ Start) & 1) && Start + 1 < Run->End) Start++;
			for (int32_t X = ((Start + 7 + Shift) & ~7) - Shift; X < Run->End; X += 8)
			{
				if (X < 0 || X >= Target.Width) continue;
				if (Bits == 32) Target.Row32(Y)[X] = Mark; else Target.Row16(Y)[X] = (uint16_t)Mark;
			}
		}
	}
}

void FSoftSurfaceRenderer::DrawSurface(const FSoftTarget& Target, const FSoftSurfaceView& View, const FSoftSurface& S)
{
	const FSoftSurfaceTexture& Tex = *S.Texture;

	// Room for one more scanline after the stream's limit (the original checks the limit between scanlines; a scanline of 1-pixel runs
	// takes 16 words per run, a long run 14 words per sub-span and mip change), and for a light line of such a scanline.
	const size_t RowWords = 16 * ((size_t)View.FrameX + 16);
	if (StreamBuf.size() < STREAM_WORDS + RowWords) StreamBuf.resize(STREAM_WORDS + RowWords);
	if (LightLine.size() < 2 * RowWords) LightLine.resize(2 * RowWords);

	if (S.PolyFlags & 0x40000000u)
	{
		// A flat-coloured surface: the free spans in FlatColor (R, G, B, A bytes).
		const uint32_t Pixel = SoftPixel(S.FlatColor, Target.ColorBits);
		for (int32_t y = S.Spans.StartY; y < S.Spans.EndY; y++)
			for (const FSoftSpan* Run = S.Spans.Index[y - S.Spans.StartY]; Run; Run = Run->Next)
				for (int32_t x = Run->Start; x < Run->End; x++)
				{
					if (Target.ColorBits == 32) Target.Row32(y)[x] = Pixel;
					else Target.Row16(y)[x] = (uint16_t)Pixel;
				}
		return;
	}
	// The surface mode (the original's this+0xd8), the last matching flag winning.
	int Mode = OP_OPAQUE;
	const bool Fast = (S.PolyFlags & SOFT_PF_Translucent) && FastTranslucency;
	if (S.PolyFlags & SOFT_PF_Masked) Mode = OP_MASKED;
	if (S.PolyFlags & SOFT_PF_Modulated) Mode = OP_MODULATED;
	if (S.PolyFlags & SOFT_PF_Translucent) Mode = OP_TRANSLUCENT;
	if (Fast) Mode = OP_FAST;
	const float* MC = S.MapCoords;
	const float *MO = MC, *MX = MC + 3, *MY = MC + 6, *MZ = MC + 9;

	PaletteWords = Palettes.Get(Tex.PaletteKey, Tex.Palette);
	SetupMips(Tex);

	// Texture units to 16.16 fixed point.
	const float InvU = 1.f / Tex.UScale, InvV = 1.f / Tex.VScale;
	const float FixU = InvU * 65536.f, FixV = InvV * 65536.f;

	const bool E227 = Target.Engine == SOFT_ENGINE_227;
	// Light map placement relative to the texture.
	const FSoftSurfaceTexture* LM = S.LightMap;
	float LightU0 = 0.f, LightV0 = 0.f, LightScaleU = 0.f, LightScaleV = 0.f, LightStepU = 0.f, LightStepV = 0.f;
	if (LM)
	{
		// (227 keeps the light map's origin as a whole number: each step is truncated.)
		auto Origin = [E227](float F) { return E227 ? (float)SoftTrunc(F) : F; };
		LightU0 = Origin((LM->Pan[0] - Tex.Pan[0]) * FixU);
		LightV0 = Origin((LM->Pan[1] - Tex.Pan[1]) * FixV);
		LightScaleU = Tex.UScale / LM->UScale; LightStepU = LightScaleU * 8.f;
		LightScaleV = Tex.VScale / LM->VScale; LightStepV = LightScaleV * 8.f;
		if (!Mmx)
		{
			// The Pentium light pass samples four taps around the position; the origin is moved back by the first tap's offset less
			// 2/16 texel (2/16 in U, 14/16 in V).
			LightU0 = Origin(LightU0 - (float)(2 - 2) * (FixU * 0.0625f) * LM->UScale);
			LightV0 = Origin(LightV0 - (float)(14 - 2) * (FixV * 0.0625f) * LM->VScale);
		}
	}

	// The texture origin: the camera position in texture space, less the texture's pan (469e: wrapped into one tile of the texture, which
	// keeps the 16.16 coordinates in range far from the map's origin; 227 does not wrap).
	const float Neg[3] = { -MO[0], -MO[1], -MO[2] };
	float OrgU = (Neg[0] * MX[0] + Neg[1] * MX[1]) + Neg[2] * MX[2];
	float OrgV = (Neg[0] * MY[0] + Neg[1] * MY[1]) + Neg[2] * MY[2];
	const float OrgW = (Neg[0] * MZ[0] + Neg[1] * MZ[1]) + Neg[2] * MZ[2];
	OrgU -= Tex.Pan[0]; OrgV -= Tex.Pan[1];
	const float PlaneDist = OrgW - Tex.Pan[2];
	if (!E227 && (float)Tex.USize < fabsf(OrgU))
	{
		const float Tile = (float)Tex.USize * Tex.UScale, Wrap = (float)(int32_t)(OrgU / Tile) * Tile;
		OrgU -= Wrap;
		if (LM) LightU0 = LightU0 - Wrap * FixU;
	}
	if (!E227 && (float)Tex.VSize < fabsf(OrgV))
	{
		const float Tile = (float)Tex.VSize * Tex.VScale, Wrap = (float)(int32_t)(OrgV / Tile) * Tile;
		OrgV -= Wrap;
		if (LM) LightV0 = LightV0 - Wrap * FixV;
	}

	// The origin in 16.16 fixed point.
	const float OrgUF = OrgU * FixU, OrgVF = OrgV * FixV;

	// Screen to texture: the transposed coordinate system of (Proj, X, Y, Z / -PlaneDist). Per pixel x of a row, U = A/D, V = B/D with
	// A = AX*x - OX, B = BX*x - OY, D = DX*x - OZ; the row origin steps by (AY, BY, DY) per scanline.
	const float ProjOrg[3] = { View.Proj[0], (float)S.Spans.StartY + View.Proj[1], View.Proj[2] };
	const float InvDist = 1.f / -PlaneDist;
	const float ZS[3] = { InvDist * MZ[0], InvDist * MZ[1], InvDist * MZ[2] };
	auto Dot = [](const float* A, const float* B) { return (A[0] * B[0] + A[1] * B[1]) + A[2] * B[2]; };
	float OX = -Dot(ProjOrg, MX), OY = -Dot(ProjOrg, MY), OZ = -Dot(ProjOrg, ZS);
	const float AX = MX[0], BX = MY[0], DX = ZS[0];
	const float AY = MX[1], BY = MY[1], DY = ZS[1];

	// Mip selection: the scale of a texel on screen at depth 1, from the texture axes and the plane's distance.
	const float Facing = 120.f / ((MO[1] * MZ[1] + MZ[0] * MO[0]) + MO[2] * MZ[2]);
	const float Detail = (DetailBias + 1.f) * 60.f;
	const float LenX = (MX[0] * MX[0] + MX[1] * MX[1]) + MX[2] * MX[2], LenY = (MY[0] * MY[0] + MY[1] * MY[1]) + MY[2] * MY[2];
	const float AxisLen = (LenY + LenX) * (Facing * Facing + 1.f);
	const float Root = (float)SqrtApprox(FloatBits(AxisLen)) * Detail;
	float MipScale = Root * View.FovAngle * 0.011111111f * InvU;
	if (View.FrameX < 401) MipScale *= 0.67f;
	auto MipOf = [&](float InvDepth) -> int32_t
	{
		const int32_t E = (int32_t)(FloatBits(InvDepth * MipScale) >> 23) - 0x85;
		return E < 0 ? 0 : (E > 11 ? 11 : E);
	};

	// Sub-span length: from the depth gradient across a run (constants depend on the frame width).
	const float K1 = 632.f / (float)View.FrameX, K3 = K1 * 0.5f, K2 = K1 * K1 * 0.25f;
	const int32_t MaxSeg = ((View.FrameX >> 1) < 0x101 ? (View.FrameX >> 1) : 0x100) & ~7;
	const int32_t MinRun = (View.FrameX > 799 ? 8 : 0) + 16;
	if (!Mmx)
	{
		FSetup Setup = { FixU, FixV, InvU, InvV, OrgUF, OrgVF, LightU0, LightV0, OX, OY, OZ, AX, BX, DX, AY, BY, DY, MipScale, K1, K2, K3, MaxSeg, MinRun };
		DrawPentium(Target, S, Setup);
		return;
	}
	// Texture smoothing (the device's HighResTextureSmooth / LowResTextureSmooth): offsets of the texture position for even and odd
	// pixels on even and odd scanlines (FUN_1000fa30), from the top mip's width. PF_NoSmooth surfaces get zero offsets.
	const bool Smooth = (LowResSmooth && View.FrameX <= 400) || (HighResSmooth && View.FrameX > 400);
	memset(SmoothOffsets, 0, sizeof SmoothOffsets);
	if (Smooth && Mode == OP_OPAQUE && !(S.PolyFlags & SOFT_PF_NoSmooth))
	{
		const uint32_t Shift = (uint32_t)(0x10 - Tex.Mips[0].UBits) & 31;
		SmoothOffsets[1][0].Lo = 0xFFF80000u; SmoothOffsets[1][0].Hi = (uint32_t)(-4) << Shift;	// odd scanlines
		SmoothOffsets[1][1].Lo = 0;           SmoothOffsets[1][1].Hi = (uint32_t)(-8) << Shift;
		SmoothOffsets[0][0].Lo = 0x40000u;    SmoothOffsets[0][0].Hi = 0;							// even scanlines
		SmoothOffsets[0][1].Lo = 0xFFFC0000u; SmoothOffsets[0][1].Hi = (uint32_t)4 << Shift;
	}

	// Without a light map, the light line holds the frame's flash light (modulated surfaces: a neutral 0x3F00).
	if (!LM)
	{
		const int16_t Neutral[4] = { 0x3F00, 0x3F00, 0x3F00, 0x3F00 };
		const int16_t* Fill = Mode == OP_MODULATED ? Neutral : UnlitLight;
		for (size_t i = 0; i + 4 <= LightLine.size(); i += 4) memcpy(&LightLine[i], Fill, 8);
	}

	// Generate the stream for as many scanlines as it holds, draw them, repeat. A computed sub-span length is reused for 16 runs.
	int32_t SubdivCount = 0, SubdivLength = 0;
	int32_t Row = S.Spans.StartY;
	while (Row < S.Spans.EndY)
	{
		int32_t* P = StreamBuf.data();
		const int32_t FirstRow = Row;
		do
		{
			const FSoftSpan* Run = S.Spans.Index[Row - S.Spans.StartY];
			int32_t* const RowStart = P;
			for (; Run; Run = Run->Next)
			{
				// Fast translucency draws every other pixel: a run starts on the scanline's parity (the original moves the span's start).
				int32_t X0 = Run->Start;
				const int32_t X1 = Run->End;
				if (Fast && ((Row ^ X0) & 1)) { if (++X0 >= X1) continue; }
				const int32_t Len = X1 - X0;
				// Texture position at the run's start.
				const float FX0 = (float)X0;
				float D = DX * FX0 - OZ, A = AX * FX0 - OX, B = BX * FX0 - OY;
				float Inv = (float)(1.0 / (double)D);
				float U0 = Inv * A, V0 = Inv * B;
				float U = U0 * FixU + OrgUF, V = V0 * FixV + OrgVF;
				// ... and at its last pixel.
				const float FL = (float)((double)(float)X1 - 1.0);
				const float DL = FL * DX - OZ, InvL = (float)(1.0 / (double)DL);
				const float UL = (FL * AX - OX) * InvL, VL = (FL * BX - OY) * InvL;
				int32_t Mip = MipOf(Inv);
				auto Start = [&](int32_t X, float U, float V)
				{
					P[0] = X; P[1] = Mip;
					P[2] = (int32_t)Rotl((uint32_t)SoftRound(V), Mips[Mip].RotV);
					P[3] = (int32_t)Rotl((uint32_t)SoftRound(U), Mips[Mip].RotU);
					if (LM) { P[4] = SoftRound(LightScaleU * (U - LightU0)); P[5] = SoftRound(LightScaleV * (V - LightV0)); }
					P += 6;
				};
				auto Segment = [&](int32_t N, float DU, float DV)
				{
					P[0] = N;
					P[2] = (int32_t)Rotl((uint32_t)SoftRound(DV), Mips[Mip].RotV);
					P[3] = (int32_t)Rotl((uint32_t)SoftRound(DU), Mips[Mip].RotU);
					if (LM) { P[4] = SoftRound(DU * LightStepU); P[5] = SoftRound(DV * LightStepV); }
					P += 6;
				};
				Start(X0, U, V);

				// Sub-span length.
				int32_t Seg = 0;
				bool Subdivide = false;
				if (SubdivCount < 1)
				{
					if (MinRun < Len)
					{
						const float Diff = D - DL;
						if ((FloatBits(Diff) & 0x7FFFFFFFu) < 0x38D1B718u) Seg = MaxSeg;
						else
						{
							const float LenF = (float)X1 - (float)X0;
							const float T = D <= DL ? (LenF * D) / (DL - D) : (LenF * DL) / Diff;
							const float Q = (float)(SqrtApprox(FloatBits(T * K1 + K2)) + K3);
							Seg = SoftRound(Q) & ~7;
							if (Seg < 16) Seg = 16;
							else if (MaxSeg < Seg) Seg = MaxSeg;
							else { SubdivCount = 16; SubdivLength = Seg; }
						}
						Subdivide = true;
					}
				}
				else { Seg = SubdivLength; SubdivCount--; Subdivide = true; }

				int32_t X = X0;
				float Scale;
				if (Subdivide && Seg < Len)
				{
					const float R = Recip[Seg], FS = (float)Seg;
					const float SA = FS * AX, SB = FS * BX, SD = FS * DX;
					do
					{
						D = SD + D; Inv = (float)(1.0 / (double)D);
						A = SA + A; B = SB + B;
						const float U1 = Inv * A, V1 = Inv * B;
						const float DU = (U1 - U0) * R * InvU, DV = (V1 - V0) * R * InvV;
						const int32_t NewMip = MipOf(Inv);
						Segment(Seg, DU, DV);
						U0 = U1; V0 = V1;
						X += Seg;
						if (NewMip != Mip)
						{
							P[0] = MARK_MIP; P += 2;
							Mip = NewMip;
							Start(X, U1 * FixU + OrgUF, V1 * FixV + OrgVF);
						}
					} while (Seg + X < X1);
					Scale = Recip[X1 - X];
				}
				else Scale = Recip[Len];

				// The last sub-span, the run-end marker and the light map position at the run's last pixel.
				Segment(X1 - X, (UL - U0) * Scale * InvU, (VL - V0) * Scale * InvV);
				P[0] = MARK_RUN; P += 2;
				P[0] = SoftRound(((UL * FixU + OrgUF) - LightU0) * LightScaleU);
				P[1] = SoftRound(((VL * FixV + OrgVF) - LightV0) * LightScaleV);
				P += 2;
			}
			if (P == RowStart) { P[0] = MARK_ROW; P += 4; }		// no run drawn on this scanline
			P[-4] = MARK_ROW;
			OX -= AY; OY -= BY; OZ -= DY;
			Row++;
		} while (Row < S.Spans.EndY && P < StreamBuf.data() + STREAM_WORDS);

		// Draw the scanlines [FirstRow, Row). Unlit surfaces always take the smoothing combiners (with zero offsets when not smoothing).
		const int32_t* Q = StreamBuf.data();
		const bool Rel = S.Relief && LM != NULL;		// materials layer relief (32-bit MMX path; see FSoftSurface)
		ReliefX = S.ReliefX; ReliefY = S.ReliefY;
		for (int32_t R = FirstRow; R < Row; R++)
		{
			if (Target.ColorBits != 32)
			{
				if (Target.ColorBits == 16) CombineRow16<16>(Mode, LM != NULL, S.FogMap != NULL, Q, S, Target.Row16(R), R);
				else CombineRow16<15>(Mode, LM != NULL, S.FogMap != NULL, Q, S, Target.Row16(R), R);
				continue;
			}
			uint32_t* Dest = Target.Row32(R);
			const Lanes* Offsets = (Smooth || !LM) ? SmoothOffsets[R & 1] : NULL;
			if (LM && S.FogMap)
			{
				// With a fog map (RenderSurfSpansMMX32's fog branch). Translucent surfaces fold the fog into the light.
				if (Mode == OP_TRANSLUCENT) { LightSpans<FOGGED>(Q, S); CombineSpans<OP_TRANSLUCENT, false>(Q, Dest, NULL); continue; }
				LightSpans<LIGHT_FOG>(Q, S);
				switch (Mode)
				{
					case OP_OPAQUE:
					{
						// The fogged smoothing routines (FUN_10016320 / FUN_10015e00) take the two offsets in the other order.
						Lanes Swapped[2] = {};
						if (Smooth) { Swapped[0] = Offsets[1]; Swapped[1] = Offsets[0]; }
						if (Rel) CombineSpans<OP_OPAQUE, true, true>(Q, Dest, Smooth ? Swapped : NULL);
						else CombineSpans<OP_OPAQUE, true>(Q, Dest, Smooth ? Swapped : NULL);
						break;
					}
					case OP_MASKED: if (Rel) CombineSpans<OP_MASKED, true, true>(Q, Dest, NULL); else CombineSpans<OP_MASKED, true>(Q, Dest, NULL); break;
					case OP_MODULATED: CombineSpans<OP_MODULATED, true>(Q, Dest, NULL); break;
					default: CombineSpans<OP_FAST, true>(Q, Dest, NULL); break;
				}
				continue;
			}
			if (LM) LightSpans<LIGHT>(Q, S);
			switch (Mode)
			{
				case OP_OPAQUE: if (Rel) CombineSpans<OP_OPAQUE, false, true>(Q, Dest, Offsets); else CombineSpans<OP_OPAQUE, false>(Q, Dest, Offsets); break;
				case OP_MASKED: if (Rel) CombineSpans<OP_MASKED, false, true>(Q, Dest, NULL); else CombineSpans<OP_MASKED, false>(Q, Dest, NULL); break;
				case OP_TRANSLUCENT: CombineSpans<OP_TRANSLUCENT, false>(Q, Dest, NULL); break;
				case OP_MODULATED: CombineSpans<OP_MODULATED, false>(Q, Dest, NULL); break;
				default: CombineSpans<OP_FAST, false>(Q, Dest, NULL); break;
			}
		}
	}
}
