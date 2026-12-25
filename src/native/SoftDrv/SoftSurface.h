/*=============================================================================
	SoftSurface.h: BSP surfaces of the Unreal software renderer (SoftDrv), 32-bit colour, MMX path, without engine types.

	Ported from USoftwareRenderDevice::DrawComplexSurface (SoftDrv.dll 0x1000d250), InitDrawSurf, InitMMXFlashes and the MMX scanline
	routines behind RenderSurfSpansMMX32. A surface is drawn in two passes per group of scanlines:

	  1. Command stream. For every free run of every scanline the perspective-correct texture position is computed at the run's start
	     and then every 16-256 pixels (the sub-span length follows the depth gradient); between those points the texture is stepped
	     linearly. Each sub-span records its pixel count, the texture step (two packed 32-bit lanes), the light map step, and the mip
	     level, which can change along a run.
	  2. Scanlines. The light map is sampled bilinearly once per 8 pixels (and at the end of each run) into a light line, and every pixel
	     is palette colour x light (interpolated across the 8 pixels) + fog.

	The stream keeps the original's layout and markers so that each step can be compared with the original
	(tests/native/softdrv_surface_test.py).
=============================================================================*/

#pragma once
#include "SoftTarget.h"
#include "SoftTile.h"
#include "SoftMmx.h"
#include <stdint.h>
#include <unordered_map>
#include <vector>

// One mip level of an 8-bit texture.
struct FSoftSurfaceMip { const uint8_t* Data; uint8_t UBits, VBits; };

struct FSoftSurfaceTexture
{
	const uint8_t* Palette;			// 256 x (R, G, B, A); NULL for light and fog maps
	uint64_t PaletteKey;			// identifies the palette in the cache
	float Pan[3];
	float UScale, VScale;
	int32_t USize, VSize;
	int32_t NumMips;
	FSoftSurfaceMip Mips[12];		// light and fog maps: 4 bytes per texel (B, G, R, A; 0..127), mip 0 only
	// Materials layer (not in the original): per mip, the normal map's x and y (-127..127) at exactly this mip's size, or NULL.
	const int8_t* BumpX[12] = {};
	const int8_t* BumpY[12] = {};
};

struct FSoftSurface
{
	uint32_t PolyFlags;
	uint32_t FlatColor;						// R, G, B, A bytes (flat-coloured surfaces)
	const FSoftSurfaceTexture* Texture;
	const FSoftSurfaceTexture* LightMap;	// may be NULL
	const FSoftSurfaceTexture* FogMap;		// may be NULL
	float MapCoords[12];					// the facet's MapCoords in camera space: Origin, XAxis, YAxis, ZAxis
	FSoftSpanRows Spans;					// the free scanlines to fill
	bool Selected = false;					// in the editor, a selected surface (PF_Selected): hatched
	// Materials layer relief (not in the original; 32-bit MMX path, opaque and masked surfaces with a light map): the light at a
	// texel is scaled by 1 + (ReliefX * x + ReliefY * y) / 16384 (x, y: the texture's normal map; 1.0 = 16384), clamped to 0.4..1.6.
	// ReliefX/Y come from the static lights reaching the surface (SoftDrv.cpp). Relief = false: the original's code, unchanged.
	bool Relief = false;
	int32_t ReliefX = 0, ReliefY = 0;
};

struct FSoftSurfaceView
{
	int32_t FrameX;			// frame width
	float Proj[3];			// the scene node's projection vector
	float FovAngle;			// the viewing player's field of view, in degrees
};

// Texture palettes as the MMX code reads them: per colour four 16-bit lanes B, G, R << 7 and 0. Cached by palette.
struct FSoftPaletteWords { int16_t W[256][4]; };
class FSoftPaletteWordsCache
{
public:
	~FSoftPaletteWordsCache() { Clear(); }
	void Clear() { for (auto& E : Entries) delete E.second; Entries.clear(); }
	const FSoftPaletteWords* Get(uint64_t Key, const uint8_t* Palette);	// Palette: 256 x (R, G, B, A)
private:
	std::unordered_map<uint64_t, FSoftPaletteWords*> Entries;
};

// The original's lighting inputs, as Lock stores them: flash scale and fog times 255, and the brightness setting.
struct FSoftFlash
{
	float Scale255[3], Fog255[3];
	float Brightness;
};

class FSoftSurfaceRenderer
{
public:
	FSoftSurfaceRenderer();

	// Options of the render device (HighResTextureSmooth, LowResTextureSmooth, FastTranslucency, DetailBias).
	bool HighResSmooth = true, LowResSmooth = false, FastTranslucency = true;
	float DetailBias = 0.f;
	// The original's MMX code (RenderSurfSpansMMX*) or its plain Pentium code (SoftSurfacePentium.cpp).
	bool Mmx = true;

