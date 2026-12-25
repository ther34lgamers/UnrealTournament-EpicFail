/*=============================================================================
	EXPixelLight.h: XOpenGLDrvEX's per-pixel lighting of meshes (docs/PIXEL_LIGHTING.md, docs/RENDERERS.md). AXOpenGLDrv, the
	Android fork (docs/RENDERERS.md), includes it too: the engine side is the same for both, each has its own shader.

	The engine lights a mesh per vertex in FLightManager::Light (Render; docs/MESHLIGHT.md has the formula). The device
	takes that over, and needs nothing from the game:

	  * It puts its own function into the light manager's vtable (as src/native/common/NabMeshLight.h does, whose lookups
	    and layouts it uses). For a lit mesh that function returns the zone's ambient light only and skips the lights.
	  * The engine lights an actor's vertices, calls FinishActor (which lets go of the actor's lights) and only then hands
	    the triangles to the device. So FinishActor is hooked too and keeps the lights of an actor whose vertices were left
	    to the shader: their places in camera space, 1/radius and colour (up to EX_KEEP_LIGHTS). They belong to every mesh
	    draw until the next SetupForActor (hooked as well). EXGatherLights copies the strongest EX_MAX_LIGHTS at the batch
	    into the draw's parameters.
	  * The mesh shader (EXPixelLight_GLSL.h) works the engine's own formula out per pixel from the interpolated vertex
	    normal, with a wrap term, the zone's ambient as a hemisphere, and the engine's highlight.

	So the lights, their colours and their falloff are the engine's (moving lights and light effects' brightness
	included), and with wrap 0 and hemisphere 0 a pixel on a vertex gets what the engine gave the vertex.

	227k (Linux x86-64 and ARM64: Render.so's symbols) works the other way round, as its Light is 2.5 KB of light effects: the hook
	runs 227's own Light with the actor's light list cut down to the lights the shader cannot do (directional and angle-free
	effects, lights with a spatial effect such as a spotlight, lights of a light group not shown), and keeps the rest for the
	shader at the first vertex after SetupForActor. 227's formula per light (read from Render.so; docs/RENDERERS.md, "227"):
	    g = LightBrightness x LightMultiFactor x ((c + 1 - MinLightDot)^2 - 1.5) x (1 - d / radius),  added if > 0
	    colour = clamp( (base + sum of FloatColor x g, bDarkLight subtracting) x RenderColor x Diffuse + AmbientVector )
	so a kept light's colour is FloatColor x LightBrightness x LightMultiFactor x RenderColor x Diffuse, and MinLightDot (the
	zone's) goes with it. RenderColor is a static Render.so does not export: its address is read from SetRenderColor's first
	instructions (x86-64: mov to rip-relative; ARM64: adrp + add), else nothing is hooked. EX_LIGHT_CHECK=1 compares, per vertex,
	227's one call with the cut-down call plus the kept lights worked out here (the largest difference, now and then, on stderr).
	227's highlights (an actor's Specular, its super-specular) go with the kept lights: off, as PixelHighlight's default.

	469e: Linux (Render.so's symbols) and Windows (NabMeshLight.h's table of Render.dll); 227k: Linux. Elsewhere, or when the
	light manager is not the one expected, nothing is hooked and meshes are lit by the engine as before.

	Include in one source file of a driver, after the engine's headers. The log lines say EX_DRIVER (default "XOpenGLDrvEX").
=============================================================================*/
#ifndef EX_PIXEL_LIGHT_H
#define EX_PIXEL_LIGHT_H

#define EX_MAX_LIGHTS 8
#ifndef EX_DRIVER
#define EX_DRIVER "XOpenGLDrvEX"
#endif
#define EX_KEEP_LIGHTS 64

#if ENGINE_VERSION==227
#define NABML_ENGINE 227
#else
#define NABML_ENGINE 469
#endif
#include "NabMeshLight.h"

static UBOOL GEXOn = 0;            // the option, each frame
static INT   GEXState = 0;         // 0 not tried, 1 hooked, -1 no light manager this file knows
static UBOOL GEXStripped = 0;      // the vertices being lit get the ambient light only
static UBOOL GEXPending = 0;       // the meshes drawn now belong to an actor lit that way: GEXKept are its lights
static INT   GEXKeptNum = 0;
static FLOAT GEXKept[EX_KEEP_LIGHTS][8];      // camera space x y z, 1/radius, colour x the engine's scale, MinLightDot (227; 469: 0)
static INT   GEXLog = 0;           // EX_LIGHT_LOG=1: counts, and what happens in one frame every 600 (stderr)
static UBOOL GEXTrace = 0;         // this frame is traced
static INT   GEXTraceLit = 0, GEXTracePlain = 0;
#if NABML_ENGINE==469
static void EXTraceFlush( const char* Why )
{
	if( GEXTraceLit || GEXTracePlain )
		fprintf( stderr, EX_DRIVER ":   %s: actor %ls, %d vertices left to the shader, %d lit by the engine, %d lights\n", Why,
			*GML469Actor ? ((AActor*)*GML469Actor)->GetFullName() : TEXT("none"), GEXTraceLit, GEXTracePlain, (INT)((*GML469Last - GML469First) / ML469_STRIDE) );
	GEXTraceLit = GEXTracePlain = 0;
}

