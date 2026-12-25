/*=============================================================================
	EXConfig.h: XOpenGLDrvEX starts from the game's XOpenGLDrv settings (docs/RENDERERS.md).

	A game the fork is dropped into has no [XOpenGLDrvEX.XOpenGLRenderDevice] section in its ini, and the driver would start with
	its built-in defaults instead of what the player set for XOpenGLDrv. So, when the fork's section is missing or empty, the device
	copies [XOpenGLDrv.XOpenGLRenderDevice] into it at Init and reads its options again. From then on the fork has its own section:
	the two drivers' settings are separate after the first start.

	Include in one source file (XOpenGL.cpp), after the engine's headers; called first thing in UXOpenGLRenderDevice::Init.
=============================================================================*/
#ifndef EX_CONFIG_H
#define EX_CONFIG_H

static void EXInheritConfig( UObject* Device )
{
	static UBOOL Done = 0;
	if( Done || !GConfig )
		return;
	Done = 1;
	const TCHAR* Own = TEXT("XOpenGLDrvEX.XOpenGLRenderDevice");
	const TCHAR* Base = TEXT("XOpenGLDrv.XOpenGLRenderDevice");
	TMultiMap<FString,FString>* Mine = GConfig->GetSectionPrivate( Own, 0, 1 );
	if( Mine && Mine->Num() > 0 )
		return;
	TMultiMap<FString,FString>* Theirs = GConfig->GetSectionPrivate( Base, 0, 1 );
	if( !Theirs || Theirs->Num() == 0 )
		return;
	// (copied first: writing the new section may move the cache's maps)
	TArray<FString> Keys, Values;
	for( TMultiMap<FString,FString>::TIterator It(*Theirs); It; ++It )
	{
		new(Keys) FString( It.Key() );
		new(Values) FString( It.Value() );
	}
	for( INT i=0; i<Keys.Num(); i++ )
		GConfig->SetString( Own, *Keys(i), *Values(i) );
	Device->GetClass()->GetDefaultObject()->LoadConfig();
	Device->LoadConfig();
	debugf( NAME_Init, TEXT("XOpenGLDrvEX: no settings of its own yet: started from XOpenGLDrv's (%i keys)"), Keys.Num() );
}

#endif
