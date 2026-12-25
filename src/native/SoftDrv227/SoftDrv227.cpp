/*=============================================================================
	SoftDrv227: the Unreal software renderer for OldUnreal's Unreal 227 (227k), ported from that release's SoftDrv.dll (Windows x86) to
	portable C++ for Linux x86-64 and ARM64 (and the Android app, which runs the Linux ARM64 engine).

	227's SoftDrv.dll and UT 469e's are the same renderer: 227k's drawing routines are 469e's instruction for instruction except where this
	port follows 227 explicitly (FSoftTarget::Engine = SOFT_ENGINE_227; docs/RENDERERS.md, "Unreal 227"):
	  - DrawTile: the rectangle is clamped to the frame; a tile is drawn 1:1 within 0.0005 of its texture size or when the engine passes
	    PF_RenderHint; PF_AlphaBlend and PF_Highlighted pick the alpha palette (and the alpha blitter when 1:1); scaled PF_AlphaBlend tiles
	    are drawn masked;
	  - screen coordinates are floored where 469e rounds x - 0.5 (meshes, 2D points and lines); a shallow line going left reaches its end
	    column;
	  - BSP surfaces: no wrapping of the texture origin, the light map origin a whole number;
	  - DrawGouraudPolygon applies the texture's coordinate Modifier (227's FTextureInfo::Modifier).
	The drawing code is the one of the 469 port (src/native/SoftDrv: SoftDraw, SoftTile, SoftLine, SoftSurface, SoftSurfacePentium,
	SoftMesh, SoftHit), engine independent and checked against 227k's machine code as well (tests/native/softdrv227_*_test.py). This file
	is the 227 engine glue only.

	Not taken over from 227k's DLL, on purpose: its SetRes limit of 2048 x 1200 and DrawGouraudPolygon's refusal to draw meshes in a
	viewport taller than 1200 (both guard the original's fixed-size tables; the port's buffers grow with the frame).

	Frames go to the viewport's frame buffer: 227's SDLDrv hands a software device an SDL surface as ScreenPointer (its DIB section
	analog) when asked for BLIT_DibSection, and presents it in Unlock; WinDrv a DIB section. On Android NAB_SOFT_SHM selects the app's
	shared-memory presenter (src/native/common/NabFrameSink.h).
=============================================================================*/

#include <stddef.h>      // offsetof (the SDK headers use it without including it)
#include "Core.h"
#include "Engine.h"
#include "UnRender.h"
#ifndef RENDER_API
#define RENDER_API
#endif
#include "UnSpan.h"      // FSpan / FSpanBuffer
#include "../common/NabFrameSink.h"
#include "../common/NabVideoModes.h"
#include "../SoftDrv/SoftColor.h"
#include "../SoftDrv/SoftDraw.h"
#include "../SoftDrv/SoftHit.h"
#include "../SoftDrv/SoftLine.h"
#include "../SoftDrv/SoftMath.h"
#include "../SoftDrv/SoftMesh.h"
#include "../SoftDrv/SoftSurface.h"
#include "../SoftDrv/SoftTile.h"

#include <math.h>
#include <stdlib.h>
#ifdef _WIN32
#include <chrono>
#else
#include <sys/time.h>
#endif

#if ENGINE_VERSION != 227
#error SoftDrv227 is the Unreal 227 device: build it against the OldUnreal 227 SDK (src/native/SoftDrv is the 469 one)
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
	static double Now() { timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec * 1e-6; }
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

struct FSoftProfileScope
{
	int Slot; double Start;
	explicit FSoftProfileScope(int InSlot) : Slot(InSlot), Start(GSoftProfile.Enabled ? FSoftProfile::Now() : 0) {}
	~FSoftProfileScope() { if (GSoftProfile.Enabled) { GSoftProfile.Spent[Slot] += FSoftProfile::Now() - Start; GSoftProfile.Calls[Slot]++; } }
};

extern "C" { void autoInitializeRegistrantsSoftDrv(void); }
#define AUTO_INITIALIZE_REGISTRANTS_SOFTDRV autoInitializeRegistrantsSoftDrv();

IMPLEMENT_PACKAGE(SoftDrv);

static_assert(sizeof(FSoftSpan) == sizeof(FSpan) && offsetof(FSoftSpan, Start) == offsetof(FSpan, Start) &&
              offsetof(FSoftSpan, End) == offsetof(FSpan, End) && offsetof(FSoftSpan, Next) == offsetof(FSpan, Next),
              "FSoftSpan must match the engine's FSpan");

/*-----------------------------------------------------------------------------
	The device.
-----------------------------------------------------------------------------*/

