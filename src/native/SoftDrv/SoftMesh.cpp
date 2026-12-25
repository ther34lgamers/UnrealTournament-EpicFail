/*=============================================================================
	SoftMesh.cpp: Gouraud polygons (see SoftMesh.h).
=============================================================================*/

#include "SoftMesh.h"
#include "SoftMath.h"
#include "SoftPixel.h"
#include <math.h>
#include <string.h>

using namespace SoftMmx;

namespace
{
	enum { OP_OPAQUE, OP_TRANSLUCENT, OP_MODULATED, OP_MASKED };

	// The float magic-number conversion the original uses for light and fog: the bits of (x + 768.0) (or + 1536.0) hold x in fixed
	// point in the low bits (2^-14, 2^-13 per unit).
	inline uint32_t Magic(float X, float Bias) { return FloatBits(X + Bias); }
	// Three channels (R, G, B) packed as the original packs them: lanes B, G from the low 16 bits of their magic values, lanes R and 3
	// from the whole magic value of R.
	inline W4 PackRGB(uint32_t R, uint32_t G, uint32_t B)
	{
		const uint32_t Lo = (G << 16) + (B & 0xFFFF);
		W4 Out; Out.W[0] = (int16_t)(Lo & 0xFFFF); Out.W[1] = (int16_t)(Lo >> 16); Out.W[2] = (int16_t)(R & 0xFFFF); Out.W[3] = (int16_t)(R >> 16);
		return Out;
	}
	inline float MinF(float A, float B) { return B <= A ? B : A; }		// FUN_10005110
	inline int32_t Exponent(float F) { return (int32_t)(((FloatBits(F) & 0x7FFFFFFFu) + 0x600000u) >> 23); }

	const float LIGHT_BIAS = 768.f, FOG_BIAS = 1536.f;
}

/*-----------------------------------------------------------------------------
	Scanlines (InnerGouraudMMX32, InnerGouraudMMX15 0x10001eb0, InnerGouraudMMX16 0x10002a40).
-----------------------------------------------------------------------------*/

// How a texel reaches the screen: Lit = palette x light.
//   Opaque       (Lit + Fog) >> 5
//   Translucent  screen + (Lit >> 5), saturated per byte (15/16 bits: (Lit + (screen << 8)) >> 5, as words); texel 0 is transparent
//   Modulated    (palette x (screen << 7)) >> 16 >> 5 (no light; 15/16 bits: palette x (screen << 8) >> 16 >> 3); texel 0 is
//                transparent on a run's last pixel only
//   Masked       as Opaque; texel 0 is transparent
// At 15/16 bits the 8-bit result is then cut to 5-5-5 or 5-6-5 (no dither) and the screen pixel is read back as 5-bit channels.
template <int Op, int Bits>
void FSoftMeshRenderer::Scanlines(const FSoftTarget& Target, int32_t Y0, int32_t Y1, const FSoftSurfaceMip& Mip, const FSoftSpanRows& Spans,
                                  Lanes TexStep, W4 LightStep, W4 FogStep)
{
	const uint32_t Shift = 32u - Mip.UBits, Mask = 0x3FFFFFFFu >> ((0x1Eu - Mip.VBits - Mip.UBits) & 31);
	for (int32_t Y = Y0; Y < Y1; Y++)
	{
		FRow* E = RowAt(Y);
		if (!E || Y < 0 || Y >= Target.Height) continue;
		uint32_t* Dest = Bits == 32 ? Target.Row32(Y) : NULL;
		uint16_t* Dest16 = Bits == 32 ? NULL : Target.Row16(Y);
		for (const FSoftSpan* Run = Spans.Index[Y - Spans.StartY]; Run; Run = Run->Next)
		{
			const int32_t Right = E->Right < Run->End ? E->Right : Run->End;
			int32_t Left = E->Left;
			if (Left < Run->Start)
			{
				if (Run->Start >= Right) continue;
				// Step the row's values to the run's start. The original stores them back without moving the row's left edge, so a
				// later run on the same scanline is stepped again from there (kept).
				for (int32_t i = Run->Start - Left; i > 0; i--)
				{
					E->Tex = Add(E->Tex, TexStep); E->Light = paddw(E->Light, LightStep); E->Fog = paddw(E->Fog, FogStep);
				}
				Left = Run->Start;
			}
			if (Right <= Left) continue;
			Lanes T = E->Tex;
			W4 L = E->Light, F = E->Fog;
			for (int32_t X = Left; X < Right; X++)
			{
				if (X < 0 || X >= Target.Width) { T = Add(T, TexStep); L = paddw(L, LightStep); F = paddw(F, FogStep); continue; }
				const uint8_t Tx = Mip.Data[TexelIndex(T, Shift, Mask)];
				const W4 Pal = *(const W4*)PaletteWords->W[Tx];
				if (Bits != 32)
				{
					uint16_t* D = Dest16 + X;
					if (Op == OP_OPAQUE || (Op == OP_MASKED && Tx)) *D = SoftPack16<Bits>(Pack(psraw(paddw(pmulhw(L, Pal), F), 5)));
					else if (Op == OP_TRANSLUCENT) { if (Tx) *D = SoftPack16<Bits>(Pack(psraw(paddw(pmulhw(L, Pal), SoftScreenLanes<Bits>(*D, 8)), 5))); }
					else if (Op == OP_MODULATED && (Tx || X < Right - 1)) *D = SoftPack16<Bits>(Pack(psrlw(pmulhw(Pal, SoftScreenLanes<Bits>(*D, 8)), 3)));
					T = Add(T, TexStep); L = paddw(L, LightStep); F = paddw(F, FogStep);
					continue;
				}
				uint32_t* D = Dest + X;
				if (Op == OP_OPAQUE) *D = Pack(psraw(paddw(pmulhw(L, Pal), F), 5));
				else if (Op == OP_MASKED) { if (Tx) *D = Pack(psraw(paddw(pmulhw(L, Pal), F), 5)); }
				else if (Op == OP_TRANSLUCENT) { if (Tx) *D = AddSat(Pack(psraw(pmulhw(L, Pal), 5)), *D); }
				else if (Tx || X < Right - 1) *D = Pack(psrlw(pmulhw(Pal, psrlw(Unpack((const uint8_t*)D), 1)), 5));
				T = Add(T, TexStep); L = paddw(L, LightStep); F = paddw(F, FogStep);
			}
		}
	}
}

