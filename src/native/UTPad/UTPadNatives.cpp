/*=============================================================================
	UTPadNatives.cpp: the gamepad natives of the UTPad package (Unreal Tournament on OldUnreal 469e, unmodified). The pad itself
	is NAB RePumped's backend (src/native/NabCompat/GamepadSDL.cpp: SDL2 GameController, hot-plugging, rumble, and the
	test file NAB_GAMEPAD_TEST_FILE "lx ly rx ry lt rt buttons" the Android app writes for its on-screen pad and for controllers).

	  UTPadNatives.PadPoll( out LX, LY, RX, RY, LT, RT, out Buttons ) -> bool connected
	  UTPadNatives.PadRumble( Low, High, Seconds )
	  UTPadNatives.PadName() -> string
	  UTPadNatives.WarpMouse( X, Y ) -> bool      the system mouse in window pixels (the menus' pad cursor)

	  UTPadNatives.ApplyHDSkins( bNewLevel ) -> int   the HD mesh skins and the skins' normal maps, client-side (see below)

	The natives are found by name (no index), so they cannot collide with another mod's.
=============================================================================*/

#include <stddef.h>
#include "Engine.h"
#include "GamepadBackend.h"
#include "MacStaticModule.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

IMPLEMENT_PACKAGE(UTPad);

class UUTPadNatives : public UObject
{
public:
	DECLARE_CLASS(UUTPadNatives,UObject,0,UTPad)
	NO_DEFAULT_CONSTRUCTOR(UUTPadNatives)
	DECLARE_FUNCTION(execPadPoll);
	DECLARE_FUNCTION(execPadRumble);
	DECLARE_FUNCTION(execPadName);
	DECLARE_FUNCTION(execWarpMouse);
	DECLARE_FUNCTION(execApplyHDSkins);
};

IMPLEMENT_CLASS(UUTPadNatives);
MAC_MODULE_CLASS(UUTPadNatives);

void UUTPadNatives::execPadPoll( FFrame& Stack, RESULT_DECL )
{
	P_GET_FLOAT_REF(LX); P_GET_FLOAT_REF(LY); P_GET_FLOAT_REF(RX); P_GET_FLOAT_REF(RY);
	P_GET_FLOAT_REF(LT); P_GET_FLOAT_REF(RT); P_GET_INT_REF(Buttons); P_FINISH;
	NabPadState S;
	NabPadPoll( &S );
	*LX = S.Axis[0]; *LY = S.Axis[1]; *RX = S.Axis[2]; *RY = S.Axis[3]; *LT = S.Axis[4]; *RT = S.Axis[5];
	*Buttons = S.Buttons;
	*(DWORD*)Result = S.Connected ? 1 : 0;
}
IMPLEMENT_FUNCTION( UUTPadNatives, -1, execPadPoll );

void UUTPadNatives::execPadRumble( FFrame& Stack, RESULT_DECL )
{
	P_GET_FLOAT(Low); P_GET_FLOAT(High); P_GET_FLOAT(Seconds); P_FINISH;
	NabPadRumble( Low, High, Seconds );
}
IMPLEMENT_FUNCTION( UUTPadNatives, -1, execPadRumble );

void UUTPadNatives::execPadName( FFrame& Stack, RESULT_DECL )
{
	P_FINISH;
	*(FString*)Result = FString( appFromAnsi( NabPadName() ) );
}
IMPLEMENT_FUNCTION( UUTPadNatives, -1, execPadName );

