/*=============================================================================
	NabMeshLight.h: softer shading of mesh actors on OldUnreal 469e and 227k (DS9 The Fallen, NAB RePumped, Unreal Gold).
	The write-up: docs/MESHLIGHT.md.

	Both engines light a mesh per vertex in FLightManager::Light (Render). For every light that reaches the actor, with c
	the cosine between the vertex normal and the direction to the light, the angular term is

	    classic   max( 0, (c + 1 - m)^2 - 1.5 )                          m = 0 (469e), the zone's LightNormalMinAng (227)

	2.5 facing the light, 0.75 at 60 degrees and 0 from 77 degrees, with nothing but the zone's ambient light behind that: a
	low-polygon mesh's far side goes black in a dim room, with a hard band where the Gouraud ramp meets zero. The soft curve
	moves the cut-off around the mesh, keeps the facing brightness, and gives every side a share of each light:

	    soft      (1 - Fill) x K(W) x max( 0, (c + 1 - m + W)^2 - 1.5 )  +  Fill x K(S) x ((c + 1 - m + S)^2 - 1.5)
	              K(x) = 2.5 / ((2 + x)^2 - 1.5),  W = Softness (0..1),  S = 50 (an almost flat curve: 0.93 behind, 1 facing)

	Softness 0 and Fill 0 is the classic curve exactly; Softness 0.6 moves the cut-off to 112 degrees.

	469e: the replacement is a copy of 469e's function with the curve changed. 227k: Light is 2.5 KB of light effects, negative
	lights, sprite-lit meshes and volumetrics, so the replacement runs 227's own function more than once instead, on parts of
	the actor's light list, with the two globals its curve reads set for each pass. Both are installed in the vtable of the one
	FLightManager (a copy of the vtable for that object), except 227 on Linux, where the preloaded host defines the symbol.

	Where: Linux and Android read Render.so's exported symbols. Windows exports none of them (only GLightManager): a table per
	Render.dll (469e x86, 227k x86, 227k x64) gives the vtable slot and the statics, checked against the loaded module (its
	TimeDateStamp and SizeOfImage, and inside Light one instruction operand per static); any other Render.dll keeps the
	engine's lighting. The table: tools/meshlight_win_table.py's output (docs/MESHLIGHT.md, "Windows").

	Settings: a config class of the game (Classic or Soft, Softness, Fill), read from its defaults at most four times a second,
	so the options page applies at once:
	    var config bool  bSoftMeshLight;       // true: the soft curve
	    var config float MeshLightSoftness;    // 0..1
	    var config float MeshLightFill;        // 0..0.5
	NAB_MESH_LIGHT (environment) overrides them for tests: classic | soft | soft:<softness>,<fill>. NAB_MESH_LIGHT_CHECK=1
	checks this file against the engine on every call (469e: its classic curve against 469e's function; 227k: the split
	passes with softness 0 against 227's one call) and prints the largest difference now and then.

	Hosts: DS9Layout (DS9), NabCompat (NAB), UGoldLight.so (Unreal Gold on Linux and Android, preloaded), UGoldLightNative.dll
	(Unreal Gold on Windows, a native package). Include after Core.h, with NABML_ENGINE defined as 469 or 227.
=============================================================================*/
#ifndef NAB_MESH_LIGHT_H
#define NAB_MESH_LIGHT_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#if !defined(__APPLE__)
#include <link.h>
#endif
#include <sys/time.h>
#endif

#define NABML_FILL_SHIFT 50.f

struct FNabMeshLight
{
	UBOOL Soft; FLOAT Softness, Fill;       // the settings
	FLOAT K, KFill;                         // K(Softness), K(NABML_FILL_SHIFT)
};
static FNabMeshLight GNabML = { 1, 0.6f, 0.08f, 0.f, 0.f };
static const TCHAR* GNabMLClass = NULL;      // the game's settings class (set by the host before installing)
static INT GNabMLForced = 0;                 // NAB_MESH_LIGHT given
static UBOOL GNabMLCheck = 0;

static FLOAT NabMLK( FLOAT X ) { return 2.5f / ((2.f + X) * (2.f + X) - 1.5f); }
static void NabMLDerive() { GNabML.K = NabMLK( GNabML.Softness ); GNabML.KFill = NabMLK( NABML_FILL_SHIFT ); }
static inline UBOOL NabMLActive() { return GNabML.Soft && (GNabML.Softness > 0.f || GNabML.Fill > 0.f); }

static void NabMLEnv()
{
	const char* E = getenv( "NAB_MESH_LIGHT" );
	GNabMLCheck = getenv( "NAB_MESH_LIGHT_CHECK" ) && atoi( getenv( "NAB_MESH_LIGHT_CHECK" ) );
	if( E && *E )
	{
		GNabMLForced = 1;
		if( !strncmp( E, "classic", 7 ) || !strcmp( E, "0" ) || !strcmp( E, "off" ) ) GNabML.Soft = 0;
		else
		{
			float S, F; GNabML.Soft = 1;
			if( sscanf( E, "soft:%f,%f", &S, &F )==2 ) { GNabML.Softness = Clamp( (FLOAT)S, 0.f, 1.f ); GNabML.Fill = Clamp( (FLOAT)F, 0.f, 0.5f ); }
		}
	}
	NabMLDerive();
}