/*-----------------------------------------------------------------------------
	Triangles (MMXFlashTriangle).
-----------------------------------------------------------------------------*/

void FSoftMeshRenderer::Triangle(const FSoftTarget& Target, const FSoftLighting& Lg, const FSoftSurfaceTexture& Tex, const FSoftMeshVertex* V[3],
                                 uint32_t PolyFlags, const FSoftSpanRows& Spans)
{
	// The bounding box (x: rounded screen x; y: the vertices' first scanlines), clipped to the span buffer's rows.
	// (469e: round(x - 0.5); 227: floor.)
	const bool E227 = Target.Engine == SOFT_ENGINE_227;
	const int32_t XA = SoftFloorFor(E227, V[0]->ScreenX), XB = SoftFloorFor(E227, V[1]->ScreenX), XC = SoftFloorFor(E227, V[2]->ScreenX);
	int32_t XMax = XB <= XA ? XA : XB, XMin = XA <= XB ? XA : XB;
	int32_t YMin = V[0]->IntY <= V[1]->IntY ? V[0]->IntY : V[1]->IntY, YMax = V[1]->IntY <= V[0]->IntY ? V[0]->IntY : V[1]->IntY;
	YMin = YMin <= V[2]->IntY ? YMin : V[2]->IntY;
	YMax = V[2]->IntY <= YMax ? YMax : V[2]->IntY;
	const int32_t Y0 = Spans.StartY <= YMin ? YMin : Spans.StartY, Y1 = YMax <= Spans.EndY ? YMax : Spans.EndY;
	XMax = XC <= XMax ? XMax : XC;
	XMin = XMin <= XC ? XMin : XC;
	if (XMax - XMin <= 0 || Y1 - Y0 <= 0) return;

	// Screen-space gradients (1/area); a degenerate triangle is skipped.
	const float DY12 = V[1]->ScreenY - V[2]->ScreenY, DY02 = V[0]->ScreenY - V[2]->ScreenY;
	const float Area = (V[0]->ScreenX - V[2]->ScreenX) * DY12 - (V[1]->ScreenX - V[2]->ScreenX) * DY02;
	const float InvArea = 1.f / Area;
	if ((FloatBits(Area) & 0x7FFFFFFFu) <= 0x7FFFFFFu) return;
	const float GA = InvArea * DY12, GB = InvArea * DY02;
	auto GradX = [&](float A, float B, float C) { return (A - C) * GA - (B - C) * GB; };
	const float DUDX = GradX(V[0]->U, V[1]->U, V[2]->U), DVDX = GradX(V[0]->V, V[1]->V, V[2]->V);

	// Mip level from the larger texture gradient.
	const int32_t E = (Exponent(DVDX) > Exponent(DUDX) ? Exponent(DVDX) : Exponent(DUDX)) - 0x7F;
	const int32_t MipLevel = E < 0 ? 0 : (E < Tex.NumMips - 1 ? E : Tex.NumMips - 1);
	const FSoftSurfaceMip& Mip = Tex.Mips[MipLevel];

	// Per-vertex light and fog (R, G, B), with the frame's flash.
	float Fog[3][3], Light[3][3];
	for (int v = 0; v < 3; v++)
		for (int c = 0; c < 3; c++)
		{
			if (!(PolyFlags & SOFT_PF_RenderFog))
			{
				Fog[v][c] = Lg.FlashFog[c];
				Light[v][c] = MinF(V[v]->Light[c] * Lg.Tint[c], Lg.Headroom[c]);
			}
			else
			{
				Fog[v][c] = Lg.Tint[c] * V[v]->Fog[c] + Lg.FlashFog[c];
				Light[v][c] = (1.f - V[v]->Fog[c]) * V[v]->Light[c] * Lg.Tint[c];
			}
		}
	auto GradPacked = [&](float Val[3][3], float Bias)
	{
		return PackRGB(Magic(GradX(Val[0][0], Val[1][0], Val[2][0]), Bias), Magic(GradX(Val[0][1], Val[1][1], Val[2][1]), Bias),
		               Magic(GradX(Val[0][2], Val[1][2], Val[2][2]), Bias));
	};
	const W4 LightStep = GradPacked(Light, LIGHT_BIAS), FogStep = GradPacked(Fog, FOG_BIAS);

	// Texture coordinates to the mip's packed lanes: V in the low lane, U in the high (the scales pair 1/UScale with V and 1/VScale
	// with U, as the original does; textures have equal scales).
	float ScaleV, ScaleU;
	const float MipV = (float)(int32_t)(0x100000u >> (MipLevel & 31)), MipU = (float)(int32_t)(1u << ((20 - Mip.UBits - MipLevel) & 31));
	if (Tex.VScale == 1.f && Tex.UScale == 1.f) { ScaleV = MipV; ScaleU = MipU; }
	else
	{
		float IU, IV;
		if (Tex.VScale == 2.f && Tex.UScale == 2.f) IU = IV = 0.5f;
		else { IU = 1.f / Tex.UScale; IV = 1.f / Tex.VScale; }
		ScaleV = MipV * IU; ScaleU = MipU * IV;
	}

	// Walk the three edges (V1->V0, V2->V1, V0->V2). A downward edge is a left edge: it carries the values; an upward one is a right edge.
	struct FEdge { int32_t Kind; Lanes Tex, TexStep; W4 Light, LightStep, Fog, FogStep; int32_t X, DX, YStart, YEnd; } Edges[3];
	for (int e = 0; e < 3; e++)
	{
		const int a = (e + 1) % 3, b = e;			// from vertex a to vertex b
		const FSoftMeshVertex& A = *V[a]; const FSoftMeshVertex& B = *V[b];
		FEdge& Ed = Edges[e];
		Ed.Kind = 0;
		if (A.IntY < B.IntY)
		{
			Ed.Kind = 1; Ed.YStart = A.IntY; Ed.YEnd = B.IntY;
			const float Inv = 1.f / (B.ScreenY - A.ScreenY);
			const float DXDY = (B.ScreenX - A.ScreenX) * Inv;
			const float Sub = (float)A.IntY - A.ScreenY;		// from the vertex to its first scanline
			Ed.X = SoftRound((Sub * DXDY + A.ScreenX) * 262144.f);
			Ed.DX = SoftRound(DXDY * 262144.f);
			const float DU = (B.U - A.U) * Inv * ScaleU, DV = (B.V - A.V) * Inv * ScaleV;
			Ed.Tex.Lo = (uint32_t)SoftRound(DV * Sub + ScaleV * A.V); Ed.Tex.Hi = (uint32_t)SoftRound(DU * Sub + ScaleU * A.U);
			Ed.TexStep.Lo = (uint32_t)SoftRound(DV); Ed.TexStep.Hi = (uint32_t)SoftRound(DU);
			float DL[3], DF[3];
			for (int c = 0; c < 3; c++) { DL[c] = (Light[b][c] - Light[a][c]) * Inv; DF[c] = (Fog[b][c] - Fog[a][c]) * Inv; }
			Ed.LightStep = PackRGB(Magic(DL[0], LIGHT_BIAS), Magic(DL[1], LIGHT_BIAS), Magic(DL[2], LIGHT_BIAS));
			Ed.Light = PackRGB(Magic(DL[0] * Sub + Light[a][0], LIGHT_BIAS), Magic(DL[1] * Sub + Light[a][1], LIGHT_BIAS), Magic(DL[2] * Sub + Light[a][2], LIGHT_BIAS));
			Ed.FogStep = PackRGB(Magic(DF[0], FOG_BIAS), Magic(DF[1], FOG_BIAS), Magic(DF[2], FOG_BIAS));
			Ed.Fog = PackRGB(Magic(DF[0] * Sub + Fog[a][0], FOG_BIAS), Magic(DF[1] * Sub + Fog[a][1], FOG_BIAS), Magic(DF[2] * Sub + Fog[a][2], FOG_BIAS));
		}
		if (B.IntY < A.IntY)
		{
			Ed.Kind = 2; Ed.YStart = B.IntY; Ed.YEnd = A.IntY;
			const float DXDY = (1.f / (A.ScreenY - B.ScreenY)) * (A.ScreenX - B.ScreenX);
			Ed.X = SoftRound((((float)B.IntY - B.ScreenY) * DXDY + B.ScreenX) * 262144.f);
			Ed.DX = SoftRound(DXDY * 262144.f);
		}
	}

	// Texture step per pixel, and the 4-step dither added at each scanline's start from the left edge's sub-pixel position.
	const Lanes TexStep = { (uint32_t)SoftRound(ScaleV * DVDX), (uint32_t)SoftRound(ScaleU * DUDX) };
	const Lanes Half = { (uint32_t)((int32_t)TexStep.Lo >> 1), (uint32_t)((int32_t)TexStep.Hi >> 1) };
	const Lanes Quarter = { (uint32_t)((int32_t)TexStep.Lo >> 2), (uint32_t)((int32_t)TexStep.Hi >> 2) };
	const Lanes Dither[4] = { Add(Half, Quarter), Half, Quarter, { 0, 0 } };

	// The scanline records.
	const int32_t Need = Target.Height + 2;
	if ((int32_t)Rows.size() < Need) Rows.resize(Need);
	RowBase = 0;
	for (int e = 0; e < 3; e++)
	{
		FEdge& Ed = Edges[e];
		if (Ed.Kind == 0) continue;
		uint32_t X = (uint32_t)Ed.X;
		for (int32_t Y = Ed.YStart; Y < Ed.YEnd; Y++)
		{
			X += (uint32_t)Ed.DX;
			FRow* R = RowAt(Y);
			if (Ed.Kind == 2) { if (R) R->Right = (int32_t)X >> 18; continue; }
			Ed.Light = paddw(Ed.Light, Ed.LightStep); Ed.Fog = paddw(Ed.Fog, Ed.FogStep); Ed.Tex = Add(Ed.Tex, Ed.TexStep);
			if (!R) continue;
			R->Left = (int32_t)X >> 18;
			R->Light = Ed.Light; R->Fog = Ed.Fog;
			R->Tex = Add(Ed.Tex, Dither[(X >> 16) & 3]);
		}
	}

	if (!(PolyFlags & (SOFT_PF_Masked | SOFT_PF_Translucent | SOFT_PF_Modulated)))
		Lines<OP_OPAQUE>(Target, Y0, Y1, Mip, Spans, TexStep, LightStep, FogStep);
	else if (PolyFlags & SOFT_PF_Translucent) Lines<OP_TRANSLUCENT>(Target, Y0, Y1, Mip, Spans, TexStep, LightStep, FogStep);
	else if (PolyFlags & SOFT_PF_Modulated) Lines<OP_MODULATED>(Target, Y0, Y1, Mip, Spans, TexStep, LightStep, FogStep);
	else Lines<OP_MASKED>(Target, Y0, Y1, Mip, Spans, TexStep, LightStep, FogStep);
}

