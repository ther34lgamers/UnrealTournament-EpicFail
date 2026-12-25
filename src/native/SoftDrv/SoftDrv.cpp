/*=============================================================================
	SoftDrv: the Unreal software renderer, ported from SoftDrv.dll (OldUnreal 469e, Windows x86) to portable C++: Linux x86-64 and
	ARM64, Android and Windows x86. Frames are shown through the viewport's frame buffer (WinDrv), its SDL window (SDLDrv) or the
	Android app (src/native/common/NabFrameSink.h).

	The original is a span-based renderer (the engine's Render cooperates through FSpanBuffer): BSP surfaces are textured span by span,
	meshes are Gouraud triangles, and everything 2D (HUD, fonts, menus) goes through DrawTile. This port keeps the original's
	structure and arithmetic so that frames match it; each ported routine is checked against the original machine code
	(tools/softdrv_oracle.py, tests/native/). docs/RENDERERS.md maps the original's functions to this source and lists what is done.

	The device draws in 32-bit colour (0x00RRGGBB), or, as the original does in a 16-bit display mode, in 5-6-5 or 5-5-5 pixels (option
	ColorBits); the frame is expanded to 32 bits only to be presented.

	Source layout:
	  SoftDrv.cpp    this file: the render device (lifecycle, frame lock, lighting state, DrawTile front end)
	  SoftDraw.*     DrawTile and the lighting state (portable, engine-independent, differential-tested)
	  SoftTile.*     2D blitters (same)
	  SoftPixel.h    the three pixel formats
	  SoftLine.*     2D lines: solid, dotted, depth-cued (same)
	  SoftSurface.*  BSP surfaces: perspective subdivision, light maps, fog maps, texture smoothing (same)
	  SoftSurfacePentium.cpp  BSP surfaces on the original's plain (non-MMX) path (same)
	  SoftMesh.*     Gouraud polygons (meshes) (same)
	  SoftHit.*      hit testing (the editor's picking) (same)
	  SoftMmx.h      the MMX lane arithmetic (SSE2 / NEON / portable) shared by the drawing code
	  SoftMath.h     the original's float-to-int conversions (x87 rounding)
=============================================================================*/

#include <stddef.h>      // offsetof (the SDK headers use it without including it; clang needs this first)
#include "Core.h"
#include "Engine.h"
#include "UnRender.h"
#ifndef RENDER_API
#define RENDER_API
#endif
#include "UnSpan.h"      // FSpan / FSpanBuffer
#include "../common/NabFrameSink.h"
#include "../common/NabVideoModes.h"
#include "SoftDraw.h"
#include "SoftHit.h"
#include "SoftLine.h"
#include "SoftMath.h"
#include "SoftMesh.h"
#include "SoftSurface.h"
#include "SoftTile.h"
#include "../common/NabMaterials.h"

#include <math.h>
#include <stdlib.h>
#ifdef _WIN32
#include <chrono>
#else
#include <sys/time.h>
#endif

/*-----------------------------------------------------------------------------
	Optional profile (NAB_SOFT_PROFILE=1): milliseconds per second spent in each entry point, logged as NABPROF once a second.
-----------------------------------------------------------------------------*/

struct FSoftProfile
{
	enum { TILE, SURFACE, MESH, PRESENT, COUNT };
	double Spent[COUNT] = {}, LastLog = 0;
	INT Calls[COUNT] = {};
	const bool Enabled = getenv("NAB_SOFT_PROFILE") != NULL;
#ifdef _WIN32
	static double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#else
	static double Now() { timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec * 1e-6; }		// the engine's own clock source
#endif
	void Log()
	{
		const double T = Now();
		if (!LastLog) LastLog = T;
		if (T - LastLog < 1.0) return;
		debugf(TEXT("NABPROF: tiles %.1f ms (%d), surfaces %.1f ms (%d), meshes %.1f ms (%d), present %.1f ms per second"),
		       Spent[TILE] * 1e3, Calls[TILE], Spent[SURFACE] * 1e3, Calls[SURFACE], Spent[MESH] * 1e3, Calls[MESH], Spent[PRESENT] * 1e3);
		for (INT i = 0; i < COUNT; i++) { Spent[i] = 0; Calls[i] = 0; }
		LastLog = T;
	}
};
static FSoftProfile GSoftProfile;

