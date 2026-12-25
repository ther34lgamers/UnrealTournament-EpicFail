/*=============================================================================
	SoftHit.h: hit testing (the editor's picking) of the Unreal software renderer (SoftDrv), without engine types.

	Ported from USoftwareRenderDevice::PushHit, PopHit, Lock and Unlock (SoftDrv.dll 0x1001e7b0, 0x1001e570). The engine pushes the name of
	what it is about to draw; the renderer saves the pixels of the hit rectangle (at most 8x8) and fills them with a marker colour. When the
	engine pops, any pixel that no longer holds the marker means the object was drawn there: the stack of names is copied out as the hit.
	As in the original, one buffer holds the saved pixels, so a nested push replaces what the outer push saved. Tested against the original
	(tests/native/softdrv_hit_test.py).
=============================================================================*/

#pragma once
#include <stdint.h>
#include <vector>

// The hit rectangle in the frame: pixel (X,Y) of Pixels (stride in pixels), XL x YL pixels, at most 8 x 8. Pixels are 32 or 16 bits
// (BytesPerPixel 4 or 2).
struct FSoftHitRect { void* Pixels; int32_t Stride; int32_t X, Y, XL, YL; int32_t BytesPerPixel = 4; };

class FSoftHitTest
{
public:
	enum { MAX_SIZE = 8, MARKER = 0xFE0D };

	// Lock: where the hit goes (HitSize: the buffer's capacity on entry, the hit's size after End). Either may be NULL.
	void Begin(uint8_t* InHitData, int32_t* InHitSize) { HitData = InHitData; HitSize = InHitSize; Result = 0; }
	// Unlock: report the hit's size. Returns false if pushes were left unpopped (the original asserts).
	bool End();

	void Push(const uint8_t* Data, int32_t Count, const FSoftHitRect& R);
	void Pop(int32_t Count, bool Force, const FSoftHitRect& R);

private:
	template <class T> void Save(const FSoftHitRect& R);
	template <class T> bool Restore(const FSoftHitRect& R);

	std::vector<uint8_t> Stack;
	uint32_t Saved[MAX_SIZE * MAX_SIZE] = {};
	uint8_t* HitData = nullptr;
	int32_t* HitSize = nullptr;
	int32_t Result = 0;
};