// SetupForActor( FSceneNode*, AActor*, FVolActorLink*, FActorLink* ): four pointers passed on; whatever it returns fits a PTRINT.
struct FEXHook469 { FNabMLColor Light( void* Sample, DWORD Flags ); void FinishActor(); PTRINT SetupForActor( void* Frame, void* Actor, void* Vol, void* Link ); };
typedef FNabMLColor (FEXHook469::*FEXLight469)( void*, DWORD );
typedef void (FEXHook469::*FEXFinish469)();
typedef PTRINT (FEXHook469::*FEXSetup469)( void*, void*, void*, void* );
static FEXLight469 GEXPrevLight;       // what was in the slot: the engine's function, or a game's own hook
static FEXFinish469 GEXPrevFinish;
static FEXSetup469 GEXPrevSetup;

// Unlit (0x400000) keeps the engine's path: its 0.5 grey is not light the shader could add.
FNabMLColor FEXHook469::Light( void* Sample, DWORD Flags )
{
	if( !GEXOn || (Flags & 0x400000) ) { GEXStripped = 0; GEXTracePlain++; return (this->*GEXPrevLight)( Sample, Flags ); }
	GEXStripped = 1; GEXTraceLit++;
	FNabMLColor R;                                                     // NabML469Compute with no lights
	R.X = Min( 1.f, GML469Ambient[0] ); R.Y = Min( 1.f, GML469Ambient[1] ); R.Z = Min( 1.f, GML469Ambient[2] );
#if defined(__aarch64__)
	R.W = GML469Ambient[3];
#else
	R.W = Min( 1.f, GML469Ambient[3] );
#endif
	if( Flags & 0x10020000 ) memcpy( &R.W, *GML469Actor + ML469_ACTORW, 4 );
	if( (Flags & 0x2000000) && GML469Editor && *GML469Editor ) { R.X = R.X*0.5f + 0.5f; R.Y = R.Y*0.5f + 0.5f; R.Z = R.Z*0.5f + 0.5f; R.W *= 0.5f; }
	return R;
}
void FEXHook469::FinishActor()
{
	if( GEXTrace ) EXTraceFlush( "FinishActor" );
	if( GEXStripped )
	{
		const FLOAT Df = *GML469Diffuse; GEXKeptNum = 0;
		for( const BYTE* I = GML469First, *Last = *GML469Last; I < Last && GEXKeptNum < EX_KEEP_LIGHTS; I += ML469_STRIDE )
		{
			const FLOAT* L = (const FLOAT*)(I + ML469_LOC); const FLOAT* K = (const FLOAT*)(I + ML469_COL); FLOAT* O = GEXKept[GEXKeptNum++];
			O[0] = L[0]; O[1] = L[1]; O[2] = L[2]; O[3] = *(const FLOAT*)(I + ML469_RR); O[4] = K[0] * Df; O[5] = K[1] * Df; O[6] = K[2] * Df; O[7] = 0.f;
		}
		GEXPending = 1;
	}
	GEXStripped = 0; (this->*GEXPrevFinish)();
}
PTRINT FEXHook469::SetupForActor( void* Frame, void* Actor, void* Vol, void* Link )
{
	GEXPending = 0; GEXStripped = 0;
	return (this->*GEXPrevSetup)( Frame, Actor, Vol, Link );
}

