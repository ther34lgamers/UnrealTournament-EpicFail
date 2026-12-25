/*=============================================================================
	AXOpenGLDrv: the fork of NabGpuDrv (src/native/NabGpuDrv) for the lighting experiments; docs/RENDERERS.md. Package and class
	AXOpenGLDrv.NabGpuRenderDevice; its executor is src/native/AXOpenGLExec, its stream AXOpenGLStream.h. Inside, the names are
	NabGpuDrv's (NabGpu..., NABGPU_..., the NAB_GPU_ and NABGPU_ environment variables), so that a diff against NabGpuDrv.cpp shows what
	the fork changed (marked "AX:"). NabGpuDrv's own description follows.

	NabGpuDrv: the engine side of the GPU path. A RenderDevice that does not rasterise: it records each frame into a command stream
	(src/native/common/NabGpuStream.h: texture uploads, draw batches, flash) in a memory-mapped ring that an executor replays with GLES 3
	(src/native/NabGpuExec). The engine runs in a glibc process that cannot load Android's GPU drivers; the executor lives in the app.

	Semantics follow NabSoftDrv (BSP surfaces: diffuse * macro * lightmap + fog map; meshes: vertex light + fog; tiles; lines/points;
	flash); the executor reproduces the software device's blend rules. NAB_GPU_SHM=<path> selects the stream file.

	Materials (src/native/common/NabMaterials.h; NAB RePumped's materials layer on 469, Unreal Gold's UGoldMaterials on 227): a BSP surface
	whose texture's normal map (BumpMap) comes from a NabNrm package is drawn with it, its material values and the strongest static
	lights reaching it (up to 8 per surface, 16 per batch); the executor shades relief and reflections as NAB's patched XOpenGLDrv does.
	Mesh textures likewise (stream v10): the vertex normals go along, the light set is chosen per mesh actor (4 lights), and relief and
	reflections are multiplied by the vertex light.
	BumpIntensity / SpecularIntensity (config, live) scale them.

	XOpenGLDrv parity (the desktop's renderer, on UT 469): brightness as XOpenGL's gamma ((Brightness + 0.1) x GammaMultiplier, on every
	draw but modulated ones), detail textures (DetailMax layers, XOpenGL's near fade and HSV modulation), coronas, volumetric lighting
	and shiny surfaces enabled as in XOpenGL, anisotropic filtering (MaxAnisotropy), multisampling (UseAA, NumAASamples) and
	screenshots (ReadPixels, through the executor). Not on 469 XOpenGL either: distance fog and environment maps (227 / unimplemented).

	One source, two devices: built against the OldUnreal UT 469 SDK it is a URenderDeviceOldUnreal469, against the Unreal 227 SDK a
	227 URenderDevice (the SDK's ENGINE_VERSION decides, as in XOpenGLDrv's own source). 227 gets the same drawing, the materials for
	NabNrm normal maps included; other normal maps it draws as 227's own bump maps, on BSP surfaces and meshes, as its XOpenGLDrv does (BumpMaps;
	FSurfaceInfo.BumpMap / the mesh texture's BumpMap, lit by the level's static lights that have a NormalLightRadius), its straight
	alpha blending, its distance fog (PreDrawGouraud / PostDrawGouraud) and its HD light maps. Its other extensions (clip planes,
	mesh lists, render targets) are not used yet: the device leaves them to the engine's own code paths (LegacyRenderingOnly).
=============================================================================*/

#include <stddef.h>
#include "Core.h"
#include "Engine.h"
#include "UnRender.h"
#if ENGINE_VERSION == 227
# define NAB_BC1_PUNCH 1                           // 227's BC1 has the transparent fourth entry (its XOpenGLDrv uploads it as RGBA; no BC1_PA in its textures)
#endif
#include "../common/NabTexDecode.h"
#include "AXOpenGLStream.h"
#include "../common/NabGpuShare.h"
#include "../common/NabVideoModes.h"

#if ENGINE_VERSION == 227
# define NABGPU_227 1
typedef URenderDevice FNabGpuDeviceBase;
#else
# define NABGPU_227 0
typedef URenderDeviceOldUnreal469 FNabGpuDeviceBase;
#endif
#define NABGPU_MATERIALS 1
#include "../common/NabMaterials.h"
#if !NABGPU_227
#include "../common/NabDistFog.h"
#endif
#define EX_DRIVER "AXOpenGLDrv"
#include "../XOpenGLDrvEX/EXPixelLight.h"      // AX: meshes lit per pixel (the engine side, shared with XOpenGLDrvEX)

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C" { void autoInitializeRegistrantsAXOpenGLDrv(void); }
#define AUTO_INITIALIZE_REGISTRANTS_AXOPENGLDRV autoInitializeRegistrantsAXOpenGLDrv();
IMPLEMENT_PACKAGE(AXOpenGLDrv);

static double NowSeconds() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static inline FLOAT Sat(FLOAT f) { return f < 0.f ? 0.f : (f > 1.f ? 1.f : f); }

class UNabGpuRenderDevice : public FNabGpuDeviceBase
{
	DECLARE_CLASS(UNabGpuRenderDevice, FNabGpuDeviceBase, CLASS_Config, AXOpenGLDrv)

	INT W, H;
	INT LockCount;
	FPlane FlashScale, FlashFog; UBOOL FlashSent;     // FlashSent: EndFlash applied this frame's flash (OP_FLASH)

	// The stream.
	NabGpuHeader* Hdr; BYTE* Ring; size_t MapBytes; uint64_t WPos; UBOOL Active; DWORD LastBeat, LastEpoch; double LastBeatTime;
	double NextConnect = 0; UBOOL WaitLogged = 0;                                  // asking the executor for the stream (OpenStream)
	std::unordered_map<QWORD, DWORD> TexIds; DWORD NextId; UBOOL ArrowSent;
	std::unordered_map<QWORD, UINT> TexTags;                                       // the RenderTag (227) or RealtimeChangeCount (469) each texture was last sent with

	// The draw batch being collected (and the level-light indices of its light set).
	struct FBatch { NabGpuDraw D; std::vector<NabGpuVertex> V; std::vector<float> N; UBOOL Open; std::vector<INT> LightIds; std::vector<INT> Surfs; } B;   // N: BUMP227 mesh normals; Surfs: material surfaces drawn (NABGPU_LIGHT_LOG)

	// Materials.
	FLOAT BumpIntensity, SpecularIntensity;
	BITFIELD PixelLighting;        // AX: meshes lit per pixel (EXPixelLight.h; 469 and 227 on Linux/Android)
	FLOAT PixelWrap, PixelFill, PixelHemisphere, PixelHighlight, PixelIndirect;      // AX: as XOpenGLDrvEX's (docs/RENDERERS.md)
#if NABGPU_227
	UBOOL BumpMaps;                                 // XOpenGLDrv's option: 227 bump maps (BSP surfaces and meshes)
	// The level's normal-mapping lights, collected as 227's XOpenGLDrv does (static or immovable, lit, NormalLightRadius set).
	struct FBumpLight { FVector Pos; FLOAT Radius, R, G, B, Bright; INT Zone; UBOOL ZoneOnly, Sun; };
	TArray<FBumpLight> BumpLights; ULevel* BumpLevel = NULL; INT BumpLevelActors = -1; INT BumpCollectZone = 0;
#endif
	// XOpenGL parity options.
	INT DetailMax, NumAASamples; FLOAT MaxAnisotropy, GammaMultiplier; UBOOL UseAA, PreciseDepth;
#if NABGPU_MATERIALS
	FNabLights Lights;
	// Materials on meshes (MeshLights): one light set per mesh actor on 227 (BeginMeshDraw), per mesh batch on 469 (DrawGouraudTriangles),
	// else per 256-unit world cell and frame.
	struct FMeshCell { INT N; FNabLightSel Sel[9]; };
	INT MeshLightsMax = 4;          // lights per mesh actor (cell): the shading's cost is per light and pixel (NABGPU_MESH_LIGHTS=1..8)
	std::unordered_map<QWORD, FMeshCell> MeshCells; FSceneNode* MeshCellFrame = NULL; DWORD MeshCellFrameNo = ~0u;
	AActor* MeshOwner = NULL; UBOOL MeshGroupSet = 0; FMeshCell MeshGroup;      // 227: one light set per mesh actor (BeginMeshDraw .. EndMeshDraw)
	UBOOL MeshBatch = 0; FVector MeshBatchC; FLOAT MeshBatchR = 0.f;              // 469: one per mesh batch (DrawGouraudTriangles)
	// NABGPU_MESHSET_LOG=<part of a texture name>: every 60 frames, in how many frames that mesh texture's polygons had more than one
	// light set (a seam across the mesh) and in how many its set differed from the previous frame's; polygons within 150 units of the
	// camera only, i.e. the first-person weapon (debugging its shading)
	const char* MeshSetLog = getenv("NABGPU_MESHSET_LOG"); std::vector<QWORD> MeshSetCur; QWORD MeshSetIdx = 0, MeshSetIdxPrev = 0; INT MeshSetFrames = 0, MeshSetSeams = 0, MeshSetChanges = 0, MeshSetSeen = 0; FLOAT MeshSetJump = 0.f; std::unordered_map<INT, FLOAT> MeshSetLum, MeshSetLumPrev;
#endif
	DWORD FrameNo = 0;
	// NABGPU_TRACE=<frame>: that frame's scene nodes, Z clears, clip planes and world surfaces in the log (debugging; 227)
	bool Tracing() { static const INT T = getenv("NABGPU_TRACE") ? atoi(getenv("NABGPU_TRACE")) : -1; return (INT)FrameNo == T; }
	// Light sets of material draws: one per BSP surface, fixed per level (FNabLights::SelectSurface), and a material draw joins a batch only
	// with the same set, so what lights a surface does not depend on the view or on what else is drawn. NABGPU_SURF_LIGHTS=0: the old way
	// (lights chosen at the clipped polygons' centre, batches sharing the union of their lights). NABGPU_LIGHT_LOG=1: every 60 frames, how
	// many material surfaces were shaded with another set of lights than in the frame before.
	bool OldLights = getenv("NABGPU_SURF_LIGHTS") && atoi(getenv("NABGPU_SURF_LIGHTS")) == 0, LightLog = getenv("NABGPU_LIGHT_LOG") != NULL;
	std::unordered_map<INT, QWORD> LightSetCur, LightSetPrev; QWORD LightLogSeen = 0, LightLogChanged = 0, LightLogDraws = 0, LightLogBatches = 0; INT LightLogFrames = 0;

	INT FramesThisSecond, TotalFrames; double LastReport;
	UBOOL UseMips;

	UNabGpuRenderDevice() : W(0), H(0), LockCount(0), Hdr(NULL), Ring(NULL), MapBytes(0), WPos(0), Active(0), LastBeat(0), LastEpoch(0), LastBeatTime(0), NextId(0), ArrowSent(0),
		FramesThisSecond(0), TotalFrames(0), LastReport(0) { B.Open = 0; }

	void StaticConstructor()
	{
		guard(UNabGpuRenderDevice::StaticConstructor);
		new(GetClass(), TEXT("UseMips"), RF_Public) UBoolProperty(CPP_PROPERTY(UseMips), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("BumpIntensity"), RF_Public) UFloatProperty(CPP_PROPERTY(BumpIntensity), TEXT("Options"), CPF_Config);
#if NABGPU_227
		new(GetClass(), TEXT("BumpMaps"), RF_Public) UBoolProperty(CPP_PROPERTY(BumpMaps), TEXT("Options"), CPF_Config);
		BumpMaps = 1;
#endif
		new(GetClass(), TEXT("SpecularIntensity"), RF_Public) UFloatProperty(CPP_PROPERTY(SpecularIntensity), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("PixelLighting"), RF_Public) UBoolProperty(CPP_PROPERTY(PixelLighting), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("PixelWrap"), RF_Public) UFloatProperty(CPP_PROPERTY(PixelWrap), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("PixelFill"), RF_Public) UFloatProperty(CPP_PROPERTY(PixelFill), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("PixelHemisphere"), RF_Public) UFloatProperty(CPP_PROPERTY(PixelHemisphere), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("PixelHighlight"), RF_Public) UFloatProperty(CPP_PROPERTY(PixelHighlight), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("PixelIndirect"), RF_Public) UFloatProperty(CPP_PROPERTY(PixelIndirect), TEXT("Options"), CPF_Config);
		PixelLighting = 1; PixelWrap = 1.0f; PixelFill = 0.15f; PixelHemisphere = 0.175f; PixelHighlight = 0.0f; PixelIndirect = 0.3f;
		new(GetClass(), TEXT("DetailMax"), RF_Public) UIntProperty(CPP_PROPERTY(DetailMax), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("UseAA"), RF_Public) UBoolProperty(CPP_PROPERTY(UseAA), TEXT("Options"), CPF_Config);
		// PreciseDepth: reversed Z with a float depth buffer where the GPU has clip control (no depth fighting of close surfaces far
		// away, as DS9's shuttle at 2000-6000 units under a zoomed camera); off, or without clip control: XOpenGLDrv's 24-bit depth.
		new(GetClass(), TEXT("PreciseDepth"), RF_Public) UBoolProperty(CPP_PROPERTY(PreciseDepth), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("NumAASamples"), RF_Public) UIntProperty(CPP_PROPERTY(NumAASamples), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("MaxAnisotropy"), RF_Public) UFloatProperty(CPP_PROPERTY(MaxAnisotropy), TEXT("Options"), CPF_Config);
		new(GetClass(), TEXT("GammaMultiplier"), RF_Public) UFloatProperty(CPP_PROPERTY(GammaMultiplier), TEXT("Options"), CPF_Config);
		SpanBased = 0; FullscreenOnly = 0; SupportsFogMaps = 1; SupportsDistanceFog = 0;      // (227: on, below) VolumetricLighting = 1; ShinySurfaces = 1;
		Coronas = 1; HighDetailActors = 1; SupportsLazyTextures = 0; PrefersDeferredLoad = 0; DetailTextures = 1; SupportsTC = 1;
		UseMips = 1; BumpIntensity = 1.5f; SpecularIntensity = 1.0f;
		// XOpenGL's defaults (anisotropy: the desktop's 8). UseAA off as in XOpenGL: the target is already drawn at the screen's resolution
		// (Adreno 650, 2560x1600 target: 82 fps without, 58 with 4x MSAA).
		DetailMax = 2; UseAA = 0; PreciseDepth = 1; NumAASamples = 4; MaxAnisotropy = 8.f; GammaMultiplier = 1.75f;
#if NABGPU_227
		GammaMultiplier = 2.0f;          // what Unreal 227's shipped ini (DefaultLinux.ini) gives XOpenGLDrv
#endif
#if NABGPU_227
		// The engine decompresses what the device does not take (BC4 and newer) to true-colour RGBA8; S3TC BC1-3 is decoded here.
		// Straight alpha blending (PF_AlphaBlend) and HD light maps (TEXF_RGB10A2_LM) are drawn; no render-side mesh clipping yet: the
		// engine keeps its own path for that.
		NeedsMaskedFonts = 0; UseLightmapAtlas = 0; MaxTextureSize = 4096; SupportsNewBTC = 0; DecompFormat = TEXF_RGBA8_; SupportsDistanceFog = 1;
		SupportsHDLightmaps = 1; UnsupportHDLightFlags = 0; SupportsAlphaBlend = 1; LegacyRenderingOnly = 0; SupportsNoClipRender = 0; MeshDetailTextures = 0;
#else
		NeedsMaskedFonts = 0; UseLightmapAtlas = 0; SupportsUpdateTextureRect = 0; SupportsStaticBsp = 0; SupportsDrawTileList = 0; UseAmbientlessLightmaps = 0; MaxTextureSize = 4096;
#endif
		unguard;
	}