// The settings class's defaults (the options page sets them and saves the ini).
static void NabMLRead()
{
	static UClass* C = NULL; static UBoolProperty* On = NULL; static UFloatProperty* Soft = NULL; static UFloatProperty* Fill = NULL;
	if( !C )
	{
		if( !GNabMLClass ) return;
		C = FindObject<UClass>( ANY_PACKAGE, GNabMLClass );
		if( !C ) return;
		On = FindField<UBoolProperty>( C, TEXT("bSoftMeshLight") );
		Soft = FindField<UFloatProperty>( C, TEXT("MeshLightSoftness") );
		Fill = FindField<UFloatProperty>( C, TEXT("MeshLightFill") );
	}
	UObject* D = C->GetDefaultObject(); if( !D ) return;
	const FNabMeshLight Was = GNabML;
	if( On ) GNabML.Soft = (*(DWORD*)((BYTE*)D + On->Offset) & On->BitMask) != 0;
	if( Soft ) GNabML.Softness = Clamp( *(FLOAT*)((BYTE*)D + Soft->Offset), 0.f, 1.f );
	if( Fill ) GNabML.Fill = Clamp( *(FLOAT*)((BYTE*)D + Fill->Offset), 0.f, 0.5f );
	NabMLDerive();
	static UBOOL Told = 0;
	if( Told && (Was.Soft!=GNabML.Soft || Was.Softness!=GNabML.Softness || Was.Fill!=GNabML.Fill) )
		fprintf( stderr, "NabMeshLight: settings changed: %s, softness %.2f, fill %.2f\n", GNabML.Soft ? "soft" : "classic", GNabML.Softness, GNabML.Fill );
	Told = 1;
}

static double NabMLNow()
{
#if defined(_WIN32)
	return GetTickCount() * 0.001;
#else
	struct timeval T; gettimeofday( &T, NULL ); return T.tv_sec + T.tv_usec * 1e-6;     // (not clock_gettime: GLIBC_2.17, 469e's Linux engine needs 2.14)
#endif
}

// From the light hook: the settings again at most four times a second (a clock read every 256 calls).
static inline void NabMLPoll()
{
	static unsigned N = 0; static double Last = -1.0;
	if( (N++ & 255) && Last >= 0.0 ) return;
	const double T = NabMLNow();
	if( Last >= 0.0 && T - Last < 0.25 ) return;
	Last = T;
	if( !GNabMLForced ) NabMLRead();
}

static void NabMLSay( const char* Engine )
{
	if( !GNabML.Soft ) fprintf( stderr, "NabMeshLight: %s mesh lighting hooked; classic curve%s\n", Engine, GNabMLForced ? " (NAB_MESH_LIGHT)" : "" );
	else fprintf( stderr, "NabMeshLight: %s mesh lighting hooked; soft curve: softness %.2f, fill %.2f%s\n", Engine, GNabML.Softness, GNabML.Fill, GNabMLForced ? " (NAB_MESH_LIGHT)" : "" );
}

// A non-virtual member function's code address, and a pointer to member that calls a code address (Itanium: { code, 0 };
// Microsoft, a class without bases: the code pointer itself).
template<class P> static void* NabMLCode( P Ptr ) { void* V; memcpy( &V, &Ptr, sizeof V ); return V; }
template<class P> static void NabMLSetMember( P& Ptr, void* Code ) { memset( &Ptr, 0, sizeof Ptr ); memcpy( &Ptr, &Code, sizeof Code ); }

// The object's vtable copied (with the words before slot 0: Itanium offset and RTTI, Microsoft the locator) and one slot
// replaced; only this object uses the copy.
static void NabMLSwapSlot( void** Object, INT Slot, void* Fn )
{
	static void* Copy[2 + 32];
	void** VTable = (void**)*Object;
	memcpy( Copy, VTable - 2, sizeof Copy );
	Copy[2 + Slot] = Fn;
	*(void* volatile*)Object = &Copy[2];
}