static void EXInstall469()
{
	void** Object; const INT LightSlot = 6, FinishSlot = 5, SetupSlot = 2;
#if defined(_WIN32)
	if( !GetModuleHandleA( "Render.dll" ) ) return;                        // no Render yet: later
	GEXState = -1;
	const FNabMLWinBuild* B = NULL; BYTE* Base = NabMLWinRender( 469, &B );
	void** Manager = Base ? (void**)GetProcAddress( (HMODULE)Base, "?GLightManager@@3PAVFLightManagerBase@@A" ) : NULL;
	if( !Base || !Manager || !*Manager || B->Slot!=LightSlot ) { debugf( NAME_Init, TEXT("%ls: not a Render.dll this driver knows: meshes lit per vertex"), appFromAnsi( EX_DRIVER ) ); return; }
	Object = (void**)*Manager;
	GML469First = Base + B->Static[0]; GML469Last = (BYTE**)(Base + B->Static[1]); GML469Diffuse = (FLOAT*)(Base + B->Static[2]);
	GML469Ambient = (FLOAT*)(Base + B->Static[3]); GML469Actor = (BYTE**)(Base + B->Static[4]);
	HMODULE Core = GetModuleHandleA( "Core.dll" ); GML469Editor = Core ? (UBOOL*)GetProcAddress( Core, "?GIsEditor@@3HA" ) : NULL;
#else
	void*** Manager = (void***)NabMLRenderSym( "GLightManager" );
	if( !Manager || !*Manager ) return;                                    // no Render.so yet: later
	GEXState = -1;
	void* Real = NabMLRenderSym( "_ZN13FLightManager5LightER12FTransSamplej" );
	void* RealFinish = NabMLRenderSym( "_ZN13FLightManager11FinishActorEv" );
	void* RealSetup = NabMLRenderSym( "_ZN13FLightManager13SetupForActorEP10FSceneNodeP6AActorP13FVolActorLinkP10FActorLink" );
	GML469First = (BYTE*)NabMLRenderSym( "_ZN13FLightManager10FirstLightE" );
	GML469Last = (BYTE**)NabMLRenderSym( "_ZN13FLightManager14LastUsualLightE" );
	GML469Diffuse = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager10Diffuse14fE" );
	GML469Ambient = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager13AmbientVectorE" );
	GML469Actor = (BYTE**)NabMLRenderSym( "_ZN13FLightManager5ActorE" );
	GML469Editor = (UBOOL*)dlsym( RTLD_DEFAULT, "GIsEditor" );
	if( !Real || !RealFinish || !RealSetup || !GML469First || !GML469Last || !GML469Diffuse || !GML469Ambient || !GML469Actor )
		{ debugf( NAME_Init, TEXT("%ls: 469e's light manager not found: meshes lit per vertex"), appFromAnsi( EX_DRIVER ) ); return; }
	Object = *Manager;
	// FinishActor and SetupForActor must be the engine's own; Light may already be a game's hook (it is then called for what stays per vertex)
	if( ((void**)*Object)[FinishSlot] != RealFinish || ((void**)*Object)[SetupSlot] != RealSetup ) { debugf( NAME_Init, TEXT("%ls: the light manager's vtable is not 469e's: meshes lit per vertex"), appFromAnsi( EX_DRIVER ) ); return; }
#endif
	NabMLSetMember( GEXPrevLight, ((void**)*Object)[LightSlot] );
	NabMLSetMember( GEXPrevFinish, ((void**)*Object)[FinishSlot] );
	NabMLSetMember( GEXPrevSetup, ((void**)*Object)[SetupSlot] );
	NabMLSwapSlot( Object, LightSlot, NabMLCode( &FEXHook469::Light ) );
	((void**)*Object)[FinishSlot] = NabMLCode( &FEXHook469::FinishActor );           // the copy NabMLSwapSlot made
	((void**)*Object)[SetupSlot] = NabMLCode( &FEXHook469::SetupForActor );
	GEXState = 1; GEXLog = getenv( "EX_LIGHT_LOG" ) ? atoi( getenv( "EX_LIGHT_LOG" ) ) : 0;
	debugf( NAME_Init, TEXT("%ls: mesh lighting hooked (per pixel)"), appFromAnsi( EX_DRIVER ) );
}

#endif // NABML_ENGINE==469

#if NABML_ENGINE==227
// 227k's FLightInfo (Render.h: FLightVisibilityCache::FLightData, then FLightInfo; offsets of the 64-bit Linux builds, x86-64 and ARM64
// alike, read from their Light): Next, FloatColor, LightBrightness, RRadius, Opt (ELightKind), Location (camera space), VertEffect.
#define EX227_NEXT 0x18
#define EX227_ACTOR 0x08
#define EX227_COLOR 0x30
#define EX227_LBRIGHT 0x44
#define EX227_RR 0x4c
#define EX227_OPT 0x80
#define EX227_LOC 0x90
#define EX227_VERT 0x150
#define EX227_SAMPLE_N 0x30           // FTransSample: Point at 0, Normal at 0x30 (camera space), the colour 0x40
#define EX227_MAX 128

struct FEXHook227 { DWORD Light( void* Sample, DWORD Flags ); DWORD SetupForActor( void* Frame, void* Sprite, void* Fog, INT Selected ); };
typedef DWORD (FEXHook227::*FEXLight227)( void*, DWORD );
typedef DWORD (FEXHook227::*FEXSetup227)( void*, void*, void*, INT );
static FEXLight227 GEXPrev227;
static FEXSetup227 GEXPrevSetup227;
static BYTE** GEX227First; static FLOAT* GEX227MinDot; static FLOAT* GEX227Multi; static INT* GEX227SpriteLit; static FLOAT* GEX227Diffuse;
static FLOAT* GEX227Render; static INT* GEX227Visible; static void* GEX227VNone; static FLOAT* GEX227Ambient;
static FLOAT* GEX227Spec; static FLOAT* GEX227BaseSpec;
static FLOAT GEXSpec = 0.f;              // 227: the actor's highlight, min( GLightSpecular + GBaseSpecularity, 1 ) (Unreal Gold: 1 on every mesh)
static UBOOL GEXCaptured = 0;
static FVector GEXLo, GEXHi;           // the lit vertices' bounds (camera space), for EXActorSphere
static INT GEXCheck = 0;