	/*-------------------------------------------------------------------------
		The ring.
	-------------------------------------------------------------------------*/

	// The stream's memory comes from the executor (NabGpuShare.h: never a file on storage, which the ring would wear). Asked for at Init,
	// then once a frame, at most every 0.2 s, until an executor answers: on Android the app's screen, and with it the executor, may start
	// after the engine.
	void OpenStream()
	{
		const char* path = getenv("NAB_GPU_SHM"); if (!path || !*path || Hdr) return;
		const double now = NowSeconds(); if (now < NextConnect) return; NextConnect = now + 0.2;
		const size_t Want = NABGPU_HEADER + (size_t)NABGPU_RING_BYTES; uint64_t Bytes = 0;
		const int fd = nabgpu_share_receive(path, &Bytes, 100);
		if (fd < 0) { if (!WaitLogged) { WaitLogged = 1; debugf(TEXT("AXOpenGLDrv: waiting for the executor to hand over the stream (%s.sock)"), ANSI_TO_TCHAR(path)); } return; }
		if (Bytes != Want) { debugf(TEXT("AXOpenGLDrv: the executor's stream has %d bytes, this device needs %d (executor and driver from different builds)"), (INT)Bytes, (INT)Want); close(fd); NextConnect = now + 5.0; return; }
		void* m = mmap(NULL, Want, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
		if (m == MAP_FAILED) { debugf(TEXT("AXOpenGLDrv: cannot map the stream")); NextConnect = now + 5.0; return; }
		NabGpuHeader* h = (NabGpuHeader*)m;
		if (__atomic_load_n(&h->magic, __ATOMIC_ACQUIRE) != NABGPU_MAGIC || h->version != NABGPU_VERSION || h->capacity != NABGPU_RING_BYTES)
		{
			debugf(TEXT("AXOpenGLDrv: the executor's stream is version %d, this device writes %d (executor and driver from different builds)"), (INT)h->version, (INT)NABGPU_VERSION);
			munmap(m, Want); NextConnect = now + 5.0; return;
		}
		MapBytes = Want; Hdr = h; Ring = (BYTE*)m + NABGPU_HEADER;
		// This process owns the stream: start it fresh (the executor attaches afterwards and resynchronises by epoch).
		Hdr->wpos = 0; Hdr->rpos = 0; Hdr->frames_submitted = 0; Hdr->frames_presented = 0;
		WPos = 0; LastEpoch = Hdr->exec_epoch; LastBeat = Hdr->exec_heartbeat; LastBeatTime = NowSeconds();
		debugf(TEXT("AXOpenGLDrv: command stream from the executor, in memory (%d MB ring)"), (INT)(NABGPU_RING_BYTES >> 20));
	}

	void ResetTextures() { TexIds.clear(); TexTags.clear();
		ArrowSent = 0; B.Open = 0; B.V.clear(); B.N.clear(); }

	// Is an executor attached and alive? (Called once per frame.)
	void CheckExecutor()
	{
		if (!Hdr) OpenStream();
		if (!Hdr) { Active = 0; return; }
		const double now = NowSeconds(); const DWORD beat = __atomic_load_n(&Hdr->exec_heartbeat, __ATOMIC_ACQUIRE), epoch = __atomic_load_n(&Hdr->exec_epoch, __ATOMIC_ACQUIRE);
		if (beat != LastBeat) { LastBeat = beat; LastBeatTime = now; if (!Active) { Active = 1; ResetTextures(); } }
		else if (Active && now - LastBeatTime > 1.0) { Active = 0; }
		if (epoch != LastEpoch) { LastEpoch = epoch; ResetTextures(); WPos = __atomic_load_n(&Hdr->wpos, __ATOMIC_ACQUIRE); }
	}

	// Reserve room for a command of `size` bytes; NULL when there is no executor or the stream stays full.
	BYTE* Reserve(size_t size)
	{
		if (!Active) return NULL;
		size = (size + 7) & ~(size_t)7; const uint64_t cap = Hdr->capacity;
		if (size > cap / 2) return NULL;
		const double t0 = NowSeconds();
		for (;;)
		{
			const uint64_t rpos = __atomic_load_n(&Hdr->rpos, __ATOMIC_ACQUIRE), off = WPos % cap, pad = (cap - off < size) ? cap - off : 0;
			if (cap - (WPos - rpos) >= size + pad)
			{
				if (pad) { NabGpuCmd* w = (NabGpuCmd*)(Ring + off); w->op = NABGPU_OP_WRAP; w->size = (uint32_t)pad; WPos += pad; __atomic_store_n(&Hdr->wpos, WPos, __ATOMIC_RELEASE); }
				return Ring + (WPos % cap);
			}
			if (NowSeconds() - t0 > 0.25) { Active = 0; return NULL; }                  // the executor stopped draining: drop to inactive until it beats again
			usleep(200);
		}
	}
	void Commit(size_t size) { WPos += (size + 7) & ~(size_t)7; __atomic_store_n(&Hdr->wpos, WPos, __ATOMIC_RELEASE); }

	template <class T> T* Cmd(uint32_t op, size_t extra = 0)
	{
		size_t size = (sizeof(T) + extra + 7) & ~(size_t)7; BYTE* p = Reserve(size); if (!p) return NULL;
		T* c = (T*)p; memset(c, 0, sizeof(T)); c->c.op = op; c->c.size = (uint32_t)size; return c;
	}

	/*-------------------------------------------------------------------------
		Textures.
	-------------------------------------------------------------------------*/

	static bool NameHas(const TCHAR* Name, const char* Part) { TCHAR P[128]; INT i = 0; for (; Part[i] && i < 127; i++) P[i] = (TCHAR)Part[i]; P[i] = 0; return appStrstr(Name, P) != NULL; }
	// Make sure the texture is on the executor; returns its id (0 if it cannot be sent). Image: drawn as a picture (a tile), not as a light or
	// fog map: a TEXF_BGRA8_LM texture then goes over as plain BGRA8 with its own alpha, as XOpenGLDrv uploads it (227 draws such run-time
	// textures as full-screen PF_Highlighted tiles, e.g. in the intro flyby; with the light-map decoding, opaque alpha, they hid the scene).
	QWORD LastTexKey = 0; DWORD LastTexId = 0;         // the last texture asked for (GetTex)
	std::unordered_set<QWORD> Refused;                  // textures too large to send, logged once
#if NABGPU_MATERIALS
	// The last normal map asked about, in this frame: whether it is a material map (NabIsMaterialMap compares its package's name)
	// and its texture. Meshes ask with every triangle: the comparison and the map's Lock were 19% of the engine's CPU time in
	// DS9's scenes of characters.
	struct FMapCache { UTexture* Map; DWORD Frame, Id; UBOOL Material, HasId; } MapCache = { NULL, 0, 0, 0, 0 };
	// No materials in mirrored views (in every game): their reflections made what a mirror shows brighter than the game draws it (The
	// Fallen's desk in Ops: 13 to 23%), and the scene's materials were paid for twice. NABGPU_MIRROR_MATERIALS=1: with them (comparisons).
	static UBOOL PlainView(const FSceneNode* Frame) { static const bool With = getenv("NABGPU_MIRROR_MATERIALS") != NULL; return !With && Frame->Mirror < 0.f; }
	UBOOL IsMaterialMap(UTexture* Map)
	{
		if (MapCache.Map != Map || MapCache.Frame != FrameNo) { MapCache.Map = Map; MapCache.Frame = FrameNo; MapCache.Material = NabIsMaterialMap(Map); MapCache.HasId = 0; }
		return MapCache.Material;
	}
#endif
	// The largest texture the device sends: 2048 a side. A level of 4096 x 4096 is 64 MB, more than half the command ring, so its upload
	// was refused (Reserve) and every surface with such a texture was left out: UT's 4096 HD pack on the Lenovo showed the sky through
	// the walls of AS-Guardia, CTF-Coret and DM-Deck16][. Such a texture starts at its first mip within the limit instead (the 2048
	// pack's picture); coordinates follow through TexelsU/TexelsV. The mips counted are those of the full chain GetTex sends.
	enum { MAX_TEX_SIDE = 2048 };
	static INT SkipMips(const FTextureInfo& I)
	{
		if (!I.Mips[0]) return 0;
		const INT W0 = I.Mips[0]->USize, H0 = I.Mips[0]->VSize, N = Min<INT>(I.NumMips, 12);
		INT b = 0;
		while (Max(W0 >> b, H0 >> b) > MAX_TEX_SIDE && b + 1 < N && I.Mips[b + 1] && I.Mips[b + 1]->DataPtr
			&& I.Mips[b + 1]->USize == Max(1, W0 >> (b + 1)) && I.Mips[b + 1]->VSize == Max(1, H0 >> (b + 1)))
			b++;
		return b;
	}

	DWORD GetTex(FTextureInfo& Info, UBOOL Masked, UBOOL Image = 0)
	{
		if (!Active) return 0;
		const UBOOL RawImage = Image && Info.Format == TEXF_BGRA8_LM;
		const QWORD Key = Info.CacheID ^ (Masked ? 0x8000000000000000ull : 0ull) ^ (RawImage ? 0x4000000000000000ull : 0ull);
		if (Key == LastTexKey && LastTexId && !Info.bRealtimeChanged) return LastTexId;      // meshes ask for the same texture with every triangle
		std::unordered_map<QWORD, DWORD>::iterator it = TexIds.find(Key);
		if (it != TexIds.end()) { LastTexKey = Key; LastTexId = it->second; }                // (ids stay until Flush)
#if NABGPU_227
		// 227 sets bRealtimeChanged on realtime textures whether or not they changed since this device last took them; RenderTag tells:
		// send again only when it differs from the tag last sent, as XOpenGLDrv (textures made at run time, no UTexture: always).
		if (it != TexIds.end() && (!Info.bRealtimeChanged || (Info.Texture && TexTags[Key] == Info.RenderTag))) return it->second;
		TexTags[Key] = Info.RenderTag;
#else
		// 469 keeps bRealtimeChanged set for the whole frame, whoever has taken the texture since: send it again only when its
		// RealtimeChangeCount moved, as XOpenGLDrv (FTextureInfo::NeedsRealtimeUpdate), and clear the flag in the engine's FTextureInfo
		// once sent, as XOpenGLDrv's SetTexture. Before, a realtime texture went again with every draw: DS9's transporter beam
		// (CTV_TransporterBeamIn, its strip quads) had its mips converted and streamed for each triangle, 18 instead of 55 fps on an
		// Adreno 650, the same on the desktop (half the engine's time in GetTex). (UT's health vials look darker with this on the
		// desktop harness: at 1000+ fps their FireTexture evolves per frame; capped at 320 fps they match XOpenGLDrv.)
		if (it != TexIds.end() && (!Info.bRealtimeChanged || (Info.Texture && TexTags[Key] == (UINT)Info.Texture->RealtimeChangeCount))) { Info.bRealtimeChanged = 0; return it->second; }
		if (Info.Texture) TexTags[Key] = (UINT)Info.Texture->RealtimeChangeCount;
#endif
		FlushBatch();                                                             // a replaced texture must not change draws already collected
		const DWORD Id = it != TexIds.end() ? it->second : ++NextId;
		INT Mips = Min<INT>(Info.NumMips, 12); if (Mips < 1 || !Info.Mips[0] || !Info.Mips[0]->DataPtr) return 0;
		INT W0 = Info.Mips[0]->USize, H0 = Info.Mips[0]->VSize;
		for (INT m = 1; m < Mips; m++)                                            // the executor allocates a full chain: stop at the first mip that is not half the previous
		{
			if (!Info.Mips[m] || !Info.Mips[m]->DataPtr || Info.Mips[m]->USize != Max(1, W0 >> m) || Info.Mips[m]->VSize != Max(1, H0 >> m)) { Mips = m; break; }
		}
		const INT Base = SkipMips(Info);                                          // over MAX_TEX_SIDE: start at a smaller mip (0 else)
		if (Max(W0 >> Base, H0 >> Base) > MAX_TEX_SIDE)                          // no mip within the limit: not drawn (said once)
		{
			if (Refused.insert(Key).second) debugf(TEXT("AXOpenGLDrv: %ls (%dx%d, %d mips) has no mip of %d or less: not drawn"), Info.Texture ? Info.Texture->GetFullName() : TEXT("(run-time)"), W0, H0, Mips, (INT)MAX_TEX_SIDE);
			return 0;
		}
		W0 = Max(1, W0 >> Base); H0 = Max(1, H0 >> Base);
		static const bool TexLog = getenv("NABGPU_TEX_LOG") != NULL;             // NABGPU_TEX_LOG=1: every texture as it is first sent
		if (TexLog && it == TexIds.end()) debugf(TEXT("AXOpenGLDrv: texture %u %ls format %d %dx%d mips %d realtime %d masked %d image %d"), Id, Info.Texture ? Info.Texture->GetFullName() : TEXT("(run-time)"),
			(INT)Info.Format, W0, H0, Mips, (INT)Info.bRealtimeChanged, (INT)Masked, (INT)Image);
		NabGpuTexCreate* tc = Cmd<NabGpuTexCreate>(NABGPU_OP_TEX_CREATE); if (!tc) return 0;
#if NABGPU_227
		const UBOOL HD = Info.Format == TEXF_RGB10A2_LM;                       // HD light maps: passed through as they are
#else
		const UBOOL HD = 0;
#endif
		tc->id = Id; tc->width = W0; tc->height = H0; tc->mips = Mips - Base;
		tc->flags = ((Info.Format == TEXF_BGRA8_LM && !RawImage) || HD) ? NABGPU_TEXF_LIGHTMAP : 0; if (HD) tc->flags |= NABGPU_TEXF_RGB10A2;
		// A world texture that has no mips (The Fallen's station panels: stpanels04-06 hold only level 0) sparkled in the distance
		// (fine lit windows, one or two pixels wide, minified without filtering): the executor makes its mips (OpenGL's own
		// drivers do the same with automatic mip generation).
		// Not for textures that change while drawn (fire, water, movies: their level 0 comes again every frame).
		if (Mips == 1 && !Image && !(tc->flags & NABGPU_TEXF_LIGHTMAP) && Max(W0, H0) >= 16 && !Info.bRealtime && !Info.bParametric && !Info.bRealtimeChanged)
			tc->flags |= NABGPU_TEXF_AUTOMIP;
		Commit(tc->c.size);
		std::vector<DWORD> Tmp;
		for (INT m = Base; m < Mips; m++)
		{
			const INT w = Info.Mips[m]->USize, h = Info.Mips[m]->VSize;
			NabGpuTexMip* tm = Cmd<NabGpuTexMip>(NABGPU_OP_TEX_MIP, (size_t)w * h * 4); if (!tm) return 0;
			tm->id = Id; tm->level = m - Base; tm->width = w; tm->height = h;
			if (HD) { memcpy(tm + 1, Info.Mips[m]->DataPtr, (size_t)w * h * 4); Commit(tm->c.size); continue; }
			if (RawImage)                                                     // BGRA bytes -> the stream's RGBA, alpha kept
			{
				const BYTE* S = Info.Mips[m]->DataPtr; BYTE* Dst = (BYTE*)(tm + 1);
				for (size_t i = 0; i < (size_t)w * h; i++) { Dst[i * 4 + 0] = S[i * 4 + 2]; Dst[i * 4 + 1] = S[i * 4 + 1]; Dst[i * 4 + 2] = S[i * 4 + 0]; Dst[i * 4 + 3] = S[i * 4 + 3]; }
				static const char* DumpDir = getenv("NABGPU_TILE_DUMP"); static INT Dumped = 0;     // debugging: such textures as PAM (RGBA) files
				if (DumpDir && m == 0 && Dumped < 20) { char Name[512]; snprintf(Name, sizeof Name, "%s/tile-%02d-%dx%d.pam", DumpDir, Dumped++, w, h);
					if (FILE* F = fopen(Name, "wb")) { fprintf(F, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h); fwrite(Dst, 4, (size_t)w * h, F); fclose(F); } }
				Commit(tm->c.size); continue;
			}
			Tmp.resize((size_t)w * h); UBOOL HasAlpha = 0;
			NabDecodeMip(Info, Masked, Info.Mips[m]->DataPtr, w, h, &Tmp[0], HasAlpha);
			BYTE* Dst = (BYTE*)(tm + 1);
			for (size_t i = 0; i < Tmp.size(); i++) { DWORD c = Tmp[i]; Dst[i * 4 + 0] = (BYTE)(c >> 16); Dst[i * 4 + 1] = (BYTE)(c >> 8); Dst[i * 4 + 2] = (BYTE)c; Dst[i * 4 + 3] = (BYTE)(c >> 24); }
			static const char* DumpName = getenv("NABGPU_TEX_DUMP"); static const char* DumpDir = getenv("NABGPU_TILE_DUMP");    // debugging: textures whose name contains NABGPU_TEX_DUMP, as sent (PAM)
			if (DumpName && DumpDir && m == Base && Info.Texture && NameHas(Info.Texture->GetFullName(), DumpName)) { char Name[512]; snprintf(Name, sizeof Name, "%s/tex-%u-%dx%d.pam", DumpDir, Id, w, h);
				if (FILE* F = fopen(Name, "wb")) { fprintf(F, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h); fwrite(Dst, 4, (size_t)w * h, F); fclose(F); } }
			Commit(tm->c.size);
		}
		TexIds[Key] = Id;
#if !NABGPU_227
		Info.bRealtimeChanged = 0;
#endif
		return Id;
	}

	/*-------------------------------------------------------------------------
		Draw batching.
	-------------------------------------------------------------------------*/

	void FlushBatch()
	{
		if (!B.Open || B.V.empty()) { B.Open = 0; B.V.clear(); B.N.clear(); B.Surfs.clear(); return; }
		const size_t vb = B.V.size() * sizeof(NabGpuVertex);
		const size_t nb = (B.D.kind == NABGPU_KIND_MESH && (B.D.flags & (NABGPU_DF_BUMP227 | NABGPU_DF_NORMALS)) && B.N.size() == B.V.size() * 4) ? B.N.size() * sizeof(float) : 0;
		if (LightLog && !B.Surfs.empty())
		{
			QWORD h = 1469598103934665603ull, x = 0;
			for (INT i = 0; i < (INT)B.D.nlights; i++) { DWORD l; memcpy(&l, &B.D.lights[i][7], 4); x += ((QWORD)(DWORD)B.LightIds[i] * 0x9E3779B97F4A7C15ull) ^ ((QWORD)l << 17); }   // order-free
			h ^= x + B.D.nlights; LightLogBatches++;
			for (size_t i = 0; i < B.Surfs.size(); i++) LightSetCur[B.Surfs[i]] = h;
		}
		B.Surfs.clear();
		NabGpuDraw* d = (NabGpuDraw*)Reserve(sizeof(NabGpuDraw) + vb + nb);
		if (d)
		{
			*d = B.D; d->c.op = NABGPU_OP_DRAW; d->c.size = (uint32_t)((sizeof(NabGpuDraw) + vb + nb + 7) & ~(size_t)7); d->nverts = (uint32_t)B.V.size();
			if (!nb && d->kind == NABGPU_KIND_MESH) d->flags &= ~(uint32_t)(NABGPU_DF_BUMP227 | NABGPU_DF_NORMALS);      // (a mesh bump draw always has its normals)
			if (nb) d->flags |= NABGPU_DF_NORMALS;
			memcpy(d + 1, &B.V[0], vb); if (nb) memcpy((BYTE*)(d + 1) + vb, &B.N[0], nb); Commit(d->c.size);
		}
		B.Open = 0; B.V.clear(); B.N.clear();
	}

	// Start (or continue) a batch for this state. Surfaces with a normal map bring their lights; a batch merges them up to
	// NABGPU_MAX_LIGHTS (the executor tests each light's reach per pixel, so a light that does not reach a surface adds nothing).
	void Begin(const NabGpuDraw& S, const FNabLightSel* Sel = NULL, INT NSel = 0)
	{
		const size_t StateBytes = offsetof(NabGpuDraw, nlights) - offsetof(NabGpuDraw, kind);
		if (B.Open && !memcmp(&B.D.kind, &S.kind, StateBytes) && B.V.size() < 30000 && (OldLights ? LightsFit(Sel, NSel) : LightsSame(Sel, NSel))) { AddLights(Sel, NSel); return; }
		FlushBatch(); B.D = S; B.D.nlights = 0; B.LightIds.clear(); B.Open = 1; AddLights(Sel, NSel);
	}
	// (the same light with the same brightness: mesh light sets fade lights near their cut, so one light can come with two brightnesses)
	UBOOL HasLight(const FNabLightSel& L) const { for (size_t k = 0; k < B.LightIds.size(); k++) if (B.LightIds[k] == L.Index && B.D.lights[k][7] == L.Lum) return 1; return 0; }
	UBOOL LightsSame(const FNabLightSel* Sel, INT NSel) const
	{
		if ((INT)B.LightIds.size() != NSel) return 0;
		for (INT i = 0; i < NSel; i++) if (!HasLight(Sel[i])) return 0;
		return 1;
	}
	UBOOL LightsFit(const FNabLightSel* Sel, INT NSel) const
	{
		INT n = (INT)B.LightIds.size(); for (INT i = 0; i < NSel; i++) if (!HasLight(Sel[i])) n++;
		return n <= NABGPU_MAX_LIGHTS;
	}
	void AddLights(const FNabLightSel* Sel, INT NSel)
	{
		for (INT i = 0; i < NSel && B.D.nlights < NABGPU_MAX_LIGHTS; i++)
		{
			if (HasLight(Sel[i])) continue;
			float* L = B.D.lights[B.D.nlights++]; B.LightIds.push_back(Sel[i].Index);
			L[0] = Sel[i].Pos.X; L[1] = Sel[i].Pos.Y; L[2] = Sel[i].Pos.Z; L[3] = Sel[i].Radius; L[4] = Sel[i].R; L[5] = Sel[i].G; L[6] = Sel[i].B; L[7] = Sel[i].Lum;
		}
	}

#if !NABGPU_227
	// The formats Lock may hand over: P8 (also the 2x logo mips the materials layer installs as CompMips), light maps, true colour, and
	// S3TC (the DXT5nm normal maps; decoded on this side, Android GPUs have no BC formats). (227: SupportsTC / DecompFormat instead.)
	UBOOL SupportsTextureFormat(ETextureFormat Format)
	{
		switch (Format)
		{
			case TEXF_P8: case TEXF_BGRA8_LM: case TEXF_BGRA8: case TEXF_RGB8: case TEXF_BC1: case TEXF_BC1_PA: case TEXF_BC2: case TEXF_BC3: return 1;
			default: return 0;
		}
	}
#endif

	// Texels of the mips sent per texel the engine counts in. 227 keeps a texture's USize/VSize when its mips are larger (a package texture
	// with bHasComp: its compressed mips become Mips, the 8-bit ones DecompMips; the HD textures, docs/HD_TEXTURES.md),
	// and XOpenGLDrv divides by USize. Here coordinates go to the executor in the mips' own texels, so they are scaled by the ratio (1 else).
	// A texture sent from a smaller mip (SkipMips) has 2^Base fewer texels per side.
#if NABGPU_227
	static FLOAT TexelsU(const FTextureInfo& I) { return ((I.Texture && I.Mips[0] && I.USize > 0 && I.Mips[0]->USize > I.USize) ? (FLOAT)I.Mips[0]->USize / I.USize : 1.f) / (FLOAT)(1 << SkipMips(I)); }
	static FLOAT TexelsV(const FTextureInfo& I) { return ((I.Texture && I.Mips[0] && I.VSize > 0 && I.Mips[0]->VSize > I.VSize) ? (FLOAT)I.Mips[0]->VSize / I.VSize : 1.f) / (FLOAT)(1 << SkipMips(I)); }
#else
	static FLOAT TexelsU(const FTextureInfo& I) { return 1.f / (FLOAT)(1 << SkipMips(I)); }   // 469: UScale already counts the compressed mips' size
	static FLOAT TexelsV(const FTextureInfo& I) { return 1.f / (FLOAT)(1 << SkipMips(I)); }
#endif

	// A texture's Alpha property as XOpenGLDrv applies it to alpha-blended draws (0 = unset = 1).
	static FLOAT TexAlpha(const FTextureInfo& I) { return (I.Texture && I.Texture->Alpha > 0.f) ? I.Texture->Alpha : 1.f; }

	static void FrameParams(const FSceneNode* F, NabGpuDraw& D)
	{
		D.frame[0] = F->Proj.Z; D.frame[1] = F->FX15; D.frame[2] = F->FY15; D.frame[3] = (FLOAT)F->XB; D.frame[4] = (FLOAT)F->YB; D.frame[5] = (FLOAT)F->X; D.frame[6] = (FLOAT)F->Y; D.frame[7] = 0.f;
	}

	// The software device's flag handling, resolved to a blend mode + draw flags.
	// TexMasked: the texture itself is converted with the flags as given (a masked P8 texture gets a transparent palette index 0),
	// as 469's OpenGLDrv does (its SetBlend drops PF_Masked for translucent on its own copy; SetTexture gets the caller's flags).
	// Only the blend and the discard follow the precedence below: a translucent sprite of a masked texture (NAB's score popups,
	// NerfI.Skins.WPS_*: index 0 is magenta and covers most of the texture) was drawn as a magenta square.
	static void ResolveFlags(DWORD F, UBOOL HighlightPalette, NabGpuDraw& D)
	{
		// Straight alpha blending (PF_AlphaBlend; on 469 the same bit as PF_AlphaTexture), below translucent and modulated and
		// above highlighted (XOpenGLDrv's SetBlend on both engines): never depth-written; masked keeps its discard (the alpha factor
		// is set by the caller, frame[7]). 469's OpenGLDrv, XOpenGLDrv and D3D9Drv draw it too (The Fallen's STY_Blended meshes).
		if ((F & PF_AlphaBlend) && !(F & (PF_Translucent | PF_Modulated)))
		{
			D.blend = NABGPU_BLEND_ALPHA; D.flags = ((F & PF_NoSmooth) ? NABGPU_DF_POINT : 0) | ((F & PF_Masked) ? NABGPU_DF_MASKED : 0);
			return;
		}
		const DWORD Given = F;
		if (!(F & (PF_Translucent | PF_Modulated))) F |= PF_Occlude; else if (F & PF_Translucent) F &= ~PF_Masked;
		if (HighlightPalette && !(F & PF_Translucent)) F |= PF_Highlighted;
		D.blend = (F & PF_Translucent) ? NABGPU_BLEND_TRANSLUCENT : ((F & PF_Modulated) ? NABGPU_BLEND_MODULATED : ((F & PF_Highlighted) ? NABGPU_BLEND_HIGHLIGHTED : NABGPU_BLEND_OPAQUE));
		D.flags = ((F & PF_Occlude) && D.blend == NABGPU_BLEND_OPAQUE ? NABGPU_DF_DEPTH_WRITE : 0) | ((F & PF_NoSmooth) ? NABGPU_DF_POINT : 0) | ((F & PF_Masked) ? NABGPU_DF_MASKED : 0);
#if NABGPU_227
		// 227's XOpenGLDrv writes depth only for PF_Occlude as given (its SetBlend adds none): 227 draws a full-screen run-time overlay
		// (PF_Highlighted, Z = 1) mid-frame, which with depth written hid or whitened what came after it (black frames in the intro flyby).
		// Its depth mask follows PF_Occlude as given for every blend: 227 draws a mirror surface (PF_Mirrored) as PF_Translucent |
		// PF_Occlude, right after Z is cleared behind its reflected view and before the rest of the parent view; without depth the
		// geometry below the mirror drawn after it covered it (Unreal.unr's flyby: the castle's moat wall over half the walkway).
		if (Given & PF_Occlude) D.flags |= NABGPU_DF_DEPTH_WRITE;
#else
		// Surfaces and meshes: PF_Occlude as given counts with any blend (XOpenGLDrv's GetPolyFlagsAndShaderOptions; not its tiles). A
		// translucent mirror (The Fallen's desk in Ops) comes so; without depth the floor below it, drawn later, covered it.
		if ((F & PF_Occlude) && (D.blend == NABGPU_BLEND_HIGHLIGHTED || (D.kind != NABGPU_KIND_TILE && (Given & PF_Occlude)))) D.flags |= NABGPU_DF_DEPTH_WRITE;
#endif
	}

	/*-------------------------------------------------------------------------
		Device interface.
	-------------------------------------------------------------------------*/

	UBOOL Init(UViewport* InViewport, INT NewX, INT NewY, INT NewColorBytes, UBOOL Fullscreen)
	{
		guard(UNabGpuRenderDevice::Init);
		debugf(TEXT("Initializing AXOpenGLDrv (GPU command stream)..."));
		// The render device's display options are config properties read from the device's own ini section; without an entry the
		// engines (469 and 227) leave VolumetricLighting and ShinySurfaces off, whatever the defaults above say (XOpenGLDrv and
		// OpenGLDrv get them from their sections in the shipped inis). An option the ini does not set takes the default here:
		// on, as XOpenGLDrv's; an ini entry (the menu's, or the player's) still decides.
		auto Unset = [](const TCHAR* Key) { UBOOL V = 0; return !GConfig->GetBool(TEXT("AXOpenGLDrv.NabGpuRenderDevice"), Key, V); };
		if (Unset(TEXT("VolumetricLighting"))) VolumetricLighting = 1;
		if (Unset(TEXT("ShinySurfaces"))) ShinySurfaces = 1;
		if (Unset(TEXT("Coronas"))) Coronas = 1;
		if (Unset(TEXT("HighDetailActors"))) HighDetailActors = 1;
		if (Unset(TEXT("DetailTextures"))) DetailTextures = 1;
		debugf(TEXT("AXOpenGLDrv: VolumetricLighting %d ShinySurfaces %d Coronas %d HighDetailActors %d DetailTextures %d"),
			(INT)VolumetricLighting, (INT)ShinySurfaces, (INT)Coronas, (INT)HighDetailActors, (INT)DetailTextures);
		Viewport = InViewport; LastReport = NowSeconds();
		OpenStream();
		return SetRes(NewX, NewY, NewColorBytes, Fullscreen);
		unguard;
	}
	UBOOL SetRes(INT NewX, INT NewY, INT NewColorBytes, UBOOL Fullscreen)
	{
		guard(UNabGpuRenderDevice::SetRes);
		if (!Viewport->ResizeViewport(Fullscreen ? BLIT_Fullscreen : BLIT_HardwarePaint, NewX, NewY, 4)) return 0;
		W = Viewport->SizeX; H = Viewport->SizeY; debugf(TEXT("AXOpenGLDrv: %dx%d frame"), W, H);
		return 1;
		unguard;
	}
	void Exit() { if (Hdr) { munmap(Hdr, MapBytes); Hdr = NULL; Ring = NULL; } }
	void Flush(UBOOL AllowPrecache)
	{
		FlushBatch();
		if (Active) { NabGpuSimple* c = Cmd<NabGpuSimple>(NABGPU_OP_TEX_CLEAR_ALL); if (c) Commit(c->c.size); }
		TexIds.clear(); ArrowSent = 0; TexTags.clear(); LastTexKey = 0; LastTexId = 0;
#if NABGPU_MATERIALS
		MapCache.Map = NULL;
		Lights.Invalidate();
#endif
	}
	// GETRES on Android (see NabVideoModes.h): the SDL client hands the device the rest of the command, an empty string.
	UBOOL Exec(const TCHAR* Cmd, FOutputDevice& Ar)
	{
		int SW, SH;
		if ((ParseCommand(&Cmd, TEXT("GETRES")) || !*Cmd) && NabScreenSize(SW, SH))
		{
			char List[1024];
			NabResolutionList(List, sizeof List, W, H, 4096, 4096);
			Ar.Log(ANSI_TO_TCHAR(List));
			return 1;
		}
		return URenderDevice::Exec(Cmd, Ar);
	}
	void GetStats(TCHAR* Result) { Result[0] = 0; }
	void PushHit(const BYTE* Data, INT Count) {}
	void PopHit(INT Count, UBOOL bForce) {}
	// Screenshots: ask the executor for its last complete frame (NabGpuStream.h) and scale it to the engine's frame size: as XOpenGLDrv
	// returns it, with gamma on 469 (applied per draw) and before gamma on 227 (applied when presenting). 227's bGammaCorrectOutput
	// (XOpenGL's GammaCorrectScreenshots brightening) is not applied.
#if NABGPU_227
	void ReadPixels(FColor* Pixels, UBOOL bGammaCorrectOutput) { ReadFrame(Pixels); }
#else
	void ReadPixels(FColor* Pixels) { ReadFrame(Pixels); }
#endif
	void ReadFrame(FColor* Pixels)
	{
		for (INT i = 0; i < W * H; i++) Pixels[i] = FColor(0, 0, 0, 255);
		const char* Path = getenv("NAB_GPU_SHM"); if (!Hdr || !Active || !Path) return;
		FlushBatch();
		const double t0 = NowSeconds();
		// Between frames (227's save-game screenshot: CommitSaveGame draws one frame without HUD and menus, then reads it back), the
		// frame wanted is the one just sent: wait until the executor has drawn everything sent so far, else it can answer with the frame
		// before (the save menu). Within a frame: the last complete one, as before. NABGPU_SHOT_WAIT=0: no wait (comparisons).
		static const bool NoWait = getenv("NABGPU_SHOT_WAIT") && atoi(getenv("NABGPU_SHOT_WAIT")) == 0;
		if (!LockCount && !NoWait)
			while (__atomic_load_n(&Hdr->rpos, __ATOMIC_ACQUIRE) < WPos) { if (NowSeconds() - t0 > 2.0) { debugf(TEXT("AXOpenGLDrv: screenshot: the executor did not catch up")); break; } usleep(1000); }
		const uint32_t Req = __atomic_add_fetch(&Hdr->shot_request, 1, __ATOMIC_ACQ_REL);
		const double t1 = NowSeconds();
		while ((int32_t)(__atomic_load_n(&Hdr->shot_done, __ATOMIC_ACQUIRE) - Req) < 0) { if (NowSeconds() - t1 > 2.0) { debugf(TEXT("AXOpenGLDrv: screenshot timed out")); return; } usleep(1000); }
		char Shot[1024]; snprintf(Shot, sizeof Shot, "%s.shot", Path);
		FILE* F = fopen(Shot, "rb"); if (!F) return;
		const INT SW = (INT)Hdr->shot_w, SH = (INT)Hdr->shot_h; std::vector<BYTE> Px((size_t)SW * SH * 4);
		const size_t Got = fread(&Px[0], 1, Px.size(), F); fclose(F); if (Got != Px.size() || SW < 1 || SH < 1) return;
		for (INT y = 0; y < H; y++) for (INT x = 0; x < W; x++)
		{
			const BYTE* P = &Px[((size_t)(y * SH / H) * SW + (x * SW / W)) * 4];
			Pixels[y * W + x] = FColor(P[2], P[1], P[0], 255);          // red and blue exchanged, as XOpenGLDrv hands them to the screenshot writer
		}
		static const char* DumpDir = getenv("NABGPU_SHOT_DUMP"); static INT Dumped = 0;     // debugging: each frame handed back, <dir>/readpixels-<n>.ppm
		if (DumpDir && Dumped < 20)
		{
			char Name[1024]; snprintf(Name, sizeof Name, "%s/readpixels-%d.ppm", DumpDir, Dumped++);
			if (FILE* O = fopen(Name, "wb"))
			{
				fprintf(O, "P6\n%d %d\n255\n", W, H);
				for (INT i = 0; i < W * H; i++) { const BYTE c[3] = { Pixels[i].B, Pixels[i].G, Pixels[i].R }; fwrite(c, 1, 3, O); }
				fclose(O);
			}
		}
	}

	void Lock(FPlane InFlashScale, FPlane InFlashFog, FPlane ScreenClear, DWORD RenderLockFlags, BYTE* HitData, INT* HitSize)
	{
		guard(UNabGpuRenderDevice::Lock);
		PixelWrap = Clamp(PixelWrap, 0.f, 1.f); PixelFill = Clamp(PixelFill, 0.f, 0.5f); PixelHemisphere = Clamp(PixelHemisphere, 0.f, 0.5f); PixelHighlight = Clamp(PixelHighlight, 0.f, 2.f); PixelIndirect = Clamp(PixelIndirect, 0.f, 1.f);
		EXPixelLightFrame(PixelLighting && Active);                    // AX: (no executor: nothing is drawn, the engine lights as ever)
		LockCount++; FrameNo++; FlashScale = InFlashScale; FlashFog = InFlashFog; FlashSent = 0; if (HitSize) *HitSize = 0;
#if NABGPU_227
		memset(&FogNow, 0, sizeof FogNow); FogNow.Mode = -1;                                  // the executor turns fog off at each frame's start
		NumClip = 0;                                                                          // ... and drops the clip planes
#else
		DistFogFrame = NULL; memset(DistFogSent, 0, sizeof DistFogSent); DistFog.Dist = 0.f;
		if (Viewport && Viewport->Actor && Viewport->Actor->XLevel)
		{
			FNabDistFog F; const AActor* Eye = Viewport->Actor->ViewTarget ? Viewport->Actor->ViewTarget : (AActor*)Viewport->Actor;
			if (NabDistFog(Viewport->Actor->XLevel, Eye->Region.ZoneNumber, F) && F.Clear) { ScreenClear = FPlane(F.R, F.G, F.B, 0.f); RenderLockFlags |= LOCKR_ClearScreen; }
		}
#endif
		CheckExecutor();
		if (Hdr)
		{
			ExecReversedZ = (__atomic_load_n(&Hdr->exec_flags, __ATOMIC_ACQUIRE) & NABGPU_EXECF_REVERSED_Z) != 0;
			const FLOAT N = Hdr->exec_depth_near; ExecDepthNear = N > 0.f ? N : 0.5f;
		}
		if (NabGpuFrameBegin* f = Cmd<NabGpuFrameBegin>(NABGPU_OP_FRAME_BEGIN))
		{
			f->width = W; f->height = H; f->clear = (RenderLockFlags & LOCKR_ClearScreen) ? 1 : 0;
			f->clearColor[0] = ScreenClear.X; f->clearColor[1] = ScreenClear.Y; f->clearColor[2] = ScreenClear.Z; f->clearColor[3] = 1.f;
			// XOpenGLDrv's brightness: gamma = (Brightness + 0.1) x GammaMultiplier (1.0 in orthographic views)
			const FLOAT Bright = Viewport->GetOuterUClient() ? Viewport->GetOuterUClient()->Brightness : 0.5f;
			f->gamma = Viewport->IsOrtho() ? 1.f : Max(0.1f, (Bright + 0.1f) * GammaMultiplier);
			f->aaSamples = UseAA ? (uint32_t)Clamp(NumAASamples, 1, 16) : 1; f->anisotropy = MaxAnisotropy;
			f->flags = NABGPU_227 ? NABGPU_FRAMEF_GAMMA_AT_PRESENT : 0;      // as XOpenGLDrv on each engine (NabGpuStream.h)
			static const char* DepthEnv = getenv("NABGPU_DEPTH");                // tests: xopengl / precise override the setting
			const UBOOL Precise = DepthEnv && !strcmp(DepthEnv, "xopengl") ? 0 : DepthEnv && !strcmp(DepthEnv, "precise") ? 1 : PreciseDepth;
			if (!Precise) f->flags |= NABGPU_FRAMEF_XOPENGL_DEPTH;
			f->depthNear = NABGPU_227 ? 1.f : 0.5f;                          // XOpenGLDrv's near plane on each engine (its SetProjection)
			Commit(f->c.size);
			if (Hdr) { Hdr->width = W; Hdr->height = H; }
		}
		unguard;
	}

#if !NABGPU_227
	// The zone's distance fog (NabDistFog.h), looked up when the scene node changes; the executor's fog state is 227's.
	FNabDistFog DistFog; const FSceneNode* DistFogFrame = NULL; FLOAT DistFogSent[4];
	void UpdateDistFog(FSceneNode* Frame)
	{
		if (Frame == DistFogFrame) return;
		DistFogFrame = Frame; NabDistFog(Frame->Level, Frame->ZoneNumber, DistFog);
		const FLOAT N[4] = { DistFog.Dist, DistFog.R, DistFog.G, DistFog.B };
		if (!Active || !memcmp(N, DistFogSent, sizeof N)) return;
		FlushBatch();
		if (NabGpuFog* c = Cmd<NabGpuFog>(NABGPU_OP_FOG))
		{
			c->mode = DistFog.Dist > 0.f ? 0 : -1; c->start = 0.f; c->end = DistFog.Dist; c->density = 0.f;
			c->color[0] = DistFog.R; c->color[1] = DistFog.G; c->color[2] = DistFog.B; c->color[3] = -1.f;      // (-1: D3DDrv's rules for modulated and alpha-blended polygons)
			Commit(c->c.size); memcpy(DistFogSent, N, sizeof N);
		}
	}
#endif

	void ClearZ(FSceneNode* Frame)
	{
		FlushBatch(); if (NabGpuSimple* c = Cmd<NabGpuSimple>(NABGPU_OP_CLEARZ)) Commit(c->c.size);
		if (Tracing()) debugf(TEXT("NABTRACE ClearZ rec %d mirror %.0f iSurf %d"), Frame->Recursion, Frame->Mirror, Frame->iSurf);
	}

#if NABGPU_227
	// 227's distance fog: the engine sets it before it draws (PreDrawGouraud, for surfaces and meshes alike, as XOpenGLDrv reads it)
	// and clears it after (PostDrawGouraud). The executor keeps the state until changed and turns it off at each frame's start.
	struct FFogState { INT Mode; FLOAT Start, End, Density, C[4]; bool operator==(const FFogState& O) const { return !memcmp(this, &O, sizeof *this); } } FogNow;
	void SetFog(FFogSurf* F)
	{
		FFogState N; memset(&N, 0, sizeof N); N.Mode = -1;
		if (F) { N.Mode = F->FogMode; N.Start = F->FogDistanceStart; N.End = F->FogDistanceEnd; N.Density = F->FogDensity; N.C[0] = F->FogColor.X; N.C[1] = F->FogColor.Y; N.C[2] = F->FogColor.Z; N.C[3] = F->FogColor.W; }
		if (!Active || N == FogNow) return;
		FlushBatch();
		if (NabGpuFog* c = Cmd<NabGpuFog>(NABGPU_OP_FOG))
		{
			c->mode = N.Mode; c->start = N.Start; c->end = N.End; c->density = N.Density; memcpy(c->color, N.C, sizeof c->color);
			Commit(c->c.size); FogNow = N;
		}
	}
	void PreDrawGouraud(FSceneNode* Frame, FFogSurf& FogSurf)
	{
		static const bool Log = getenv("NABGPU_FOG_LOG") != NULL; static INT Logged = 0;     // NABGPU_FOG_LOG=1: what the engine hands over
		if (Log && Logged < 40) { Logged++; debugf(TEXT("AXOpenGLDrv: PreDrawGouraud fog mode %d start %f end %f density %f colour %f %f %f %f valid %d bsp %d"),
			FogSurf.FogMode, FogSurf.FogDistanceStart, FogSurf.FogDistanceEnd, FogSurf.FogDensity, FogSurf.FogColor.X, FogSurf.FogColor.Y, FogSurf.FogColor.Z, FogSurf.FogColor.W, (INT)FogSurf.IsValid(), (INT)FogSurf.bBSP); }
		SetFog(FogSurf.IsValid() ? &FogSurf : NULL);
	}
	// 227 brackets each mesh actor's polygons with these (also without SupportsNoClipRender): the materials' light set per actor.
	void BeginMeshDraw(FSceneNode* Frame, AActor* Owner)
	{
		MeshOwner = Owner; MeshGroupSet = 0;
	}
	void EndMeshDraw(FSceneNode* Frame, AActor* Owner) { MeshOwner = NULL; MeshGroupSet = 0; }
	void PostDrawGouraud(FSceneNode* Frame, FFogSurf& FogSurf) { SetFog(NULL); }
	// 227's clip planes, as XOpenGLDrv takes them: 1 = the device clips (the engine then leaves the polygons whole), 2 = no room
	// (the engine clips that plane itself). The executor discards what lies behind any plane in force (GLES 3.0 has no clip
	// distances). Render targets (PushRenderToTexture) stay declined, as in XOpenGLDrv: the engine draws those with its software
	// renderer (ScriptedTexture.DrawPortal).
	FPlane ClipPlanes[NABGPU_MAX_CLIP]; INT NumClip = 0;
	void SendClip()
	{
		if (!Active) return;
		FlushBatch();
		if (NabGpuClip* c = Cmd<NabGpuClip>(NABGPU_OP_CLIP))
		{
			c->n = NumClip; for (INT i = 0; i < NumClip; i++) { c->planes[i][0] = ClipPlanes[i].X; c->planes[i][1] = ClipPlanes[i].Y; c->planes[i][2] = ClipPlanes[i].Z; c->planes[i][3] = ClipPlanes[i].W; }
			Commit(c->c.size);
		}
	}
	BYTE PushClipPlane(const FPlane& Plane)
	{
		static const bool Off = getenv("NABGPU_NO_HWCLIP") != NULL; if (Off) return 0;     // NABGPU_NO_HWCLIP=1: the engine clips (comparisons)
		if (Tracing()) debugf(TEXT("NABTRACE PushClipPlane %.3f %.3f %.3f %.1f (now %d)"), Plane.X, Plane.Y, Plane.Z, Plane.W, NumClip + 1);
		if (NumClip == NABGPU_MAX_CLIP) return 2; ClipPlanes[NumClip++] = Plane; SendClip(); return 1;
	}
	// A new scene node (the main view, a sky zone, a portal) starts without clip planes: XOpenGLDrv pops them all in SetSceneNode,
	// and the engine pushes a node's planes after selecting it, without popping them.
	void SetSceneNode(FSceneNode* Frame) { if (Tracing()) debugf(TEXT("NABTRACE SetSceneNode rec %d mirror %.0f iSurf %d clips %d"), Frame->Recursion, Frame->Mirror, Frame->iSurf, NumClip); if (NumClip) { NumClip = 0; SendClip(); } }
	BYTE PopClipPlane()
	{
		if (Tracing()) debugf(TEXT("NABTRACE PopClipPlane (now %d)"), NumClip - 1);
		if (NumClip == 0) return 2; NumClip--; SendClip(); return 1;
	}
#endif

	void DrawPointer()
	{
		if (!Viewport || !Viewport->bShowWindowsMouse || !Viewport->bWindowsMouseAvailable || !Active) return;
		static const char* Arrow[17] = {
			"X               ", "XX              ", "X.X             ", "X..X            ", "X...X           ", "X....X          ", "X.....X         ", "X......X        ",
			"X.......X       ", "X........X      ", "X.....XXXXX     ", "X..X..X         ", "X.X X..X        ", "XX  X..X        ", "X    X..X       ", "     X..X       ", "      XX        " };
		const DWORD Id = 0xFFFFFFF0u;
		if (!ArrowSent)
		{
			FlushBatch();
			NabGpuTexCreate* tc = Cmd<NabGpuTexCreate>(NABGPU_OP_TEX_CREATE); if (!tc) return;
			tc->id = Id; tc->width = 16; tc->height = 17; tc->mips = 1; tc->flags = 0; Commit(tc->c.size);
			NabGpuTexMip* tm = Cmd<NabGpuTexMip>(NABGPU_OP_TEX_MIP, 16 * 17 * 4); if (!tm) return;
			tm->id = Id; tm->level = 0; tm->width = 16; tm->height = 17; BYTE* P = (BYTE*)(tm + 1);
			for (INT y = 0; y < 17; y++) for (INT x = 0; x < 16; x++)
			{
				const char c = Arrow[y][x]; BYTE* q = P + (y * 16 + x) * 4;
				q[0] = q[1] = q[2] = (c == '.') ? 255 : 0; q[3] = (c == 'X' || c == '.') ? 255 : 0;
			}
			Commit(tm->c.size); ArrowSent = 1;
		}
		const FLOAT Scale = (FLOAT)Max<INT>(1, H / 400), X0 = floorf(Viewport->WindowsMouseX), Y0 = floorf(Viewport->WindowsMouseY);
		NabGpuDraw S; memset(&S, 0, sizeof S); S.kind = NABGPU_KIND_TILE; S.blend = NABGPU_BLEND_HIGHLIGHTED; S.flags = NABGPU_DF_POINT | NABGPU_DF_NO_DEPTH_TEST; S.tex[0] = Id;
		S.color[0] = S.color[1] = S.color[2] = S.color[3] = 1.f; S.frame[5] = (FLOAT)W; S.frame[6] = (FLOAT)H; Begin(S);          // the whole window is the scissor rectangle
		Quad(X0, Y0, X0 + 16 * Scale, Y0 + 17 * Scale, 0.f, 0.f, 16.f, 17.f, 0.f);
	}

	void Unlock(UBOOL Blit)
	{
		guard(UNabGpuRenderDevice::Unlock);
		LockCount--;
		if (!Blit) return;
		DrawPointer(); FlushBatch();
		if (MeshSetLog && *MeshSetLog)
		{
			if (!MeshSetCur.empty())
			{
				MeshSetSeen++; bool Seam = false; for (QWORD h : MeshSetCur) Seam |= h != MeshSetCur[0];
				MeshSetSeams += Seam; MeshSetChanges += MeshSetIdxPrev && MeshSetIdxPrev != MeshSetIdx;
				if (MeshSetIdxPrev)                                    // the largest change of one light's weight (a light missing counts as 0)
				{
					for (auto& E : MeshSetLum) { auto It = MeshSetLumPrev.find(E.first); MeshSetJump = Max(MeshSetJump, Abs(E.second - (It == MeshSetLumPrev.end() ? 0.f : It->second))); }
					for (auto& E : MeshSetLumPrev) if (!MeshSetLum.count(E.first)) MeshSetJump = Max(MeshSetJump, Abs(E.second));
				}
				MeshSetIdxPrev = MeshSetIdx; MeshSetLumPrev.swap(MeshSetLum); MeshSetLum.clear(); MeshSetCur.clear();
			}
			else { MeshSetIdxPrev = 0; MeshSetLumPrev.clear(); }
			if (++MeshSetFrames == 60)
			{
				debugf(TEXT("AXOpenGLDrv: mesh light sets (%ls): %d frames, %d with the texture, %d with a seam, %d with other lights than the frame before, largest step of one light's weight %.3f"), appFromAnsi(MeshSetLog), MeshSetFrames, MeshSetSeen, MeshSetSeams, MeshSetChanges, MeshSetJump);
				MeshSetFrames = MeshSetSeen = MeshSetSeams = MeshSetChanges = 0; MeshSetJump = 0.f;
			}
		}
		if (LightLog)
		{
			for (auto& E : LightSetCur) { auto It = LightSetPrev.find(E.first); if (It != LightSetPrev.end()) { LightLogSeen++; LightLogChanged += It->second != E.second; } }
			LightLogDraws += LightSetCur.size(); LightSetPrev.swap(LightSetCur); LightSetCur.clear();
			if (++LightLogFrames == 60)
			{
				debugf(TEXT("AXOpenGLDrv: light sets: %d frames, %llu material surfaces in %llu batches, %llu seen in consecutive frames, %llu of those with other lights (%.2f%%)%ls"),
					LightLogFrames, LightLogDraws, LightLogBatches, LightLogSeen, LightLogChanged, LightLogSeen ? 100.0 * LightLogChanged / LightLogSeen : 0.0, OldLights ? TEXT(" [old]") : TEXT(""));
				LightLogFrames = 0; LightLogSeen = LightLogChanged = LightLogDraws = LightLogBatches = 0;
			}
		}
		if (NabGpuFrameEnd* e = Cmd<NabGpuFrameEnd>(NABGPU_OP_FRAME_END))
		{
			for (INT i = 0; i < 4; i++) { e->flashScale[i] = FlashSent ? (i < 3 ? 0.5f : 0.f) : (&FlashScale.X)[i]; e->flashFog[i] = FlashSent ? 0.f : (&FlashFog.X)[i]; }
			Commit(e->c.size);
			__atomic_add_fetch(&Hdr->frames_submitted, 1, __ATOMIC_RELEASE);
			const double t0 = NowSeconds();                                           // pace to the display: never more than a couple of frames ahead
			while (Active && (int32_t)(Hdr->frames_submitted - __atomic_load_n(&Hdr->frames_presented, __ATOMIC_ACQUIRE)) > NABGPU_MAX_FRAMES_AHEAD)
			{
				if (NowSeconds() - t0 > 0.1) break;
				usleep(300);
			}
		}
		if (!Active) usleep(8000);                                                    // no executor: do not spin
		FramesThisSecond++; TotalFrames++;
		const double t = NowSeconds();
		if (t - LastReport >= 1.0) { debugf(TEXT("NABFPS: %.1f fps (%dx%d, %d frames total, gpu %s)"), FramesThisSecond / (t - LastReport), W, H, TotalFrames, Active ? TEXT("attached") : TEXT("waiting")); FramesThisSecond = 0; LastReport = t; }
		unguard;
	}

	/*-------------------------------------------------------------------------
		Geometry.
	-------------------------------------------------------------------------*/

	NabGpuVertex* AddV() { B.V.push_back(NabGpuVertex()); NabGpuVertex* v = &B.V.back(); memset(v, 0, sizeof(*v)); return v; }

	// Axis-aligned screen quad (two triangles), texels (u0,v0)-(u1,v1).
	void Quad(FLOAT x0, FLOAT y0, FLOAT x1, FLOAT y1, FLOAT u0, FLOAT v0, FLOAT u1, FLOAT v1, FLOAT z)
	{
		const FLOAT P[4][4] = { { x0, y0, u0, v0 }, { x1, y0, u1, v0 }, { x1, y1, u1, v1 }, { x0, y1, u0, v1 } };
		static const INT Idx[6] = { 0, 1, 2, 0, 2, 3 };
		for (INT k = 0; k < 6; k++) { NabGpuVertex* v = AddV(); const FLOAT* p = P[Idx[k]]; v->pos[0] = p[0]; v->pos[1] = p[1]; v->pos[2] = z; v->uv[0] = p[2]; v->uv[1] = p[3]; }
	}

	static FVector Unit(const FVector& V) { const FLOAT L = appSqrt(V.X * V.X + V.Y * V.Y + V.Z * V.Z); return L > 1e-8f ? V / L : FVector(0, 0, 0); }
	// (inline normalisation: the engine's exported FVector::SafeNormal faulted when called from a port's module on ARM64)

#if NABGPU_227
	/*-------------------------------------------------------------------------
		227 bump maps (BSP surfaces), as 227's XOpenGLDrv draws them (DrawComplex.cpp, DrawComplex_GLSL.cpp): per light within its
		NormalLightRadius (sunlight: any distance; bZoneNormalLight: only in the viewer's zone), (0.1 + N.L) x colour + Blinn-Phong
		specular (exponent 8, x the bump map's Specular, at least 0.1) x light colour x LightBrightness/255, weighted by
		R / (d + d^2 / (0.05 R)); the sum, clamped to 1, is added before the light map. The tangent frame is the facet's MapCoords axes.
		XOpenGL loops over all such lights per pixel; a light out of range adds nothing, so sending those that can reach the surface
		(up to NABGPU_MAX_LIGHTS, strongest at its centre first) draws the same.
	-------------------------------------------------------------------------*/
	void RefreshBumpLights(FSceneNode* Frame)
	{
		ULevel* Lv = Frame->Level;
		if (!Lv) { BumpLights.Empty(); BumpLevel = NULL; return; }
		if (Lv == BumpLevel && Lv->Actors.Num() == BumpLevelActors) return;
		BumpLevel = Lv; BumpLevelActors = Lv->Actors.Num(); BumpLights.Empty();
		BumpCollectZone = (Frame->Viewport && Frame->Viewport->Actor) ? Frame->Viewport->Actor->CameraRegion.ZoneNumber : 0;
		for (INT i = 0; i < Lv->Actors.Num(); i++)
		{
			AActor* A = Lv->Actors(i);
			if (!A || A->bDeleteMe || A->LightType == LT_None || A->LightRadius == 0 || A->LightBrightness == 0) continue;
			if (!A->bStatic && A->bMovable) continue;
			if (A->NormalLightRadius == 0.f) continue;
			const FPlane C = FPlane::GetHSV(A->LightHue, A->LightSaturation, A->LightBrightness);
			FBumpLight L; L.Pos = A->Location; L.Radius = A->NormalLightRadius; L.R = C.X; L.G = C.Y; L.B = C.Z; L.Bright = A->LightBrightness / 255.f;
			L.Zone = A->Region.ZoneNumber; L.ZoneOnly = A->bZoneNormalLight; L.Sun = A->LightEffect == LE_Sunlight;
			BumpLights.AddItem(L);
		}
		debugf(TEXT("AXOpenGLDrv: %d normal-mapping lights"), BumpLights.Num());
	}


	// The normal-mapping lights that can reach a sphere (camera space), strongest at its centre first.
	void SelectBumpLights(FSceneNode* Frame, const FVector& C, FLOAT Rad, FNabLightSel* Sel, INT& NSel)
	{
		// bZoneNormalLight (on by default): only in the viewer's zone. 227's XOpenGLDrv takes the viewer's zone once, when it collects the
		// lights on the level's first frame, and keeps it; NABGPU_BUMP_ZONE=xopengl does the same (for comparisons with it).
		static const bool CollectZone = getenv("NABGPU_BUMP_ZONE") && !strcmp(getenv("NABGPU_BUMP_ZONE"), "xopengl");
		const INT ViewZone = CollectZone ? BumpCollectZone : (Frame->Viewport && Frame->Viewport->Actor) ? Frame->Viewport->Actor->CameraRegion.ZoneNumber : 0;
		for (INT i = 0; i < BumpLights.Num(); i++)
		{
			const FBumpLight& L = BumpLights(i);
			if (L.ZoneOnly && L.Zone != ViewZone && !L.Sun) continue;
			const FVector P = L.Pos.TransformPointBy(Frame->Coords); const FLOAT d = (P - C).Size();
			if (!L.Sun && d - Rad > L.Radius) continue;
			const FLOAT dc = Max(d, 1.f), W = L.Radius / (dc + dc * dc / (0.05f * L.Radius));       // XOpenGL's attenuation at the centre
			INT k = NSel < NABGPU_MAX_LIGHTS ? NSel++ : NABGPU_MAX_LIGHTS;
			if (k == NABGPU_MAX_LIGHTS) { if (W <= Sel[NABGPU_MAX_LIGHTS - 1].W) continue; k = NABGPU_MAX_LIGHTS - 1; }
			while (k > 0 && Sel[k - 1].W < W) { Sel[k] = Sel[k - 1]; k--; }
			FNabLightSel& O = Sel[k]; O.Pos = P; O.Radius = L.Sun ? -L.Radius : L.Radius; O.R = L.R; O.G = L.G; O.B = L.B; O.Lum = L.Bright; O.W = W; O.Index = i;
		}
	}

	void Bump227(FSceneNode* Frame, FSurfaceInfo& Surface, FSurfaceFacet& Facet, NabGpuDraw& S, FNabLightSel* Sel, INT& NSel)
	{
		RefreshBumpLights(Frame);
		if (!BumpLights.Num() || !Facet.Polys) return;
		// the facet's bounding sphere (camera space)
		FVector C(0, 0, 0); INT N = 0;
		for (FSavedPoly* P = Facet.Polys; P; P = P->Next) for (INT i = 0; i < P->NumPts; i++) { C += P->Pts[i]->Point; N++; }
		if (!N) return;
		C /= (FLOAT)N; FLOAT Rad = 0.f;
		for (FSavedPoly* P = Facet.Polys; P; P = P->Next) for (INT i = 0; i < P->NumPts; i++) Rad = Max(Rad, (P->Pts[i]->Point - C).Size());
		SelectBumpLights(Frame, C, Rad, Sel, NSel);
		if (!NSel) return;
		S.tex[4] = GetTex(*Surface.BumpMap, 0); if (!S.tex[4]) { NSel = 0; return; }
		S.flags |= NABGPU_DF_BUMP227;
		S.mat[0] = Max(Surface.BumpMap->Texture ? Surface.BumpMap->Texture->Specular : 0.f, 0.1f);
		const FVector T = Unit(Facet.MapCoords.XAxis), B = Unit(Facet.MapCoords.YAxis), Nz = Unit(Facet.MapCoords.ZAxis);
		const FVector O = Unit(Frame->Coords.Origin);               // XOpenGL: the view position is normalize(Frame->Coords.Origin), as is
		const FLOAT F[12] = { T.X, T.Y, T.Z, B.X, B.Y, B.Z, Nz.X, Nz.Y, Nz.Z, T | O, B | O, Nz | O };
		memcpy(S.tbn, F, sizeof F);
	}

	/*-------------------------------------------------------------------------
		227 bump maps on meshes (DrawGouraud.cpp, DrawGouraud_GLSL.cpp): the texture's BumpMap, the same lights and terms as on
		surfaces but added after the vertex light and fog, with a fixed specular factor of 0.01; the normal map is not renormalised.
		The tangent frame is per vertex: XOpenGL's geometry shader computes the triangle's tangent and bitangent from its corners and
		texture coordinates (GetTangent / GetBitangent, below), N is the vertex normal, and the matrix is used untransposed
		(mat3(T, B, N)), as XOpenGL does; GLES 3.0 has no geometry shaders, so the tangents are computed here.
	-------------------------------------------------------------------------*/
	UBOOL MeshBump227(FSceneNode* Frame, FTextureInfo& Info, FTransTexture** Pts, INT NumPts, NabGpuDraw& S, FNabLightSel* Sel, INT& NSel)
	{
		RefreshBumpLights(Frame);
		if (!BumpLights.Num()) return 0;
		FVector C(0, 0, 0); for (INT i = 0; i < NumPts; i++) C += Pts[i]->Point; C /= (FLOAT)NumPts;
		FLOAT Rad = 0.f; for (INT i = 0; i < NumPts; i++) Rad = Max(Rad, (Pts[i]->Point - C).Size());
		SelectBumpLights(Frame, C, Rad, Sel, NSel);
		if (!NSel) return 0;
		FTextureInfo* BI = Info.Texture->BumpMap->GetTexture(INDEX_NONE, this);
		if (!BI || !(S.tex[4] = GetTex(*BI, 0))) { NSel = 0; return 0; }
		S.flags |= NABGPU_DF_BUMP227; S.mat[0] = 0.01f;
		const FVector O = Unit(Frame->Coords.Origin); S.tbn[9] = O.X; S.tbn[10] = O.Y; S.tbn[11] = O.Z;
		return 1;
	}
	// XOpenGL's GetTangent (a triangle's tangent from its corners and texture coordinates, not normalised).
	static FVector GetTangent(const FVector& A, const FVector& B, const FVector& C, FLOAT Au, FLOAT Av, FLOAT Bu, FLOAT Bv, FLOAT Cu, FLOAT Cv)
	{
		const FLOAT BvCv = Bv - Cv;
		if (BvCv == 0.f) return (B - C) / (Bu - Cu);
		const FLOAT Q = (Av - Cv) / BvCv; const FVector D = C + (B - C) * Q; const FLOAT Du = Cu + (Bu - Cu) * Q;
		return (D - A) / (Du - Au);
	}
#endif

	// The static lights for a mesh polygon. On 227 one set per mesh actor (the engine brackets each actor's polygons with BeginMeshDraw
	// and EndMeshDraw): chosen around its location, so a whole weapon or creature shares it and it moves smoothly with the actor. Without
	// that bracket, 469: one set per mesh batch (DrawGouraudTriangles: an actor's triangles of one texture), around its bounding sphere;
	// else one set per 256-unit world cell. Either way: the lights that can reach a sphere around that point, strongest
	// first, up to MeshLightsMax; when more reach it, those near the cut fade out (FadeCut), so a change in the ranking does not pop.
	static void FadeCut(FMeshCell& M, INT MaxN)
	{
		if (M.N <= MaxN) return;
		const FLOAT Cut = Max<FLOAT>(M.Sel[MaxN].W, 1e-6f);
		for (INT i = 0; i < MaxN; i++) M.Sel[i].Lum *= Clamp((M.Sel[i].W / Cut - 1.f) * 2.f, 0.f, 1.f);      // full from 1.5x the cut
		M.N = MaxN; while (M.N > 0 && M.Sel[M.N - 1].Lum <= 0.f) M.N--;
	}
	UBOOL MeshLights(FSceneNode* Frame, FTransTexture** Pts, INT NumPts, FNabLightSel* Sel, INT& NSel)
	{
		{ static const INT E = getenv("NABGPU_MESH_LIGHTS") ? atoi(getenv("NABGPU_MESH_LIGHTS")) : 0; if (E >= 1 && E <= 8) MeshLightsMax = E; }
		Lights.Refresh(Frame); if (Lights.L.empty()) return 0;
		FVector C(0, 0, 0); for (INT i = 0; i < NumPts; i++) C += Pts[i]->Point; C /= (FLOAT)NumPts;
		const FMeshCell* M = NULL;
		if (MeshOwner || MeshBatch)
		{
			if (!MeshGroupSet)
			{
				const FLOAT R = MeshOwner ? Max(Max(MeshOwner->CollisionRadius, MeshOwner->CollisionHeight) * 1.5f, 64.f) : MeshBatchR;
				const FVector Cv = MeshOwner ? MeshOwner->Location.TransformPointBy(Frame->Coords) : MeshBatchC;
				MeshGroup.N = Lights.SelectSphere(Frame, FrameNo, Cv, R, MeshLightsMax + 1, MeshGroup.Sel); FadeCut(MeshGroup, MeshLightsMax); MeshGroupSet = 1;
			}
			M = &MeshGroup;
		}
		else
		{
			if (MeshCellFrame != Frame || MeshCellFrameNo != FrameNo) { MeshCells.clear(); MeshCellFrame = Frame; MeshCellFrameNo = FrameNo; }
			const FVector W = C.TransformPointBy(Frame->Uncoords); const FLOAT Cell = 256.f;
			const INT ix = appFloor(W.X / Cell), iy = appFloor(W.Y / Cell), iz = appFloor(W.Z / Cell);
			const QWORD Key = ((QWORD)(ix & 0x1fffff) << 42) | ((QWORD)(iy & 0x1fffff) << 21) | (QWORD)(iz & 0x1fffff);
			auto It = MeshCells.find(Key);
			if (It == MeshCells.end())
			{
				FMeshCell N; const FVector Wc((ix + 0.5f) * Cell, (iy + 0.5f) * Cell, (iz + 0.5f) * Cell);
				N.N = Lights.SelectSphere(Frame, FrameNo, Wc.TransformPointBy(Frame->Coords), Cell * 0.8661f, MeshLightsMax + 1, N.Sel); FadeCut(N, MeshLightsMax);
				It = MeshCells.emplace(Key, N).first;
			}
			M = &It->second;
		}
		NSel = M->N; for (INT i = 0; i < NSel; i++) Sel[i] = M->Sel[i];
		return NSel > 0;
	}

	// A mesh polygon's vertex normals. 227 clips mesh polygons to the view frustum itself (SupportsNoClipRender is off), and the
	// vertices it makes on the frustum's planes have no normal: 227's FTransTexture operators (UnRender.h) carry Point, Light, Fog, U
	// and V over and leave Normal as whatever was on the stack (469's interpolate it, so there the values are taken as they come,
	// unless they are no normal at all). Such a vertex takes the normal of the nearest vertex along the polygon that
	// the clipper kept (on a shared edge both triangles pick the same one, so the shading stays continuous); a polygon without any
	// gets its own normal, towards the viewer. NABGPU_CLIP_NORMALS=0: the engine's values (comparisons).
	enum { MAX_MESH_PTS = 32 };
	static void MeshNormals(FSceneNode* Frame, FTransTexture** Pts, INT NumPts, FVector* Out)
	{
		static const bool Raw = getenv("NABGPU_CLIP_NORMALS") && atoi(getenv("NABGPU_CLIP_NORMALS")) == 0;
		UBOOL Made[MAX_MESH_PTS]; INT NumMade = 0;
		for (INT i = 0; i < NumPts; i++)
		{
			const FTransTexture* P = Pts[i]; const FVector N(P->Normal.X, P->Normal.Y, P->Normal.Z); const FLOAT S = N.SizeSquared();
			const FLOAT E = 2e-4f * Abs(P->Point.Z); (void)E;                               // on a frustum plane (about 0.1 pixel)
			Made[i] = !Raw && (!(S > 0.25f && S < 2.25f)                                     // (also not a number)
#if NABGPU_227
				|| Abs(Frame->PrjXM * P->Point.Z + P->Point.X) <= E || Abs(Frame->PrjXP * P->Point.Z - P->Point.X) <= E
				|| Abs(Frame->PrjYM * P->Point.Z + P->Point.Y) <= E || Abs(Frame->PrjYP * P->Point.Z - P->Point.Y) <= E
#endif
				);
			if (Made[i]) NumMade++; else Out[i] = Unit(N);
		}
		if (!NumMade) return;
		FVector Face(0, 0, 0);
		if (NumMade == NumPts)
		{
			for (INT i = 1; i + 1 < NumPts; i++) Face += (Pts[i]->Point - Pts[0]->Point) ^ (Pts[i + 1]->Point - Pts[0]->Point);
			Face = Unit(Face); if ((Face | Pts[0]->Point) > 0.f) Face = -Face;                // the camera is at the origin
		}
		for (INT i = 0; i < NumPts; i++)
		{
			if (!Made[i]) continue;
			Out[i] = Face;
			for (INT d = 1; d < NumPts && NumMade < NumPts; d++)
			{
				const INT a = (i + d) % NumPts, b = (i + NumPts - d) % NumPts;
				if (Made[a] && Made[b]) continue;
				Out[i] = Made[b] ? Out[a] : Made[a] || a == b ? Out[b] : Unit(Out[a] + Out[b]);
				break;
			}
		}
	}

	// Coplanar BSP surfaces (a lamp's plate on its wall: M01_KiraL1A's bmlight05 on bmW02, both semisolid, in different BSP nodes):
	// the software renderers draw the world front to back without a depth test, so of surfaces on one plane the one reached first
	// shows, always; with a depth buffer they fought pixel by pixel, differently each frame (lamps that flickered as the camera
	// moved). 469e hands surfaces over grouped by texture, so their order says nothing. Here every BSP polygon goes back by a few
	// depth steps that grow with the area of its BSP node (world space, unclipped, so stable as the camera moves): of overlapping
	// coplanar polygons the smaller one (the lamp, the sign, the trim) shows, as in the original's maps. log2(area / 256) steps,
	// 0..6. With the executor's reversed float depth (NABGPU_EXECF_REVERSED_Z) one step is 1e-6 z, about 8 to 16 of the float's
	// steps at any distance (6 steps: 0.006 units at 1000); with XOpenGLDrv's 24-bit depth it is one step of that buffer, z^2 / (near
	// 2^24): 6 steps are 0.36 units at 1000 with near 0.5 (they were 3.6 with the earlier near 0.1). The vertices are scaled along
	// their view rays (the same pixels): CoplanarScale. NABGPU_COPLANAR=off: as before.
	std::vector<float> NodeSteps; UModel* NodeStepsModel = NULL; UBOOL ExecReversedZ = 0; FLOAT ExecDepthNear = 0.5f;
	FLOAT CoplanarScale(FLOAT Steps, FLOAT Z) const { return 1.f + Steps * (ExecReversedZ ? 1e-6f : Z / (ExecDepthNear * 16777216.f)); }
	FLOAT CoplanarPush(FSceneNode* Frame, INT iNode)
	{
		static INT Off = -1; if (Off < 0) { const char* E = getenv("NABGPU_COPLANAR"); Off = E && !strcmp(E, "off"); }
		UModel* M = Off || !Frame || !Frame->Level ? NULL : Frame->Level->Model;
		if (!M || iNode < 0 || iNode >= M->Nodes.Num()) return 0.f;
		if (NodeStepsModel != M || (INT)NodeSteps.size() != M->Nodes.Num()) { NodeSteps.assign(M->Nodes.Num(), -1.f); NodeStepsModel = M; }
		float& St = NodeSteps[iNode];
		if (St < 0.f)
		{
			const FBspNode& N = M->Nodes(iNode); FVector Sum(0, 0, 0);
			if (N.NumVertices >= 3 && N.iVertPool >= 0 && N.iVertPool + N.NumVertices <= M->Verts.Num())
			{
				const FVector P0 = M->Points(M->Verts(N.iVertPool).pVertex);
				for (INT i = 1; i + 1 < N.NumVertices; i++)
					Sum += (M->Points(M->Verts(N.iVertPool + i).pVertex) - P0) ^ (M->Points(M->Verts(N.iVertPool + i + 1).pVertex) - P0);
			}
			const FLOAT Area = 0.5f * Sum.Size();
			St = Area > 256.f ? Min(6.f, (FLOAT)appFloor(appLoge(Area / 256.f) / appLoge(2.f))) : 0.f;
		}
		return St;
	}

	void DrawComplexSurface(FSceneNode* Frame, FSurfaceInfo& Surface, FSurfaceFacet& Facet)
	{
		guard(UNabGpuRenderDevice::DrawComplexSurface);
		{ static const char* Want = getenv("NABGPU_DRAW_LOG"); static INT Logged = 0;
		  if (Want && Logged < 30 && Surface.Texture && Surface.Texture->Texture && NameHas(Surface.Texture->Texture->GetFullName(), Want)) { Logged++;
			debugf(TEXT("AXOpenGLDrv: surface %ls flags 0x%x polys %d lightmap %d fogmap %d frame %d"), Surface.Texture->Texture->GetFullName(), Surface.PolyFlags, Facet.Polys ? 1 : 0, Surface.LightMap != NULL, Surface.FogMap != NULL, FrameNo); } }
		if (Tracing()) { INT n = 0; for (FSavedPoly* P = Facet.Polys; P; P = P->Next) n++;
			debugf(TEXT("NABTRACE Surface %ls flags 0x%08x rec %d mirror %.0f polys %d normal %.2f %.2f %.2f"), Surface.Texture && Surface.Texture->Texture ? Surface.Texture->Texture->GetName() : TEXT("?"),
				Surface.PolyFlags, Frame->Recursion, Frame->Mirror, n, Facet.MapCoords.ZAxis.X, Facet.MapCoords.ZAxis.Y, Facet.MapCoords.ZAxis.Z); }
		if ((Surface.PolyFlags & PF_Mirrored) && Surface.Texture && Surface.Texture->Texture)      // NABGPU_MIRROR_LOG=1: each mirror texture once (debugging)
		{
			static const bool Log = getenv("NABGPU_MIRROR_LOG") != NULL; static TArray<UTexture*> Seen;
			if (Log && Seen.FindItemIndex(Surface.Texture->Texture) == INDEX_NONE) { Seen.AddItem(Surface.Texture->Texture);
				debugf(TEXT("NABMIRROR %ls flags 0x%08x"), Surface.Texture->Texture->GetFullName(), Surface.PolyFlags); }
		}
		if (!Active || !Surface.Texture || (Surface.PolyFlags & PF_Invisible)) return;
#if !NABGPU_227
		UpdateDistFog(Frame);
#endif
		NabGpuDraw S; memset(&S, 0, sizeof S); S.kind = NABGPU_KIND_SURFACE; FrameParams(Frame, S);
		ResolveFlags(Surface.PolyFlags & ~PF_RenderFog, 0, S);
		S.tex[0] = GetTex(*Surface.Texture, (Surface.PolyFlags & PF_Masked) != 0); if (!S.tex[0]) return;   // (TexMasked)
		if (S.blend == NABGPU_BLEND_ALPHA) S.frame[7] = TexAlpha(*Surface.Texture);
		if (Surface.LightMap) S.tex[1] = GetTex(*Surface.LightMap, 0);
		if (Surface.MacroTexture) S.tex[2] = GetTex(*Surface.MacroTexture, 0);
		if (Surface.FogMap) S.tex[3] = GetTex(*Surface.FogMap, 0);
		if (Surface.DetailTexture && DetailTextures && DetailMax > 0) S.tex[5] = GetTex(*Surface.DetailTexture, 0);
		S.color[3] = S.tex[5] ? (FLOAT)Clamp(DetailMax, 1, 3) : 0.f;        // detail layers (color is unused for BSP surfaces)
		// Materials (NAB's layer on 469, Unreal Gold's UGoldMaterials on 227): lit opaque/masked surfaces whose texture has a normal map
		// from a NabNrm package (NabIsMaterialMap), with the static lights that reach them. Other normal maps: 227's bump mapping below.
		FNabLightSel Sel[NABGPU_MAX_LIGHTS]; INT NSel = 0;
		UTexture* Bump = Surface.Texture->Texture ? Surface.Texture->Texture->BumpMap : NULL;
		const UBOOL Material = Bump && IsMaterialMap(Bump);
		const FLOAT BI = Clamp(BumpIntensity, 0.f, 3.f), SI = Clamp(SpecularIntensity, 0.f, 3.f);
		if (Material && S.tex[1] && S.blend == NABGPU_BLEND_OPAQUE && (BI > 0.f || SI > 0.f) && !PlainView(Frame))
		{
			FVector C, N; Lights.Refresh(Frame);
			// NABGPU_SURF_MAX (1..8, environment; DS9 The Fallen's Android app): fewer lights per surface, and none weaker than a twelfth of
			// the strongest: the shading costs by the light and the pixel.
			static const INT SurfMax = getenv("NABGPU_SURF_MAX") ? Clamp(atoi(getenv("NABGPU_SURF_MAX")), 1, 8) : 8;
			NSel = OldLights || !Facet.Polys ? -1 : Lights.SelectSurface(Frame, FrameNo, Facet.Polys->iNode, SurfMax, Sel);
			if (NSel < 0) { NSel = 0; if (NabFacetFrame(Facet, C, N)) NSel = Lights.Select(Frame, FrameNo, C, N, SurfMax, Sel); }
			if (SurfMax < 8) while (NSel > 1 && Sel[NSel - 1].W * 12.f < Sel[0].W) NSel--;
			if (NSel)
			{
#if NABGPU_227
				FTextureInfo* BumpInfo = Bump->GetTexture(INDEX_NONE, this);
				if (BumpInfo) S.tex[4] = GetTex(*BumpInfo, 0);
#else
				FTextureInfo BumpInfo; Bump->Lock(BumpInfo, Viewport->CurrentTime, 0, this);
				S.tex[4] = GetTex(BumpInfo, 0); Bump->Unlock(BumpInfo);
#endif
				const FNabMaterial M = NabMaterialOf(Bump);
				S.mat[0] = M.Spec * SI; S.mat[1] = M.Gloss; S.mat[2] = M.Metal; S.mat[3] = BI;
			}
			if (!S.tex[4]) NSel = 0;
		}
#if NABGPU_227
		if (!Material && Surface.BumpMap && BumpMaps) Bump227(Frame, Surface, Facet, S, Sel, NSel);
#endif
		Begin(S, Sel, NSel);
		if (LightLog && NSel > 0 && S.tex[4]) { const INT iS = FNabLights::SurfaceOf(Frame, Facet); if (iS >= 0) B.Surfs.push_back(iS); }
		const FLOAT UDot = Facet.MapCoords.XAxis | Facet.MapCoords.Origin, VDot = Facet.MapCoords.YAxis | Facet.MapCoords.Origin;
		FTextureInfo* Ti = Surface.Texture; const FLOAT rUS = TexelsU(*Ti) / Ti->UScale, rVS = TexelsV(*Ti) / Ti->VScale;
		const FLOAT rMU = S.tex[2] ? TexelsU(*Surface.MacroTexture) / Surface.MacroTexture->UScale : 0.f, rMV = S.tex[2] ? TexelsV(*Surface.MacroTexture) / Surface.MacroTexture->VScale : 0.f;
		const FLOAT rDU = S.tex[5] ? TexelsU(*Surface.DetailTexture) / Surface.DetailTexture->UScale : 0.f, rDV = S.tex[5] ? TexelsV(*Surface.DetailTexture) / Surface.DetailTexture->VScale : 0.f;
		auto PanOf = [&](FTextureInfo* I, FLOAT Bias, FLOAT& pu, FLOAT& pv) { pu = I->Pan.X + Bias * I->UScale; pv = I->Pan.Y + Bias * I->VScale; };
		FLOAT tpu, tpv, lpu = 0, lpv = 0, mpu = 0, mpv = 0, fpu = 0, fpv = 0, dpu = 0, dpv = 0;
		PanOf(Ti, 0.f, tpu, tpv);
		if (S.tex[5]) PanOf(Surface.DetailTexture, 0.f, dpu, dpv);
		if (S.tex[1]) PanOf(Surface.LightMap, -0.5f, lpu, lpv);
		if (S.tex[2]) PanOf(Surface.MacroTexture, -0.5f, mpu, mpv);
		if (S.tex[3]) PanOf(Surface.FogMap, -0.5f, fpu, fpv);
		for (FSavedPoly* Poly = Facet.Polys; Poly; Poly = Poly->Next)
		{
			const INT n = Poly->NumPts; if (n < 3) continue;
			const FLOAT Steps = CoplanarPush(Frame, Poly->iNode);
			for (INT i = 1; i + 1 < n; i++)
			{
				const INT idx[3] = { 0, i, i + 1 };
				for (INT k = 0; k < 3; k++)
				{
					const FVector& P = Poly->Pts[idx[k]]->Point; NabGpuVertex* v = AddV();
					const FLOAT Sc = CoplanarScale(Steps, P.Z);         // along the view ray: the same pixels, a little deeper
					v->pos[0] = P.X * Sc; v->pos[1] = P.Y * Sc; v->pos[2] = P.Z * Sc;
					const FLOAT U = (Facet.MapCoords.XAxis | P) - UDot, Vv = (Facet.MapCoords.YAxis | P) - VDot;
					v->uv[0] = (U - tpu) * rUS; v->uv[1] = (Vv - tpv) * rVS;
					if (S.tex[1]) { v->uv[2] = (U - lpu) / Surface.LightMap->UScale; v->uv[3] = (Vv - lpv) / Surface.LightMap->VScale; }
					if (S.tex[2]) { v->uv[4] = (U - mpu) * rMU; v->uv[5] = (Vv - mpv) * rMV; }
					if (S.tex[3]) { v->uv[6] = (U - fpu) / Surface.FogMap->UScale; v->uv[7] = (Vv - fpv) / Surface.FogMap->VScale; }
					if (S.tex[5]) { v->fog[0] = (U - dpu) * rDU; v->fog[1] = (Vv - dpv) * rDV; }
				}
			}
		}
		unguard;
	}

	// The state of a mesh draw (its texture sent, its lights chosen); 0: nothing to draw. Pts: the points the lights are chosen around
	// (one light set per batch when MeshBatch or MeshOwner is set).
	UBOOL MeshState(FSceneNode* Frame, FTextureInfo& Info, FTransTexture** Pts, INT NumPts, DWORD PolyFlags, NabGpuDraw& S, FNabLightSel* Sel, INT& NSel)
	{
		memset(&S, 0, sizeof S); S.kind = NABGPU_KIND_MESH; FrameParams(Frame, S);
		ResolveFlags(PolyFlags, Info.Palette && Info.Palette[128].A != 255, S);
#if !NABGPU_227
		// A translucent mesh given with PF_Occlude writes depth, as in 469's OpenGLDrv and XOpenGLDrv (The Fallen's depth pass of a blended mesh).
		if ((PolyFlags & (PF_Translucent | PF_Occlude)) == (PF_Translucent | PF_Occlude)) S.flags |= NABGPU_DF_DEPTH_WRITE | ((PolyFlags & PF_Masked) ? NABGPU_DF_MASKED : 0);
#endif
		if ((PolyFlags & (PF_RenderFog | PF_Translucent | PF_Modulated)) == PF_RenderFog) S.flags |= NABGPU_DF_FOG;
		if (PolyFlags & PF_Modulated) S.flags |= NABGPU_DF_UNLIT;
		S.tex[0] = GetTex(Info, (PolyFlags & PF_Masked) != 0); if (!S.tex[0]) return 0;                       // (TexMasked)
		// Meshes: 227's XOpenGL takes no texture Alpha, only the vertex light's; 469's multiplies the texture's Alpha (when set) too.
		const UBOOL AlphaBlended = S.blend == NABGPU_BLEND_ALPHA; if (AlphaBlended) S.frame[7] = NABGPU_227 ? 1.f : TexAlpha(Info);
		NSel = 0;
		// Materials on meshes: lit opaque/masked mesh textures whose normal map comes from a NabNrm package, with the static lights near
		// them; the executor shades relief and reflections with the vertex normals and multiplies both by the vertex light.
		UTexture* Bump = Info.Texture ? Info.Texture->BumpMap : NULL;
		const UBOOL Material = Bump && IsMaterialMap(Bump);
		const UBOOL Lit = S.blend == NABGPU_BLEND_OPAQUE && !(S.flags & NABGPU_DF_UNLIT) && !(PolyFlags & (PF_Environment | PF_Unlit));
		const FLOAT BI = Clamp(BumpIntensity, 0.f, 3.f), SI = Clamp(SpecularIntensity, 0.f, 3.f);
		if (Material && Lit && (BI > 0.f || SI > 0.f) && !PlainView(Frame) && MeshLights(Frame, Pts, NumPts, Sel, NSel))
		{
			if (MeshSetLog && *MeshSetLog && Info.Texture && Pts[0]->Point.Size() < 150.f && FString(Info.Texture->GetName()).InStr(FString(appFromAnsi(MeshSetLog))) >= 0)     // (near the camera: the first-person weapon)
			{
				QWORD h = 1469598103934665603ull, hi = h;
				for (INT i = 0; i < NSel; i++) { h = (h ^ (QWORD)Sel[i].Index) * 1099511628211ull; hi = h; h = (h ^ (QWORD)appRound(Sel[i].Lum * 64.f)) * 1099511628211ull; }
				if (MeshSetCur.empty()) { MeshSetIdx = hi ^ NSel; for (INT i = 0; i < NSel; i++) MeshSetLum[Sel[i].Index] = Sel[i].Lum; }
				MeshSetCur.push_back(h);
			}
#if NABGPU_227
			FTextureInfo* BumpInfo = Bump->GetTexture(INDEX_NONE, this);
			if (BumpInfo) S.tex[4] = GetTex(*BumpInfo, 0);
#else
			if (!MapCache.HasId) { FTextureInfo BumpInfo; Bump->Lock(BumpInfo, Viewport->CurrentTime, 0, this); MapCache.Id = GetTex(BumpInfo, 0); Bump->Unlock(BumpInfo); MapCache.HasId = 1; }
			S.tex[4] = MapCache.Id;
#endif
			if (S.tex[4])
			{
				const FNabMaterial M = NabMaterialOf(Bump);
				S.mat[0] = M.Spec * SI; S.mat[1] = M.Gloss; S.mat[2] = M.Metal; S.mat[3] = BI; S.flags |= NABGPU_DF_NORMALS;
			}
			else NSel = 0;
		}
		// AX: the actor's vertices were lit with the ambient light only (EXPixelLight.h): its lights go with the draw, with the vertex normals
		// (227: not the polygons its Light leaves alone or lights its own way: unlit, modulated, alpha-blended, occluders; EXPixelLight.h)
		if (EXPixelLitNow() && !(S.flags & NABGPU_DF_UNLIT) && (!NABGPU_227 || !(PolyFlags & (PF_Unlit | PF_Modulated | 0x00020000 | 0x20000000))))
		{
			FLOAT P[EX_MAX_LIGHTS][4], C[EX_MAX_LIGHTS][4]; FVector SC; FLOAT SR;
			if (!EXActorSphere(SC, SR)) { SC = MeshBatchC; SR = MeshBatch ? MeshBatchR : 0.f; }      // 227: the actor's lit vertices; 469: the batch
			S.npix = EXGatherLights(SC, SR, P, C); S.flags |= NABGPU_DF_PIXELLIT | NABGPU_DF_NORMALS; S.pad0 = (uint32_t)EXDrawFlags(PolyFlags);      // pad0: the shader's flags
			for (uint32_t i = 0; i < S.npix; i++) { memcpy(S.pix[i], P[i], 16); memcpy(S.pix[i] + 4, C[i], 16); }      // [7]: MinLightDot (227)
			S.pixp[0] = PixelWrap; S.pixp[1] = PixelHemisphere; S.pixp[2] = EXHighlight(PixelHighlight); S.pixp[3] = PixelFill;
			S.pixp[4] = Frame->Coords.XAxis.Z; S.pixp[5] = Frame->Coords.YAxis.Z; S.pixp[6] = Frame->Coords.ZAxis.Z; S.pixp[7] = PixelIndirect;
			{ static const char* E = getenv("NABGPU_PIXEL_INDIRECT"); if (E && *E) S.pixp[7] = Clamp((FLOAT)atof(E), 0.f, 1.f); }     // AX: tests (devices, where the ini is out of reach); the setting itself unchanged
		}
		return 1;
	}
#if !NABGPU_227
	// A batch's triangles with one state and one light set, as URenderDeviceOldUnreal469::DrawGouraudTriangles hands them one by one to
	// DrawGouraudPolygon (PushTriangle in 469e's Engine.so: mirrored views turn the triangles, environment mapping, triangles off one side
	// of the screen left out, two-sided ones turned to the viewer; it clips at the near plane only, and at the screen's sides for
	// software devices). 0: not for this batch (a part of it past the frame's clip plane, no normals, or a debugging aid is on).
	UBOOL MeshTriangles(FSceneNode* Frame, FTextureInfo& Info, FTransTexture* Pts, INT NumPts, DWORD PolyFlags)
	{
		static const bool Off = getenv("NABGPU_MESH_SINGLE") || getenv("NABGPU_DRAW_LOG") || getenv("NABGPU_CLIP_NORMALS");      // NABGPU_MESH_SINGLE=1: triangle by triangle (comparisons)
		if (Off || (MeshSetLog && *MeshSetLog)) return 0;
		if (Frame->NearClip.W != 0.f)                                              // all of the bounding sphere on the drawn side
		{
			const FPlane& C = Frame->NearClip;
			if ((C.X * MeshBatchC.X + C.Y * MeshBatchC.Y + C.Z * MeshBatchC.Z) - C.W < MeshBatchR) return 0;
		}
		if (!Active || (PolyFlags & PF_Invisible)) return 1;
		UpdateDistFog(Frame);
		NabGpuDraw S; FNabLightSel Sel[NABGPU_MAX_LIGHTS]; INT NSel = 0; FTransTexture* First[3] = { Pts, Pts + 1, Pts + 2 };
		if (NumPts < 3) return 1;
		if (!MeshState(Frame, Info, First, 3, PolyFlags, S, Sel, NSel)) return 1;
		const UBOOL Alpha = S.blend == NABGPU_BLEND_ALPHA, Normals = (S.flags & NABGPU_DF_NORMALS) != 0, Env = (PolyFlags & PF_Environment) != 0, Two = (PolyFlags & PF_TwoSided) != 0, Mirror = Frame->Mirror == -1.f;
		const FLOAT tU = TexelsU(Info) / Info.UScale, tV = TexelsV(Info) / Info.VScale, eU = Info.UScale * Info.USize * 0.5f, eV = Info.VScale * Info.VSize * 0.5f;
		for (INT t = 0; t + 2 < NumPts; )
		{
			Begin(S, Sel, NSel);                                                  // (a new batch when the last is full)
			const INT End = Min(NumPts, t + 3 * 512); const size_t V0 = B.V.size(), N0 = B.N.size();
			B.V.resize(V0 + (End - t)); if (Normals) B.N.resize(N0 + (End - t) * 4);
			NabGpuVertex* v = &B.V[0] + V0; float* n4 = Normals ? &B.N[0] + N0 : NULL;
			for (; t + 2 < End; t += 3)
			{
				FTransTexture* P[3] = { Pts + t, Pts + t + 1, Pts + t + 2 };
				if (Mirror) { FTransTexture* X = P[0]; P[0] = P[2]; P[2] = X; }
				if (Env) for (INT k = 0; k < 3; k++)
				{
					const FVector N(P[k]->Normal.X, P[k]->Normal.Y, P[k]->Normal.Z), T = P[k]->Point.UnsafeNormal().MirrorByVector(N).TransformVectorBy(Frame->Uncoords);
					P[k]->U = (T.X + 1.f) * eU; P[k]->V = (T.Y + 1.f) * eV;
				}
				if (P[0]->Flags & P[1]->Flags & P[2]->Flags) continue;
				if (Two && FTriple(P[0]->Point, P[1]->Point, P[2]->Point) <= 0.f) { FTransTexture* X = P[0]; P[0] = P[2]; P[2] = X; }
				for (INT k = 0; k < 3; k++, v++)
				{
					const FTransTexture& Q = *P[k];
					v->pos[0] = Q.Point.X; v->pos[1] = Q.Point.Y; v->pos[2] = Q.Point.Z;
					v->uv[0] = Q.U * tU; v->uv[1] = Q.V * tV; v->uv[2] = v->uv[3] = v->uv[4] = v->uv[5] = v->uv[6] = v->uv[7] = 0.f;
					v->col[0] = Q.Light.X; v->col[1] = Q.Light.Y; v->col[2] = Q.Light.Z; v->col[3] = Alpha ? Q.Light.W : 1.f;
					v->fog[0] = Q.Fog.X; v->fog[1] = Q.Fog.Y; v->fog[2] = Q.Fog.Z; v->fog[3] = Q.Fog.W;
				}
				if (Normals)
				{
					FVector N[3]; MeshNormals(Frame, P, 3, N);
					for (INT k = 0; k < 3; k++, n4 += 4) { n4[0] = N[k].X; n4[1] = N[k].Y; n4[2] = N[k].Z; n4[3] = 0.f; }
				}
			}
			const size_t Used = v - (&B.V[0] + V0); B.V.resize(V0 + Used); if (Normals) B.N.resize(N0 + Used * 4);
			if (End - t < 3) t = End >= NumPts ? NumPts : t;
		}
		return 1;
	}
	// 469 hands each mesh's triangles over per texture (one actor, one skin) before its own clipping and culling, which then call
	// DrawGouraudPolygon: the materials' light set is chosen once per batch, around its bounding sphere (view space), as 227's per
	// actor. NABGPU_MESH_CELLS=1: the 256-unit world cells instead (comparisons).
	void DrawGouraudTriangles(const FSceneNode* Frame, const FTextureInfo& Info, FTransTexture* const Pts, INT NumPts, DWORD PolyFlags, DWORD DataFlags, FSpanBuffer* Span)
	{
		static const bool Cells = getenv("NABGPU_MESH_CELLS") && atoi(getenv("NABGPU_MESH_CELLS")) == 1;
		if (!Cells && NumPts > 0)
		{
			FVector Lo = Pts[0].Point, Hi = Pts[0].Point;
			for (INT i = 1; i < NumPts; i++)
			{
				const FVector& P = Pts[i].Point;
				Lo.X = Min(Lo.X, P.X); Lo.Y = Min(Lo.Y, P.Y); Lo.Z = Min(Lo.Z, P.Z); Hi.X = Max(Hi.X, P.X); Hi.Y = Max(Hi.Y, P.Y); Hi.Z = Max(Hi.Z, P.Z);
			}
			MeshBatchC = (Lo + Hi) * 0.5f; MeshBatchR = Max((Hi - Lo).Size() * 0.5f * 1.5f, 64.f); MeshBatch = 1; MeshGroupSet = 0;
		}
		if (!MeshBatch || !MeshTriangles(const_cast<FSceneNode*>(Frame), const_cast<FTextureInfo&>(Info), Pts, NumPts, PolyFlags))
			FNabGpuDeviceBase::DrawGouraudTriangles(Frame, Info, Pts, NumPts, PolyFlags, DataFlags, Span);
		MeshBatch = 0; MeshGroupSet = 0;
	}
#endif
	void DrawGouraudPolygon(FSceneNode* Frame, FTextureInfo& Info, FTransTexture** Pts, INT NumPts, DWORD PolyFlags, FSpanBuffer* Span)
	{
		guard(UNabGpuRenderDevice::DrawGouraudPolygon);
		{ static const char* Want = getenv("NABGPU_DRAW_LOG"); static INT Logged = 0;            // debugging: mesh draws of textures whose name contains NABGPU_DRAW_LOG
		  if (Want && Logged < 30 && Info.Texture && NameHas(Info.Texture->GetFullName(), Want)) { Logged++;
			debugf(TEXT("AXOpenGLDrv: gouraud %ls n %d flags 0x%x p0 %f %f %f light %f %f %f frame %d"), Info.Texture->GetFullName(), NumPts, PolyFlags, Pts[0]->Point.X, Pts[0]->Point.Y, Pts[0]->Point.Z, Pts[0]->Light.X, Pts[0]->Light.Y, Pts[0]->Light.Z, FrameNo); } }
		if (!Active || NumPts < 3 || (PolyFlags & PF_Invisible)) return;
#if !NABGPU_227
		UpdateDistFog(Frame);
#endif
		NabGpuDraw S; FNabLightSel Sel[NABGPU_MAX_LIGHTS]; INT NSel = 0; UBOOL Bumped = 0;
		if (!MeshState(Frame, Info, Pts, NumPts, PolyFlags, S, Sel, NSel)) return;
		const UBOOL AlphaBlended = S.blend == NABGPU_BLEND_ALPHA;
#if NABGPU_227
		const UBOOL Material = Info.Texture && Info.Texture->BumpMap && IsMaterialMap(Info.Texture->BumpMap);
#endif
		const UBOOL Normals = (S.flags & NABGPU_DF_NORMALS) != 0;
#if NABGPU_227
		if (!Material && BumpMaps && Info.Texture && Info.Texture->BumpMap) Bumped = MeshBump227(Frame, Info, Pts, NumPts, S, Sel, NSel);
		const FLOAT rU = 1.f / (Info.UScale * Info.USize), rV = 1.f / (Info.VScale * Info.VSize);      // XOpenGL's texture coordinates (0..1)
#endif
		const FLOAT tU = TexelsU(Info) / Info.UScale, tV = TexelsV(Info) / Info.VScale;
		FVector Nrm[MAX_MESH_PTS];
		if (Bumped || Normals) { if (NumPts <= MAX_MESH_PTS) MeshNormals(Frame, Pts, NumPts, Nrm); else for (INT i = 0; i < MAX_MESH_PTS; i++) Nrm[i] = FVector(0, 0, 0); }
		Begin(S, Sel, NSel);
		for (INT i = 1; i + 1 < NumPts; i++)
		{
			const INT idx[3] = { 0, i, i + 1 };
			FVector Tn(0, 0, 0), Bn(0, 0, 0);
#if NABGPU_227
			if (Bumped)
			{
				const FTransTexture *A = Pts[idx[0]], *B = Pts[idx[1]], *C = Pts[idx[2]];
				Tn = Unit(GetTangent(A->Point, B->Point, C->Point, A->U * rU, A->V * rV, B->U * rU, B->V * rV, C->U * rU, C->V * rV));
				Bn = Unit(GetTangent(A->Point, C->Point, B->Point, A->V * rV, A->U * rU, C->V * rV, C->U * rU, B->V * rV, B->U * rU));     // GetBitangent
			}
#endif
			for (INT k = 0; k < 3; k++)
			{
				const FTransTexture* P = Pts[idx[k]]; NabGpuVertex* v = AddV();
				v->pos[0] = P->Point.X; v->pos[1] = P->Point.Y; v->pos[2] = P->Point.Z;
				v->uv[0] = P->U * tU; v->uv[1] = P->V * tV;
				v->col[0] = P->Light.X; v->col[1] = P->Light.Y; v->col[2] = P->Light.Z; v->col[3] = AlphaBlended ? P->Light.W : 1.f;    // the vertex light's alpha (227 and 469)
				v->fog[0] = P->Fog.X; v->fog[1] = P->Fog.Y; v->fog[2] = P->Fog.Z; v->fog[3] = P->Fog.W;
#if NABGPU_227
				if (Bumped) { v->uv[2] = Tn.X; v->uv[3] = Tn.Y; v->uv[4] = Tn.Z; v->uv[5] = Bn.X; v->uv[6] = Bn.Y; v->uv[7] = Bn.Z; }
#endif
				if (Bumped || Normals)
				{
					const FVector& Nv = Nrm[Min<INT>(idx[k], MAX_MESH_PTS - 1)]; const float n4[4] = { Nv.X, Nv.Y, Nv.Z, 0.f };
					B.N.insert(B.N.end(), n4, n4 + 4);
				}
			}
		}
		unguard;
	}

	void DrawTile(FSceneNode* Frame, FTextureInfo& Info, FLOAT X, FLOAT Y, FLOAT XL, FLOAT YL, FLOAT U, FLOAT V, FLOAT UL, FLOAT VL, FSpanBuffer* Span, FLOAT Z, FPlane Col, FPlane Fog, DWORD PolyFlags)
	{
		guard(UNabGpuRenderDevice::DrawTile);
		{ static const char* Want = getenv("NABGPU_DRAW_LOG"); static INT Logged = 0;
		  if (Want && Logged < 30 && Info.Texture && NameHas(Info.Texture->GetFullName(), Want)) { Logged++;
			debugf(TEXT("AXOpenGLDrv: tile %ls %.0f,%.0f %.0fx%.0f Z %f flags 0x%x col %f %f %f frame %d active %d"), Info.Texture->GetFullName(), X, Y, XL, YL, Z, PolyFlags, Col.X, Col.Y, Col.Z, FrameNo, Active); } }
		if (!Active || (PolyFlags & PF_Invisible)) return;
		static const INT TileLog = getenv("NABGPU_TILE_LOG") ? atoi(getenv("NABGPU_TILE_LOG")) : 0; static INT TileLogFrame = -100;   // NABGPU_TILE_LOG=1: tiles that cover the frame; 2: all tiles every 200th frame
		if ((TileLog == 1 && XL >= Frame->X * 0.9f && YL >= Frame->Y * 0.9f && (INT)FrameNo - TileLogFrame >= 30) || (TileLog == 2 && FrameNo % 200 == 0)) { TileLogFrame = FrameNo;
			debugf(TEXT("AXOpenGLDrv: frame %d tile %ls %.0f,%.0f %.0fx%.0f flags 0x%x col %f %f %f %f Z %f format %d uv %f %f %f %f scale %f %f size %dx%d"), FrameNo, Info.Texture ? Info.Texture->GetFullName() : TEXT("?"), X, Y, XL, YL, PolyFlags, Col.X, Col.Y, Col.Z, Col.W, Z, (INT)Info.Format, U, V, UL, VL, Info.UScale, Info.VScale, Info.USize, Info.VSize); }
#if !NABGPU_227
		UpdateDistFog(Frame);
#endif
		NabGpuDraw S; memset(&S, 0, sizeof S); S.kind = NABGPU_KIND_TILE; FrameParams(Frame, S);
		ResolveFlags(PolyFlags, Info.Palette && Info.Palette[128].A != 255, S);
		S.tex[0] = GetTex(Info, (PolyFlags & PF_Masked) != 0, 1); if (!S.tex[0]) return;                    // (TexMasked)
		const UBOOL Mod = S.blend == NABGPU_BLEND_MODULATED;
		S.color[0] = Mod ? 1.f : Sat(Col.X); S.color[1] = Mod ? 1.f : Sat(Col.Y); S.color[2] = Mod ? 1.f : Sat(Col.Z); S.color[3] = 1.f;
#if !NABGPU_227
		if (DistFog.Dist > 0.f && Z > 1.f && !Mod) { const FLOAT V = Clamp(1.f - Z / DistFog.Dist, 0.f, 1.f); for (INT i = 0; i < 3; i++) S.color[i] *= V; }    // sprites and coronas: towards black
#endif
		if (S.blend == NABGPU_BLEND_ALPHA) S.frame[7] = NABGPU_227 ? Sat(Col.W) : TexAlpha(Info);   // XOpenGL's DrawTile: 227 the colour's alpha, 469 the texture's Alpha
		Begin(S);
		const FLOAT tU = TexelsU(Info) / Info.UScale, tV = TexelsV(Info) / Info.VScale;
		Quad(X + Frame->XB, Y + Frame->YB, X + XL + Frame->XB, Y + YL + Frame->YB, U * tU, V * tV, (U + UL) * tU, (V + VL) * tV, Z);
		unguard;
	}

	void Draw2DLine(FSceneNode* Frame, FPlane Col, DWORD LineFlags, FVector P1, FVector P2)
	{
		guard(UNabGpuRenderDevice::Draw2DLine);
		if (!Active) return;
		NabGpuDraw S; memset(&S, 0, sizeof S); S.kind = NABGPU_KIND_LINES; FrameParams(Frame, S);
		S.flags = (P1.Z > 0.f) ? 0 : NABGPU_DF_NO_DEPTH_TEST; S.color[0] = Sat(Col.X); S.color[1] = Sat(Col.Y); S.color[2] = Sat(Col.Z); S.color[3] = 1.f;
		Begin(S);
		NabGpuVertex* a = AddV(); a->pos[0] = floorf(P1.X + Frame->XB) + 0.5f; a->pos[1] = floorf(P1.Y + Frame->YB) + 0.5f; a->pos[2] = P1.Z;
		NabGpuVertex* b = AddV(); b->pos[0] = floorf(P2.X + Frame->XB) + 0.5f; b->pos[1] = floorf(P2.Y + Frame->YB) + 0.5f; b->pos[2] = P1.Z;
		unguard;
	}

	void Draw2DPoint(FSceneNode* Frame, FPlane Col, DWORD LineFlags, FLOAT X1, FLOAT Y1, FLOAT X2, FLOAT Y2, FLOAT Z)
	{
		guard(UNabGpuRenderDevice::Draw2DPoint);
		if (!Active) return;
		NabGpuDraw S; memset(&S, 0, sizeof S); S.kind = NABGPU_KIND_SOLID; FrameParams(Frame, S);
		S.flags = (Z > 0.f) ? 0 : NABGPU_DF_NO_DEPTH_TEST; S.color[0] = Sat(Col.X); S.color[1] = Sat(Col.Y); S.color[2] = Sat(Col.Z); S.color[3] = 1.f;
		Begin(S);
		Quad(floorf(X1 + Frame->XB), floorf(Y1 + Frame->YB), floorf(X2 + Frame->XB) + 1.f, floorf(Y2 + Frame->YB) + 1.f, 0, 0, 0, 0, Z);
		unguard;
	}

	// The engine calls EndFlash after the world and before the HUD and the menus (469e: UGameEngine::Draw, then the PostRender
	// events; 227 likewise): the flash goes on the world only, as OpenGLDrv and XOpenGLDrv draw it there. (Until stream
	// version 11 it was applied when the frame ended, over the HUD and the menus too: a menu faded out with the scene.)
	void EndFlash()
	{
		if (!Active || FlashSent) return;
		FlushBatch();
		if (NabGpuFrameEnd* e = Cmd<NabGpuFrameEnd>(NABGPU_OP_FLASH))
		{
			for (INT i = 0; i < 4; i++) { e->flashScale[i] = (&FlashScale.X)[i]; e->flashFog[i] = (&FlashFog.X)[i]; }
			Commit(e->c.size); FlashSent = 1;
		}
	}
};

IMPLEMENT_CLASS(UNabGpuRenderDevice);

void autoInitializeRegistrantsAXOpenGLDrv(void)
{
	UClass* C = UNabGpuRenderDevice::StaticClass();
	debugf(TEXT("AXOpenGLDrv: registered class %s"), *C->GetFullName());
}
