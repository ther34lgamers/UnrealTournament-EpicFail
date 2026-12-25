/*=============================================================================
	SoftHit.cpp: hit testing (see SoftHit.h).
=============================================================================*/

#include "SoftHit.h"
#include <string.h>

bool FSoftHitTest::End()
{
	if (HitSize) *HitSize = Result;
	return Stack.empty();
}

// Save the rectangle (column-major, as the original) and fill it with the marker.
template <class T> void FSoftHitTest::Save(const FSoftHitRect& R)
{
	for (int32_t y = 0; y < R.YL && y < MAX_SIZE; y++)
		for (int32_t x = 0; x < R.XL && x < MAX_SIZE; x++)
		{
			T& P = ((T*)R.Pixels)[(int64_t)(R.Y + y) * R.Stride + R.X + x];
			Saved[y + x * MAX_SIZE] = P;
			P = (T)MARKER;
		}
}

// Restore it; true if a pixel had lost the marker, i.e. something was drawn there since the push.
template <class T> bool FSoftHitTest::Restore(const FSoftHitRect& R)
{
	bool Hit = false;
	for (int32_t y = 0; y < R.YL && y < MAX_SIZE; y++)
		for (int32_t x = 0; x < R.XL && x < MAX_SIZE; x++)
		{
			T& P = ((T*)R.Pixels)[(int64_t)(R.Y + y) * R.Stride + R.X + x];
			if (P != (T)MARKER) Hit = true;
			P = (T)Saved[y + x * MAX_SIZE];
		}
	return Hit;
}

void FSoftHitTest::Push(const uint8_t* Data, int32_t Count, const FSoftHitRect& R)
{
	Stack.insert(Stack.end(), Data, Data + Count);
	if (R.BytesPerPixel == 2) Save<uint16_t>(R); else Save<uint32_t>(R);
}

void FSoftHitTest::Pop(int32_t Count, bool Force, const FSoftHitRect& R)
{
	const bool Hit = R.BytesPerPixel == 2 ? Restore<uint16_t>(R) : Restore<uint32_t>(R);
	if ((Hit || Force) && HitSize)
	{
		// The whole stack is the hit, if it fits the caller's buffer.
		const int32_t N = (int32_t)Stack.size();
		if (*HitSize < N) Result = 0;
		else { Result = N; if (N) memcpy(HitData, Stack.data(), N); }
	}
	if (Count > (int32_t)Stack.size()) Count = (int32_t)Stack.size();
	Stack.resize(Stack.size() - Count);
}