/*-----------------------------------------------------------------------------
	DrawGouraudPolygon.
-----------------------------------------------------------------------------*/

/*-----------------------------------------------------------------------------
	The plain (Pentium, non-MMX) path: PentiumFlashTriangle (0x10005130) and its inner loops (32-bit 0x10006ba0 opaque, 0x100068a0
	masked, 0x100069e0 modulated, 0x10006cd0 translucent; 5-5-5 0x100060d0, 0x10005e20, 0x10005f60, 0x10006200; 5-6-5 0x10006610,
	0x10006360, 0x100064a0, 0x10006740).

	The same polygons, computed in single-precision floats (SSE, so the arithmetic below reproduces it as written). Each channel is
	light x palette + flash fog, with the palette pre-scaled to the channel's place in the pixel and 1.5 x 2^23 added, so that the
	float's low mantissa bits are the rounded channel value: 32-bit pixels take the low byte of each (no saturation), 15/16-bit ones
	mask and add the three bit patterns (blue unmasked). The texture position is 64 bits stepped with a carry.
-----------------------------------------------------------------------------*/

namespace
{
	const float MAGIC = 12582912.f;		// 1.5 x 2^23
	inline uint32_t Rot16(uint32_t V) { return V << 16 | V >> 16; }
	// minss: the first operand if it is less, else the second.
	inline float MinSS(float A, float B) { return A < B ? A : B; }
	// The original's float-to-int helper for in-range values (0x10024d90): truncation.
	inline int32_t Trunc(float F) { return (int32_t)F; }
}