// Times the rest of the enclosing scope into one profile slot.
struct FSoftProfileScope
{
	int Slot; double Start;
	explicit FSoftProfileScope(int InSlot) : Slot(InSlot), Start(GSoftProfile.Enabled ? FSoftProfile::Now() : 0) {}
	~FSoftProfileScope() { if (GSoftProfile.Enabled) { GSoftProfile.Spent[Slot] += FSoftProfile::Now() - Start; GSoftProfile.Calls[Slot]++; } }
};

extern "C" { void autoInitializeRegistrantsSoftDrv(void); }
#define AUTO_INITIALIZE_REGISTRANTS_SOFTDRV autoInitializeRegistrantsSoftDrv();

IMPLEMENT_PACKAGE(SoftDrv);

// The engine's span structures are consumed by the portable blitters as FSoftSpan / FSoftSpanRows; check they agree.
static_assert(sizeof(FSoftSpan) == sizeof(FSpan) && offsetof(FSoftSpan, Start) == offsetof(FSpan, Start) &&
              offsetof(FSoftSpan, End) == offsetof(FSpan, End) && offsetof(FSoftSpan, Next) == offsetof(FSpan, Next),
              "FSoftSpan must match the engine's FSpan");

/*-----------------------------------------------------------------------------
	The device.
-----------------------------------------------------------------------------*/

class USoftwareRenderDevice : public URenderDeviceOldUnreal469
{
	DECLARE_CLASS(USoftwareRenderDevice, URenderDeviceOldUnreal469, CLASS_Config, SoftDrv)

	// Frame buffer: W x H pixels, stride W, in the ColorBits format (32: 0x00RRGGBB; 16: 5-6-5; 15: 5-5-5). Shown is the frame as
	// presented (32 bits; the 15/16-bit frame expanded).
	INT W, H;
	BYTE* Color;
	DWORD* Shown;
	FNabFrameSink Sink;

	FSoftLighting Lighting;           // from Lock
	FSoftPaletteCache Palettes;       // tile palettes as screen pixels
	FSoftSurfaceRenderer Surfaces;    // BSP surfaces
	FSoftMeshRenderer Meshes;         // Gouraud polygons
	FSoftHitTest Hits;                // the editor's picking

	// Options (the original's keys in [SoftDrv.SoftwareRenderDevice]).
	UBOOL HighResTextureSmooth, LowResTextureSmooth, FastTranslucency;
	FLOAT DetailBias;
	// Options of this port: the pixel format (32, 16 or 15; NAB_SOFT_COLORBITS overrides) and whether to take the original's MMX code
	// or its plain Pentium code where they differ (NAB_SOFT_MMX=0|1 overrides). The original chose these from the display mode and
	// the CPU.
	INT ColorBits;
	UBOOL UseMMX;
	INT AllocBits = 0;		// the depth the frame buffer was allocated for
	UBOOL Started = 0;		// Init has run: SetRes calls come from the SETRES command

	// The brightness ramp of the last depth-cued line colour.
	uint32_t LineRamp[256]; DWORD LineRampPixel;		// uint32_t: DWORD is unsigned long on Windows
	UBOOL LineRampValid;

	INT LockCount;

	// NAB RePumped materials layer: relief from the textures' normal maps (BumpIntensity, config, live; 0 = off). Software relief is
	// limited to the 32-bit MMX path: a per-surface light direction from the static lights, no reflections (src/native/common/NabMaterials.h).
	FLOAT BumpIntensity;
	FNabLights Lights; FNabBumpCache BumpCache; DWORD FrameNo = 0; ULevel* BumpLevel = NULL;

	USoftwareRenderDevice() : W(0), H(0), Color(NULL), Shown(NULL), LineRampPixel(0), LineRampValid(0), LockCount(0) {}

	INT Bpp() const { return ColorBits == 32 ? 4 : 2; }
	// The frame (a sub-rectangle of the viewport) as a drawing target.
	FSoftTarget FrameTarget(const FSceneNode* Frame) const
	{
		const FSoftTarget T = { Color + ((size_t)Frame->YB * W + Frame->XB) * Bpp(), W, Frame->X, Frame->Y, ColorBits };
		return T;
	}