class USoftwareRenderDevice : public URenderDevice
{
	DECLARE_CLASS(USoftwareRenderDevice, URenderDevice, CLASS_Config, SoftDrv)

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
	// Options of this port: the pixel format (32, 16 or 15; NAB_SOFT_COLORBITS overrides) and the original's MMX code or its plain
	// Pentium code where they differ (NAB_SOFT_MMX=0|1 overrides). The original chose these from the display mode and the CPU.
	INT ColorBits;
	UBOOL UseMMX;
	INT AllocBits = 0;
	UBOOL Started = 0;

	uint32_t LineRamp[256]; DWORD LineRampPixel;
	UBOOL LineRampValid;

	INT LockCount;

	USoftwareRenderDevice() : W(0), H(0), Color(NULL), Shown(NULL), LineRampPixel(0), LineRampValid(0), LockCount(0) {}

	INT Bpp() const { return ColorBits == 32 ? 4 : 2; }
	FSoftTarget FrameTarget(const FSceneNode* Frame) const
	{
		FSoftTarget T = { Color + ((size_t)Frame->YB * W + Frame->XB) * Bpp(), W, Frame->X, Frame->Y, ColorBits };
		T.Engine = SOFT_ENGINE_227;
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
		ColorBits = 32; UseMMX = 1;
		unguard;
	}

	/*-------------------------------------------------------------------------
		Lifetime.
	-------------------------------------------------------------------------*/

	// USoftwareRenderDevice::Init (227k 0x100234a0): what the device reports about itself, then SetRes.
	UBOOL Init(UViewport* InViewport, INT NewX, INT NewY, INT NewColorBytes, UBOOL Fullscreen)
	{
		guard(USoftwareRenderDevice::Init);
		if (const char* E = getenv("NAB_SOFT_COLORBITS")) ColorBits = atoi(E);
		if (const char* E = getenv("NAB_SOFT_MMX")) UseMMX = atoi(E) != 0;
		if (ColorBits != 16 && ColorBits != 15) ColorBits = 32;
		debugf(TEXT("Initializing SoftDrv (software renderer for Unreal 227, %d-bit colour, %s code)..."), ColorBits, UseMMX ? TEXT("MMX") : TEXT("Pentium"));
		Viewport = InViewport;
		DecompFormat = TEXF_P8;
		SpanBased = 1; FullscreenOnly = 0; SupportsNoClipRender = 0;
		SupportsFogMaps = UseMMX;		// (the original: GIsMMX)
		SupportsDistanceFog = 0; LegacyRenderingOnly = 1;
		SupportsTC = 0; SupportsNewBTC = 0; SupportsHDLightmaps = 0;
		Sink.Open("SoftDrv");
		const UBOOL Ok = SetRes(NewX, NewY, 0, Fullscreen);		// the depth comes from ColorBits, not from the client's setting
		if (!Ok) GWarn->Logf(TEXT("SoftDrv: SetRes failed"));
		Started = 1;
		return Ok;
		unguard;
	}

	// SETRES WxHx32 / WxHx16 switches between 32 bits and 16 (5-6-5, or 5-5-5 when ColorBits is 15 already) and saves the choice.
	UBOOL SetRes(INT NewX, INT NewY, INT NewColorBytes, UBOOL Fullscreen)
	{
		guard(USoftwareRenderDevice::SetRes);
		if (Started && (NewColorBytes == 4 || NewColorBytes == 2))
		{
			const INT Bits = NewColorBytes == 4 ? 32 : (ColorBits == 15 ? 15 : 16);
			if (Bits != ColorBits) { ColorBits = Bits; SaveConfig(); }
		}
		// The original's minimum outside the editor: 320 x 200.
		if (!GIsEditor) { NewX = Max(NewX, 320); NewY = Max(NewY, 200); }
		// The original's request: a DIB section in a window, DirectDraw fullscreen (227's SDLDrv serves both from an SDL surface).
		if (!Viewport->ResizeViewport(Fullscreen ? (BLIT_Fullscreen | BLIT_DirectDraw) : BLIT_DibSection, (NewX + 1) & ~1, NewY, 4)) return 0;
		W = Viewport->SizeX; H = Viewport->SizeY;
		Allocate();
		return 1;
		unguard;
	}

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
	void Flush(UBOOL AllowPrecache) { Palettes.Clear(); Surfaces.Flush(); Meshes.Flush(); }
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