/*-----------------------------------------------------------------------------
	Finding the engine's code and data.
-----------------------------------------------------------------------------*/
#if defined(_WIN32)
// One Render.dll. Statics: 469e FirstLight, LastUsualLight, Diffuse14f, AmbientVector, Actor; 227k FirstLight, MinLightDot,
// LightMultiFactor, bSpriteLitMode, AmbientVector. Operand: where Light reads that static (Next 0: an absolute address,
// relocated with the module; else rip-relative, Next the following instruction).
struct FNabMLWinBuild { INT Engine; DWORD Stamp, Size, VTable, Slot, Light; DWORD Static[5], Operand[5], Next[5]; };
static const FNabMLWinBuild GNabMLWinBuilds[] =
{
	{ 469, 0x690cceb5, 0x6c000, 0x38cd4, 6, 0x8440,                       // 469e, System/Render.dll (sha256 8eb73328...)
	  { 0x59104, 0x50314, 0x50720, 0x590ac, 0x5072c }, { 0x84c3, 0x84b2, 0x86a4, 0x86b8, 0x86db }, { 0, 0, 0, 0, 0 } },
	{ 227, 0x6a8051ee, 0x136000, 0x5380c, 5, 0xe520,                      // 227k_15, System/Render.dll
	  { 0x71cc0, 0x7a4f0, 0x6c004, 0x7a4ec, 0x7a5c4 }, { 0xe59b, 0xe9ad, 0xe686, 0xe58f, 0xedfd }, { 0, 0, 0, 0, 0 } },
	{ 227, 0x6a80523b, 0x147000, 0x43e80, 5, 0xf0b0,                      // 227k_15, System64/Render.dll
	  { 0x505f0, 0x58e34, 0x50010, 0x58e30, 0x5df90 }, { 0xf1a6, 0xf53c, 0xf1ca, 0xf175, 0xf9c4 }, { 0xf1aa, 0xf540, 0xf1ce, 0xf179, 0xf9c8 } },
};
// The loaded Render.dll if it is one of the table's (and its entry), else NULL.
static BYTE* NabMLWinRender( INT Engine, const FNabMLWinBuild** Out )
{
	BYTE* Base = (BYTE*)GetModuleHandleA( "Render.dll" );
	if( !Base ) return NULL;
	const IMAGE_NT_HEADERS* Nt = (const IMAGE_NT_HEADERS*)(Base + ((const IMAGE_DOS_HEADER*)Base)->e_lfanew);
	for( size_t i=0; i<sizeof GNabMLWinBuilds / sizeof GNabMLWinBuilds[0]; i++ )
	{
		const FNabMLWinBuild& B = GNabMLWinBuilds[i];
		if( B.Engine!=Engine || Nt->FileHeader.TimeDateStamp!=B.Stamp || Nt->OptionalHeader.SizeOfImage!=B.Size ) continue;
		UBOOL Ok = 1;
		for( INT k=0; k<5 && Ok; k++ )
		{
			if( B.Next[k] ) Ok = (DWORD)(B.Next[k] + *(const INT*)(Base + B.Operand[k])) == B.Static[k];
			else Ok = (PTRINT)*(const DWORD*)(Base + B.Operand[k]) == (PTRINT)(Base + B.Static[k]);
		}
		if( Ok ) { *Out = &B; return Base; }
	}
	return NULL;
}
#elif defined(__APPLE__)
// macOS: OldUnreal's apps are one executable that exports Render's functions and variables (469e and 227k checked); a few the
// linker kept local (227k's FLightManager::SetRenderColor) are found in its symbol table, which the apps keep
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
static void* NabMLRenderSym( const char* Name )
{
	void* P = dlsym( RTLD_DEFAULT, Name );
	if( P ) return P;
	for( uint32_t Image = 0; Image < _dyld_image_count(); Image++ )
	{
		const struct mach_header_64* H = (const struct mach_header_64*)_dyld_get_image_header( Image );
		if( !H || H->magic != MH_MAGIC_64 || H->filetype != MH_EXECUTE ) continue;
		const intptr_t Slide = _dyld_get_image_vmaddr_slide( Image );
		const struct segment_command_64* Link = NULL; const struct symtab_command* Tab = NULL;
		const struct load_command* C = (const struct load_command*)(H + 1);
		for( uint32_t i = 0; i < H->ncmds; i++, C = (const struct load_command*)((const char*)C + C->cmdsize) )
		{
			if( C->cmd == LC_SEGMENT_64 && !strcmp( ((const struct segment_command_64*)C)->segname, "__LINKEDIT" ) ) Link = (const struct segment_command_64*)C;
			else if( C->cmd == LC_SYMTAB ) Tab = (const struct symtab_command*)C;
		}
		if( !Link || !Tab ) return NULL;
		const char* Base = (const char*)(Link->vmaddr + Slide - Link->fileoff);     // file offsets inside __LINKEDIT
		const struct nlist_64* N = (const struct nlist_64*)(Base + Tab->symoff); const char* Str = Base + Tab->stroff;
		for( uint32_t i = 0; i < Tab->nsyms; i++ )
			if( !(N[i].n_type & N_STAB) && (N[i].n_type & N_TYPE) == N_SECT && N[i].n_un.n_strx < Tab->strsize
			 && Str[N[i].n_un.n_strx] == '_' && !strcmp( Str + N[i].n_un.n_strx + 1, Name ) )
				return (void*)(N[i].n_value + Slide);
		return NULL;
	}
	return NULL;
}
#else
// A function or variable of the engine's Render.so (it is loaded with the first viewport).
static void* NabMLRenderSym( const char* Name )
{
	void* P = dlsym( RTLD_DEFAULT, Name );
	if( P ) return P;
	struct Find { static int Each( struct dl_phdr_info* Info, size_t, void* Data ) {
		const char* N = Info->dlpi_name; size_t L = N ? strlen( N ) : 0;
		if( L>=9 && !strcmp( N + L - 9, "Render.so" ) ) { *(const char**)Data = N; return 1; }
		return 0; } };
	const char* Path = NULL; dl_iterate_phdr( Find::Each, &Path );
	void* H = Path ? dlopen( Path, RTLD_LAZY | RTLD_NOLOAD ) : NULL;
	return H ? dlsym( H, Name ) : NULL;
}
#endif