static inline DWORD EX227Real( void* This, void* Sample, DWORD Flags ) { return (((FEXHook227*)This)->*GEXPrev227)( Sample, Flags ); }

// A light the shader does: a surface light on the general path (227 sends LightEffect 7 and 19 down a directional path, 13 and 17
// down an angle-free one; NabMeshLight.h's ML227_OTHER), with no spatial vertex effect, in a light group that is shown.
static inline UBOOL EX227Shader( BYTE* L )
{
	if( *(INT*)(L + EX227_OPT) == 3 ) return 0;
	AActor* A = *(AActor**)(L + EX227_ACTOR); if( !A ) return 0;
	const BYTE E = A->LightEffect;
	if( E < 32 && (ML227_OTHER >> E & 1) ) return 0;
	if( *(void**)(L + EX227_VERT) != GEX227VNone ) return 0;
	if( A->OtherTag && !(A->OtherTag & *GEX227Visible) ) return 0;
	return 1;
}
// The kept lights' colour: FloatColor x LightBrightness x LightMultiFactor x RenderColor x Diffuse (227's Light), negative for bDarkLight.
static inline void EX227Keep( BYTE* L, FLOAT* O )
{
	const FLOAT* C = (const FLOAT*)(L + EX227_COLOR); const FLOAT* P = (const FLOAT*)(L + EX227_LOC);
	AActor* A = *(AActor**)(L + EX227_ACTOR);
	const FLOAT S = *(const FLOAT*)(L + EX227_LBRIGHT) * *GEX227Multi * *GEX227Diffuse * (A->bDarkLight ? -1.f : 1.f);
	O[0] = P[0]; O[1] = P[1]; O[2] = P[2]; O[3] = *(const FLOAT*)(L + EX227_RR);
	O[4] = C[0] * S * GEX227Render[0]; O[5] = C[1] * S * GEX227Render[1]; O[6] = C[2] * S * GEX227Render[2]; O[7] = *GEX227MinDot;
}
static inline void EX227Chain( BYTE** Arr, INT N ) { for( INT i = 0; i < N; i++ ) *(BYTE**)(Arr[i] + EX227_NEXT) = i + 1 < N ? Arr[i + 1] : NULL; *GEX227First = N ? Arr[0] : NULL; }