	FSoftHitRect HitRect() const
	{
		const FSoftHitRect R = { Color, W, Viewport->HitX, Viewport->HitY, Min<INT>(Viewport->HitXL, FSoftHitTest::MAX_SIZE), Min<INT>(Viewport->HitYL, FSoftHitTest::MAX_SIZE), Bpp() };
		return R;
	}
	void PushHit(const BYTE* Data, INT Count) { Hits.Push(Data, Count, HitRect()); }
	void PopHit(INT Count, UBOOL bForce) { Hits.Pop(Count, bForce != 0, HitRect()); }

	// ReadPixels (227k 0x1001d7b0): as 469e (B,G,R,A bytes); the gamma flag is not looked at, as in the original.
	void ReadPixels(FColor* Pixels, UBOOL bGammaCorrectOutput)
	{
		for (INT i = 0; i < W * H; i++)
		{
			if (ColorBits == 32) { ((DWORD*)Pixels)[i] = ((DWORD*)Color)[i]; continue; }
			const _WORD p = ((_WORD*)Color)[i];
			Pixels[i] = ColorBits == 16 ? FColor((BYTE)(p << 3 & 0xF8), (BYTE)(p >> 3 & 0xFC), (BYTE)(p >> 8 & 0xF8), 255)
			                            : FColor((BYTE)(p << 3 & 0xF8), (BYTE)(p >> 2 & 0xF8), (BYTE)(p >> 7 & 0xF8), 255);
		}
	}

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