/*-----------------------------------------------------------------------------
	469e. FPlane FLightManager::Light( FTransSample&, DWORD ) (the FPlane through a hidden pointer on every platform: 469e's
	compilers saw a copy constructor). Vtable slot 6 (Init, Exit, SetupForActor, SetupForSurf, FinishSurf, FinishActor,
	Light). For each light from FirstLight (an array of FLightInfo) to LastUsualLight, with P the vertex (camera space), N its
	normal (W the plane distance), L the light's Location, D = L - P, d = |D|, c = N.D / d:
	    diffuse  = the curve above (469e: classic)
	    R        = L - 2 (N.L - N.W) N                    (the light mirrored in the vertex's plane)
	    spec     = s > 0 ? s^2 x 6 / (|P|^2 d^2) : 0,  s = R.P - |P|^2
	    value    = (1 - d x RRadius) x (diffuse + spec);  if value > 0: Sum += value x FloatColor
	and returns min( 1, Diffuse14f x Sum + AmbientVector ); flag 0x400000 (unlit) makes Sum 0.5 grey and skips the lights,
	flags 0x10020000 put a float of the actor into W, flag 0x2000000 in the editor halves the colour towards grey.
	Layouts (FLightInfo stride, Location, RRadius, FloatColor; the sample's normal; the actor's W field) and W:
	    Linux x86-64, ARM64    0xc0, +0x10, +0x24, +0x90;  +0x30;  +0x200   W: x86-64 sums and clamps all four lanes, ARM64
	                                                                          takes AmbientVector's
	    Windows x86            0x94, +0x08, +0x18, +0x6c;  +0x20;  +0x14c   W: Sum's is cleared, then min( 1, ambient )
	A light whose falloff is not above 0 adds nothing (diffuse and spec are never negative), so it is skipped before its
	angle and highlight are worked out (the engine works them out and then drops it).
-----------------------------------------------------------------------------*/
#if NABML_ENGINE==469

#if defined(_WIN32)
#define ML469_STRIDE 0x94
#define ML469_LOC    0x08
#define ML469_RR     0x18
#define ML469_COL    0x6c
#define ML469_NRM    0x20
#define ML469_ACTORW 0x14c
#else
#define ML469_STRIDE 0xc0
#define ML469_LOC    0x10
#define ML469_RR     0x24
#define ML469_COL    0x90
#define ML469_NRM    0x30
#define ML469_ACTORW 0x200
#endif

struct FNabMLColor
{
	FLOAT X, Y, Z, W;
	FNabMLColor() {}
	FNabMLColor( const FNabMLColor& O ) : X( O.X ), Y( O.Y ), Z( O.Z ), W( O.W ) {}
};
struct FNabMLHook469 { FNabMLColor Light( void* Sample, DWORD Flags ); };
typedef FNabMLColor (FNabMLHook469::*FNabMLLight469)( void*, DWORD );

static BYTE*  GML469First = NULL;      // FLightInfo[]
static BYTE** GML469Last = NULL;       // FLightInfo*
static FLOAT* GML469Diffuse = NULL;    // Diffuse14f
static FLOAT* GML469Ambient = NULL;    // AmbientVector
static BYTE** GML469Actor = NULL;      // AActor*
static UBOOL* GML469Editor = NULL;
static FNabMLLight469 GML469Real;

static inline FLOAT NabMLDot3( const FLOAT* A, const FLOAT* B ) { return A[0]*B[0] + A[1]*B[1] + A[2]*B[2]; }