// EX_LIGHT_CHECK=1: 227's one call against the cut-down call plus the kept lights (227's formula, worked out here), where neither clamps.
static void EX227CheckVertex( void* This, BYTE* Sample, DWORD Flags, BYTE** All, INT NAll, BYTE** Oth, INT NOth, BYTE** Gen, INT NGen )
{
	static QWORD Calls = 0, Compared = 0; static FLOAT MaxDiff = 0.f;
	BYTE Saved[0x20]; memcpy( Saved, Sample + 0x40, sizeof Saved );
	EX227Chain( All, NAll ); EX227Real( This, Sample, Flags ); FLOAT A[3]; memcpy( A, Sample + 0x40, sizeof A );
	memcpy( Sample + 0x40, Saved, sizeof Saved );
	EX227Chain( Oth, NOth ); EX227Real( This, Sample, Flags ); FLOAT B[3]; memcpy( B, Sample + 0x40, sizeof B );
	memcpy( Sample + 0x40, Saved, sizeof Saved ); EX227Chain( All, NAll );
	const FLOAT* P = (const FLOAT*)Sample; const FLOAT* N = (const FLOAT*)(Sample + EX227_SAMPLE_N); FLOAT Sum[3] = { 0.f, 0.f, 0.f };
	for( INT i = 0; i < NGen; i++ )
	{
		FLOAT K[8]; EX227Keep( Gen[i], K );
		const FLOAT Dx = K[0] - P[0], Dy = K[1] - P[1], Dz = K[2] - P[2], d = appSqrt( Dx*Dx + Dy*Dy + Dz*Dz );
		FLOAT ND = N[0]*Dx + N[1]*Dy + N[2]*Dz; if( Flags & 0x100 ) ND = Abs( ND );          // two-sided: either side faces the light
		const FLOAT c = ND / d, G = Square( c + 1.f - K[7] ) - 1.5f, Fall = 1.f - d * K[3];
		// 227's highlight: the light's place mirrored in the plane through the eye, S = (L - 2 (N.L) N - P) . P
		const FLOAT NL = N[0]*K[0] + N[1]*K[1] + N[2]*K[2], PP = P[0]*P[0] + P[1]*P[1] + P[2]*P[2];
		const FLOAT S = (K[0] - 2.f*NL*N[0] - P[0]) * P[0] + (K[1] - 2.f*NL*N[1] - P[1]) * P[1] + (K[2] - 2.f*NL*N[2] - P[2]) * P[2];
		const FLOAT Sp = Min( *GEX227Spec + *GEX227BaseSpec, 1.f ) * 6.f;
		const FLOAT V = (Sp > 0.f && S > 0.f) ? Max( G, 0.f ) + S * S / (d * d * PP) * Sp : G;
		if( V < 0.f || Fall <= 0.f ) continue;
		Sum[0] += K[4] * V * Fall; Sum[1] += K[5] * V * Fall; Sum[2] += K[6] * V * Fall;
	}
	Calls++;
	UBOOL Inside = 1; for( INT k = 0; k < 3; k++ ) if( !(A[k] > 0.002f && A[k] < 0.998f && B[k] > 0.002f && B[k] < 0.998f) ) Inside = 0;
	if( Inside ) { Compared++; for( INT k = 0; k < 3; k++ ) MaxDiff = Max( MaxDiff, Abs( A[k] - (B[k] + Sum[k]) ) ); }
	static INT Told = 0;
	if( Inside && GEXCheck > 1 && Told < 12 && Abs( A[0] - (B[0] + Sum[0]) ) > 0.05f )
	{
		const FLOAT* Spec = GEX227Spec; const FLOAT* BaseSpec = GEX227BaseSpec;
		Told++;
		fprintf( stderr, EX_DRIVER ": check detail: flags %08x A %.3f %.3f %.3f B %.3f %.3f %.3f sum %.3f %.3f %.3f gen %d oth %d mindot %.3f multi %.3f diffuse %.3f render %.3f %.3f %.3f spec %.3f base %.3f |N| %.3f\n",
			Flags, A[0], A[1], A[2], B[0], B[1], B[2], Sum[0], Sum[1], Sum[2], NGen, NOth, *GEX227MinDot, *GEX227Multi, *GEX227Diffuse, GEX227Render[0], GEX227Render[1], GEX227Render[2],
			Spec ? *Spec : -1.f, BaseSpec ? *BaseSpec : -1.f, appSqrt( N[0]*N[0] + N[1]*N[1] + N[2]*N[2] ) );
		for( INT i = 0; i < NGen; i++ )
		{
			FLOAT K[8]; EX227Keep( Gen[i], K ); AActor* LA = *(AActor**)(Gen[i] + EX227_ACTOR);
			const FLOAT Dx = K[0] - P[0], Dy = K[1] - P[1], Dz = K[2] - P[2], d = appSqrt( Dx*Dx + Dy*Dy + Dz*Dz );
			fprintf( stderr, EX_DRIVER ":   light %ls effect %d dark %d lb %.3f col %.3f %.3f %.3f d %.1f rr %.5f c %.3f\n", LA->GetName(), LA->LightEffect, (INT)LA->bDarkLight,
				*(FLOAT*)(Gen[i] + EX227_LBRIGHT), K[4], K[5], K[6], d, K[3], (N[0]*Dx + N[1]*Dy + N[2]*Dz) / d );
		}
	}
	if( Calls % 20000 == 0 )
		fprintf( stderr, EX_DRIVER ": check: %llu vertices, %llu compared (no clamping), largest difference of 227's call from the cut-down call plus the kept lights %g\n",
			(unsigned long long)Calls, (unsigned long long)Compared, MaxDiff );
}

