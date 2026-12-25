/*=============================================================================
	MacStaticModule.h: native modules of ours inside OldUnreal's macOS engines.

	OldUnreal's macOS apps (469e UnrealTournament.app, 227k Unreal.app) are one
	executable built with __STATIC_LINK: every stock module is linked in, a class's
	PrivateStaticClass is a pointer made on first use, and UPackage::GetDllExport
	never calls dlsym. It asks the functions in GNativeLookupFuncs[32] for
	"autoclass<CppClass>" (UClass::Bind, which wants a UClass** whose UClass is the
	class being loaded) and "int<CppClass><execFunc>" (UFunction::Bind, which wants
	a Native*). UObject::BindPackage still dlopens appBaseDir()+<Package>.dylib, so
	the engine loads our module by itself when its package loads.

	A module for those engines is therefore built with -DMACOSX=1 -D__STATIC_LINK=1
	(so its classes have the executable's layout) against the executable's symbols
	(-undefined dynamic_lookup), and each IMPLEMENT_CLASS gets a
	MAC_MODULE_CLASS(<CppClass>) beside it. That makes the class when the module is
	loaded (before the package's exports are made, so the loader finds it) and
	puts one lookup per module into GNativeLookupFuncs, answering from the module's
	own exported symbols only. Everywhere else the macro is empty.
=============================================================================*/
#ifndef MAC_STATIC_MODULE_H
#define MAC_STATIC_MODULE_H

#if MACOSX && __STATIC_LINK
#include <dlfcn.h>
#include <string.h>

namespace MacStaticModule
{
	struct FEntry { const char* Name; UClass** Var; };
	static FEntry GEntries[64];
	static int GCount = 0;
	static void* GSelf = NULL;

	static void* Find( const char* Name )
	{
		for( int i=0; i<GCount; i++ )
			if( strcmp(Name, GEntries[i].Name) == 0 )
				return GEntries[i].Var;
		if( GSelf && strncmp(Name, "int", 3) == 0 )
			return dlsym(GSelf, Name);
		return NULL;
	}

	// MAC_MODULE_TRACE=1 in the environment prints every name asked for and the answer.
	static void* Lookup( const char* Name )
	{
		void* Result = Find(Name);
		static int Trace = -1;
		if( Trace < 0 )
			Trace = getenv("MAC_MODULE_TRACE") != NULL;
		if( Trace )
			fprintf(stderr, "MacStaticModule: %s -> %p\n", Name, Result);
		return Result;
	}

	static void Install()
	{
		if( GSelf )
			return;
		Dl_info Info;
		if( dladdr((void*)&Lookup, &Info) && Info.dli_fname )
			GSelf = dlopen(Info.dli_fname, RTLD_NOLOAD | RTLD_LAZY | RTLD_LOCAL);
		for( int i=0; i<(int)ARRAY_COUNT(GNativeLookupFuncs); i++ )
			if( !GNativeLookupFuncs[i] )
			{
				GNativeLookupFuncs[i] = &Lookup;
				return;
			}
		fprintf(stderr, "MacStaticModule: GNativeLookupFuncs is full\n");
	}

	static int Add( const char* Name, UClass** Var, UClass* Class )
	{
		Install();
		*Var = Class;
		if( GCount < (int)ARRAY_COUNT(GEntries) )
		{
			GEntries[GCount].Name = Name;
			GEntries[GCount].Var  = Var;
			GCount++;
		}
		return 1;
	}
}

#define MAC_MODULE_CLASS(TClass) \
	static UClass* GMacAutoclass##TClass = NULL; \
	static int GMacRegistered##TClass = MacStaticModule::Add("autoclass" #TClass, &GMacAutoclass##TClass, TClass::StaticClass());

#else
#define MAC_MODULE_CLASS(TClass)
#endif

#endif