	// Forget cached palettes (the device's Flush).
	void Flush() { Palettes.Clear(); }

	// Call once per frame (the original keys its per-frame state on Lock).
	void BeginFrame(const FSoftFlash& Flash);

	// Draw a surface into the frame (pixel (0,0) of Target is the frame's top left).
	void Draw(const FSoftTarget& Target, const FSoftSurfaceView& View, const FSoftSurface& Surface)
	{
		DrawSurface(Target, View, Surface);
		if (Surface.Selected) DrawSelection(Target, Surface);
	}

	// The command stream of the last group of scanlines (for tests).
	const int32_t* Stream() const { return StreamBuf.data(); }
	const int16_t* Light() const { return LightLine.data(); }		// the light samples of the last scanline
	const uint32_t* PentiumLineData(size_t& Words) const { Words = PentiumLine.size(); return PentiumLine.data(); }	// Pentium path: light, colour per pixel
	enum { STREAM_WORDS = 0x18000 / 4 };

private:
	// A mip level as the scanline code reads it: data, and how to turn the packed texture position into a texel index.
	struct FMipDesc
	{
		const uint8_t* Data;
		uint32_t Shift;		// 32 - UBits
		uint32_t Mask;		// (1 << (UBits + VBits)) - 1
		uint32_t RotV;		// rotation of the V coordinate into its lane: 36 - mip
		uint32_t RotU;		// rotation of the U coordinate: 36 - UBits - mip
		const int8_t* BumpX;	// materials layer: the normal map at this mip's size, or NULL
		const int8_t* BumpY;
	};

	// Shared tables (InitDrawSurf, the square-root table).
	float Recip[258];					// 65536 / n
	int16_t PartialWeight[16];			// 32767 / (n - 1): light steps across a short final block
	uint32_t SqrtTable[512];
	float SqrtApprox(uint32_t Bits) const;

	// Per frame (InitMMXFlashes).
	int16_t FlashScaleWords[4];			// light multiplier, B, G, R
	int16_t FlashFogWords[4];			// light offset, B, G, R
	int16_t UnlitLight[4];				// the light of surfaces without a light map (note: R, G, B order, as in the original)

	// Per surface.
	FMipDesc Mips[12];
	const FSoftPaletteWords* PaletteWords;
	FSoftPaletteWordsCache Palettes;
	std::vector<int32_t> StreamBuf;		// the command stream (the descriptor slot holds a mip index)
	std::vector<int16_t> LightLine;		// 4 words per light sample

	void SetupMips(const FSoftSurfaceTexture& Tex);
	void DrawSurface(const FSoftTarget& Target, const FSoftSurfaceView& View, const FSoftSurface& Surface);
	void DrawSelection(const FSoftTarget& Target, const FSoftSurface& Surface);
	template <int Kind> void LightSpans(const int32_t* Row, const FSoftSurface& S);
	SoftMmx::Lanes SmoothOffsets[2][2];			// [scanline parity][pixel parity]
	template <int Op, bool Fogged, bool Relief = false> void CombineSpans(const int32_t*& Row, uint32_t* Dest, const SoftMmx::Lanes* Smooth);
	int32_t ReliefX = 0, ReliefY = 0;	// the surface being drawn (FSoftSurface::ReliefX/Y)
	template <int Op, bool Fogged, int Bits> void CombineSpans16(const int32_t*& Row, uint16_t* Dest, const SoftMmx::Lanes* Smooth, int32_t Parity);
	template <int Bits> void CombineRow16(int32_t Mode, bool Lit, bool FogMap, const int32_t*& Q, const FSoftSurface& S, uint16_t* Dest, int32_t Row);

	// The Pentium path (SoftSurfacePentium.cpp). Setup is what DrawComplexSurface computes for both paths.
	struct FSetup
	{
		float FixU, FixV, InvU, InvV, OrgUF, OrgVF, LightU0, LightV0;
		float OX, OY, OZ, AX, BX, DX, AY, BY, DY;
		float MipScale, K1, K2, K3;
		int32_t MaxSeg, MinRun;
	};
	struct FPentiumTables;
	FSoftFlash FlashState = {};
	FPentiumTables* PentiumTables = NULL;
	std::vector<uint32_t> PentiumLine;		// per pixel: light (B, G, R bytes), colour (R, G, B 6-bit bytes)
	void DrawPentium(const FSoftTarget& Target, const FSoftSurface& S, FSetup& Setup);
public:
	~FSoftSurfaceRenderer();
};