	void StaticConstructor()
	{
		guard(USoftwareRenderDevice::StaticConstructor);
		new(GetClass(), TEXT("HighResTextureSmooth"), RF_Public) UBoolProperty(CPP_PROPERTY(HighResTextureSmooth), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("LowResTextureSmooth"), RF_Public) UBoolProperty(CPP_PROPERTY(LowResTextureSmooth), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("FastTranslucency"), RF_Public) UBoolProperty(CPP_PROPERTY(FastTranslucency), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("DetailBias"), RF_Public) UFloatProperty(CPP_PROPERTY(DetailBias), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("ColorBits"), RF_Public) UIntProperty(CPP_PROPERTY(ColorBits), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("UseMMX"), RF_Public) UBoolProperty(CPP_PROPERTY(UseMMX), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("BumpIntensity"), RF_Public) UFloatProperty(CPP_PROPERTY(BumpIntensity), TEXT("Options"), CPF_Config);
		ColorBits = 32; UseMMX = 1; BumpIntensity = 1.5f;
		// What the original reports about itself (its Init sets these).
		SpanBased = 1; FullscreenOnly = 0; SupportsFogMaps = 1; SupportsDistanceFog = 0;
		// 469e draws font glyphs with PF_Highlighted unless told otherwise; the original knows only PF_Masked.
		NeedsMaskedFonts = 1; UseLightmapAtlas = 0; SupportsUpdateTextureRect = 0; SupportsStaticBsp = 0; SupportsDrawTileList = 0;
		UseAmbientlessLightmaps = 0; MaxTextureSize = 4096;
		unguard;
	}

	/*-------------------------------------------------------------------------
		Lifetime.
	-------------------------------------------------------------------------*/

	UBOOL Init(UViewport* InViewport, INT NewX, INT NewY, INT NewColorBytes, UBOOL Fullscreen)
	{
		guard(USoftwareRenderDevice::Init);
		if (const char* E = getenv("NAB_SOFT_COLORBITS")) ColorBits = atoi(E);
		if (const char* E = getenv("NAB_SOFT_MMX")) UseMMX = atoi(E) != 0;
		if (ColorBits != 16 && ColorBits != 15) ColorBits = 32;
		debugf(TEXT("Initializing SoftDrv (software renderer, %d-bit colour, %s code)..."), ColorBits, UseMMX ? TEXT("MMX") : TEXT("Pentium"));
		Viewport = InViewport;
		Sink.Open("SoftDrv");
		const UBOOL Ok = SetRes(NewX, NewY, 0, Fullscreen);		// the depth comes from ColorBits, not from the client's setting
		Started = 1;
		return Ok;
		unguard;
	}

	// SETRES WxHx32 / WxHx16 (the SDL client passes 4 or 2 bytes per pixel; 0 when no depth is given) switches between 32 bits and 16
	// (5-6-5, or 5-5-5 when ColorBits is 15 already) and saves the choice.
	UBOOL SetRes(INT NewX, INT NewY, INT NewColorBytes, UBOOL Fullscreen)
	{
		guard(USoftwareRenderDevice::SetRes);
		if (Started && (NewColorBytes == 4 || NewColorBytes == 2))
		{
			const INT Bits = NewColorBytes == 4 ? 32 : (ColorBits == 15 ? 15 : 16);
			if (Bits != ColorBits) { ColorBits = Bits; SaveConfig(); }
		}
		// The original's request: a DIB section in a window, DirectDraw fullscreen. WinDrv then hands out a frame buffer at each Lock
		// (and falls back to the DIB section when DirectDraw is off); SDLDrv takes either as a plain window without a frame buffer.
		if (!Viewport->ResizeViewport(Fullscreen ? (BLIT_Fullscreen | BLIT_DirectDraw) : BLIT_DibSection, NewX, NewY, 4)) return 0;
		W = Viewport->SizeX; H = Viewport->SizeY;
		Allocate();
		return 1;
		unguard;
	}

	// The frame buffer for W x H at ColorBits (an invalid ColorBits counts as 32).
	void Allocate()
	{
		if (ColorBits != 16 && ColorBits != 15) ColorBits = 32;
		delete[] Color; delete[] Shown;
		Color = new BYTE[(size_t)W * H * Bpp()];
		memset(Color, 0, (size_t)W * H * Bpp());
		Shown = ColorBits == 32 ? NULL : new DWORD[(size_t)W * H];
		AllocBits = ColorBits;
		Flush(0); LineRampValid = 0;
		debugf(TEXT("SoftDrv: %dx%d %d-bit frame buffer"), W, H, ColorBits);
	}