static FNabMLColor NabML469Compute( const BYTE* Sample, DWORD Flags, UBOOL Soft )
{
	const FLOAT* P = (const FLOAT*)Sample;
	const FLOAT* N = (const FLOAT*)(Sample + ML469_NRM);
	FLOAT Sum[4] = { 0.f, 0.f, 0.f, 0.f };
	if( Flags & 0x400000 ) { Sum[0] = Sum[1] = Sum[2] = 0.5f; }
	else
	{
		const FLOAT PP = NabMLDot3( P, P ), SpecK = 6.f / PP;
		const BYTE* Last = *GML469Last;
		const FLOAT Wrap = 1.f + GNabML.Softness, Flat = 1.f + NABML_FILL_SHIFT;
		const FLOAT KMain = (1.f - GNabML.Fill) * GNabML.K, KFill = GNabML.Fill * GNabML.KFill;
		for( const BYTE* I = GML469First; I < Last; I += ML469_STRIDE )
		{
			const FLOAT* L = (const FLOAT*)(I + ML469_LOC);
			const FLOAT D[3] = { L[0]-P[0], L[1]-P[1], L[2]-P[2] };
			const FLOAT DD = NabMLDot3( D, D ), Dist = sqrtf( DD );
			const FLOAT Falloff = 1.f - Dist * *(const FLOAT*)(I + ML469_RR);
			if( !(Falloff > 0.f) ) continue;
			const FLOAT C = NabMLDot3( N, D ) / Dist;
			FLOAT Diffuse;
			if( !Soft ) { Diffuse = (C + 1.f) * (C + 1.f) - 1.5f; if( !(Diffuse > 0.f) ) Diffuse = 0.f; }
			else
			{
				const FLOAT A = C + Wrap, B = C + Flat;
				Diffuse = A*A - 1.5f; if( !(Diffuse > 0.f) ) Diffuse = 0.f;
				Diffuse = KMain * Diffuse + KFill * (B*B - 1.5f);
			}
			const FLOAT T2 = 2.f * (NabMLDot3( L, N ) - N[3]);
			const FLOAT R[3] = { L[0] - T2*N[0], L[1] - T2*N[1], L[2] - T2*N[2] };
			const FLOAT S = NabMLDot3( R, P ) - PP;
			if( S > 0.f ) Diffuse += S * S * SpecK / DD;
			const FLOAT Value = Falloff * Diffuse;
			if( Value > 0.f )
			{
				const FLOAT* Col = (const FLOAT*)(I + ML469_COL);
				Sum[0] += Value * Col[0]; Sum[1] += Value * Col[1]; Sum[2] += Value * Col[2]; Sum[3] += Value * Col[3];
			}
		}
	}
	FNabMLColor R;
	const FLOAT Df = *GML469Diffuse;
	R.X = Min( 1.f, Df*Sum[0] + GML469Ambient[0] ); R.Y = Min( 1.f, Df*Sum[1] + GML469Ambient[1] ); R.Z = Min( 1.f, Df*Sum[2] + GML469Ambient[2] );
#if defined(_WIN32)
	R.W = Min( 1.f, GML469Ambient[3] );
#elif defined(__aarch64__)
	R.W = GML469Ambient[3];
#else
	R.W = Min( 1.f, Df*Sum[3] + GML469Ambient[3] );
#endif
	if( Flags & 0x10020000 ) memcpy( &R.W, *GML469Actor + ML469_ACTORW, 4 );
	if( (Flags & 0x2000000) && GML469Editor && *GML469Editor ) { R.X = R.X*0.5f + 0.5f; R.Y = R.Y*0.5f + 0.5f; R.Z = R.Z*0.5f + 0.5f; R.W *= 0.5f; }
	return R;
}

FNabMLColor FNabMLHook469::Light( void* Sample, DWORD Flags )
{
	NabMLPoll();
	if( GNabMLCheck )
	{
		static QWORD Calls = 0; static FLOAT MaxDiff = 0.f;
		const FNabMLColor Real = (this->*GML469Real)( Sample, Flags );
		const FNabMLColor Mine = NabML469Compute( (const BYTE*)Sample, Flags, 0 );
		const FLOAT Diff = Max( Max( Abs( Real.X - Mine.X ), Abs( Real.Y - Mine.Y ) ), Max( Abs( Real.Z - Mine.Z ), Abs( Real.W - Mine.W ) ) );
		if( Diff > MaxDiff ) MaxDiff = Diff;
		if( ++Calls % 200000 == 0 ) fprintf( stderr, "NabMeshLight: %llu calls, largest difference of the classic curve from 469e's %g\n", (unsigned long long)Calls, MaxDiff );
	}
	if( !NabMLActive() ) return (this->*GML469Real)( Sample, Flags );
	return NabML469Compute( (const BYTE*)Sample, Flags, 1 );
}

