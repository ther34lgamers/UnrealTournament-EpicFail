/*=============================================================================
	SoftDraw.h: DrawTile of the Unreal software renderer (SoftDrv), without engine types.

	Ported from USoftwareRenderDevice::Lock (the lighting state) and DrawTile (SoftDrv.dll 0x10023ee0, 0x1001b870): turn a tile's colour
	and the frame's flash into a screen palette, choose the mip level, and run the right blitter. Tested against the original
	(tests/native/softdrv_tile_test.py); the render device only copies engine structures into these.
=============================================================================*/

#pragma once
#include "SoftTarget.h"
#include "SoftTile.h"
#include <unordered_map>

// The engine's polygon flags this code reads. (227 only: PF_AlphaBlend, PF_RenderHint = "the tile is 1:1", PF_Highlighted.)
enum { SOFT_PF_Masked = 0x2, SOFT_PF_Translucent = 0x4, SOFT_PF_Modulated = 0x40, SOFT_PF_NoSmooth = 0x800, SOFT_PF_AlphaBlend = 0x20000,
       SOFT_PF_RenderHint = 0x1000000, SOFT_PF_Highlighted = 0x10000000, SOFT_PF_RenderFog = 0x40000000 };


// What Lock computes for the frame from the flash and the brightness setting.
struct FSoftLighting
{
	float Bright;			// brightness + 0.5
	float Tint[3];			// Bright / 128 * flash scale * 255: multiplies a tile's colour
	float FlashFog[3];		// flash fog, at most the depth's limit (1 at 32 bits; 31/32, or 63/64 for 5-6-5 green, at 15/16 bits)
	float Headroom[3];		// limit - FlashFog: what a scaled colour may add up to
	float Limit[3] = { 1.f, 1.f, 1.f };	// the largest channel value of the pixel format, as a fraction
};
FSoftLighting SoftLighting(const float FlashScale[3], const float FlashFog[3], float Brightness, int32_t ColorBits = 32);

struct FSoftMip { const uint8_t* Data; int32_t USize, VSize; uint8_t UBits; };

// An 8-bit texture.
struct FSoftTexture
{
	const uint8_t* Palette;		// 256 entries of R, G, B, A bytes
	uint64_t CacheID;			// identifies the texture in the palette cache
	float UScale, VScale;
	int32_t NumMips;
	const FSoftMip* Mips;
};

struct FSoftTile
{
	float X, Y, XL, YL;			// screen rectangle
	float U, V, UL, VL;			// texture rectangle, in the units of the stored texture times its scale
	float Z;					// below 2 the tile belongs to the head-up display: no flash
	float Color[3], Fog[3];
	uint32_t PolyFlags;
};

// The per-channel scale (1 = unchanged) and offset (0..255) a tile's colour, the brightness and the flash make.
void SoftTileColor(const FSoftLighting& Light, const FSoftTile& Tile, float Scale[3], float Offset[3]);

// Tile palettes already converted to screen pixels, keyed by texture and format; valid while the scale and offset still match.
class FSoftPaletteCache
{
public:
	~FSoftPaletteCache() { Clear(); }
	void Clear() { for (auto& e : Entries) delete e.second; Entries.clear(); }
	const uint32_t* Get(const FSoftTexture& Tex, uint8_t Format, int32_t ColorBits, const float Scale[3], const float Offset[3]);
private:
	struct FEntry { float Scale[3], Offset[3]; uint32_t Pixel[256]; };
	std::unordered_map<uint64_t, FEntry*> Entries;
};

// Draw a tile into a frame of any of the three pixel formats. Spans (may be NULL: the whole frame is free) are the free scanlines. Mmx
// picks the original's MMX or plain (Pentium) code where they differ: 32-bit translucent and modulated scaled tiles.
// Target.Engine 227 (Unreal 227k's DrawTile, 0x1001aed0): the rectangle is clamped to the frame first (the texture origin is not moved with it,
// as in the original); a tile counts as 1:1 within a relative 0.0005 of its texture size or when the engine passes PF_RenderHint;
// PF_AlphaBlend / PF_Highlighted tiles take the alpha palette and, when 1:1, the alpha blitter (469e instead looks at the palette's alpha);
// scaled PF_AlphaBlend tiles draw masked.
void SoftDrawTile(const FSoftTarget& Target, const FSoftLighting& Light, const FSoftTexture& Tex, const FSoftTile& Tile,
                  const FSoftSpanRows* Spans, FSoftPaletteCache& Palettes, bool Mmx = true);