	void Exit() { delete[] Color; delete[] Shown; Color = NULL; Shown = NULL; Flush(0); Sink.Close(); }
	void Flush(UBOOL AllowPrecache) { Palettes.Clear(); Surfaces.Flush(); Meshes.Flush(); BumpCache.Clear(); Lights.Invalidate(); BumpLevel = NULL; }
	// GETRES on Android (see NabVideoModes.h): the SDL client hands the device the rest of the command, an empty string.
	UBOOL Exec(const TCHAR* Cmd, FOutputDevice& Ar)
	{
		int SW, SH;
		if ((ParseCommand(&Cmd, TEXT("GETRES")) || !*Cmd) && NabScreenSize(SW, SH))
		{
			char List[1024];
			NabResolutionList(List, sizeof List, W, H, FNabFrameSink::CAP_W, FNabFrameSink::CAP_H);
			Ar.Log(ANSI_TO_TCHAR(List));
			return 1;
		}
		return 0;
	}
	void GetStats(TCHAR* Result) { appSprintf(Result, TEXT("No stats available")); }

	// PushHit / PopHit (0x1001e7b0, 0x1001e570): the editor's picking, on the viewport's hit rectangle. The work is in SoftHit.cpp.
	FSoftHitRect HitRect() const
	{
		const FSoftHitRect R = { Color, W, Viewport->HitX, Viewport->HitY, Min<INT>(Viewport->HitXL, FSoftHitTest::MAX_SIZE), Min<INT>(Viewport->HitYL, FSoftHitTest::MAX_SIZE), Bpp() };
		return R;
	}
	void PushHit(const BYTE* Data, INT Count) { Hits.Push(Data, Count, HitRect()); }
	void PopHit(INT Count, UBOOL bForce) { Hits.Pop(Count, bForce != 0, HitRect()); }

	// ReadPixels (0x1001e390): the engine's screenshot code takes the pixels as B,G,R,A bytes (OpenGLDrv and XOpenGLDrv swap
	// R and B after glReadPixels for it), so the original copies each 32-bit pixel (0x00RRGGBB) as it is and packs 15/16-bit
	// pixels into blue, green, red bytes with their low bits zero. (FColor's fields are named R,G,B,A in memory order, hence
	// the blue value goes to the first argument.) Alpha: the frame's top byte for 32-bit, 255 here for 15/16-bit.
	void ReadPixels(FColor* Pixels)
	{
		for (INT i = 0; i < W * H; i++)
		{
			if (ColorBits == 32) { ((DWORD*)Pixels)[i] = ((DWORD*)Color)[i]; continue; }
			const _WORD p = ((_WORD*)Color)[i];
			Pixels[i] = ColorBits == 16 ? FColor((BYTE)(p << 3 & 0xF8), (BYTE)(p >> 3 & 0xFC), (BYTE)(p >> 8 & 0xF8), 255)
			                            : FColor((BYTE)(p << 3 & 0xF8), (BYTE)(p >> 2 & 0xF8), (BYTE)(p >> 7 & 0xF8), 255);
		}
	}

	// The 15/16-bit frame as 32-bit pixels for presenting (each channel's top bits repeated into its low bits).
	DWORD* Present32()
	{
		if (ColorBits == 32) return (DWORD*)Color;
		const _WORD* S = (const _WORD*)Color;
		for (size_t i = 0, N = (size_t)W * H; i < N; i++)
		{
			const DWORD p = S[i];
			DWORD R, G, B;
			if (ColorBits == 16) { R = p >> 11; G = p >> 5 & 0x3F; B = p & 0x1F; G = G << 2 | G >> 4; }
			else { R = p >> 10 & 0x1F; G = p >> 5 & 0x1F; B = p & 0x1F; G = G << 3 | G >> 2; }
			R = R << 3 | R >> 2; B = B << 3 | B >> 2;
			Shown[i] = R << 16 | G << 8 | B;
		}
		return Shown;
	}

	/*-------------------------------------------------------------------------
		Frame start / end.
	-------------------------------------------------------------------------*/

