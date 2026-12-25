/*=============================================================================
	MacBoot.cpp: the hooks tools/macos/mac_hook_patch.py patched into OldUnreal's statically linked macOS executable, made
	live, and the library that uses them loaded at the right time. Built per game with that game's generated table
	(MAC_HOOK_TABLE: the .h; the trampolines: the .S beside it) into <Game>Boot.dylib, which the launcher inserts
	(DYLD_INSERT_LIBRARIES). No engine headers: it runs before the engine.

	At load (before the executable's own initializers):
	* finds the executable, its slide and the UUID of its slice, and takes the table's rows for that executable (none: it
	  is another executable, e.g. a stock app: nothing is done);
	* checks that each row's function starts with the patched jump (otherwise it stops: a slot left 0 would crash);
	* sets every slot to its trampoline (the function's own first instructions, then a jump back): an unhooked function
	  runs as before; and the trampolines' return and branch words to their places in the executable;
	* routes appInit (the executable's main calls it after its static setup, before any package is loaded) through
	  MacBootAppInit, which dlopens the game's library (MAC_BOOT_LIBRARY, beside this one, or $MAC_BOOT_LIBRARY) and then
	  runs appInit. So that library's initializers (vtable slots, GNatives entries, classes in the Engine package) run
	  after the executable's, as a preloaded library's do on Linux. (An inserted library's run before the executable's.)

	The game's library replaces functions with
	    extern "C" void* MacHookInstall( const char* MangledName, void* Replacement );   // the original, callable; NULL: no hook
	MACHOOK_TEST=1 hooks UObject::CollectGarbage with a counter that logs and calls the original (a test of the mechanism).
=============================================================================*/
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MAC_BOOT_LIBRARY
#define MAC_BOOT_LIBRARY ""
#endif

struct FMacHook
{
	const char* Exe; const char* Uuid; const char* Name; uint64_t Va, Slot; unsigned Moved; const char* Jump; unsigned JumpLen;
	void* Tramp; void** Back;
};
struct FMacHookAux { void** Word; uint64_t Target; };

#define MAC_HOOK(Exe, Uuid, Name, Va, Slot, Moved, Jump, JumpLen, Tramp, Back) extern "C" char Tramp[]; extern "C" void* Back;
#define MAC_HOOK_AUX(Word, Target) extern "C" void* Word;
#include MAC_HOOK_TABLE
#undef MAC_HOOK
#undef MAC_HOOK_AUX
static FMacHook GHooks[] = {
#define MAC_HOOK(Exe, Uuid, Name, Va, Slot, Moved, Jump, JumpLen, Tramp, Back) { Exe, Uuid, Name, Va, Slot, Moved, Jump, JumpLen, (void*)Tramp, &Back },
#define MAC_HOOK_AUX(Word, Target)
#include MAC_HOOK_TABLE
#undef MAC_HOOK
#undef MAC_HOOK_AUX
	{ NULL }
};
static FMacHookAux GAux[] = {
#define MAC_HOOK(Exe, Uuid, Name, Va, Slot, Moved, Jump, JumpLen, Tramp, Back)
#define MAC_HOOK_AUX(Word, Target) { &Word, Target },
#include MAC_HOOK_TABLE
#undef MAC_HOOK
#undef MAC_HOOK_AUX
	{ NULL, 0 }
};

static intptr_t GSlide = 0;
static const char* GExe = NULL;     // the table's name of the executable this process runs; NULL: none of them
static bool GLive = false;

static FMacHook* Find( const char* Name )
{
	if( !GLive ) return NULL;
	for( FMacHook* H = GHooks; H->Name; H++ )
		if( !strcmp( H->Exe, GExe ) && !strcmp( H->Name, Name ) ) return H;
	return NULL;
}

extern "C" __attribute__((visibility("default"))) void* MacHookInstall( const char* Name, void* Replacement )
{
	FMacHook* H = Find( Name );
	if( !H ) { fprintf( stderr, "MacBoot: no hook for %s\n", Name ); return NULL; }
	*(void* volatile*)(uintptr_t)(H->Slot + GSlide) = Replacement;
	return H->Tramp;
}