// Flags that keep a vertex the engine's: 0x20000000 and 0x400040 (227 skips the lights: unlit, modulated), 0x20000 (the light not
// scaled by Diffuse); sprite-lit meshes too.
#define EX227_ENGINE_FLAGS 0x20420040u
DWORD FEXHook227::Light( void* Sample, DWORD Flags )
{
	BYTE* First = *GEX227First;
	if( !GEXOn || !First || (Flags & EX227_ENGINE_FLAGS) || *GEX227SpriteLit ) { GEXTracePlain++; return EX227Real( this, Sample, Flags ); }
	BYTE* All[EX227_MAX]; BYTE* Gen[EX227_MAX]; BYTE* Oth[EX227_MAX]; INT NAll = 0, NGen = 0, NOth = 0;
	for( BYTE* L = First; L; L = *(BYTE**)(L + EX227_NEXT) )
	{
		if( NAll == EX227_MAX ) { GEXTracePlain++; return EX227Real( this, Sample, Flags ); }
		All[NAll++] = L;
		if( EX227Shader( L ) ) Gen[NGen++] = L; else Oth[NOth++] = L;
	}
	if( !NGen || GEXCaptured < 0 ) { GEXTracePlain++; return EX227Real( this, Sample, Flags ); }
	if( !GEXCaptured )
	{
		GEXKeptNum = 0;
		for( INT i = 0; i < NGen && GEXKeptNum < EX_KEEP_LIGHTS; i++ ) EX227Keep( Gen[i], GEXKept[GEXKeptNum++] );
		GEXCaptured = 1; GEXPending = 1; GEXLo = GEXHi = *(const FVector*)Sample; GEXSpec = Min( *GEX227Spec + *GEX227BaseSpec, 1.f );
	}
	if( GEXCheck ) EX227CheckVertex( this, (BYTE*)Sample, Flags, All, NAll, Oth, NOth, Gen, NGen );
	const FVector& P = *(const FVector*)Sample;
	GEXLo.X = Min( GEXLo.X, P.X ); GEXLo.Y = Min( GEXLo.Y, P.Y ); GEXLo.Z = Min( GEXLo.Z, P.Z );
	GEXHi.X = Max( GEXHi.X, P.X ); GEXHi.Y = Max( GEXHi.Y, P.Y ); GEXHi.Z = Max( GEXHi.Z, P.Z );
	GEXTraceLit++;
	EX227Chain( Oth, NOth );
	const DWORD R = EX227Real( this, Sample, Flags );
	EX227Chain( All, NAll );
	return R;
}
DWORD FEXHook227::SetupForActor( void* Frame, void* Sprite, void* Fog, INT Selected )
{
	if( GEXTrace && (GEXTraceLit || GEXTracePlain) ) fprintf( stderr, EX_DRIVER ":   actor: %d vertices left to the shader, %d lit by the engine, %d lights kept\n", GEXTraceLit, GEXTracePlain, GEXCaptured > 0 ? GEXKeptNum : 0 );
	GEXTraceLit = GEXTracePlain = 0;
	GEXPending = 0; GEXCaptured = 0;
	return (this->*GEXPrevSetup227)( Frame, Sprite, Fog, Selected );
}

// RenderColor's address from SetRenderColor's first instructions (it stores its first argument there).
static FLOAT* EX227RenderColor( const BYTE* F )
{
	if( !F ) return NULL;
#if defined(__x86_64__)
#if defined(__APPLE__)
	if( !memcmp( F, "\x55\x48\x89\xe5", 4 ) ) F += 4;                   // macOS: push %rbp; mov %rsp,%rbp first
#endif
	// mov 0x8(%rsi),%eax; mov %eax,X+8(%rip); mov (%rsi),%rax; mov %rax,X(%rip)
	if( memcmp( F, "\x8b\x46\x08\x89\x05", 5 ) || memcmp( F + 9, "\x48\x8b\x06\x48\x89\x05", 6 ) ) return NULL;
	INT D1, D2; memcpy( &D1, F + 5, 4 ); memcpy( &D2, F + 15, 4 );
	const BYTE* X1 = F + 9 + D1 - 8; const BYTE* X2 = F + 19 + D2;
	return X1 == X2 ? (FLOAT*)X2 : NULL;
#elif defined(__aarch64__) && defined(__APPLE__)
	// macOS: ldr x8,[x1]; ldr w9,[x1,#8]; adrp x10,page; add x10,x10,#lo; str w9,[x10,#8]; str x8,[x10]
	DWORD I[4]; memcpy( I, F, sizeof I );
	if( I[0] != 0xf9400028u || I[1] != 0xb9400829u || (I[2] & 0x9f00001fu) != 0x9000000au || (I[3] & 0xffc003ffu) != 0x9100014au ) return NULL;
	long long Imm = (long long)((((I[2] >> 5) & 0x7ffff) << 2) | ((I[2] >> 29) & 3)); if( Imm & (1 << 20) ) Imm -= (1 << 21);
	return (FLOAT*)((((PTRINT)(F + 8)) & ~(PTRINT)0xfff) + (Imm << 12) + ((I[3] >> 10) & 0xfff));
#elif defined(__aarch64__)
	// ldr x8,[x1]; adrp x9,page; add x9,x9,#lo; ... str x8,[x9]
	DWORD I[3]; memcpy( I, F, sizeof I );
	if( I[0] != 0xf9400028u || (I[1] & 0x9f00001fu) != 0x90000009u || (I[2] & 0xffc003ffu) != 0x91000129u ) return NULL;
	long long Imm = (long long)((((I[1] >> 5) & 0x7ffff) << 2) | ((I[1] >> 29) & 3)); if( Imm & (1 << 20) ) Imm -= (1 << 21);
	return (FLOAT*)((((PTRINT)(F + 4)) & ~(PTRINT)0xfff) + (Imm << 12) + ((I[2] >> 10) & 0xfff));
#else
	return NULL;
#endif
}