struct FSoftMeshRenderer::FPentiumSpan
{
	uint8_t* Dest;					// pixel 0 of the scanline
	int32_t X0, X1, Width;
	const uint8_t* Texels;
	uint32_t Mask, UBits;
	uint32_t Lo, Hi, StepLo, StepHi;
	float Light[3], LightStep[3], Fog[3];
	const float (*Pal)[4];
};

FSoftMeshRenderer::FPentiumRow* FSoftMeshRenderer::PentiumRowAt(int32_t Y)
{
	const int64_t I = (int64_t)Y + PENTIUM_ROW_BASE;
	if (I < 0 || I > (1 << 16)) return NULL;
	if ((size_t)I >= PentiumRows.size()) PentiumRows.resize((size_t)I + 64);
	return &PentiumRows[(size_t)I];
}

template <int Op, int Bits>
void FSoftMeshRenderer::PentiumSpan(FPentiumSpan& S)
{
	for (int32_t X = S.X0; X < S.X1; X++)
	{
		const uint32_t H = S.Hi & S.Mask, R = S.UBits & 31;
		const uint8_t Tx = S.Texels[R ? (H << R | H >> (32 - R)) : H];
		const float* P = S.Pal[Tx];
		const bool Inside = X >= 0 && X < S.Width;
		uint32_t* D32 = (uint32_t*)S.Dest + X;
		uint16_t* D16 = (uint16_t*)S.Dest + X;
		if (Inside && Op == OP_MODULATED)
		{
			if (Bits == 32)
			{
				const uint32_t D = *D32;
				// Each channel: screen x palette / 128, rounded, clamped, truncated.
				auto Chan = [&](uint32_t Screen, float Pal, float Max) -> int32_t
				{
					const float F = (float)Screen * Pal;
					return Trunc(MinSS((float)SoftRoundD((double)F * 0.0078125), Max));
				};
				const int32_t R2 = Chan(D & 0xFF0000, P[0], 16711680.f), G2 = Chan(D & 0xFF00, P[1], 65280.f), B2 = Chan(D & 0xFF, P[2], 255.f);
				*D32 = (uint32_t)B2 + ((uint32_t)G2 & 0xFF00) + ((uint32_t)R2 & 0xFF0000);
			}
			else
			{
				const uint32_t D = *D16;
				const uint32_t RM = Bits == 15 ? 0x7C00 : 0xF800, GM = Bits == 15 ? 0x3E0 : 0x7C0;
				const float RK = Bits == 15 ? 6.103515625e-05f : 3.0517578125e-05f, GK = Bits == 15 ? 0.001953125f : 0.0009765625f;
				auto Chan = [&](uint32_t Screen, float Pal, float K, int32_t Max) -> int32_t
				{
					const int32_t V = SoftRound((float)(int32_t)Screen * Pal * K);
					return V <= Max ? V : Max;
				};
				const int32_t R2 = Chan(D & RM, P[0], RK, (int32_t)RM), G2 = Chan(D & GM, P[1], GK, (int32_t)GM), B2 = Chan(D & 0x1F, P[2], 0.0625f, 0x1F);
				*D16 = (uint16_t)(((uint32_t)B2 & 0x1F) + ((uint32_t)R2 & RM) + ((uint32_t)G2 & (Bits == 15 ? 0x3E0 : 0x7E0)));
			}
		}
		else if (Inside && (Tx || Op == OP_OPAQUE))
		{
			const uint32_t RB = FloatBits(S.Light[0] * P[0] + S.Fog[0]), GB = FloatBits(S.Light[1] * P[1] + S.Fog[1]), BB = FloatBits(S.Light[2] * P[2] + S.Fog[2]);
			if (Op == OP_TRANSLUCENT)
			{
				if (Bits == 32)
				{
					uint32_t Sum = ((RB & 0xFE) << 16) + ((GB & 0xFE) << 8) + (*D32 & 0xFEFEFE) + (BB & 0xFE);
					const uint32_t C = Sum & 0x1010100;
					if (C) Sum |= C - (C >> 7);
					*D32 = Sum;
				}
				else
				{
					uint32_t Sum = Bits == 15 ? (RB & 0x7800) + BB + (*D16 & 0x7BDFu) + (GB & 0x3C0) : (RB & 0xF000) + BB + (*D16 & 0xF7DFu) + (GB & 0x7C0);
					const uint32_t C = Sum & (Bits == 15 ? 0x8420u : 0x10820u);
					if (C) Sum |= C - (C >> 5);
					*D16 = (uint16_t)Sum;
				}
			}
			else if (Bits == 32) *D32 = (RB & 0xFF) << 16 | (GB & 0xFF) << 8 | (BB & 0xFF);
			else if (Bits == 15) *D16 = (uint16_t)((RB & 0x7C00) + BB + (GB & 0x3E0));
			else *D16 = (uint16_t)((RB & 0xF800) + BB + (GB & 0x7E0));
		}
		const uint32_t Lo = S.Lo + S.StepLo;
		S.Hi += S.StepHi + (Lo < S.Lo ? 1u : 0u);
		S.Lo = Lo;
		for (int c = 0; c < 3; c++) S.Light[c] = S.LightStep[c] + S.Light[c];
	}
}