	// USoftwareRenderDevice::Lock (227k 0x100235e0): as 469e's.
	void Lock(FPlane FlashScale, FPlane FlashFog, FPlane ScreenClear, DWORD RenderLockFlags, BYTE* HitData, INT* HitSize)
	{
		guard(USoftwareRenderDevice::Lock);
		check(Viewport);
		LockCount++;
		if (ColorBits != AllocBits || W != Viewport->SizeX || H != Viewport->SizeY) { W = Viewport->SizeX; H = Viewport->SizeY; Allocate(); }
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

	void ClearZ(FSceneNode* Frame) {}

	/*-------------------------------------------------------------------------
		DrawTile (227k 0x1001aed0): HUD, fonts, menus and sprites. The work is in SoftDraw.cpp.
	-------------------------------------------------------------------------*/

	void DrawTile(FSceneNode* Frame, FTextureInfo& Info, FLOAT X, FLOAT Y, FLOAT XL, FLOAT YL, FLOAT U, FLOAT V, FLOAT UL, FLOAT VL,
	              FSpanBuffer* Span, FLOAT Z, FPlane TileColor, FPlane TileFog, DWORD PolyFlags)
	{
		guard(USoftwareRenderDevice::DrawTile);
		FSoftProfileScope Profile(FSoftProfile::TILE);
		if (Info.Format == TEXF_BGRA8) { DrawColorTile(Frame, Info, X, Y, XL, YL, U, V, UL, VL, Span, Z, TileColor, TileFog, PolyFlags); return; }
		if (!Info.Palette || Info.Format != TEXF_P8) return;

		FSoftMip Mips[MAX_MIPS];
		const INT NumMips = Min<INT>(Info.NumMips, MAX_MIPS);
		for (INT i = 0; i < NumMips; i++)
		{
			const FMipmapBase* M = Info.Mips[i];
			if (!M) { Mips[i].Data = NULL; Mips[i].USize = Mips[i].VSize = 1; Mips[i].UBits = 0; continue; }		// (227 skips a missing mip)
			Mips[i].Data = M->DataPtr; Mips[i].USize = M->USize; Mips[i].VSize = M->VSize; Mips[i].UBits = M->UBits;
		}
		if (!NumMips || !Mips[0].Data) return;
		FSoftTexture Tex;
		Tex.Palette = (const BYTE*)Info.Palette; Tex.CacheID = Info.CacheID; Tex.UScale = Info.UScale; Tex.VScale = Info.VScale;
		Tex.NumMips = NumMips; Tex.Mips = Mips;
		const FSoftTile Tile = { X, Y, XL, YL, U, V, UL, VL, Z, { TileColor.X, TileColor.Y, TileColor.Z }, { TileFog.X, TileFog.Y, TileFog.Z }, PolyFlags };

		FSoftSpanRows Rows = { 0, 0, NULL };
		if (Span) { Rows.StartY = Span->StartY; Rows.EndY = Span->EndY; Rows.Index = (const FSoftSpan* const*)Span->Index; }
		SoftDrawTile(FrameTarget(Frame), Lighting, Tex, Tile, Span ? &Rows : NULL, Palettes, UseMMX != 0);
		unguard;
	}

	// A tile with a true colour texture (videos), which the original does not draw (SoftColor.h).
	void DrawColorTile(FSceneNode* Frame, FTextureInfo& Info, FLOAT X, FLOAT Y, FLOAT XL, FLOAT YL, FLOAT U, FLOAT V, FLOAT UL, FLOAT VL,
	                   FSpanBuffer* Span, FLOAT Z, FPlane TileColor, FPlane TileFog, DWORD PolyFlags)
	{
		const FMipmapBase* M = Info.NumMips > 0 ? Info.Mips[0] : NULL;
		if (!M || !M->DataPtr) return;
		const FSoftColorTexture Tex = { (const uint32_t*)M->DataPtr, M->USize, M->VSize, M->USize, Info.UScale, Info.VScale };
		const FSoftTile Tile = { X, Y, XL, YL, U, V, UL, VL, Z, { TileColor.X, TileColor.Y, TileColor.Z }, { TileFog.X, TileFog.Y, TileFog.Z }, PolyFlags };
		FSoftSpanRows Rows = { 0, 0, NULL };
		if (Span) { Rows.StartY = Span->StartY; Rows.EndY = Span->EndY; Rows.Index = (const FSoftSpan* const*)Span->Index; }
		SoftDrawColorTile(FrameTarget(Frame), Lighting, Tex, Tile, Span ? &Rows : NULL);
	}

	// Draw2DPoint (227k 0x10022ef0): a solid box covering [X1,X2] x [Y1,Y2] (floored), clipped to the frame.
	void Draw2DPoint(FSceneNode* Frame, FPlane Colour, DWORD LineFlags, FLOAT X1, FLOAT Y1, FLOAT X2, FLOAT Y2, FLOAT Z)
	{
		guard(USoftwareRenderDevice::Draw2DPoint);
		const FColor C(Colour);
		const INT Left = SoftFloor227(X1), Top = SoftFloor227(Y1), Right = SoftFloor227(X2), Bottom = SoftFloor227(Y2);
		if (Right < 0 || Bottom < 0 || Left >= Frame->X || Top >= Frame->Y) return;
		const INT X0 = Max(Left, 0), Y0 = Max(Top, 0), X1c = Min(Right + 1, Frame->X), Y1c = Min(Bottom + 1, Frame->Y);
		const DWORD Pixel = SoftPixel((DWORD)C.R | (DWORD)C.G << 8 | (DWORD)C.B << 16, ColorBits);
		const FSoftTarget T = FrameTarget(Frame);
		BYTE* Dest = T.RowBytes(Y0) + X0 * Bpp();
		if (ColorBits == 32) SoftClear32((uint32_t*)Dest, W, X1c - X0, Y1c - Y0, Pixel);
		else SoftClear16((_WORD*)Dest, W, X1c - X0, Y1c - Y0, (_WORD)Pixel, false);
		unguard;
	}

	// Draw2DLine (227k 0x1001dfc0). LINE_Transparent draws every other pixel; LINE_DepthCued takes the colour from a brightness ramp.
	void Draw2DLine(FSceneNode* Frame, FPlane Colour, DWORD LineFlags, FVector P1, FVector P2)
	{
		guard(USoftwareRenderDevice::Draw2DLine);
		const FColor C(Colour);
		const DWORD Pixel = SoftPixel((DWORD)C.R | (DWORD)C.G << 8 | (DWORD)C.B << 16, ColorBits);
		const UBOOL Cued = (LineFlags & LINE_DepthCued) != 0;
		if (Cued && (!LineRampValid || LineRampPixel != Pixel))
		{
			SoftLineRamp(LineRamp, C.R / 255.f, C.G / 255.f, C.B / 255.f, ColorBits, SOFT_ENGINE_227);
			LineRampPixel = Pixel; LineRampValid = 1;
		}
		SoftDrawLine(FrameTarget(Frame), (LineFlags & LINE_Transparent) != 0, Cued != 0, Pixel, LineRamp, P1.X, P1.Y, P1.Z, P2.X, P2.Y, P2.Z);
		unguard;
	}

	// DrawComplexSurface (227k 0x1000c7f0): a BSP surface through its span buffer. The work is in SoftSurface.cpp.
	static void SurfaceTexture(FTextureInfo& Info, FSoftSurfaceTexture& T)
	{
		T.Palette = (const BYTE*)Info.Palette; T.PaletteKey = Info.PaletteCacheID;
		T.Pan[0] = Info.Pan.X; T.Pan[1] = Info.Pan.Y; T.Pan[2] = Info.Pan.Z;
		T.UScale = Info.UScale; T.VScale = Info.VScale; T.USize = Info.USize; T.VSize = Info.VSize;
		T.NumMips = 0;
		for (INT i = 0; i < Min<INT>(Info.NumMips, 12) && Info.Mips[i]; i++, T.NumMips++)
		{
			const FMipmapBase* M = Info.Mips[i];
			T.Mips[i].Data = M->DataPtr; T.Mips[i].UBits = M->UBits; T.Mips[i].VBits = M->VBits;
		}
	}

	void DrawComplexSurface(FSceneNode* Frame, FSurfaceInfo& Surface, FSurfaceFacet& Facet)
	{
		guard(USoftwareRenderDevice::DrawComplexSurface);
		FSoftProfileScope Profile(FSoftProfile::SURFACE);
		FTextureInfo* Info = Surface.Texture;
		if (!Info || !Info->Palette || Info->Format != TEXF_P8 || !Info->NumMips || !Info->Mips[0] || !Facet.Span) return;
		FSoftSurfaceTexture Tex = {}, Light = {}, Fog = {};
		SurfaceTexture(*Info, Tex);
		// Light and fog maps as the original reads them: 4 bytes a texel (227 builds them in its classic format for a device without
		// SupportsHDLightmaps).
		const UBOOL HasLight = Surface.LightMap && Surface.LightMap->NumMips && Surface.LightMap->Mips[0];
		const UBOOL HasFog = Surface.FogMap && Surface.FogMap->NumMips && Surface.FogMap->Mips[0];
		if (HasLight) SurfaceTexture(*Surface.LightMap, Light);
		if (HasFog) SurfaceTexture(*Surface.FogMap, Fog);

		FSoftSurface S;
		S.PolyFlags = Surface.PolyFlags; S.Texture = &Tex;
		const FColor& FC = Surface.FlatColor;
		S.FlatColor = (DWORD)FC.R | ((DWORD)FC.G << 8) | ((DWORD)FC.B << 16) | ((DWORD)FC.A << 24);
		S.LightMap = HasLight ? &Light : NULL; S.FogMap = HasFog ? &Fog : NULL;
		S.Selected = GIsEditor && (Surface.PolyFlags & PF_Selected);
		const FCoords& C = Facet.MapCoords;
		const FVector* V[4] = { &C.Origin, &C.XAxis, &C.YAxis, &C.ZAxis };
		for (INT i = 0; i < 4; i++) { S.MapCoords[3 * i] = V[i]->X; S.MapCoords[3 * i + 1] = V[i]->Y; S.MapCoords[3 * i + 2] = V[i]->Z; }
		S.Spans.StartY = Facet.Span->StartY; S.Spans.EndY = Facet.Span->EndY; S.Spans.Index = (const FSoftSpan* const*)Facet.Span->Index;

		FSoftSurfaceView View;
		View.FrameX = Frame->X; View.Proj[0] = Frame->Proj.X; View.Proj[1] = Frame->Proj.Y; View.Proj[2] = Frame->Proj.Z;
		View.FovAngle = Frame->Viewport && Frame->Viewport->Actor ? Frame->Viewport->Actor->FovAngle : 90.f;

		Surfaces.HighResSmooth = HighResTextureSmooth != 0; Surfaces.LowResSmooth = LowResTextureSmooth != 0;
		Surfaces.FastTranslucency = FastTranslucency != 0; Surfaces.DetailBias = DetailBias; Surfaces.Mmx = UseMMX != 0;
		Surfaces.Draw(FrameTarget(Frame), View, S);
		unguard;
	}

	// DrawGouraudPolygon (227k 0x10001670): meshes. The texture's Modifier (227) moves the vertices' texture coordinates first; the
	// original writes them back into the engine's vertices, and so does this. The work is in SoftMesh.cpp.
	void DrawGouraudPolygon(FSceneNode* Frame, FTextureInfo& Info, FTransTexture** Pts, int NumPts, DWORD PolyFlags, FSpanBuffer* Span)
	{
		guard(USoftwareRenderDevice::DrawGouraudPolygon);
		FSoftProfileScope Profile(FSoftProfile::MESH);
		if (Info.Modifier)
		{
			const FCoords2D& M = *Info.Modifier;
			const float MF[6] = { M.Origin.X, M.Origin.Y, M.XAxis.X, M.XAxis.Y, M.YAxis.X, M.YAxis.Y };
			for (INT i = 0; i < NumPts; i++) SoftModifyUV227(MF, Info.USize, Info.VSize, Pts[i]->U, Pts[i]->V);
		}
		if (NumPts < 3 || !Info.Palette || Info.Format != TEXF_P8 || !Info.NumMips || !Info.Mips[0]) return;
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