	// USoftwareRenderDevice::Lock (0x10023ee0).
	void Lock(FPlane FlashScale, FPlane FlashFog, FPlane ScreenClear, DWORD RenderLockFlags, BYTE* HitData, INT* HitSize)
	{
		guard(USoftwareRenderDevice::Lock);
		check(Viewport);
		LockCount++; FrameNo++;
		if (ColorBits != AllocBits) Allocate();		// the menu changed the colour depth (set SoftDrv.SoftwareRenderDevice ColorBits N)
		Hits.Begin(HitData, HitSize);

		if (RenderLockFlags & LOCKR_ClearScreen)
		{
			const FColor C(ScreenClear);
			const DWORD Pixel = SoftPixel((DWORD)C.R | (DWORD)C.G << 8 | (DWORD)C.B << 16, ColorBits);
			if (ColorBits == 32) SoftClear32((uint32_t*)Color, W, W, H, Pixel);
			else SoftClear16((_WORD*)Color, W, W, H, (_WORD)Pixel, UseMMX != 0);
		}

		const FLOAT Scale[3] = { FlashScale.X, FlashScale.Y, FlashScale.Z }, Fog[3] = { FlashFog.X, FlashFog.Y, FlashFog.Z };
		const FLOAT Brightness = Viewport->GetOuterUClient()->Brightness;
		Lighting = SoftLighting(Scale, Fog, Brightness, ColorBits);
		FSoftFlash Flash;
		for (INT i = 0; i < 3; i++) { Flash.Scale255[i] = Scale[i] * 255.f; Flash.Fog255[i] = Fog[i] * 255.f; }
		Flash.Brightness = Brightness;
		Surfaces.BeginFrame(Flash);
		unguard;
	}

	void Unlock(UBOOL Blit)
	{
		guard(USoftwareRenderDevice::Unlock);
		LockCount--;
		if (!Hits.End()) debugf(NAME_Warning, TEXT("SoftDrv: unbalanced PushHit/PopHit"));
		if (Blit) { FSoftProfileScope P(FSoftProfile::PRESENT); Sink.Present(Present32(), W, H, Viewport); }
		if (GSoftProfile.Enabled) GSoftProfile.Log();
		unguard;
	}

	void ClearZ(FSceneNode* Frame) {}      // the original has no Z buffer to clear

	/*-------------------------------------------------------------------------
		DrawTile (0x1001b870): HUD, fonts, menus and sprites. The work is in SoftDraw.cpp.
	-------------------------------------------------------------------------*/

	void DrawTile(FSceneNode* Frame, FTextureInfo& Info, FLOAT X, FLOAT Y, FLOAT XL, FLOAT YL, FLOAT U, FLOAT V, FLOAT UL, FLOAT VL,
	              FSpanBuffer* Span, FLOAT Z, FPlane TileColor, FPlane TileFog, DWORD PolyFlags)
	{
		guard(USoftwareRenderDevice::DrawTile);
		FSoftProfileScope Profile(FSoftProfile::TILE);
		if (!Info.Palette) return;

		FSoftMip Mips[MAX_MIPS];
		const INT NumMips = Min<INT>(Info.NumMips, MAX_MIPS);
		for (INT i = 0; i < NumMips; i++)
		{
			const FMipmapBase* M = Info.Mips[i];
			Mips[i].Data = M->DataPtr; Mips[i].USize = M->USize; Mips[i].VSize = M->VSize; Mips[i].UBits = M->UBits;
		}
		FSoftTexture Tex;
		Tex.Palette = (const BYTE*)Info.Palette; Tex.CacheID = Info.CacheID; Tex.UScale = Info.UScale; Tex.VScale = Info.VScale;
		Tex.NumMips = NumMips; Tex.Mips = Mips;
		// NAB RePumped: 469 draws fonts whose palette carries alpha (anti-aliased fonts such as NAB's UWindowFonts.TahomaB, the bold
		// text of the PDA's HTML pages) with PF_Highlighted (premultiplied alpha) instead of PF_Masked. The original SoftDrv does
		// not know the flag and draws such a tile opaque: palette index 0 made a black box behind every glyph. Drawn as masked,
		// an unscaled tile with an alpha palette takes the original's alpha path (destination darkened by the texel plus the
		// premultiplied colour, i.e. smooth text); anything else at least gets its transparent texels.
		DWORD Flags = PolyFlags;
		if ((Flags & PF_Highlighted) && !(Flags & (PF_Translucent | PF_Modulated)))
			Flags = (Flags & ~PF_Highlighted) | PF_Masked;
		const FSoftTile Tile = { X, Y, XL, YL, U, V, UL, VL, Z, { TileColor.X, TileColor.Y, TileColor.Z }, { TileFog.X, TileFog.Y, TileFog.Z }, Flags };

		FSoftSpanRows Rows = { 0, 0, NULL };
		if (Span) { Rows.StartY = Span->StartY; Rows.EndY = Span->EndY; Rows.Index = (const FSoftSpan* const*)Span->Index; }
		SoftDrawTile(FrameTarget(Frame), Lighting, Tex, Tile, Span ? &Rows : NULL, Palettes, UseMMX != 0);
		unguard;
	}