static void EXInstall227()
{
	const INT SetupSlot = 5, LightSlot = 6;
#if defined(_WIN32)
	GEXState = -1; debugf( NAME_Init, TEXT("%ls: 227 on Windows: meshes lit per vertex (not done yet)"), appFromAnsi( EX_DRIVER ) ); return;
#else
#if !defined(__x86_64__) && !defined(__aarch64__)
	GEXState = -1; debugf( NAME_Init, TEXT("%ls: 227 on 32-bit Linux: meshes lit per vertex (the light records' layout is the 64-bit one)"), appFromAnsi( EX_DRIVER ) ); return;
#endif
	void*** Manager = (void***)dlsym( RTLD_DEFAULT, "_ZN7UEngine13GLightManagerE" );     // Engine's pointer (Render.so's GLightManager is the object)
	if( !Manager || !*Manager ) return;                                    // no light manager yet: later
	GEXState = -1;
	void* Real = NabMLRenderSym( "_ZN13FLightManager5LightER12FTransSamplej" );
	void* RealSetup = NabMLRenderSym( "_ZN13FLightManager13SetupForActorEP10FSceneNodeP14FDynamicSpriteP8FFogSurfi" );
	GEX227First = (BYTE**)NabMLRenderSym( "_ZN13FLightManager10FirstLightE" );
	GEX227MinDot = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager11MinLightDotE" );
	GEX227Multi = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager16LightMultiFactorE" );
	GEX227SpriteLit = (INT*)NabMLRenderSym( "_ZN13FLightManager14bSpriteLitModeE" );
	GEX227Diffuse = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager7DiffuseE" );
	GEX227Ambient = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager13AmbientVectorE" );
	GEX227Visible = (INT*)NabMLRenderSym( "GVisibleLightFlags" );
	GEX227VNone = NabMLRenderSym( "_ZN13FLightManager14v_spatial_NoneERfP10FLightInfo" );
	GEX227Spec = (FLOAT*)NabMLRenderSym( "GLightSpecular" ); GEX227BaseSpec = (FLOAT*)NabMLRenderSym( "GBaseSpecularity" );
	GEX227Render = EX227RenderColor( (const BYTE*)NabMLRenderSym( "_ZN13FLightManager14SetRenderColorERK7FVectorS2_" ) );
	if( !Real || !RealSetup || !GEX227First || !GEX227MinDot || !GEX227Multi || !GEX227SpriteLit || !GEX227Diffuse || !GEX227Ambient || !GEX227Visible || !GEX227VNone || !GEX227Render || !GEX227Spec || !GEX227BaseSpec )
		{ debugf( NAME_Init, TEXT("%ls: 227k's light manager not found: meshes lit per vertex"), appFromAnsi( EX_DRIVER ) ); return; }
	void** Object = *Manager;
	if( ((void**)*Object)[SetupSlot] != RealSetup ) { debugf( NAME_Init, TEXT("%ls: the light manager's vtable is not 227k's: meshes lit per vertex"), appFromAnsi( EX_DRIVER ) ); return; }
	NabMLSetMember( GEXPrev227, ((void**)*Object)[LightSlot] );             // 227's Light, or a game's own hook (called for the rest)
	NabMLSetMember( GEXPrevSetup227, ((void**)*Object)[SetupSlot] );
	NabMLSwapSlot( Object, LightSlot, NabMLCode( &FEXHook227::Light ) );
	((void**)*Object)[SetupSlot] = NabMLCode( &FEXHook227::SetupForActor );         // the copy NabMLSwapSlot made
	GEXState = 1; GEXLog = getenv( "EX_LIGHT_LOG" ) ? atoi( getenv( "EX_LIGHT_LOG" ) ) : 0; GEXCheck = getenv( "EX_LIGHT_CHECK" ) ? atoi( getenv( "EX_LIGHT_CHECK" ) ) : 0;
	debugf( NAME_Init, TEXT("%ls: mesh lighting hooked (per pixel, 227)"), appFromAnsi( EX_DRIVER ) );
#endif
}
// A lit draw's shader flags (bit 0: two-sided, the angle's size only; bit 1: 227's highlight) and highlight amount (PixelHighlight x the
// actor's: 227 lights every mesh with GBaseSpecularity's highlight, Unreal Gold's 1).
static inline INT EXDrawFlags( DWORD PolyFlags ) { return 2 | ((PolyFlags & PF_TwoSided) ? 1 : 0); }
static inline FLOAT EXHighlight( FLOAT Setting ) { return Setting * GEXSpec; }
// 227: the lit vertices' bounding sphere (camera space), for EXGatherLights. 0: none yet.
static inline UBOOL EXActorSphere( FVector& C, FLOAT& R )
{
	if( GEXCaptured <= 0 ) return 0;
	C = (GEXLo + GEXHi) * 0.5f; R = Max( (GEXHi - GEXLo).Size() * 0.5f, 16.f ); return 1;
}
#else
static inline UBOOL EXActorSphere( FVector& C, FLOAT& R ) { return 0; }
static inline INT EXDrawFlags( DWORD PolyFlags ) { return 0; }
static inline FLOAT EXHighlight( FLOAT Setting ) { return Setting; }
#endif // NABML_ENGINE==227

