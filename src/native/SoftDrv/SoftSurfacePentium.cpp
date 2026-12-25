/*=============================================================================
	SoftSurfacePentium.cpp: BSP surfaces on the original's plain (non-MMX, "Pentium") path.

	Ported from DrawComplexSurface's non-MMX branch (SoftDrv.dll 0x1000d250), InitColorTables (0x1000faa0), the span stubs (144 copies
	of one routine, 0x10006eb0 + 0xb0 per mip level and texture width), the light pass (0x10010400) and its sampler (0x100105c0), and
	the combiners (32-bit 0x10018d00 opaque, 0x10018db0 masked, 0x10018f50 / 0x10018e50 modulated without / with a light map,
	0x10019110 translucent, 0x10019020 fast translucent; 15/16-bit 0x100183f0 opaque, 0x100186a0 masked, 0x10018760 fast translucent,
	0x10018910 / 0x10018820 and 0x10018b80 / 0x10018a90 modulated (5-5-5 / 5-6-5), 0x100189d0 / 0x10018c40 translucent).

	A scanline is drawn in three passes over a line buffer of two words per pixel. The span stubs walk the texture and store each texel's
	colour, 6 bits per channel (R, G, B bytes). The light pass samples the light map every 8 pixels (four dithered taps) and fills in the
	pixels between by halving. The combiner turns light and colour into the pixel through per-light-level colour tables, which hold the
	frame's flash and brightness (InitColorTables). Fog maps are ignored on this path, as in the original. Tested against the original
	(tests/native/softdrv_surface_test.py).
=============================================================================*/

#include "SoftSurface.h"
#include "SoftDraw.h"
#include "SoftMath.h"
#include "SoftPixel.h"
#include <math.h>
#include <string.h>

using SoftMmx::FloatBits;

namespace
{
	enum { P_OPAQUE, P_MASKED, P_MODULATED, P_TRANSLUCENT, P_FAST };
	const uint32_t TRANSPARENT = 0xFFFFFFFFu;			// the palette's colour 0 on masked and translucent surfaces

	inline uint32_t Rotl(uint32_t V, uint32_t N) { N &= 31; return N ? (V << N | V >> (32 - N)) : V; }
	inline uint64_t Join(uint32_t Lo, uint32_t Hi) { return (uint64_t)Hi << 32 | Lo; }
	inline uint32_t BitsOf(int32_t Size) { uint32_t B = 0; while (B < 31 && (1 << B) < Size) B++; return B; }
	// The original's float-to-int helper for in-range values (0x10024d90): truncation.
	inline int32_t Trunc(float F) { return (int32_t)F; }
	inline uint32_t Min(uint32_t V, uint32_t M) { return V <= M ? V : M; }
}

// The colour tables (InitColorTables): per light level 0..127, 68 entries per channel (a 6-bit colour plus a dither offset of up to 3):
// green at 0, red at 0x44, blue at 0x88. Entry i of level L is (fog + (i + 1) x L x scale) >> 20 in 12.20 fixed point, clamped to
// the channel's range (15/16 bits: 5 bits, 6 for 5-6-5 green; red already in its place in the high byte of the pixel).
struct FSoftSurfaceRenderer::FPentiumTables
{
	int32_t Bits = 0;
	FSoftFlash Flash = {};
	uint8_t T[129][256] = {};		// one spare row: the masked combiners read past the last level for the transparent colour
	uint32_t Unlit = 0;				// the light of surfaces without a light map, in all three bytes