void FSoftMeshRenderer::PentiumTriangle(const FSoftTarget& Target, const FSoftLighting& Lg, const FSoftSurfaceTexture& Tex, const FSoftMeshVertex* V[3],
                                        uint32_t PolyFlags, const FSoftSpanRows& Spans)
{
	const FSoftMeshVertex& A0 = *V[0]; const FSoftMeshVertex& A1 = *V[1]; const FSoftMeshVertex& A2 = *V[2];
	if (A0.IntY == INT32_MIN || A1.IntY == INT32_MIN || A2.IntY == INT32_MIN) return;

	// Extent: at least a pixel wide and a scanline high. (469e: x - 0.5 rounded, in float; 227: floor.)
	const bool E227 = Target.Engine == SOFT_ENGINE_227;
	auto Col = [E227](float X) { return E227 ? SoftFloor227(X) : SoftRound(X - 0.5f); };
	const int32_t X0 = Col(A0.ScreenX), X1 = Col(A1.ScreenX), X2 = Col(A2.ScreenX);
	const int32_t MinX01 = X0 <= X1 ? X0 : X1, MaxX01 = X1 <= X0 ? X0 : X1;
	const int32_t MaxX = X2 <= MaxX01 ? MaxX01 : X2, MinX = MinX01 <= X2 ? MinX01 : X2;
	const int32_t MinY01 = A0.IntY <= A1.IntY ? A0.IntY : A1.IntY, MaxY01 = A1.IntY <= A0.IntY ? A0.IntY : A1.IntY;
	const int32_t MinY = MinY01 <= A2.IntY ? MinY01 : A2.IntY, MaxY = A2.IntY <= MaxY01 ? MaxY01 : A2.IntY;
	const int32_t Top = Spans.StartY <= MinY ? MinY : Spans.StartY, Bottom = MaxY <= Spans.EndY ? MaxY : Spans.EndY;
	if (MaxX - MinX < 1 || Bottom - Top < 1) return;

	// Screen-space gradients (per pixel in x).
	const float DY1 = A1.ScreenY - A2.ScreenY, DY0 = A0.ScreenY - A2.ScreenY;
	const float Det = (A0.ScreenX - A2.ScreenX) * DY1 - (A1.ScreenX - A2.ScreenX) * DY0;
	if ((FloatBits(Det) & 0x7FFFFFFFu) < 0x8000000u) return;
	const float Inv = 1.f / Det, GY = Inv * DY0, GX = Inv * DY1;
	float DUDX = (A0.U - A2.U) * GX - (A1.U - A2.U) * GY;
	float DVDX = (A0.V - A2.V) * GX - (A1.V - A2.V) * GY;

	// Mip level: the larger gradient's exponent.
	const uint32_t EV = FloatBits(DVDX) >> 23 & 0xFF, EU = FloatBits(DUDX) >> 23 & 0xFF;
	const int32_t E = (int32_t)(EU < EV ? EV : EU) - 0x7F;
	const int32_t Mip = E < 0 ? 0 : (E < Tex.NumMips - 1 ? E : Tex.NumMips - 1);
	const float Fixed = (float)(int32_t)(0x10000u >> (Mip & 31));
	float VS, US;
	if (Tex.VScale == 1.f && Tex.UScale == 1.f) VS = US = Fixed;
	else
	{
		float A = 0.5f, B = 0.5f;
		if (!(Tex.VScale == 2.f && Tex.UScale == 2.f)) { A = 1.f / Tex.VScale; B = 1.f / Tex.UScale; }
		VS = Fixed * A; US = Fixed * B;
	}
	DUDX = US * DUDX; DVDX = VS * DVDX;

	// Vertex light: light x the frame's tint, at most the headroom.
	float VL[3][3];
	for (int v = 0; v < 3; v++)
		for (int c = 0; c < 3; c++)
		{
			float L = V[v]->Light[c] * Lg.Tint[c];
			if (Lg.Headroom[c] <= L) L = Lg.Headroom[c];
			VL[v][c] = L;
		}
	float LightDX[3];
	for (int c = 0; c < 3; c++) LightDX[c] = (VL[0][c] - VL[2][c]) * GX - (VL[1][c] - VL[2][c]) * GY;

	// Edges (A -> B) 0 -> 1, 1 -> 2, 2 -> 0: an edge going up from A to B is a left edge and fills the scanlines' start values, one
	// going down a right edge. The left edge steps its values before storing them, and its green start takes the blue gradient and
	// its blue start the green one (kept).
	for (int e = 0; e < 3; e++)
	{
		const int a = e, b = (e + 1) % 3;
		const FSoftMeshVertex& PA = *V[a]; const FSoftMeshVertex& PB = *V[b];
		if (PB.IntY == PA.IntY) continue;
		if (PB.IntY < PA.IntY)
		{
			const float IY = 1.f / (PA.ScreenY - PB.ScreenY);
			const float DXDY = (PA.ScreenX - PB.ScreenX) * IY;
			const float Sub = (float)PB.IntY - PB.ScreenY;
			float X = Sub * DXDY + PB.ScreenX;
			const float DU = (PA.U - PB.U) * (IY * US), DV = (PA.V - PB.V) * (IY * VS);
			float U = PB.U * US + DU * Sub, Vv = PB.V * VS + DV * Sub;
			const float GR = (VL[a][0] - VL[b][0]) * IY, GG = (VL[a][1] - VL[b][1]) * IY, GB = (VL[a][2] - VL[b][2]) * IY;
			float LR = GR * Sub + VL[b][0], LB = GG * Sub + VL[b][2], LG = GB * Sub + VL[b][1];
			for (int32_t Y = PB.IntY; Y < PA.IntY; Y++)
			{
				X = X + DXDY;
				const int32_t Left = Col(X);
				U = U + DU; LR = LR + GR; LG = LG + GB; LB = LB + GG;
				const float T = (float)(uint32_t)(Left + 1) - X;		// converted as unsigned: left of x = -1 this is ~2^32 (kept)
				Vv = Vv + DV;
				if (FPentiumRow* R = PentiumRowAt(Y))
				{
					R->Left = Left; R->Light[0] = LR; R->Light[1] = LG; R->Light[2] = LB;
					R->U = T * DUDX + U; R->V = T * DVDX + Vv;
				}
			}
		}
		else
		{
			const float DXDY = (1.f / (PB.ScreenY - PA.ScreenY)) * (PB.ScreenX - PA.ScreenX);
			float X = ((float)PA.IntY - PA.ScreenY) * DXDY + PA.ScreenX;
			for (int32_t Y = PA.IntY; Y < PB.IntY; Y++)
			{
				X = X + DXDY;
				if (FPentiumRow* R = PentiumRowAt(Y)) R->Right = Col(X);
			}
		}
	}

	// The mip and the texture step: 64-bit positions, U in the top UBits of the high word, V's integer in its low bits and V's
	// fraction in the low word.
	const FSoftSurfaceMip& M = Tex.Mips[Mip];
	const uint32_t VSize = 1u << M.VBits, VMask = VSize - 1, Shift = (uint32_t)(16 - M.UBits) & 31;
	FPentiumSpan S;
	S.Texels = M.Data; S.UBits = M.UBits;
	S.Mask = VSize - (0x10000u << Shift) - 1;
	S.StepLo = Rot16((uint32_t)SoftRound(DVDX));
	S.StepHi = (((uint32_t)SoftRound(DUDX) << Shift) & ~VMask) + (S.StepLo & VMask);
	S.Width = Target.Width;
	S.Pal = PentiumPalette->C;

	// Flash fog, as an offset in each channel's place (plus the rounding constant); none for translucent and modulated polygons.
	const int32_t Bits = Target.ColorBits;
	if (PolyFlags & (SOFT_PF_Translucent | SOFT_PF_Modulated)) for (int c = 0; c < 3; c++) S.Fog[c] = MAGIC;
	else if (Bits == 32) for (int c = 0; c < 3; c++) S.Fog[c] = Lg.FlashFog[c] * 256.f + MAGIC;
	else
	{
		S.Fog[0] = Lg.FlashFog[0] * 32.f * (Bits == 15 ? 1024.f : 2048.f) + MAGIC;
		S.Fog[1] = Lg.FlashFog[1] * (Bits == 15 ? 32.f : 64.f) * 32.f + MAGIC;
		S.Fog[2] = Lg.FlashFog[2] * 32.f + MAGIC;
	}
	for (int c = 0; c < 3; c++) S.LightStep[c] = LightDX[c];

	const int Op = !(PolyFlags & 0x46) ? OP_OPAQUE : (PolyFlags & 4) ? OP_TRANSLUCENT : (PolyFlags & 0x40) ? OP_MODULATED : OP_MASKED;
	typedef void (*FSpanFn)(FPentiumSpan&);
	static const FSpanFn Fns[3][4] = {
		{ PentiumSpan<OP_OPAQUE, 32>, PentiumSpan<OP_TRANSLUCENT, 32>, PentiumSpan<OP_MODULATED, 32>, PentiumSpan<OP_MASKED, 32> },
		{ PentiumSpan<OP_OPAQUE, 16>, PentiumSpan<OP_TRANSLUCENT, 16>, PentiumSpan<OP_MODULATED, 16>, PentiumSpan<OP_MASKED, 16> },
		{ PentiumSpan<OP_OPAQUE, 15>, PentiumSpan<OP_TRANSLUCENT, 15>, PentiumSpan<OP_MODULATED, 15>, PentiumSpan<OP_MASKED, 15> } };
	const FSpanFn Fn = Fns[Bits == 32 ? 0 : Bits == 16 ? 1 : 2][Op];

	for (int32_t Y = Top; Y < Bottom; Y++)
	{
		const FPentiumRow* R = PentiumRowAt(Y);
		if (!R || Y < 0 || Y >= Target.Height) continue;
		S.Dest = Target.RowBytes(Y);
		for (const FSoftSpan* Run = Spans.Index[Y - Spans.StartY]; Run; Run = Run->Next)
		{
			const int32_t End = Run->End < R->Right ? Run->End : R->Right;
			int32_t Start = Run->Start, IU;
			float VF;
			if (R->Left < Start)
			{
				if (Start >= End) continue;
				const float D = (float)(uint32_t)(Start - R->Left);
				for (int c = 0; c < 3; c++) S.Light[c] = D * LightDX[c] + R->Light[c];
				IU = SoftRound(D * DUDX + R->U);
				VF = D * DVDX + R->V;
			}
			else
			{
				Start = R->Left;
				if (Start >= End) continue;
				for (int c = 0; c < 3; c++) S.Light[c] = R->Light[c];
				IU = SoftRound(R->U);
				VF = R->V;
			}
			S.Lo = Rot16((uint32_t)SoftRound(VF));
			S.Hi = (((uint32_t)IU << Shift) & ~VMask) + (S.Lo & VMask);
			S.X0 = Start; S.X1 = End;
			Fn(S);
		}
	}
}