	// USoftwareRenderDevice::Draw2DPoint (0x10023810): a solid box covering [X1,X2] x [Y1,Y2], clipped to the frame.
	void Draw2DPoint(FSceneNode* Frame, FPlane Colour, DWORD LineFlags, FLOAT X1, FLOAT Y1, FLOAT X2, FLOAT Y2, FLOAT Z)
	{
		guard(USoftwareRenderDevice::Draw2DPoint);
		const FColor C(Colour);
		const INT Left = SoftFloorish(X1), Top = SoftFloorish(Y1), Right = SoftFloorish(X2), Bottom = SoftFloorish(Y2);
		if (Right < 0 || Bottom < 0 || Left >= Frame->X || Top >= Frame->Y) return;
		const INT X0 = Max(Left, 0), Y0 = Max(Top, 0), X1c = Min(Right + 1, Frame->X), Y1c = Min(Bottom + 1, Frame->Y);
		const DWORD Pixel = SoftPixel((DWORD)C.R | (DWORD)C.G << 8 | (DWORD)C.B << 16, ColorBits);
		const FSoftTarget T = FrameTarget(Frame);
		BYTE* Dest = T.RowBytes(Y0) + X0 * Bpp();
		if (ColorBits == 32) SoftClear32((uint32_t*)Dest, W, X1c - X0, Y1c - Y0, Pixel);
		else SoftClear16((_WORD*)Dest, W, X1c - X0, Y1c - Y0, (_WORD)Pixel, false);
		unguard;
	}

	// USoftwareRenderDevice::Draw2DLine (0x1001e9a0). LINE_Transparent draws every other pixel; LINE_DepthCued takes the colour from a
	// brightness ramp indexed by depth.
	void Draw2DLine(FSceneNode* Frame, FPlane Colour, DWORD LineFlags, FVector P1, FVector P2)
	{
		guard(USoftwareRenderDevice::Draw2DLine);
		const FColor C(Colour);
		const DWORD Pixel = SoftPixel((DWORD)C.R | (DWORD)C.G << 8 | (DWORD)C.B << 16, ColorBits);
		const UBOOL Cued = (LineFlags & LINE_DepthCued) != 0;
		if (Cued && (!LineRampValid || LineRampPixel != Pixel))
		{
			SoftLineRamp(LineRamp, C.R / 255.f, C.G / 255.f, C.B / 255.f, ColorBits);
			LineRampPixel = Pixel; LineRampValid = 1;
		}
		SoftDrawLine(FrameTarget(Frame), (LineFlags & LINE_Transparent) != 0, Cued != 0, Pixel, LineRamp, P1.X, P1.Y, P1.Z, P2.X, P2.Y, P2.Z);
		unguard;
	}


	// USoftwareRenderDevice::DrawComplexSurface (0x1000d250): a BSP surface through its span buffer. The work is in SoftSurface.cpp.
	static void SurfaceTexture(FTextureInfo& Info, FSoftSurfaceTexture& T)
	{
		T.Palette = (const BYTE*)Info.Palette; T.PaletteKey = Info.PaletteCacheID;
		T.Pan[0] = Info.Pan.X; T.Pan[1] = Info.Pan.Y; T.Pan[2] = Info.Pan.Z;
		T.UScale = Info.UScale; T.VScale = Info.VScale; T.USize = Info.USize; T.VSize = Info.VSize;
		T.NumMips = Min<INT>(Info.NumMips, 12);
		for (INT i = 0; i < T.NumMips; i++)
		{
			const FMipmapBase* M = Info.Mips[i];
			T.Mips[i].Data = M->DataPtr; T.Mips[i].UBits = M->UBits; T.Mips[i].VBits = M->VBits;
		}
	}

