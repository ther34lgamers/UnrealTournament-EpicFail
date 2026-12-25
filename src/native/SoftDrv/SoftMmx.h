/*=============================================================================
	SoftMmx.h: the MMX arithmetic of the original software renderer on four 16-bit lanes, in portable C++.

	Each helper keeps the instruction's name so that ported code reads against the original's assembly. Shared by the surface, mesh and
	tile code. SSE2 (x86-64) and NEON (ARM64) versions compute exactly what the portable ones do (pmulhw: the high half of the product;
	the shifts take their count in a register, as the MMX instructions do).
=============================================================================*/

#pragma once
#include <stdint.h>
#include <string.h>
#if defined(__SSE2__) && !defined(SOFTMMX_SCALAR)
#include <emmintrin.h>
#elif defined(__ARM_NEON) && !defined(SOFTMMX_SCALAR)
#include <arm_neon.h>
#endif

namespace SoftMmx
{
	inline uint32_t FloatBits(float F) { uint32_t U; memcpy(&U, &F, 4); return U; }
	inline float BitsFloat(uint32_t U) { float F; memcpy(&F, &U, 4); return F; }
	inline uint32_t Rotl(uint32_t X, uint32_t N) { N &= 31; return N ? (X << N) | (X >> (32 - N)) : X; }

	// Four 16-bit lanes. Stored as plain words; the operations use SSE2 (x86-64) or NEON (ARM64) when the compiler targets them
	// (SOFTMMX_SCALAR forces the portable code, which the tests compare against).
	struct W4 { int16_t W[4]; };
	inline W4 Load(const int16_t* P) { W4 R; memcpy(R.W, P, 8); return R; }
	inline W4 Splat(int16_t V) { W4 R = { { V, V, V, V } }; return R; }
	inline int16_t Sat16(int32_t V) { return (int16_t)(V < -32768 ? -32768 : (V > 32767 ? 32767 : V)); }

#if defined(__SSE2__) && !defined(SOFTMMX_SCALAR)
	inline __m128i In(W4 A) { return _mm_loadl_epi64((const __m128i*)A.W); }
	inline W4 Out(__m128i V) { W4 R; _mm_storel_epi64((__m128i*)R.W, V); return R; }
	inline W4 psubsw(W4 A, W4 B) { return Out(_mm_subs_epi16(In(A), In(B))); }
	inline W4 paddw(W4 A, W4 B) { return Out(_mm_add_epi16(In(A), In(B))); }
	inline W4 pmulhw(W4 A, W4 B) { return Out(_mm_mulhi_epi16(In(A), In(B))); }
	inline W4 pmullw(W4 A, W4 B) { return Out(_mm_mullo_epi16(In(A), In(B))); }
	inline W4 psllw(W4 A, int N) { return Out(_mm_sll_epi16(In(A), _mm_cvtsi32_si128(N))); }
	inline W4 psrlw(W4 A, int N) { return Out(_mm_srl_epi16(In(A), _mm_cvtsi32_si128(N))); }
	inline W4 psraw(W4 A, int N) { return Out(_mm_sra_epi16(In(A), _mm_cvtsi32_si128(N))); }
	// punpcklbw with a zero register: each byte of a pixel or texel becomes the high byte of a lane.
	inline W4 Unpack(const uint8_t* P) { int32_t V; memcpy(&V, P, 4); return Out(_mm_unpacklo_epi8(_mm_setzero_si128(), _mm_cvtsi32_si128(V))); }
	// packuswb of the four lanes.
	inline uint32_t Pack(W4 A) { return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(In(A), In(A))); }
	// paddusb of two pixels.
	inline uint32_t AddSat(uint32_t A, uint32_t B) { return (uint32_t)_mm_cvtsi128_si32(_mm_adds_epu8(_mm_cvtsi32_si128((int)A), _mm_cvtsi32_si128((int)B))); }