#ifdef _WIN32
// WinDrv's window: the foreground window of this process (the game's), the cursor set in its client coordinates
void UUTPadNatives::execWarpMouse( FFrame& Stack, RESULT_DECL )
{
	P_GET_FLOAT(X); P_GET_FLOAT(Y); P_FINISH;
	HWND W = GetForegroundWindow(); DWORD Pid = 0;
	if( W ) GetWindowThreadProcessId( W, &Pid );
	UBOOL Ok = 0;
	if( W && Pid == GetCurrentProcessId() )
	{
		POINT P; P.x = (LONG)X; P.y = (LONG)Y;
		Ok = ClientToScreen( W, &P ) && SetCursorPos( P.x, P.y );
	}
	*(DWORD*)Result = Ok;
}
#else
// SDLDrv links the shared libSDL2: its window is found and the mouse warped through dlsym, so no SDL header is needed here
void UUTPadNatives::execWarpMouse( FFrame& Stack, RESULT_DECL )
{
	P_GET_FLOAT(X); P_GET_FLOAT(Y); P_FINISH;
	typedef void* (*FWin)(); typedef void* (*FWinId)( unsigned int ); typedef void (*FWarp)( void*, int, int );
	static FWin MouseFocus = (FWin)dlsym( RTLD_DEFAULT, "SDL_GetMouseFocus" ), KeyFocus = (FWin)dlsym( RTLD_DEFAULT, "SDL_GetKeyboardFocus" );
	static FWinId ById = (FWinId)dlsym( RTLD_DEFAULT, "SDL_GetWindowFromID" );
	static FWarp Warp = (FWarp)dlsym( RTLD_DEFAULT, "SDL_WarpMouseInWindow" );
	void* W = MouseFocus ? MouseFocus() : NULL;
	if( !W && KeyFocus ) W = KeyFocus();
	if( !W && ById ) W = ById( 1 );
	if( W && Warp ) Warp( W, (int)X, (int)Y );
	*(DWORD*)Result = W && Warp ? 1 : 0;
}
#endif
IMPLEMENT_FUNCTION( UUTPadNatives, -1, execWarpMouse );

/*-----------------------------------------------------------------------------
	HD mesh skins without changing a game package.

	The HD skin of texture X of Botpack, UnrealShare or UnrealI is the texture HDX of the packages HDSkinsUT99 / HDSkins2 (Lightning
	Hunter's set, the naming rule of its mutator), used as it is. Copies of the three script packages with the HD pixels would fail
	469's MD5 check on servers that have it on, so the references are changed in memory instead, on this machine only: every mesh's
	skin slots, every actor class's default Skin / Texture / MultiSkins, every actor now in the level. A texture of the three
	packages whose normal map is in NabNrm_<package> gets it as BumpMap (on the HD skin when there is one). Nothing of it is
	replicated: mesh textures and texture properties are not sent, and an actor property equal to its default is not either.
	The skins are only referenced, so their levels are loaded when they are drawn, as before. Packages not found: nothing changes.
	Called by UTPadConsole when a level starts (bNewLevel) and every 5 seconds; cheap to repeat (a level brings its own meshes and
	classes). The lookups below hold plain pointers, which the garbage collection of a level change does not know about: it frees
	the HD skins and normal maps nothing references any more, and the textures of the old level. So a new level empties them and
	builds them again (a freed skin written to by Decide crashed the game on the second map of a rotation, Android, 2026-12-03).
-----------------------------------------------------------------------------*/

static UObject* Outermost( UObject* O ) { while( O && O->GetOuter() ) O = O->GetOuter(); return O; }

static const TCHAR* GGamePkgs[] = { TEXT("Botpack"), TEXT("UnrealShare"), TEXT("UnrealI") };
static TMap<FName,UTexture*> GHDByName;            // the replaced texture's name ("HDX" -> X) -> HD skin
static TMap<FString,UTexture*> GNrmByPath;         // "<Package>.<Group>.<Name>" -> its normal map (NabNrm_<Package>)
static TMap<UTexture*,UTexture*> GHDSkin;          // decided: the game's texture -> its HD skin, or itself (none)
static UBOOL GHDSkinsBuilt = 0;
static INT GHDReplaced = 0, GHDBumps = 0;