	// Materials layer relief for one surface (see FSoftSurface::Relief): the texture's normal map at each mip's size, and the
	// linearised relief of the static lights reaching the surface, as the GPU path computes it per pixel:
	//   shade = 1 + BumpIntensity * (x * Ax + y * Ay) / max(sum w Lz, 0.25 sum w),  A = sum w L (in the texture's U, V axes),
	//   w = brightness x (1 - d/R)^2, L the direction to the light from the surface's centre.
	void Relief(FSceneNode* Frame, FSurfaceInfo& Surface, FSurfaceFacet& Facet, FSoftSurfaceTexture& Tex, FSoftSurface& S)
	{
		const FLOAT BI = Clamp(BumpIntensity, 0.f, 3.f);
		UTexture* Bump = Surface.Texture->Texture ? Surface.Texture->Texture->BumpMap : NULL;
		if (!Bump || BI <= 0.f || Frame->Mirror < 0.f || !Surface.LightMap || !UseMMX || ColorBits != 32 || (Surface.PolyFlags & (PF_Translucent | PF_Modulated))) return;
		if (Frame->Level != BumpLevel) { BumpCache.Clear(); BumpLevel = Frame->Level; }      // texture objects of an unloaded level may be reused
		const FNabBumpPlanes* P = BumpCache.Get(Bump); if (!P) return;
		UBOOL Any = 0;
		for (INT m = 0; m < Tex.NumMips; m++)
		{
			const INT w = 1 << Tex.Mips[m].UBits, h = 1 << Tex.Mips[m].VBits;
			for (size_t k = 0; k < P->X.size(); k++) if (P->USize[k] == w && P->VSize[k] == h) { Tex.BumpX[m] = (const int8_t*)&P->X[k][0]; Tex.BumpY[m] = (const int8_t*)&P->Y[k][0]; Any = 1; break; }
		}
		if (!Any) return;
		// The surface's centre and viewer-facing normal: a span-based device gets no valid Facet.Polys, so cast a ray through the middle of
		// the span buffer's middle row onto the surface plane (MapCoords: a point on the plane and the texture axes, camera space).
		FVector N = Facet.MapCoords.XAxis ^ Facet.MapCoords.YAxis; const FLOAT NL = appSqrt(N.X * N.X + N.Y * N.Y + N.Z * N.Z); if (NL < 1e-6f) return; N *= 1.f / NL;
		const FVector& O = Facet.MapCoords.Origin; if ((N | O) > 0.f) N = -N;
		const FSpanBuffer* Sp = Facet.Span; INT Row = (Sp->StartY + Sp->EndY) / 2; const FSpan* Run = NULL;
		for (INT y = Row; y < Sp->EndY && !Run; y++) Run = Sp->Index[y - Sp->StartY];
		if (!Run) for (INT y = Row - 1; y >= Sp->StartY && !Run; y--) { Run = Sp->Index[y - Sp->StartY]; Row = y; }
		if (!Run) return;
		const FVector Ray((0.5f * (Run->Start + Run->End) - Frame->FX2) / Frame->Proj.Z, (Row + 0.5f - Frame->FY2) / Frame->Proj.Z, 1.f);
		const FLOAT Den0 = Ray | N; if (Abs(Den0) < 1e-6f) return;
		const FVector C = Ray * ((O | N) / Den0); Lights.Refresh(Frame);
		FNabLightSel Sel[8]; const INT n = Lights.Select(Frame, FrameNo, C, N, 8, Sel); if (!n) return;
		auto Unit = [](const FVector& V) { const FLOAT L = appSqrt(V.X * V.X + V.Y * V.Y + V.Z * V.Z); return L > 1e-8f ? V * (1.f / L) : FVector(0, 0, 0); };   // (not the engine's exported SafeNormal: it faulted when called from here on ARM64)
		const FVector Tu = Unit(Facet.MapCoords.XAxis), Tv = Unit(Facet.MapCoords.YAxis);
		FLOAT Ax = 0.f, Ay = 0.f, Flat = 0.f, Ws = 0.f;
		for (INT i = 0; i < n; i++)
		{
			const FVector D = Sel[i].Pos - C; const FLOAT d = D.Size(); if (d < 1.f) continue;
			const FVector L = D / d; const FLOAT w = Sel[i].Lum * (Sel[i].Radius > 0.f ? Square(1.f - d / Sel[i].Radius) : 1.f);
			Ax += w * (L | Tu); Ay += w * (L | Tv); Flat += w * Max(L | N, 0.f); Ws += w;
		}
		const FLOAT Den = Max(Max(Flat, 0.5f * Ws), 0.0001f), K = BI * 16384.f / 127.f / Den;
		S.Relief = 1; S.ReliefX = appRound(Ax * K); S.ReliefY = appRound(Ay * K);
	}

	UBOOL SupportsTextureFormat(ETextureFormat Format) { return Format == TEXF_P8 || Format == TEXF_BGRA8_LM; }

