// Texture decoding shared by the software and GPU render devices: every FTextureInfo format the engine hands to a RenderDevice -> BGRA8 (0xAARRGGBB).
// Include after the Engine SDK headers (needs FTextureInfo, FColor, TEXF_*).
#ifndef NAB_TEX_DECODE_H
#define NAB_TEX_DECODE_H

// Block-compressed textures (S3TC / DXT): BC1 (+punchthrough alpha), BC2, BC3 decoded to BGRA8. Verified against Pillow by tests/native/softdrv_dxt_test.py.

static inline DWORD Rgb565ToBgra(_WORD c, BYTE a)
{
	DWORD r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
	return ((DWORD)a << 24) | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}

// NAB_BC1_PUNCH 1 (NabGpuDrv for 227): plain BC1 has the transparent entry too.
#ifndef NAB_BC1_PUNCH
# define NAB_BC1_PUNCH 0
#endif

// Decode the colour half of a block (8 bytes) into 16 pixels. `Punch`: BC1 3-colour mode has a transparent fourth entry.
static void DecodeColorBlock(const BYTE* B, DWORD* Out, UBOOL AllowPunch)
{
	const _WORD c0 = B[0] | (B[1] << 8), c1 = B[2] | (B[3] << 8);
	DWORD P[4]; P[0] = Rgb565ToBgra(c0, 255); P[1] = Rgb565ToBgra(c1, 255);
	auto Mix = [](DWORD a, DWORD b, INT wa, INT wb, INT div) -> DWORD
	{
		DWORD o = 0xFF000000u;
		for (INT s = 0; s < 24; s += 8) o |= (DWORD)((((a >> s) & 255) * wa + ((b >> s) & 255) * wb) / div) << s;
		return o;
	};
	if (c0 > c1 || !AllowPunch) { P[2] = Mix(P[0], P[1], 2, 1, 3); P[3] = Mix(P[0], P[1], 1, 2, 3); }
	else { P[2] = Mix(P[0], P[1], 1, 1, 2); P[3] = 0; }                                  // transparent black
	const DWORD Bits = B[4] | (B[5] << 8) | (B[6] << 16) | ((DWORD)B[7] << 24);
	for (INT i = 0; i < 16; i++) Out[i] = P[(Bits >> (2 * i)) & 3];
}

static void DecodeBC(const BYTE* S, DWORD* Dst, INT w, INT h, INT Format)
{
	const INT bw = (w + 3) / 4, bh = (h + 3) / 4, BlockBytes = (Format == TEXF_BC1 || Format == TEXF_BC1_PA) ? 8 : 16;
	for (INT by = 0; by < bh; by++) for (INT bx = 0; bx < bw; bx++)
	{
		const BYTE* B = S + (size_t)(by * bw + bx) * BlockBytes; DWORD Px[16]; BYTE Alpha[16];
		for (INT i = 0; i < 16; i++) Alpha[i] = 255;
		if (Format == TEXF_BC1 || Format == TEXF_BC1_PA) DecodeColorBlock(B, Px, Format == TEXF_BC1_PA || NAB_BC1_PUNCH);
		else
		{
			DecodeColorBlock(B + 8, Px, 0);
			if (Format == TEXF_BC2) for (INT i = 0; i < 16; i++) { BYTE n = (B[i >> 1] >> ((i & 1) * 4)) & 15; Alpha[i] = (BYTE)(n | (n << 4)); }
			else      // BC3: two reference alphas and 3-bit interpolation indices
			{
				BYTE a[8]; a[0] = B[0]; a[1] = B[1];
				if (a[0] > a[1]) for (INT i = 1; i < 7; i++) a[i + 1] = (BYTE)(((7 - i) * a[0] + i * a[1]) / 7);
				else { for (INT i = 1; i < 5; i++) a[i + 1] = (BYTE)(((5 - i) * a[0] + i * a[1]) / 5); a[6] = 0; a[7] = 255; }
				QWORD Idx = 0; for (INT i = 0; i < 6; i++) Idx |= (QWORD)B[2 + i] << (8 * i);
				for (INT i = 0; i < 16; i++) Alpha[i] = a[(Idx >> (3 * i)) & 7];
			}
		}
		for (INT i = 0; i < 16; i++)
		{
			const INT x = bx * 4 + (i & 3), y = by * 4 + (i >> 2); if (x >= w || y >= h) continue;
			Dst[(size_t)y * w + x] = (Format == TEXF_BC1 || Format == TEXF_BC1_PA) ? Px[i] : ((Px[i] & 0x00FFFFFFu) | ((DWORD)Alpha[i] << 24));      // BC1: alpha comes from the colour block
		}
	}
}


