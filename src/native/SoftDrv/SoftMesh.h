/*=============================================================================
	SoftMesh.h: Gouraud-shaded, textured polygons (meshes: players, weapons, pickups) of the Unreal software renderer (SoftDrv),
	without engine types.

	Ported from USoftwareRenderDevice::DrawGouraudPolygon (SoftDrv.dll 0x10001990), MMXFlashTriangle (0x10003f10) and InnerGouraudMMX32
	(0x100035d0) / InnerGouraudMMX15 / MMX16, and the plain (non-MMX) path PentiumFlashTriangle (0x10005130) and its inner loops.
	A polygon is fanned into triangles. A triangle gets screen-space gradients of texture position, light and fog (texture in
	packed 32-bit lanes, light and fog in 16-bit lanes), its edges are walked into a per-scanline record (left x, right x and the values at
	the left edge), and each scanline is drawn through the scene's span buffer. Tested against the original (tests/native/softdrv_mesh_test.py).
=============================================================================*/

#pragma once
#include "SoftDraw.h"
#include "SoftMmx.h"
#include "SoftSurface.h"
#include "SoftTarget.h"
#include "SoftTile.h"
#include <unordered_map>
#include <vector>

// A transformed, lit vertex (the engine's FTransTexture).
struct FSoftMeshVertex
{
	float ScreenX, ScreenY;
	int32_t IntY;				// the first scanline at or below ScreenY
	float Light[3], Fog[3];		// R, G, B in 0..1
	float U, V;					// texture coordinates, in texels times the texture's scale
};

// Unreal 227's texture coordinate modifier (FTextureInfo::Modifier: an FCoords2D { Origin, XAxis, YAxis } in M[0..5]) applied to a
// vertex as 227's DrawGouraudPolygon (0x10001670) does before drawing: the origin in texture sizes, then the 2x2 axes. (The original
// writes the result back into the engine's vertex.)
static inline void SoftModifyUV227(const float M[6], int32_t USize, int32_t VSize, float& U, float& V)
{
	const float U1 = (float)USize * M[0] + U, V1 = (float)VSize * M[1] + V;
	U = V1 * M[3] + U1 * M[2];
	V = U1 * M[4] + V1 * M[5];
}

class FSoftMeshRenderer
{
public:
	FSoftMeshRenderer() : RowBase(0) {}
	void Flush() { Palettes.Clear(); ClearPentium(); }

	// Draw a polygon of NumPts vertices (a fan from Pts[0]) with the frame's lighting state, through Spans (NULL: the whole frame).
	// Mmx picks the original's MMX triangles or its plain (Pentium) ones, which compute in floats and round differently.
	void DrawPolygon(const FSoftTarget& Target, const FSoftLighting& Lighting, const FSoftSurfaceTexture& Tex,
	                 const FSoftMeshVertex* const* Pts, int32_t NumPts, uint32_t PolyFlags, const FSoftSpanRows* Spans, bool Mmx = true);

private:
	// The values of a scanline at its left edge, and the edges (the original's 32-byte record).
	struct FRow
	{
		SoftMmx::Lanes Tex;
		SoftMmx::W4 Light, Fog;
		int32_t Left, Right;
	};

	FSoftPaletteWordsCache Palettes;
	const FSoftPaletteWords* PaletteWords = NULL;
	std::vector<FRow> Rows;

	// The Pentium path: a scanline's values at its left edge as floats (texture position in 16.16 texels of the mip, light R, G, B)
	// and its edges; the palette as floats scaled to the pixel format's channel positions.
	struct FPentiumRow { float U, V, Light[3]; int32_t Left, Right; };
	struct FPentiumPalette { float C[256][4]; };
	enum { PENTIUM_ROW_BASE = 4096 };						// rows from -4096 on
	std::vector<FPentiumRow> PentiumRows;
	std::unordered_map<uint64_t, FPentiumPalette*> PentiumPalettes;
	const FPentiumPalette* PentiumPalette = NULL;
	FPentiumRow* PentiumRowAt(int32_t Y);
	void PentiumTriangle(const FSoftTarget& Target, const FSoftLighting& L, const FSoftSurfaceTexture& Tex, const FSoftMeshVertex* V[3],
	                     uint32_t PolyFlags, const FSoftSpanRows& Spans);
	struct FPentiumSpan;
	template <int Op, int Bits> static void PentiumSpan(FPentiumSpan& S);
public:
	~FSoftMeshRenderer() { ClearPentium(); }
	void ClearPentium() { for (auto& E : PentiumPalettes) delete E.second; PentiumPalettes.clear(); }
private:
	int32_t RowBase;					// Rows[i] is scanline i - RowBase

	FRow* RowAt(int32_t Y) { const int64_t I = (int64_t)Y + RowBase; return I >= 0 && I < (int64_t)Rows.size() ? &Rows[(size_t)I] : NULL; }
	void Triangle(const FSoftTarget& Target, const FSoftLighting& L, const FSoftSurfaceTexture& Tex, const FSoftMeshVertex* V[3],
	              uint32_t PolyFlags, const FSoftSpanRows& Spans);
	// The scanlines of a triangle in the target's pixel format.
	template <int Op> void Lines(const FSoftTarget& Target, int32_t Y0, int32_t Y1, const FSoftSurfaceMip& Mip, const FSoftSpanRows& Spans,
	                            SoftMmx::Lanes TexStep, SoftMmx::W4 LightStep, SoftMmx::W4 FogStep)
	{
		if (Target.ColorBits == 32) Scanlines<Op, 32>(Target, Y0, Y1, Mip, Spans, TexStep, LightStep, FogStep);
		else if (Target.ColorBits == 16) Scanlines<Op, 16>(Target, Y0, Y1, Mip, Spans, TexStep, LightStep, FogStep);
		else Scanlines<Op, 15>(Target, Y0, Y1, Mip, Spans, TexStep, LightStep, FogStep);
	}
	template <int Op, int Bits>
	void Scanlines(const FSoftTarget& Target, int32_t Y0, int32_t Y1, const FSoftSurfaceMip& Mip, const FSoftSpanRows& Spans,
	               SoftMmx::Lanes TexStep, SoftMmx::W4 LightStep, SoftMmx::W4 FogStep);
};