	void DrawComplexSurface(FSceneNode* Frame, FSurfaceInfo& Surface, FSurfaceFacet& Facet)
	{
		guard(USoftwareRenderDevice::DrawComplexSurface);
		FSoftProfileScope Profile(FSoftProfile::SURFACE);
		FTextureInfo* Info = Surface.Texture;
		if (!Info || !Info->Palette || Info->Format != TEXF_P8 || !Info->NumMips || !Facet.Span) return;
		FSoftSurfaceTexture Tex = {}, Light = {}, Fog = {};
		SurfaceTexture(*Info, Tex);
		if (Surface.LightMap) SurfaceTexture(*Surface.LightMap, Light);
		if (Surface.FogMap) SurfaceTexture(*Surface.FogMap, Fog);

		FSoftSurface S;
		S.PolyFlags = Surface.PolyFlags; S.Texture = &Tex;
		const FColor& FC = Surface.FlatColor;
		S.FlatColor = (DWORD)FC.R | ((DWORD)FC.G << 8) | ((DWORD)FC.B << 16) | ((DWORD)FC.A << 24);
		S.LightMap = Surface.LightMap ? &Light : NULL; S.FogMap = Surface.FogMap ? &Fog : NULL;
		S.Selected = GIsEditor && (Surface.PolyFlags & PF_Selected);
		const FCoords& C = Facet.MapCoords;
		const FVector* V[4] = { &C.Origin, &C.XAxis, &C.YAxis, &C.ZAxis };
		for (INT i = 0; i < 4; i++) { S.MapCoords[3 * i] = V[i]->X; S.MapCoords[3 * i + 1] = V[i]->Y; S.MapCoords[3 * i + 2] = V[i]->Z; }
		S.Spans.StartY = Facet.Span->StartY; S.Spans.EndY = Facet.Span->EndY; S.Spans.Index = (const FSoftSpan* const*)Facet.Span->Index;
		Relief(Frame, Surface, Facet, Tex, S);

		FSoftSurfaceView View;
		View.FrameX = Frame->X; View.Proj[0] = Frame->Proj.X; View.Proj[1] = Frame->Proj.Y; View.Proj[2] = Frame->Proj.Z;
		View.FovAngle = Frame->Viewport && Frame->Viewport->Actor ? Frame->Viewport->Actor->FovAngle : 90.f;

		Surfaces.HighResSmooth = HighResTextureSmooth != 0; Surfaces.LowResSmooth = LowResTextureSmooth != 0;
		Surfaces.FastTranslucency = FastTranslucency != 0; Surfaces.DetailBias = DetailBias; Surfaces.Mmx = UseMMX != 0;
		Surfaces.Draw(FrameTarget(Frame), View, S);
		unguard;
	}
	// USoftwareRenderDevice::DrawGouraudPolygon (0x10001990): meshes. The work is in SoftMesh.cpp.
	void DrawGouraudPolygon(FSceneNode* Frame, FTextureInfo& Info, FTransTexture** Pts, int NumPts, DWORD PolyFlags, FSpanBuffer* Span)
	{
		guard(USoftwareRenderDevice::DrawGouraudPolygon);
		FSoftProfileScope Profile(FSoftProfile::MESH);
		if (NumPts < 3 || !Info.Palette || Info.Format != TEXF_P8 || !Info.NumMips) return;
		FSoftSurfaceTexture Tex = {};
		SurfaceTexture(Info, Tex);
		FSoftMeshVertex V[7]; const FSoftMeshVertex* P[7];
		const INT N = Min(NumPts, 7);		// the original fans at most 7 vertices
		for (INT i = 0; i < N; i++)
		{
			const FTransTexture& T = *Pts[i];
			V[i].ScreenX = T.ScreenX; V[i].ScreenY = T.ScreenY; V[i].IntY = T.IntY;
			V[i].Light[0] = T.Light.X; V[i].Light[1] = T.Light.Y; V[i].Light[2] = T.Light.Z;
			V[i].Fog[0] = T.Fog.X; V[i].Fog[1] = T.Fog.Y; V[i].Fog[2] = T.Fog.Z;
			V[i].U = T.U; V[i].V = T.V;
			P[i] = &V[i];
		}
		FSoftSpanRows Rows = { 0, 0, NULL };
		if (Span) { Rows.StartY = Span->StartY; Rows.EndY = Span->EndY; Rows.Index = (const FSoftSpan* const*)Span->Index; }
		Meshes.DrawPolygon(FrameTarget(Frame), Lighting, Tex, P, NumPts, PolyFlags, Span ? &Rows : NULL, UseMMX != 0);
		unguard;
	}
};

IMPLEMENT_CLASS(USoftwareRenderDevice);
