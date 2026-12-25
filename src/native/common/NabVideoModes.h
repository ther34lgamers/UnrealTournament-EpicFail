/*=============================================================================
	NabVideoModes.h: the resolutions the port's render devices offer where the platform has no display modes of its own.

	On Android the engine runs with SDL's offscreen video driver, which has no meaningful display modes; the app scales the engine's frame
	to the screen. The engine's SDL client asks the render device first when the menu runs GETRES (USDLViewport::Exec passes the rest of
	the command to RenDev->Exec), so a device answers with sizes of the screen's shape: the app passes the screen as NAB_SCREEN_SIZE=WxH.
	Without NAB_SCREEN_SIZE (the desktop) the devices leave GETRES to SDL.
=============================================================================*/

#pragma once
#include <stdio.h>
#include <stdlib.h>

// The screen size from NAB_SCREEN_SIZE (landscape: the larger side first); false when the variable is not set.
static inline bool NabScreenSize(int& W, int& H)
{
	const char* E = getenv("NAB_SCREEN_SIZE");
	int A = 0, B = 0;
	if (!E || sscanf(E, "%dx%d", &A, &B) != 2 || A <= 0 || B <= 0) return false;
	W = A > B ? A : B; H = A > B ? B : A;
	return true;
}

// "640x360 800x450 ..." (ascending): standard heights at the screen's aspect ratio (widths rounded to even), the screen itself, and the
// current size, none larger than the screen or than MaxW x MaxH.
static inline void NabResolutionList(char* Out, size_t OutSize, int CurW, int CurH, int MaxW, int MaxH)
{
	int SW = 0, SH = 0;
	if (!NabScreenSize(SW, SH)) { SW = 1920; SH = 1080; }
	static const int Heights[] = { 360, 400, 450, 480, 540, 600, 720, 768, 800, 900, 1080, 1200, 1440, 1600, 1800, 2160 };
	int List[32][2], N = 0;
	auto Add = [&](int W, int H)
	{
		if (W <= 0 || H <= 0 || W > SW || H > SH || W > MaxW || H > MaxH || N >= 32) return;
		for (int i = 0; i < N; i++) if (List[i][0] == W && List[i][1] == H) return;
		int i = N++;
		while (i > 0 && (List[i - 1][1] > H || (List[i - 1][1] == H && List[i - 1][0] > W))) { List[i][0] = List[i - 1][0]; List[i][1] = List[i - 1][1]; i--; }
		List[i][0] = W; List[i][1] = H;
	};
	for (int H : Heights) Add((int)((double)H * SW / SH / 2.0 + 0.5) * 2, H);
	Add(SW, SH);
	Add(CurW, CurH);
	size_t Len = 0; Out[0] = 0;
	for (int i = 0; i < N && Len + 24 < OutSize; i++)
		Len += (size_t)snprintf(Out + Len, OutSize - Len, i ? " %dx%d" : "%dx%d", List[i][0], List[i][1]);
}