	void Build(const FSoftFlash& F, int32_t InBits)
	{
		Bits = InBits; Flash = F;
		memset(T, 0, sizeof T);
		const float B = F.Brightness;
		const int32_t U = SoftRound((B + 0.5f) * 63.f);
		Unlit = (uint32_t)(U < 0 ? 0 : (U < 0x7F ? U : 0x7F)) * 0x1010101u;
		const float K = (B + 0.5f) * 8.f * 6.1035156e-05f;
		int32_t Fog[3], Scale[3];		// R, G, B
		for (int c = 0; c < 3; c++)
		{
			Fog[c] = SoftRound(F.Fog255[c] * 1048576.f);
			Scale[c] = SoftRound(K * F.Scale255[c] * 1048576.f);
		}
		uint32_t Acc[3] = { 0, 0, 0 };
		for (int L = 0; L < 128; L++)
		{
			uint32_t V[3] = { (uint32_t)Fog[0], (uint32_t)Fog[1], (uint32_t)Fog[2] };
			for (int i = 0; i < 0x44; i++)
			{
				for (int c = 0; c < 3; c++) V[c] += Acc[c];
				const int32_t R = (int32_t)V[0], G = (int32_t)V[1], Bl = (int32_t)V[2];
				uint8_t& TR = T[L][0x44 + i]; uint8_t& TG = T[L][i]; uint8_t& TB = T[L][0x88 + i];
				if (Bits == 32)
				{
					TR = (R >> 20) < 0x100 ? (uint8_t)(R >> 20) : 0xFF;
					TG = (G >> 20) < 0x100 ? (uint8_t)(G >> 20) : 0xFF;
					TB = (Bl >> 20) < 0x100 ? (uint8_t)(Bl >> 20) : 0xFF;
				}
				else
				{
					TR = (uint8_t)(((R >> 23) < 0x20 ? (uint8_t)(R >> 23) : 0x1F) << (Bits == 15 ? 2 : 3));
					TG = Bits == 15 ? ((G >> 23) < 0x20 ? (uint8_t)(G >> 23) : 0x1F) : ((G >> 22) < 0x40 ? (uint8_t)(G >> 22) : 0x3F);
					TB = (Bl >> 23) < 0x20 ? (uint8_t)(Bl >> 23) : 0x1F;
				}
			}
			for (int c = 0; c < 3; c++) Acc[c] += (uint32_t)Scale[c];
		}
	}
	uint32_t R(uint32_t L, uint32_t C) const { return (&T[0][0])[(L << 8) + 0x44 + C]; }
	uint32_t G(uint32_t L, uint32_t C) const { return (&T[0][0])[(L << 8) + C]; }
	uint32_t B(uint32_t L, uint32_t C) const { return (&T[0][0])[(L << 8) + 0x88 + C]; }
};

FSoftSurfaceRenderer::~FSoftSurfaceRenderer() { delete PentiumTables; }