static void BuildHDSkins()
{
	GHDSkinsBuilt = 1;
	static const TCHAR* HDPkgs[] = { TEXT("HDSkinsUT99"), TEXT("HDSkins2") };
	UObject* HD[2] = { NULL, NULL };
	for( INT i = 0; i < 2; i++ )
		HD[i] = UObject::LoadPackage( NULL, HDPkgs[i], LOAD_NoWarn | LOAD_Quiet );
	UObject* Nrm[3] = { NULL, NULL, NULL };
	for( INT i = 0; i < 3; i++ )
		Nrm[i] = UObject::LoadPackage( NULL, *(FString(TEXT("NabNrm_")) + GGamePkgs[i]), LOAD_NoWarn | LOAD_Quiet );
	for( TObjectIterator<UTexture> It; It; ++It )
	{
		UObject* P = Outermost( *It );
		if( !P ) continue;
		if( (HD[0] && P == HD[0]) || (HD[1] && P == HD[1]) )
		{
			const TCHAR* N = It->GetName();
			if( appStrnicmp( N, TEXT("HD"), 2 ) == 0 && N[2] )
			{
				FName Key( N + 2 );                             // the first package wins, as in the mutator's order
				if( !GHDByName.Find( Key ) )
					GHDByName.Set( Key, *It );
			}
		}
		else
			for( INT i = 0; i < 3; i++ )
				if( Nrm[i] && P == Nrm[i] )
					GNrmByPath.Set( *FString( It->GetPathName() ).Mid( 7 ), *It );     // NabNrm_Botpack.G.N -> Botpack.G.N
	}
	debugf( NAME_Init, TEXT("UTPad: HD skins %s/%s: %i skins, %i normal maps for the game's skins"),
		HD[0] ? TEXT("HDSkinsUT99") : TEXT("-"), HD[1] ? TEXT("HDSkins2") : TEXT("-"), GHDByName.Num(), GNrmByPath.Num() );
}

// The texture to draw in place of T (T itself when it has no HD skin); decided once per texture.
static UTexture* Decide( UTexture* T )
{
	UTexture** Known = GHDSkin.Find( T );
	if( Known ) return *Known;
	UTexture* Target = T;
	UObject* P = Outermost( T );
	INT Game = -1;
	for( INT i = 0; P && i < 3; i++ )
		if( appStricmp( P->GetName(), GGamePkgs[i] ) == 0 )
			Game = i;
	if( Game >= 0 )
	{
		UTexture** H = GHDByName.Find( T->GetFName() );
		if( H && *H != T )
		{
			Target = *H;
			Target->PolyFlags |= T->PolyFlags;              // masked, translucent ... as the game's texture
			Target->LODSet = T->LODSet;
			GHDReplaced++;
		}
		UTexture** N = GNrmByPath.Find( FString( T->GetPathName() ) );
		if( N && !Target->BumpMap )
		{
			Target->BumpMap = *N;
			GHDBumps++;
		}
	}
	GHDSkin.Set( T, Target );
	return Target;
}

static inline INT SwapTex( UTexture*& T )
{
	if( !T ) return 0;
	UTexture* H = Decide( T );
	if( H == T ) return 0;
	T = H;
	return 1;
}

static INT SwapActor( AActor* A )
{
	INT n = SwapTex( A->Skin ) + SwapTex( A->Texture );
	for( INT i = 0; i < 8; i++ )
		n += SwapTex( A->MultiSkins[i] );
	return n;
}

static void ForgetHDSkins()
{
	GHDByName.Empty(); GNrmByPath.Empty(); GHDSkin.Empty();
	GHDSkinsBuilt = 0; GHDReplaced = GHDBumps = 0;
}

void UUTPadNatives::execApplyHDSkins( FFrame& Stack, RESULT_DECL )
{
	P_GET_UBOOL_OPTX(bNewLevel, 0);
	P_FINISH;
	if( bNewLevel )
		ForgetHDSkins();
	if( !GHDSkinsBuilt )
		BuildHDSkins();
	INT n = 0;
	if( GHDByName.Num() || GNrmByPath.Num() )
	{
		for( TObjectIterator<UMesh> It; It; ++It )
			for( INT i = 0; i < It->Textures.Num(); i++ )
				n += SwapTex( It->Textures(i) );
		for( TObjectIterator<UClass> It; It; ++It )
			if( It->IsChildOf( AActor::StaticClass() ) && It->Defaults.Num() )
				n += SwapActor( It->GetDefaultActor() );
		for( TObjectIterator<AActor> It; It; ++It )
			n += SwapActor( *It );
	}
	if( n )
		debugf( NAME_Log, TEXT("UTPad: HD skins: %i references changed (%i textures have an HD skin, %i a normal map so far)"), n, GHDReplaced, GHDBumps );
	*(INT*)Result = n;
}
IMPLEMENT_FUNCTION( UUTPadNatives, -1, execApplyHDSkins );
