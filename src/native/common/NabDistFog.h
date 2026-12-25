// Distance fog of a zone, for games whose ZoneInfo has the variables DistanceFogging (float, units), DistanceFogColor (Color)
// and bForceClearScreen (bool): Star Trek DS9: The Fallen. In other games the variables are not found and nothing happens.
//
// As the original's URender (Render.dll GetFogZone 0x10b1a670, SetDistanceClipping 0x10b1d540, SetDistanceFogging 0x10b1d5f0)
// and D3DDrv (SetFogDistance 0x10009400: linear table fog from 0 to the distance): the zone of the scene node (the camera's zone;
// a sky's or portal's own) when it has a distance, else the LevelInfo; none when that zone is a SkyZoneInfo. D3DDrv's polygons
// (0x10009b10): modulated ones without fog, translucent and alpha-blended ones towards black, the others towards the colour.
// NAB_DISTFOG=0 (environment): off.
#pragma once
#include <stdlib.h>
struct FNabDistFog { FLOAT Dist, R, G, B; UBOOL Clear; };      // Dist 0: none. Clear: the screen is to be cleared to the colour
static inline UBOOL NabDistFog( ULevel* Level, INT ZoneNumber, FNabDistFog& F )
{
	static UFloatProperty* DistP = NULL; static UStructProperty* ColorP = NULL; static UBoolProperty* ClearP = NULL; static INT State = -1;
	F.Dist = F.R = F.G = F.B = 0.f; F.Clear = 0;
	if( State<0 )
	{
		DistP = FindField<UFloatProperty>( AZoneInfo::StaticClass(), TEXT("DistanceFogging") );
		ColorP = FindField<UStructProperty>( AZoneInfo::StaticClass(), TEXT("DistanceFogColor") );
		ClearP = FindField<UBoolProperty>( AZoneInfo::StaticClass(), TEXT("bForceClearScreen") );
		const char* Env = getenv( "NAB_DISTFOG" );
		State = DistP && ColorP && !(Env && Env[0]=='0');
	}
	if( !State || !Level || !Level->Model || !Level->Actors.Num() || !Level->Actors(0) ) return 0;
	AZoneInfo* Z = ZoneNumber>=0 && ZoneNumber<Level->Model->NumZones ? Level->Model->Zones[ZoneNumber].ZoneActor : NULL;
	if( !Z || *(FLOAT*)((BYTE*)Z + DistP->Offset)==0.f ) Z = Level->GetLevelInfo();
	if( !Z || Z->IsA( ASkyZoneInfo::StaticClass() ) ) return 0;
	const FLOAT D = *(FLOAT*)((BYTE*)Z + DistP->Offset); if( D<=0.f ) return 0;
	const BYTE* C = (BYTE*)Z + ColorP->Offset;                 // struct Color: R, G, B, A
	F.Dist = D; F.R = C[0] / 255.f; F.G = C[1] / 255.f; F.B = C[2] / 255.f;
	(void)ClearP; F.Clear = 1;      // (the original: with bForceClearScreen only, the mappers' mark for maps where the void past the far plane shows)
	return 1;
}