void FSoftSurfaceRenderer::DrawPentium(const FSoftTarget& Target, const FSoftSurface& S, FSetup& G)
{
	const FSoftSurfaceTexture& Tex = *S.Texture;
	const FSoftSurfaceTexture* LM = S.LightMap;
	const int32_t Bits = Target.ColorBits;
	const uint32_t Flags = S.PolyFlags;

	if (!PentiumTables) PentiumTables = new FPentiumTables;
	FPentiumTables& CT = *PentiumTables;
	if (CT.Bits != Bits || memcmp(&CT.Flash, &FlashState, sizeof FlashState)) CT.Build(FlashState, Bits);

	// The combiner (translucent before masked before modulated, unlike the MMX path).
	int Op = P_OPAQUE;
	if (Flags & SOFT_PF_Translucent) Op = FastTranslucency ? P_FAST : P_TRANSLUCENT;
	else if (Flags & SOFT_PF_Masked) Op = P_MASKED;
	else if (Flags & SOFT_PF_Modulated) Op = P_MODULATED;

	// The palette as 6-bit R, G, B bytes; colour 0 marks transparency on masked and translucent surfaces.
	uint32_t Pal[256];
	for (int i = 0; i < 256; i++)
	{
		const uint8_t* P = Tex.Palette + 4 * i;
		Pal[i] = (((uint32_t)(P[2] & 0xFC) * 0x100 + (P[1] & 0xFC)) * 0x40) + (P[0] >> 2);
	}
	if (Flags & (SOFT_PF_Masked | SOFT_PF_Translucent)) Pal[0] = TRANSPARENT;

	// Mip descriptors: how a stub turns the packed position into a texel index, and how a stream entry packs a position.
	struct FDesc { const uint8_t* Data; uint32_t Mask, VMask, RotV, ShiftU, UBits; bool Stub; };
	FDesc Desc[12];
	for (int i = 0; i < 12; i++)
	{
		const int m = i < Tex.NumMips - 1 ? i : Tex.NumMips - 1;
		const FSoftSurfaceMip& M = Tex.Mips[m];
		const uint32_t VSize = 1u << M.VBits;
		FDesc& D = Desc[i];
		D.Data = M.Data; D.UBits = M.UBits; D.VMask = VSize - 1;
		D.Mask = (0xFFFF0000u << ((16u - M.UBits) & 31)) | (VSize - 1);
		D.RotV = (uint32_t)(16 - m) & 31; D.ShiftU = (uint32_t)(16 - M.UBits - m) & 31;
		D.Stub = M.UBits < 12;			// the original has stubs for widths up to 2048
	}

	// Light map: packing of its positions (FUN_10010190) and the sampler's four taps.
	const float LSU = LM ? Tex.UScale / LM->UScale : 0.f, LSV = LM ? Tex.VScale / LM->VScale : 0.f;
	const float LSU8 = LSU * 0.125f, LSV8 = LSV * 0.125f;
	uint32_t LUBits = 0, LMask = 0, LV8Mask = 0, LShiftU = 0;
	uint64_t Taps[4] = {};
	const uint8_t* LData = NULL;
	if (LM)
	{
		LUBits = BitsOf(LM->USize);
		const uint32_t LVSize = (uint32_t)LM->VSize;
		LMask = (0xFFFF0000u << ((16u - LUBits) & 31)) | (LVSize - 1);
		LV8Mask = LVSize * 8 - 1;
		LShiftU = (0x13u - LUBits) & 31;
		LData = LM->Mips[0].Data;
		// Tap k at (A_k / 16, B_k / 16) texels; the table holds the steps from tap to tap (InitDrawSurf).
		static const int64_t TA[4] = { 2, 14, 6, 10 }, TB[4] = { 14, 6, 10, 2 };
		uint64_t T[4];
		for (int k = 0; k < 4; k++) T[k] = ((uint64_t)TA[k] << ((0x3C - LUBits) & 63)) + ((uint64_t)TB[k] << 28);
		for (int k = 0; k < 4; k++) Taps[k] = T[k] - T[(k + 3) & 3];
	}
	auto Sample = [&](uint64_t Pos) -> uint32_t
	{
		auto Tap = [&](uint64_t P) { uint32_t V; memcpy(&V, LData + 4 * (size_t)Rotl((uint32_t)(P >> 32) & LMask, LUBits), 4); return V; };
		const uint32_t A = Tap(Pos); Pos += Taps[1];
		const uint32_t B = Tap(Pos); Pos += Taps[2];
		const uint32_t C = Tap(Pos); Pos += Taps[3];
		const uint32_t D = Tap(Pos);
		return ((((A + B + 0x10101u) & 0xFEFEFEu) + ((C + D + 0x10101u) & 0xFEFEFEu)) >> 2) & 0x7F7F7Fu;
	};

	// The line buffer: two words per pixel (light, colour), with room for the light pass's overrun.
	const size_t LineWords = 2 * ((size_t)Target.Width + 64) + 64;
	if (PentiumLine.size() < LineWords) PentiumLine.resize(LineWords);
	uint32_t* Line = PentiumLine.data();
	auto LightAt = [&](int32_t X) -> uint32_t* { return (X >= 0 && (size_t)(2 * X + 1) < PentiumLine.size()) ? &Line[2 * X] : NULL; };
	auto SetLight = [&](int32_t X, uint32_t V) { if (uint32_t* P = LightAt(X)) P[0] = V; };
	if (!LM)
		for (int32_t x = 0; x < Target.Width; x++) Line[2 * x] = CT.Unlit;

	// Stream entries: a group is { mip + 1, header [x, -, position lo, hi, light lo, hi], segments [count, -, step lo, hi, light step
	// lo, hi]..., 0 }; a run's groups end with a 0 where the next group's mip would be.
	if (StreamBuf.size() < STREAM_WORDS + 16 * ((size_t)Target.Width + 16)) StreamBuf.resize(STREAM_WORDS + 16 * ((size_t)Target.Width + 16));
	auto MipOf = [&](float InvDepth) -> int32_t
	{
		const int32_t E = (int32_t)(FloatBits(InvDepth * G.MipScale) >> 23) - 0x85;
		return E < 0 ? 0 : (E > 11 ? 11 : E);
	};

	int32_t SubdivCount = 0, SubdivLength = 0;
	int32_t Row = S.Spans.StartY;
	float OX = G.OX, OY = G.OY, OZ = G.OZ;
	while (Row < S.Spans.EndY)
	{
		int32_t* P = StreamBuf.data();
		const int32_t FirstRow = Row;
		do
		{
			for (const FSoftSpan* Run = S.Spans.Index[Row - S.Spans.StartY]; Run; Run = Run->Next)
			{
				const int32_t X0 = Run->Start, X1 = Run->End, Len = X1 - X0;
				int32_t Mip;
				auto Header = [&](int32_t X, float U, float V)
				{
					const FDesc& D = Desc[Mip];
					*P++ = D.Stub ? Mip + 1 : 0;
					const uint32_t Lo = Rotl((uint32_t)SoftRound(V), D.RotV);
					P[0] = X; P[1] = 0; P[2] = (int32_t)Lo;
					P[3] = (int32_t)((((uint32_t)SoftRound(U) << D.ShiftU) & ~D.VMask) + (D.VMask & Lo));
					if (LM)
					{
						const uint32_t L = Rotl((uint32_t)SoftRound((V - G.LightV0) * LSV8), 0x13);
						P[4] = (int32_t)L; P[5] = (int32_t)((((uint32_t)SoftRound((U - G.LightU0) * LSU8) << LShiftU) & ~LV8Mask) + (LV8Mask & L));
					}
					P += 6;
				};
				auto Segment = [&](int32_t N, int32_t DU, int32_t DV, int32_t LU, int32_t LV)
				{
					const FDesc& D = Desc[Mip];
					const uint32_t Lo = Rotl((uint32_t)DV, D.RotV);
					P[0] = N; P[1] = 0; P[2] = (int32_t)Lo;
					P[3] = (int32_t)((((uint32_t)DU << D.ShiftU) & ~D.VMask) + (D.VMask & Lo));
					if (LM)
					{
						const uint32_t L = Rotl((uint32_t)LV, 0x13);
						P[4] = (int32_t)L; P[5] = (int32_t)((((uint32_t)LU << LShiftU) & ~LV8Mask) + (LV8Mask & L));
					}
					P += 6;
				};

				// The run's start and last pixel in texture space.
				const float FX0 = (float)X0;
				float D = FX0 * G.DX - OZ, A = FX0 * G.AX - OX, B = FX0 * G.BX - OY;
				float Inv = (float)(1.0 / (double)D);
				float U0 = Inv * A, V0 = Inv * B;
				const float U = U0 * G.FixU + G.OrgUF, V = V0 * G.FixV + G.OrgVF;
				const float FL = (float)((double)(float)X1 - 1.0);
				const float DL = FL * G.DX - OZ, InvL = (float)(1.0 / (double)DL);
				const float UL = (FL * G.AX - OX) * InvL, VL = (FL * G.BX - OY) * InvL;
				const float LenF = (float)X1 - (float)X0;
				Mip = MipOf(Inv);
				Header(X0, U, V);

				// Sub-span length, as on the MMX path.
				int32_t Seg = 0;
				bool Subdivide = false;
				if (SubdivCount > 0) { Seg = SubdivLength; SubdivCount--; Subdivide = true; }
				else if (G.MinRun < Len)
				{
					const float Diff = D - DL;
					if ((FloatBits(Diff) & 0x7FFFFFFFu) < 0x38D1B718u) Seg = G.MaxSeg;
					else
					{
						const float T = D <= DL ? (LenF * D) / (DL - D) : (LenF * DL) / Diff;
						const float Q = (float)(SqrtApprox(FloatBits(T * G.K1 + G.K2)) + G.K3);
						Seg = SoftRound(Q) & ~7;
						if (Seg < 16) Seg = 16;
						else if (G.MaxSeg < Seg) Seg = G.MaxSeg;
						else { SubdivCount = 16; SubdivLength = Seg; }
					}
					Subdivide = true;
				}

				int32_t X = X0;
				float Scale;
				if (Subdivide && Seg < Len)
				{
					const float R = Recip[Seg], FS = (float)Seg;
					const float SA = FS * G.AX, SB = FS * G.BX, SD = FS * G.DX;
					do
					{
						D = SD + D; Inv = 1.f / D;			// single precision inside the run (double at its ends)
						A = SA + A; const float U1 = Inv * A;
						B = SB + B; const float V1 = Inv * B;
						const float DU = (U1 - U0) * R * G.InvU, DV = (V1 - V0) * R * G.InvV;
						const int32_t NewMip = MipOf(Inv);
						Segment(Seg, SoftRound(DU), SoftRound(DV), LM ? SoftRound(DU * LSU) : 0, LM ? SoftRound(DV * LSV) : 0);
						U0 = U1; V0 = V1;
						X += Seg;
						if (NewMip != Mip)
						{
							*P++ = 0;
							Mip = NewMip;
							Header(X, U1 * G.FixU + G.OrgUF, V1 * G.FixV + G.OrgVF);
						}
					} while (X + Seg < X1);
					Scale = Recip[X1 - X];
				}
				else Scale = Recip[Len];

				// The last sub-span; its light step is truncated, not rounded (the original's float-to-int helper).
				const float DU = (UL - U0) * Scale * G.InvU, DV = (VL - V0) * Scale * G.InvV;
				Segment(X1 - X, SoftRound(DU), SoftRound(DV), LM ? Trunc(DU * LSU) : 0, LM ? Trunc(DV * LSV) : 0);
				*P++ = 0; *P++ = 0;
			}
			OX -= G.AY; OY -= G.BY; OZ -= G.DY;
			Row++;
		} while (Row < S.Spans.EndY && P < StreamBuf.data() + STREAM_WORDS);

		// Draw the scanlines [FirstRow, Row).
		const int32_t* Q = StreamBuf.data();
		for (int32_t Y = FirstRow; Y < Row; Y++)
		{
			uint8_t* Dest = Target.RowBytes(Y);
			for (const FSoftSpan* Run = S.Spans.Index[Y - S.Spans.StartY]; Run; Run = Run->Next)
			{
				for (;;)
				{
					const int32_t Code = *Q++;
					if (!Code) break;
					const FDesc& D = Desc[Code - 1];
					// The light pass (0x10010400).
					if (LM)
					{
						const int32_t* E = Q;
						uint64_t Pos = Join((uint32_t)E[4], (uint32_t)E[5]);
						uint32_t Prev = Sample(Pos);
						int32_t LX = E[0];
						for (E += 6; E[0]; E += 6)
						{
							uint64_t Step = Join((uint32_t)E[4], (uint32_t)E[5]);
							const int32_t End = E[0] + LX;
							for (; LX + 8 <= End; LX += 8)
							{
								Pos += Step;
								const uint32_t New = Sample(Pos);
								const uint32_t M = ((Prev + New) & 0xFEFEFEu) >> 1;
								const uint32_t L1 = ((Prev + M) & 0xFEFEFEu) >> 1, L3 = ((New + M) & 0xFEFEFEu) >> 1;
								SetLight(LX, Prev); SetLight(LX + 1, Prev); SetLight(LX + 2, L1); SetLight(LX + 3, L1);
								SetLight(LX + 4, M); SetLight(LX + 5, M); SetLight(LX + 6, L3); SetLight(LX + 7, L3);
								Prev = New;
							}
							if (LX < End)
							{
								Step = (uint64_t)((int64_t)Step >> 1);			// a short end: half steps, a sample per 4 pixels
								do
								{
									Pos += Step;
									const uint32_t New = Sample(Pos);
									const uint32_t M = ((New + Prev) >> 1) & 0x7F7F7Fu;
									SetLight(LX, Prev); SetLight(LX + 1, Prev); SetLight(LX + 2, M); SetLight(LX + 3, M);
									Prev = New;
									LX += 4;
								} while (LX < End);
							}
						}
					}
					// The span stub: the texels' colours.
					int32_t X = Q[0];
					uint64_t Pos = Join((uint32_t)Q[2], (uint32_t)Q[3]);
					Q += 6;
					for (; Q[0]; Q += 6)
					{
						const uint64_t Step = Join((uint32_t)Q[2], (uint32_t)Q[3]);
						for (int32_t n = Q[0]; n > 0; n--, X++)
						{
							const uint8_t Texel = D.Data[Rotl((uint32_t)(Pos >> 32) & D.Mask, D.UBits)];
							if (uint32_t* L = LightAt(X)) L[1] = Pal[Texel];
							Pos += Step;
						}
					}
					Q++;
				}

				// The combiner, over the run.
				const int32_t X0 = Run->Start, X1 = Run->End;
				auto Light = [&](int32_t X) -> uint32_t { const uint32_t* L = LightAt(X); return L ? L[0] : 0; };
				auto Color = [&](int32_t X) -> uint32_t { const uint32_t* L = LightAt(X); return L ? L[1] : 0; };
				auto Inside = [&](int32_t X) { return X >= 0 && X < Target.Width; };
				if (Bits == 32)
				{
					uint32_t* D32 = (uint32_t*)Dest;
					auto Pixel = [&](int32_t X) -> uint32_t
					{
						const uint32_t L = Light(X), C = Color(X);
						return CT.R(L >> 16 & 0xFF, C & 0xFF) << 16 | CT.G(L >> 8 & 0xFF, C >> 8 & 0xFF) << 8 | CT.B(L & 0xFF, C >> 16 & 0xFF);
					};
					int32_t X = X0;
					if (Op == P_FAST) X += (Y ^ X0) & 1;
					do		// the 32-bit combiners always draw their first pixel
					{
						const uint32_t L = Light(X), C = Color(X);
						uint8_t* Px = (uint8_t*)(D32 + X);
						if (!Inside(X)) {}
						else if (Op == P_OPAQUE) D32[X] = Pixel(X);
						else if (Op == P_FAST) { if ((C & 0xFF) != 0xFF) D32[X] = Pixel(X); }
						else if (Op == P_MASKED)
						{
							if ((C >> 16 & 0xFF) != 0xFF)
							{
								Px[0] = (uint8_t)CT.B(L & 0xFF, C >> 16 & 0xFF);
								Px[1] = (uint8_t)CT.G(L >> 8 & 0xFF, C >> 8 & 0xFF);
								Px[2] = (uint8_t)CT.R(L >> 16 & 0xFF, C & 0xFF);
							}
						}
						else if (Op == P_MODULATED)
						{
							const uint32_t KB = LM ? CT.B(L & 0xFF, C >> 16 & 0xFF) : (C >> 16 & 0xFF);
							const uint32_t KG = LM ? CT.G(L >> 8 & 0xFF, C >> 8 & 0xFF) : (C >> 8 & 0xFF);
							const uint32_t KR = LM ? CT.R(L >> 16 & 0xFF, C & 0xFF) : (C & 0xFF);
							Px[0] = (uint8_t)Min(KB * Px[0] >> 5, 0xFF);
							Px[1] = (uint8_t)Min(KG * Px[1] >> 5, 0xFF);
							Px[2] = (uint8_t)Min(KR * Px[2] >> 5, 0xFF);
						}
						else if ((C >> 16 & 0xFF) != 0xFF)		// translucent: a per-byte saturating add
						{
							const uint32_t Src = Pixel(X), Dst = D32[X], Sum = Src + Dst;
							const uint32_t Carry = (Sum ^ Src ^ Dst) & 0x1010100u;
							D32[X] = (Carry - (Carry >> 8)) | Sum;
						}
						X += Op == P_FAST ? 2 : 1;
					} while (X < X1);
					continue;
				}

				uint16_t* D16 = (uint16_t*)Dest;
				const bool Is565 = Bits == 16;
				// One pixel through the tables with dither offsets (g, b, r) added to the colour indices.
				auto Parts = [&](int32_t X, int Dg, int Db, int Dr, uint32_t& PG, uint32_t& PRB)
				{
					const uint32_t L = Light(X), C = Color(X);
					PG = CT.G(L >> 8 & 0xFF, (C >> 8 & 0xFF) + Dg) << 5;
					PRB = CT.R(L >> 16 & 0xFF, (C & 0xFF) + Dr) << 8 | CT.B(L & 0xFF, (C >> 16 & 0xFF) + Db);
				};
				if (Op == P_OPAQUE)
				{
					// Dither: (green, blue, red) index offsets by scanline and pixel parity.
					static const int Off[2][2][3] = { { { 1, 0, 0 }, { 0, 1, 2 } }, { { 0, 2, 3 }, { 2, 0, 1 } } };
					const int(*O)[3] = Off[Y & 1];
					auto Single = [&](int32_t X)
					{
						uint32_t PG, PRB; Parts(X, O[X & 1][0], O[X & 1][1], O[X & 1][2], PG, PRB);
						if (Inside(X)) D16[X] = (uint16_t)(PRB + PG);
					};
					const int32_t Last = X1 - 1;
					int32_t X = X0;
					if (X & 1) Single(X++);
					for (; X < Last; X += 2)
						for (int k = 0; k < 2; k++)
						{
							uint32_t PG, PRB; Parts(X + k, O[k][0], O[k][1], O[k][2], PG, PRB);
							if (Inside(X + k)) D16[X + k] = (uint16_t)(PG | PRB);
						}
					if (X == Last) Single(X);
					continue;
				}
				if (Op == P_MASKED || Op == P_FAST)
				{
					// Runs of a single pixel are not drawn.
					int32_t X = X0;
					if (Op == P_FAST) X += (Y ^ X0) & 1;
					if (X >= X1 - 1) continue;
					for (; X <= X1 - 1; X += Op == P_FAST ? 2 : 1)
					{
						if ((Color(X) & 0xFF) == 0xFF) continue;
						uint32_t PG, PRB; Parts(X, 0, 0, 0, PG, PRB);
						if (Inside(X)) D16[X] = (uint16_t)(PG + PRB);
					}
					continue;
				}
				int32_t X = X0;
				do
				{
					if (!Inside(X)) { X++; continue; }
					const uint32_t L = Light(X), C = Color(X), Dst = D16[X];
					const uint32_t TB = CT.B(L & 0xFF, C >> 16 & 0xFF), TG = CT.G(L >> 8 & 0xFF, C >> 8 & 0xFF), TR = CT.R(L >> 16 & 0xFF, C & 0xFF);
					if (Op == P_MODULATED)
					{
						// Screen channel x colour / 32 (with a light map: x the table entry), clamped. The 5-6-5 red shifts by 18, not 16 (kept).
						const uint32_t KB = LM ? TB : (C >> 16 & 0xFF), KG = LM ? TG : (C >> 8 & 0xFF), KR = LM ? TR : (C & 0xFF);
						const uint32_t Bc = Min((KB * (Dst & 0x1F)) >> 5, 0x1F);
						uint32_t Gc, Rc;
						if (Is565) { Gc = Min((KG * (Dst & 0x7E0)) >> 10, 0x3F); Rc = Min((KR * (Dst & 0xF800)) >> 18, 0x1F); }
						else { Gc = Min((KG * (Dst & 0x3E0)) >> 10, 0x1F); Rc = Min((KR * (Dst & 0x7C00)) >> (LM ? 17 : 15), 0x1F); }
						D16[X] = (uint16_t)((((Rc << (Is565 ? 6 : 5)) + Gc) << 5) + Bc);
					}
					else if ((C >> 16 & 0xFF) != 0xFF)		// translucent: a per-channel saturating add
					{
						const uint32_t Src = (((TR * 8) + TG) << 5) + TB, Sum = Dst + Src;
						const uint32_t Carry = (Dst ^ Sum ^ Src) & (Is565 ? 0x10820u : 0x8420u);
						D16[X] = (uint16_t)((Carry - (Carry >> 5)) | Sum);
					}
					X++;
				} while (X < X1);
			}
		}
	}
}