// Once Render is loaded (each host calls this from something that runs before or while meshes are drawn; cheap after the
// first time). SettingsClass: the game's config class.
static void NabMeshLightInstall469( const TCHAR* SettingsClass )
{
	static UBOOL Done = 0; if( Done ) return;
	void** Object; void* Real; INT Slot = 6;
#if defined(_WIN32)
	if( !GetModuleHandleA( "Render.dll" ) ) return;                        // no Render yet: later
	Done = 1;
	const FNabMLWinBuild* B = NULL; BYTE* Base = NabMLWinRender( 469, &B );
	void** Manager = Base ? (void**)GetProcAddress( (HMODULE)Base, "?GLightManager@@3PAVFLightManagerBase@@A" ) : NULL;
	if( !Base || !Manager || !*Manager ) { fprintf( stderr, "NabMeshLight: not a Render.dll this library knows: mesh lighting unchanged\n" ); return; }
	Object = (void**)*Manager; Slot = B->Slot; Real = Base + B->Light;
	if( *(void***)Object != (void**)(Base + B->VTable) ) { fprintf( stderr, "NabMeshLight: the light manager's vtable is not 469e's: mesh lighting unchanged\n" ); return; }
	GML469First = Base + B->Static[0]; GML469Last = (BYTE**)(Base + B->Static[1]); GML469Diffuse = (FLOAT*)(Base + B->Static[2]);
	GML469Ambient = (FLOAT*)(Base + B->Static[3]); GML469Actor = (BYTE**)(Base + B->Static[4]);
	HMODULE Core = GetModuleHandleA( "Core.dll" ); GML469Editor = Core ? (UBOOL*)GetProcAddress( Core, "?GIsEditor@@3HA" ) : NULL;
#else
	void*** Manager = (void***)NabMLRenderSym( "GLightManager" );
	if( !Manager ) return;                                                   // no Render.so yet (or a server): later
	Done = 1;
	Real = NabMLRenderSym( "_ZN13FLightManager5LightER12FTransSamplej" );
	GML469First = (BYTE*)NabMLRenderSym( "_ZN13FLightManager10FirstLightE" );
	GML469Last = (BYTE**)NabMLRenderSym( "_ZN13FLightManager14LastUsualLightE" );
	GML469Diffuse = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager10Diffuse14fE" );
	GML469Ambient = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager13AmbientVectorE" );
	GML469Actor = (BYTE**)NabMLRenderSym( "_ZN13FLightManager5ActorE" );
	GML469Editor = (UBOOL*)dlsym( RTLD_DEFAULT, "GIsEditor" );
	if( !*Manager || !Real || !GML469First || !GML469Last || !GML469Diffuse || !GML469Ambient || !GML469Actor )
		{ fprintf( stderr, "NabMeshLight: 469e's light manager not found: mesh lighting unchanged\n" ); return; }
	Object = *Manager;
#endif
	if( ((void**)*Object)[Slot] != Real ) { fprintf( stderr, "NabMeshLight: vtable slot %d is not FLightManager::Light: mesh lighting unchanged\n", Slot ); return; }
	GNabMLClass = SettingsClass; NabMLEnv();
	NabMLSetMember( GML469Real, Real );
	NabMLSwapSlot( Object, Slot, NabMLCode( &FNabMLHook469::Light ) );
	if( !GNabMLForced ) NabMLRead();
	NabMLSay( "469e" );
}
#endif

/*-----------------------------------------------------------------------------
	227k. DWORD FLightManager::Light( FTransSample&, DWORD ) writes the vertex's colour and fog into the sample and returns
	flags. Read from the x86-64, ARM64 (Linux) and x86, x64 (Windows) code:
	  * the lights are a list from FirstLight (a pointer); a light of kind 3 is not a surface light (skipped); the light's
	    actor's LightEffect picks the path: the curve (c + 1 - MinLightDot)^2 - 1.5 (the general path), directional
	    ((N.Dir x B - MinLightDot) x LightMultiFactor: MinLightDot is an offset there) or no angle at all. Every light's value
	    is multiplied by LightMultiFactor; MinLightDot and LightMultiFactor are globals that SetupForActor sets from the zone
	    (LightNormalMinAng, LightSharpnessFactor).
	  * the colour: clamp( f(Sum) + AmbientVector ); bSpriteLitMode (sprite-lit meshes) lights without angles; flags
	    0x20000000 and 0x400040 skip the lights.
	Layouts: next, actor, kind; LightEffect in the actor; the sample's colour and fog; the effects off the general path:
	    Linux x86-64, ARM64    +0x18, +0x08, +0x80;  +0x430;  +0x40, +0x50;  directional 7, 19; no angle 13, 17
	    Windows x64            +0x20, +0x10, +0x80;  +0x430;  +0x40, +0x50;  directional 19, 20; no angle 13, 17, 22, 23
	    Windows x86            +0x0c, +0x04, +0x60;  +0x2e8;  +0x30, +0x40;  directional 19, 20; no angle 13, 17, 22, 23
	So, with the soft curve, Light runs on the general lights with MinLightDot - Softness and LightMultiFactor x (1 - Fill) x
	K(Softness), again (Fill) with MinLightDot - 50 and LightMultiFactor x Fill x K(50), and once more on the other lights
	with the zone's values; the colours add up, the ambient counted once. An actor without other lights keeps its list as it
	is (kind 3 lights are skipped by the engine anyway); only one with other lights has its list split and joined again.
-----------------------------------------------------------------------------*/
#if NABML_ENGINE==227

#if defined(_WIN64)
#define ML227_NEXT 0x20
#define ML227_LACTOR 0x10
#define ML227_KIND 0x80
#define ML227_EFFECT 0x430
#define ML227_OUT 0x40
#define ML227_FOG 0x50
#define ML227_OTHER ((1u<<19) | (1u<<20) | (1u<<13) | (1u<<17) | (1u<<22) | (1u<<23))
#elif defined(_WIN32)
#define ML227_NEXT 0x0c
#define ML227_LACTOR 0x04
#define ML227_KIND 0x60
#define ML227_EFFECT 0x2e8
#define ML227_OUT 0x30
#define ML227_FOG 0x40
#define ML227_OTHER ((1u<<19) | (1u<<20) | (1u<<13) | (1u<<17) | (1u<<22) | (1u<<23))
#else
#define ML227_NEXT 0x18
#define ML227_LACTOR 0x08
#define ML227_KIND 0x80
#define ML227_EFFECT 0x430
#define ML227_OUT 0x40
#define ML227_FOG 0x50
#define ML227_OTHER ((1u<<7) | (1u<<19) | (1u<<13) | (1u<<17))
#endif