void FSoftMeshRenderer::DrawPolygon(const FSoftTarget& Target, const FSoftLighting& Lighting, const FSoftSurfaceTexture& Tex,
                                    const FSoftMeshVertex* const* Pts, int32_t NumPts, uint32_t PolyFlags, const FSoftSpanRows* Spans, bool Mmx)
{
	if (Mmx) PaletteWords = Palettes.Get(Tex.PaletteKey, Tex.Palette);
	else
	{
		// The Pentium palette (DrawGouraudPolygon): floats, scaled to each channel's place in the pixel.
		const int32_t Bits = Target.ColorBits;
		FPentiumPalette*& P = PentiumPalettes[Tex.PaletteKey ^ ((uint64_t)Bits << 56)];
		if (!P)
		{
			if (PentiumPalettes.size() > 4096) { ClearPentium(); return DrawPolygon(Target, Lighting, Tex, Pts, NumPts, PolyFlags, Spans, Mmx); }
			P = new FPentiumPalette;
			const float RS = Bits == 32 ? 1.f : Bits == 16 ? 256.f : 128.f, GS = Bits == 32 ? 1.f : Bits == 16 ? 8.f : 4.f, BS = Bits == 32 ? 1.f : 0.125f;
			for (int i = 0; i < 256; i++)
			{
				const uint8_t* C = Tex.Palette + 4 * i;
				P->C[i][0] = (float)C[0] * RS; P->C[i][1] = (float)C[1] * GS; P->C[i][2] = (float)C[2] * BS; P->C[i][3] = 0.f;
			}
		}
		PentiumPalette = P;
	}

	// Without a span buffer, every scanline of the frame is free.
	FSoftSpanRows Full;
	std::vector<const FSoftSpan*> FullIndex;
	FSoftSpan FullRun = { 0, Target.Width, NULL };
	if (!Spans)
	{
		FullIndex.assign(Target.Height, &FullRun);
		Full.StartY = 0; Full.EndY = Target.Height; Full.Index = FullIndex.data();
		Spans = &Full;
	}

	// A fan from vertex 0: (0,1,2), (0,2,3), (0,3,4), (0,4,5), and (0,5,6) for exactly 7 vertices (as the original).
	const FSoftMeshVertex* T[3] = { Pts[0], Pts[1], Pts[2] };
	auto Draw = [&]() { if (Mmx) Triangle(Target, Lighting, Tex, T, PolyFlags, *Spans); else PentiumTriangle(Target, Lighting, Tex, T, PolyFlags, *Spans); };
	Draw();
	for (int32_t k = 3; k <= 5 && k < NumPts; k++) { T[1] = Pts[k - 1]; T[2] = Pts[k]; Draw(); }
	if (NumPts == 7) { T[1] = Pts[5]; T[2] = Pts[6]; Draw(); }
}