// Each frame (Lock): the option; hooks the light manager once it exists.
void EXPixelLightFrame( UBOOL On )
{
#if NABML_ENGINE==227
	if( !GEXState && On ) EXInstall227();
	GEXCaptured = 0;
#else
	if( !GEXState && On ) EXInstall469();
#endif
	GEXOn = On && GEXState > 0 && !GIsEditor;
	GEXStripped = 0; GEXPending = 0;
	if( GEXLog && GEXState > 0 )
	{
		static INT Frames = 0;
#if NABML_ENGINE==469
		if( GEXTrace ) EXTraceFlush( "frame end" );
#endif
		GEXTrace = (++Frames % (GEXLog > 1 ? GEXLog : 600)) == 0;      // EX_LIGHT_LOG=<n> above 1: every n-th frame GEXTraceLit = GEXTracePlain = 0;
		if( GEXTrace ) fprintf( stderr, EX_DRIVER ": frame %d\n", Frames );
	}
}
// A mesh draw, for the trace.
static inline void EXTraceDraw( UBOOL Lit, INT Lights, UTexture* Texture, DWORD PolyFlags )
{
	if( GEXTrace ) fprintf( stderr, EX_DRIVER ":   draw %ls flags %08x: %s, %d lights\n", Texture ? Texture->GetPathName() : TEXT("none"), PolyFlags, Lit ? "per pixel" : "as given", Lights );
}

// The mesh being drawn was left without its lights: the draw must add them.
static inline UBOOL EXPixelLitNow() { return GEXPending; }

// The actor's lights into a draw's parameters: Pos = camera space and 1/radius, Col = colour x the engine's scale. The
// strongest EX_MAX_LIGHTS at the batch's bounding sphere (C, Rad; Rad 0: by colour alone). Returns their number.
static INT EXGatherLights( const FVector& C, FLOAT Rad, FLOAT (*Pos)[4], FLOAT (*Col)[4] )
{
	INT N = 0, Seen = GEXKeptNum, Reach = 0; FLOAT W[EX_MAX_LIGHTS];
	for( INT i = 0; i < GEXKeptNum; i++ )
	{
		const FLOAT* L = GEXKept[i]; const FLOAT RR = L[3]; const FLOAT* K = L + 4;
		FLOAT Fall = 1.f;
		if( Rad > 0.f )
		{
			const FLOAT D = appSqrt( Square( L[0] - C.X ) + Square( L[1] - C.Y ) + Square( L[2] - C.Z ) );
			Fall = 1.f - Max( D - Rad, 0.f ) * RR;
			if( !(Fall > 0.f) ) continue;
		}
		const FLOAT Wi = Fall * (K[0] + K[1] + K[2]);
		if( !(Wi > 0.f) ) continue;
		Reach++;
		INT k = N < EX_MAX_LIGHTS ? N++ : EX_MAX_LIGHTS;
		if( k == EX_MAX_LIGHTS ) { if( Wi <= W[EX_MAX_LIGHTS - 1] ) continue; k = EX_MAX_LIGHTS - 1; }
		while( k > 0 && W[k - 1] < Wi ) { W[k] = W[k - 1]; memcpy( Pos[k], Pos[k - 1], 16 ); memcpy( Col[k], Col[k - 1], 16 ); k--; }
		W[k] = Wi; Pos[k][0] = L[0]; Pos[k][1] = L[1]; Pos[k][2] = L[2]; Pos[k][3] = RR; Col[k][0] = K[0]; Col[k][1] = K[1]; Col[k][2] = K[2]; Col[k][3] = L[7];
	}
	if( GEXTrace )
		for( INT i = 0; i < N; i++ )
			fprintf( stderr, EX_DRIVER ":     light %d: %.0f from the batch's centre (batch radius %.0f), radius %.0f, colour %.3f %.3f %.3f\n", i,
				appSqrt( Square( Pos[i][0] - C.X ) + Square( Pos[i][1] - C.Y ) + Square( Pos[i][2] - C.Z ) ), Rad, Pos[i][3] > 0.f ? 1.f / Pos[i][3] : 0.f, Col[i][0], Col[i][1], Col[i][2] );
	if( GEXLog )
	{
		static INT Draws = 0, MaxSeen = 0, MaxReach = 0, Over = 0; static QWORD SumSeen = 0, SumReach = 0;
		Draws++; SumSeen += Seen; SumReach += Reach; MaxSeen = Max( MaxSeen, Seen ); MaxReach = Max( MaxReach, Reach ); if( Reach > EX_MAX_LIGHTS ) Over++;
		if( Draws % 5000 == 0 )
			fprintf( stderr, EX_DRIVER ": %d lit mesh draws: lights per actor mean %.1f max %d, in reach of the batch mean %.1f max %d, more than %d in %d draws\n",
				Draws, (double)SumSeen / Draws, MaxSeen, (double)SumReach / Draws, MaxReach, EX_MAX_LIGHTS, Over );
	}
	return N;
}

#endif