struct FNabMLHook227 { DWORD Light( void* Sample, DWORD Flags ); };
typedef DWORD (FNabMLHook227::*FNabMLLight227)( void*, DWORD );
static FNabMLLight227 GML227Real;
static void*  GML227RealCode = NULL;    // the same, as a code address (NULL: not found)
static UBOOL  GML227Ok = 0;
static BYTE** GML227First = NULL;
static FLOAT* GML227MinDot = NULL;
static FLOAT* GML227Multi = NULL;
static INT*   GML227SpriteLit = NULL;
static FLOAT* GML227Ambient = NULL;

static inline DWORD NabML227Real( void* This, void* Sample, DWORD Flags ) { return (((FNabMLHook227*)This)->*GML227Real)( Sample, Flags ); }
#define ML227_LINK(L) (*(BYTE**)((L) + ML227_NEXT))

#define NABML227_MAX 128
static DWORD NabML227Passes( void* This, BYTE* Sample, DWORD Flags, FLOAT Softness, FLOAT Fill, FLOAT K )
{
	BYTE* All[NABML227_MAX]; BYTE* Gen[NABML227_MAX]; BYTE* Oth[NABML227_MAX]; INT NAll = 0, NGen = 0, NOth = 0;
	for( BYTE* L = *GML227First; L; L = ML227_LINK( L ) )
	{
		if( NAll == NABML227_MAX ) return NabML227Real( This, Sample, Flags );
		All[NAll++] = L;
		if( *(INT*)(L + ML227_KIND) == 3 ) continue;
		BYTE* A = *(BYTE**)(L + ML227_LACTOR); const BYTE E = A ? A[ML227_EFFECT] : 0;
		if( E < 32 && (ML227_OTHER >> E & 1) ) Oth[NOth++] = L; else Gen[NGen++] = L;
	}
	if( !NGen ) return NabML227Real( This, Sample, Flags );
	struct FChain { static void Set( BYTE** First, BYTE** Arr, INT N ) {
		for( INT i=0; i<N; i++ ) ML227_LINK( Arr[i] ) = i+1<N ? Arr[i+1] : NULL;
		*First = N ? Arr[0] : NULL; } };
	const FLOAT M0 = *GML227MinDot, L0 = *GML227Multi;
	const FLOAT Amb[3] = { GML227Ambient[0], GML227Ambient[1], GML227Ambient[2] };
	FLOAT* Out = (FLOAT*)(Sample + ML227_OUT);
	FLOAT Acc[3], W, Fog[4];
	// pass 1: the general lights, the soft curve
	if( NOth ) FChain::Set( GML227First, Gen, NGen );
	*GML227MinDot = M0 - Softness; *GML227Multi = L0 * (1.f - Fill) * K;
	DWORD R = NabML227Real( This, Sample, Flags );
	Acc[0] = Out[0]; Acc[1] = Out[1]; Acc[2] = Out[2]; W = Out[3]; memcpy( Fog, Sample + ML227_FOG, sizeof Fog );
	// pass 2: the fill (an almost flat curve)
	if( Fill > 0.f )
	{
		*GML227MinDot = M0 - NABML_FILL_SHIFT; *GML227Multi = L0 * Fill * GNabML.KFill;
		R |= NabML227Real( This, Sample, Flags );
		Acc[0] += Out[0] - Amb[0]; Acc[1] += Out[1] - Amb[1]; Acc[2] += Out[2] - Amb[2];
	}
	// pass 3: directional and angle-free lights as the engine lights them
	if( NOth )
	{
		FChain::Set( GML227First, Oth, NOth );
		*GML227MinDot = M0; *GML227Multi = L0;
		R |= NabML227Real( This, Sample, Flags );
		Acc[0] += Out[0] - Amb[0]; Acc[1] += Out[1] - Amb[1]; Acc[2] += Out[2] - Amb[2];
		FChain::Set( GML227First, All, NAll );
	}
	*GML227MinDot = M0; *GML227Multi = L0;
	Out[0] = Clamp( Acc[0], 0.f, 1.f ); Out[1] = Clamp( Acc[1], 0.f, 1.f ); Out[2] = Clamp( Acc[2], 0.f, 1.f );
	Out[3] = W; memcpy( Sample + ML227_FOG, Fog, sizeof Fog );
	return R;
}

