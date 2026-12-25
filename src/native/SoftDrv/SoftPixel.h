/*=============================================================================
	SoftPixel.h: the three pixel formats of the software renderer: 32-bit 0x00RRGGBB, 16-bit 5-6-5 and 15-bit 5-5-5, and the
	conversions the original's 15/16-bit code uses (from the MMX lane colour, and back from a screen pixel).
=============================================================================*/

#pragma once
#include "SoftMmx.h"

// A colour (R, G, B bytes in the low three bytes, R lowest, as FColor) as a pixel (Draw2DLine, Draw2DPoint, Lock's clear, flat surfaces).
static inline uint32_t SoftPixel(uint32_t C, int32_t ColorBits)
{
	if (ColorBits == 15) return ((C & 0xF8) << 7) + (C >> 6 & 0x3E0) + (C >> 19 & 0x1F);
	if (ColorBits == 16) return ((C & 0xF8) << 8) + (C >> 5 & 0x7E0) + (C >> 19 & 0x1F);
	return ((C & 0xFF) << 16) + (C & 0xFF00) + (C >> 16 & 0xFF);
}

// Bytes B, G, R (as SoftMmx::Pack makes them from lanes) to a 15/16-bit pixel: the original's pand / pmaddwd / psrld sequence.
template <int Bits> static inline uint16_t SoftPack16(uint32_t C)
{
	const uint32_t B = C & 0xFF, G = C >> 8 & 0xFF, R = C >> 16 & 0xFF;
	return Bits == 15 ? (uint16_t)((B >> 3) | (G & 0xF8) << 2 | (R & 0xF8) << 7) : (uint16_t)((B >> 3) | (G & 0xFC) << 3 | (R & 0xF8) << 8);
}

// A screen pixel's channels as lanes B, G, R, 0, each 5 bits (5-6-5 green: its top 5) shifted left by Shift.
template <int Bits> static inline SoftMmx::W4 SoftScreenLanes(uint16_t S, int Shift)
{
	SoftMmx::W4 R;
	R.W[0] = (int16_t)(uint16_t)((S & 0x1F) << Shift);
	R.W[1] = (int16_t)(uint16_t)(((S >> (Bits == 15 ? 5 : 6)) & 0x1F) << Shift);
	R.W[2] = (int16_t)(uint16_t)(((S >> (Bits == 15 ? 10 : 11)) & 0x1F) << Shift);
	R.W[3] = 0;
	return R;
}

// A screen pixel as bytes B, G, R, each channel at the top of its byte (5-6-5 green keeps its 6 bits).
template <int Bits> static inline uint32_t SoftScreenBytes(uint16_t S)
{
	return Bits == 15 ? ((S & 0x1Fu) << 3 | ((S >> 5) & 0x1Fu) << 11 | ((S >> 10) & 0x1Fu) << 19)
	                  : ((S & 0x1Fu) << 3 | ((S >> 5) & 0x3Fu) << 10 | ((S >> 11) & 0x1Fu) << 19);
}