// ---- appInit: the game's library loaded first
typedef void (*FAppInit)( const void*, const void*, void*, void*, void*, void*, void*, void*, int );
static FAppInit GRealAppInit = NULL;
static void LoadGameLibrary()
{
	const char* Env = getenv( "MAC_BOOT_LIBRARY" ); char Path[2048] = "";
	if( Env && *Env ) snprintf( Path, sizeof Path, "%s", Env );
	else if( *MAC_BOOT_LIBRARY )
	{
		Dl_info Me; static char Anchor; dladdr( (void*)&Anchor, &Me );
		snprintf( Path, sizeof Path, "%s", Me.dli_fname ); char* Slash = strrchr( Path, '/' );
		snprintf( Slash ? Slash + 1 : Path, sizeof Path - (Slash ? Slash + 1 - Path : 0), "%s", MAC_BOOT_LIBRARY );
	}
	if( !*Path ) return;
	if( !dlopen( Path, RTLD_NOW | RTLD_GLOBAL ) ) { fprintf( stderr, "MacBoot: %s\n", dlerror() ); fflush( stderr ); abort(); }
}
static void MacBootAppInit( const void* A, const void* B, void* C, void* D, void* E, void* F, void* G, void* H, int I )
{
	LoadGameLibrary();
	GRealAppInit( A, B, C, D, E, F, G, H, I );
}

// ---- MACHOOK_TEST: UObject::CollectGarbage counted
typedef void (*FCollect)( unsigned );
static FCollect GRealCollect = NULL; static int GCollects = 0;
static void TestCollect( unsigned Keep )
{
	fprintf( stderr, "MacBoot test: CollectGarbage(%#x), call %d, through the hook\n", Keep, ++GCollects ); fflush( stderr );
	GRealCollect( Keep );
}

__attribute__((constructor)) static void MacBootInit()
{
	// the executable, its slide, its slice's UUID
	const mach_header_64* Exe = NULL;
	for( uint32_t i = 0; i < _dyld_image_count(); i++ )
	{
		const mach_header* M = _dyld_get_image_header( i );
		if( M && M->filetype == MH_EXECUTE ) { Exe = (const mach_header_64*)M; GSlide = _dyld_get_image_vmaddr_slide( i ); break; }
	}
	if( !Exe ) return;
	char Uuid[33] = "";
	const load_command* C = (const load_command*)(Exe + 1);
	for( uint32_t i = 0; i < Exe->ncmds; i++, C = (const load_command*)((const char*)C + C->cmdsize) )
		if( C->cmd == LC_UUID )
			for( int k = 0; k < 16; k++ ) snprintf( Uuid + 2*k, 3, "%02x", ((const uuid_command*)C)->uuid[k] );
	for( FMacHook* H = GHooks; H->Name; H++ ) if( !strcmp( H->Uuid, Uuid ) ) { GExe = H->Exe; break; }
	if( !GExe ) { fprintf( stderr, "MacBoot: the executable (UUID %s) has none of this table's hooks\n", Uuid ); return; }
	// the sites must hold the patched jumps
	for( FMacHook* H = GHooks; H->Name; H++ )
	{
		if( strcmp( H->Exe, GExe ) ) continue;
		if( memcmp( (const void*)(uintptr_t)(H->Va + GSlide), H->Jump, H->JumpLen ) )
		{
			fprintf( stderr, "MacBoot: %s does not start with its hook's jump: not patched by this table\n", H->Name ); fflush( stderr );
			abort();
		}
	}
	for( FMacHook* H = GHooks; H->Name; H++ )
	{
		if( strcmp( H->Exe, GExe ) ) continue;
		*H->Back = (void*)(uintptr_t)(H->Va + H->Moved + GSlide);
		*(void* volatile*)(uintptr_t)(H->Slot + GSlide) = H->Tramp;
	}
	for( FMacHookAux* A = GAux; A->Word; A++ ) *A->Word = (void*)(uintptr_t)(A->Target + GSlide);   // (only the matching ones are reached)
	GLive = true;
	GRealAppInit = (FAppInit)MacHookInstall( "_Z7appInitPKwS0_P7FMallocP13FOutputDeviceP18FOutputDeviceErrorP16FFeedbackContextP12FFileManagerPFP12FConfigCachevEi", (void*)MacBootAppInit );
	if( getenv( "MACHOOK_TEST" ) ) GRealCollect = (FCollect)MacHookInstall( "_ZN7UObject14CollectGarbageEj", (void*)TestCollect );
	fprintf( stderr, "MacBoot: %s, slide %#lx: hooks live\n", GExe, (long)GSlide ); fflush( stderr );
}