static DWORD NabML227Light( void* This, BYTE* Sample, DWORD Flags )
{
	NabMLPoll();
	BYTE* First = *GML227First;
	if( GNabMLCheck && !(Flags & 0x20400040) && !*GML227SpriteLit && First )
	{
		// the passes with softness 0 and no fill must give what 227's one call gives (the light list split and joined again)
		static QWORD Calls = 0; static FLOAT MaxDiff = 0.f;
		BYTE Saved[0x20]; memcpy( Saved, Sample + ML227_OUT, sizeof Saved );
		NabML227Real( This, Sample, Flags ); FLOAT A[4]; memcpy( A, Sample + ML227_OUT, sizeof A );
		memcpy( Sample + ML227_OUT, Saved, sizeof Saved );
		NabML227Passes( This, Sample, Flags, 0.f, 0.f, 1.f ); FLOAT B[4]; memcpy( B, Sample + ML227_OUT, sizeof B );
		memcpy( Sample + ML227_OUT, Saved, sizeof Saved );
		for( INT k=0; k<4; k++ ) MaxDiff = Max( MaxDiff, Abs( A[k] - B[k] ) );
		if( ++Calls % 20000 == 0 ) fprintf( stderr, "NabMeshLight: %llu calls, largest difference of the split passes from 227's one call %g\n", (unsigned long long)Calls, MaxDiff );
	}
	if( !NabMLActive() || (Flags & 0x20400040) || *GML227SpriteLit || !First ) return NabML227Real( This, Sample, Flags );
	return NabML227Passes( This, Sample, Flags, GNabML.Softness, GNabML.Fill, GNabML.K );
}

DWORD FNabMLHook227::Light( void* Sample, DWORD Flags ) { return NabML227Light( this, (BYTE*)Sample, Flags ); }

#if defined(_WIN32)
// Windows: once Render.dll is loaded, its light manager's vtable slot (the native package's module calls this).
static void NabMeshLightInstall227( const TCHAR* SettingsClass )
{
	static UBOOL Done = 0; if( Done ) return;
	if( !GetModuleHandleA( "Render.dll" ) ) return;
	Done = 1;
	const FNabMLWinBuild* B = NULL; BYTE* Base = NabMLWinRender( 227, &B );
	if( !Base ) { fprintf( stderr, "NabMeshLight: not a Render.dll this library knows: mesh lighting unchanged\n" ); return; }
	HMODULE Engine = GetModuleHandleA( "Engine.dll" );       // 227's GLightManager is UEngine's (Engine.dll), Render.dll sets it
#if defined(_WIN64)
	void** Manager = Engine ? (void**)GetProcAddress( Engine, "?GLightManager@UEngine@@2PEAVFLightManagerBase@@EA" ) : NULL;
#else
	void** Manager = Engine ? (void**)GetProcAddress( Engine, "?GLightManager@UEngine@@2PAVFLightManagerBase@@A" ) : NULL;
#endif
	if( !Manager || !*Manager ) { fprintf( stderr, "NabMeshLight: 227's light manager not found: mesh lighting unchanged\n" ); return; }
	void** Object = (void**)*Manager;
	if( *(void***)Object != (void**)(Base + B->VTable) || ((void**)*Object)[B->Slot] != Base + B->Light )
		{ fprintf( stderr, "NabMeshLight: the light manager's vtable is not 227's: mesh lighting unchanged\n" ); return; }
	GML227First = (BYTE**)(Base + B->Static[0]); GML227MinDot = (FLOAT*)(Base + B->Static[1]); GML227Multi = (FLOAT*)(Base + B->Static[2]);
	GML227SpriteLit = (INT*)(Base + B->Static[3]); GML227Ambient = (FLOAT*)(Base + B->Static[4]);
	GNabMLClass = SettingsClass; NabMLEnv();
	NabMLSetMember( GML227Real, (void*)(Base + B->Light) ); GML227RealCode = Base + B->Light;
	NabMLSwapSlot( Object, B->Slot, NabMLCode( &FNabMLHook227::Light ) );
	GML227Ok = 1;
	if( !GNabMLForced ) NabMLRead();
	NabMLSay( "227" );
}
#else
// Linux / Android: the preloaded host defines FLightManager::Light and calls this first; 227's own Light from Render.so.
static UBOOL NabML227Init( const TCHAR* SettingsClass )
{
	static INT State = 0; if( State ) return State > 0;
	void* Real = dlsym( RTLD_NEXT, "_ZN13FLightManager5LightER12FTransSamplej" );
	if( !Real ) Real = NabMLRenderSym( "_ZN13FLightManager5LightER12FTransSamplej" );
	GML227First = (BYTE**)NabMLRenderSym( "_ZN13FLightManager10FirstLightE" );
	GML227MinDot = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager11MinLightDotE" );
	GML227Multi = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager16LightMultiFactorE" );
	GML227SpriteLit = (INT*)NabMLRenderSym( "_ZN13FLightManager14bSpriteLitModeE" );
	GML227Ambient = (FLOAT*)NabMLRenderSym( "_ZN13FLightManager13AmbientVectorE" );
	NabMLSetMember( GML227Real, Real ); GML227RealCode = Real;
	State = (Real && GML227First && GML227MinDot && GML227Multi && GML227SpriteLit && GML227Ambient) ? 1 : -1;
	GNabMLClass = SettingsClass; NabMLEnv();
	if( State < 0 ) fprintf( stderr, "NabMeshLight: 227's light manager not found (Light %p): mesh lighting unchanged\n", Real );
	else { GML227Ok = 1; if( !GNabMLForced ) NabMLRead(); NabMLSay( "227" ); }
	return State > 0;
}
#endif
#endif

#endif
