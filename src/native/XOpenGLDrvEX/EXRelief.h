/*=============================================================================
	EXRelief.h: XOpenGLDrvEX (227): a change of the relief alone skips XOpenGL's full reset (docs/RENDERERS.md).

	The menus set the device's options with "set ini:Engine.Engine.GameRenderDevice <option> <value>", which calls PostEditChange:
	XOpenGL then recompiles every shader and drops every texture from the graphics card, a stall at each step of a slider. The
	relief (BumpIntensity) needs none of that: it is a uniform, uploaded when it changes (SetFrameStateUniforms). So PostEditChange
	asks EXOnlyReliefChanged first: it keeps a copy of every other config option's value and answers 1 when none of them changed
	since the last call. The first call only takes the copy and answers 0: the device makes it at its first frame (Lock).

	Include in one source file (XOpenGL.cpp), after the engine's headers; called at the first Lock and first thing in
	UXOpenGLRenderDevice::PostEditChange.
=============================================================================*/
#ifndef EX_RELIEF_H
#define EX_RELIEF_H

static UBOOL EXOnlyReliefChanged( UObject* Device )
{
	static TArray<BYTE> Last;
	static UBOOL Have = 0;
	TArray<BYTE> Now;
	for( TFieldIterator<UProperty> It(Device->GetClass()); It; ++It )
	{
		UProperty* P = *It;
		if( !(P->PropertyFlags & CPF_Config) || appStricmp(P->GetName(), TEXT("BumpIntensity")) == 0 )
			continue;
		const INT Size = P->ElementSize * P->ArrayDim;
		const INT At = Now.Add( Size );
		appMemcpy( &Now(At), (BYTE*)Device + P->Offset, Size );
	}
	const UBOOL Same = Have && Now.Num() > 0 && Now.Num() == Last.Num() && appMemcmp( &Now(0), &Last(0), Now.Num() ) == 0;
	Last = Now;
	Have = 1;
	return Same;
}

#endif