// Decode one mip (w x h, source S) to BGRA8 in P. Lightmaps (TEXF_BGRA8_LM) keep their raw 0..127 channels. Masked P8 textures get a transparent
// palette index 0 (as the GL driver does). Sets HasAlpha when any texel is not opaque.
static inline void NabDecodeMip(FTextureInfo& Info, UBOOL Masked, const BYTE* S, INT w, INT h, DWORD* P, UBOOL& HasAlpha)
{
	const INT N = w * h;
	switch ((BYTE)Info.Format)
	{
		case TEXF_P8:
		{
			DWORD Pal[256];
			for (INT i = 0; i < 256; i++)
			{
				FColor C = Info.Palette ? Info.Palette[i] : FColor(i, i, i, 255);
				Pal[i] = ((DWORD)C.A << 24) | ((DWORD)C.R << 16) | ((DWORD)C.G << 8) | C.B;
				if (C.A != 255) HasAlpha = 1;
			}
			if (Masked) Pal[0] = 0;
			// The UWindow cursor (MouseCursor, imported from a BMP by the 469e compiler) has its transparent colour, pure red, at index 2 instead of
			// index 0; the game draws this cursor itself when there is no OS cursor (Android). Treat that red as transparent for cursor textures.
			if (Masked && Info.Texture && appStrstr(Info.Texture->GetName(), TEXT("Cursor")))
				for (INT i = 0; i < 256; i++) if ((Pal[i] & 0x00FFFFFFu) == 0x00F80000u) Pal[i] = 0;
			for (INT i = 0; i < N; i++) P[i] = Pal[S[i]];
			break;
		}
		case TEXF_BGRA8_LM:	for (INT i = 0; i < N; i++) P[i] = ((DWORD)(S[i * 4 + 2] & 127) << 16) | ((DWORD)(S[i * 4 + 1] & 127) << 8) | (DWORD)(S[i * 4 + 0] & 127) | 0xFF000000u; break;
		case TEXF_BGRA8:	for (INT i = 0; i < N; i++) { P[i] = ((const DWORD*)S)[i]; if ((P[i] >> 24) != 255) HasAlpha = 1; } break;
		case TEXF_RGB8:		for (INT i = 0; i < N; i++) P[i] = 0xFF000000u | ((DWORD)S[i * 3 + 0] << 16) | ((DWORD)S[i * 3 + 1] << 8) | S[i * 3 + 2]; break;
#if ENGINE_VERSION == 227
		case TEXF_RGBA8_:	// true RGBA byte order: what the 227 engine decompresses other formats to (the device's DecompFormat)
			for (INT i = 0; i < N; i++) { P[i] = ((DWORD)S[i * 4 + 3] << 24) | ((DWORD)S[i * 4 + 0] << 16) | ((DWORD)S[i * 4 + 1] << 8) | S[i * 4 + 2]; if (S[i * 4 + 3] != 255) HasAlpha = 1; }
			break;
#endif
		case TEXF_R5G6B5:
			for (INT i = 0; i < N; i++)
			{
				_WORD v = ((const _WORD*)S)[i]; DWORD r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
				P[i] = 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
			}
			break;
		case TEXF_BC1: case TEXF_BC1_PA: case TEXF_BC2: case TEXF_BC3:
			DecodeBC(S, P, w, h, (BYTE)Info.Format);
			for (INT i = 0; i < N; i++) if ((P[i] >> 24) != 255) HasAlpha = 1;
			break;
		default:			for (INT i = 0; i < N; i++) P[i] = 0xFF808080u; break;      // BC4-BC7 and float formats: not decoded (flat grey)
	}
}

#endif