#elif defined(__ARM_NEON) && !defined(SOFTMMX_SCALAR)
	inline int16x4_t In(W4 A) { return vld1_s16(A.W); }
	inline W4 Out(int16x4_t V) { W4 R; vst1_s16(R.W, V); return R; }
	inline W4 psubsw(W4 A, W4 B) { return Out(vqsub_s16(In(A), In(B))); }
	inline W4 paddw(W4 A, W4 B) { return Out(vadd_s16(In(A), In(B))); }
	inline W4 pmulhw(W4 A, W4 B) { return Out(vshrn_n_s32(vmull_s16(In(A), In(B)), 16)); }
	inline W4 pmullw(W4 A, W4 B) { return Out(vmul_s16(In(A), In(B))); }
	inline W4 psllw(W4 A, int N) { return Out(vshl_s16(In(A), vdup_n_s16((int16_t)N))); }
	inline W4 psrlw(W4 A, int N) { return Out(vreinterpret_s16_u16(vshl_u16(vreinterpret_u16_s16(In(A)), vdup_n_s16((int16_t)-N)))); }
	inline W4 psraw(W4 A, int N) { return Out(vshl_s16(In(A), vdup_n_s16((int16_t)-N))); }
	inline W4 Unpack(const uint8_t* P)
	{
		uint32_t V; memcpy(&V, P, 4);
		const uint16x8_t Wide = vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(V)));
		return Out(vreinterpret_s16_u16(vshl_n_u16(vget_low_u16(Wide), 8)));
	}
	inline uint32_t Pack(W4 A) { return vget_lane_u32(vreinterpret_u32_u8(vqmovun_s16(vcombine_s16(In(A), In(A)))), 0); }
	inline uint32_t AddSat(uint32_t A, uint32_t B) { return vget_lane_u32(vreinterpret_u32_u8(vqadd_u8(vreinterpret_u8_u32(vdup_n_u32(A)), vreinterpret_u8_u32(vdup_n_u32(B)))), 0); }
#else
	inline W4 psubsw(W4 A, W4 B) { W4 R; for (int i = 0; i < 4; i++) R.W[i] = Sat16(A.W[i] - B.W[i]); return R; }
	inline W4 paddw(W4 A, W4 B) { W4 R; for (int i = 0; i < 4; i++) R.W[i] = (int16_t)(uint16_t)((uint16_t)A.W[i] + (uint16_t)B.W[i]); return R; }
	inline W4 pmulhw(W4 A, W4 B) { W4 R; for (int i = 0; i < 4; i++) R.W[i] = (int16_t)(((int32_t)A.W[i] * B.W[i]) >> 16); return R; }
	inline W4 pmullw(W4 A, W4 B) { W4 R; for (int i = 0; i < 4; i++) R.W[i] = (int16_t)(uint16_t)((uint32_t)(uint16_t)A.W[i] * (uint16_t)B.W[i]); return R; }
	inline W4 psllw(W4 A, int N) { W4 R; for (int i = 0; i < 4; i++) R.W[i] = (int16_t)(uint16_t)((uint16_t)A.W[i] << N); return R; }
	inline W4 psrlw(W4 A, int N) { W4 R; for (int i = 0; i < 4; i++) R.W[i] = (int16_t)((uint16_t)A.W[i] >> N); return R; }
	inline W4 psraw(W4 A, int N) { W4 R; for (int i = 0; i < 4; i++) R.W[i] = (int16_t)(A.W[i] >> N); return R; }
	inline W4 Unpack(const uint8_t* P) { W4 R; for (int i = 0; i < 4; i++) R.W[i] = (int16_t)(uint16_t)(P[i] << 8); return R; }
	inline uint32_t Pack(W4 A)
	{
		uint32_t R = 0;
		for (int i = 0; i < 4; i++) { int32_t V = A.W[i]; R |= (uint32_t)(V < 0 ? 0 : (V > 255 ? 255 : V)) << (8 * i); }
		return R;
	}
	inline uint32_t AddSat(uint32_t A, uint32_t B)
	{
		uint32_t R = 0;
		for (int b = 0; b < 32; b += 8) { const uint32_t V = (A >> b & 0xFF) + (B >> b & 0xFF); R |= (V > 0xFF ? 0xFFu : V) << b; }
		return R;
	}
#endif

	// The bytes of a pixel as lanes 0..255.
	inline W4 Bytes(uint32_t P) { uint8_t B[4]; memcpy(B, &P, 4); return psrlw(Unpack(B), 8); }

	// Two independent 32-bit lanes stepped with paddd: a packed texture or light map position.
	struct Lanes { uint32_t Lo, Hi; };
	inline Lanes Add(Lanes A, Lanes B) { Lanes R = { A.Lo + B.Lo, A.Hi + B.Hi }; return R; }
	inline Lanes Sub(Lanes A, Lanes B) { Lanes R = { A.Lo - B.Lo, A.Hi - B.Hi }; return R; }

	// The texel at a packed position (Hi:Lo): the high 32 bits of (Hi:Lo << 12), rotated right by Shift (32 - UBits), masked.
	inline uint32_t TexelIndex(Lanes P, uint32_t Shift, uint32_t Mask)
	{
		const uint32_t H = (P.Hi << 12) | (P.Lo >> 20);
		return (Shift ? (H >> Shift) | (H << (32 - Shift)) : H) & Mask;
	}
}
