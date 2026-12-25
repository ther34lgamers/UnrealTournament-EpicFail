#include "AXOpenGLExec.h"
#include "../AXOpenGLDrv/AXOpenGLStream.h"
#include "../common/NabGpuShare.h"
#ifndef NABGPU_RING_DEFAULT
#define NABGPU_RING_DEFAULT 2      // vertex uploads: see do_draw and NabGpuExec::vboR
#endif

#include <GLES3/gl3.h>
#include <EGL/egl.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <string>
#include <vector>

#ifdef __ANDROID__
#include <android/sharedmem.h>
#include <android/log.h>
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "NABGPU", __VA_ARGS__)
#else
#include <sys/syscall.h>
#define LOGI(...) do { fprintf(stderr, "NABGPU: "); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } while (0)
#endif

struct NabGpuExec
{
	NabGpuHeader* hdr = nullptr; unsigned char* ring = nullptr; size_t mapBytes = 0; uint64_t rpos = 0;

	// GL objects
	GLuint vao = 0, vbo = 0, nbo = 0, white = 0, sampSmooth = 0, sampPoint = 0, fbo = 0, fboColor = 0, fboDepth = 0;
	// The draw program in two variants: [0] without and [1] with 227's extensions (NAB227BUMP: its bump maps and straight alpha
	// blending). Ordinary draws use [0]: the 227 code made the one program larger for every pixel (on an Adreno 650, NAB's lobby fell
	// from the 90 Hz cap to 82 fps; 87 with the bump maps split off).
	struct Prog
	{
		GLuint p = 0;
		GLint uDepth = -1, uDebug = -1, uWin = -1, uFrameA = -1, uFrameB = -1, uKind = -1, uBlend = -1, uFlags = -1, uHas = -1, uColor = -1, uTex[6] = { -1, -1, -1, -1, -1, -1 }, uGamma = -1;
		GLint uDebugMat = -1, uMat = -1, uLightA = -1, uLightB = -1, uNumLights = -1, uTBN = -1, uTanView = -1;
		GLint uFogMode = -1, uFogParams = -1, uFogColor = -1, uClipN = -1, uClip = -1;
		// the values last given to this program's per-draw uniforms (do_draw skips unchanged ones; cv false: none known)
		bool cv = false; float cFrameA[4], cFrameB[4], cColor[4], cWin[2], cGamma; int cKind, cBlend, cFlags, cHas, cDebug, cDebugMat, cFogMode;
		GLint uPixN = -1, uPixF = -1, uPixA = -1, uPixB = -1, uPixP = -1, uPixUp = -1;      // AX: per-pixel mesh lights (NABPIX)
	} progs[16];       // bit 0: 227's extensions; 1: opaque (nothing discarded, so the GPU rejects hidden pixels before shading); 2: no materials; 3 (AX): meshes lit per pixel
	// do_draw's state cache: consecutive draws skip GL calls that would set what is already set. Every other stream command
	// invalidates it (nabgpu_exec_step), so the rest of the executor needs no bookkeeping. (Measured alone on an Adreno 650 it
	// gained nothing: The Fallen's CM11_LabRitual, a particle effect of many small draws, stayed at 21 fps with the executor's
	// thread at 100%; the per-draw buffer allocation was the cost, see the ring below.)
	struct DrawCache { bool valid = false; GLuint fbo = 0; int prog = -1, blend = -99, depthTest = -1, depthMask = -1; GLuint tex[6] = {0}, samp[6] = {0}; GLint sc[4] = {0}; } dc;
	// Vertices of draws without normals stream into one ring buffer (its own vertex array) written with glBufferSubData at
	// increasing offsets and orphaned only when full, instead of a glBufferData per draw: CM11_LabRitual's effect 21 -> 32 fps
	// on the Adreno 650, the 90 Hz scenes unchanged. glMapBufferRange (unsynchronized) per draw was far slower there (2 fps).
	// NAB_GPU_RING=0 (glBufferData per draw), 1 (mapping), 2 (the ring) for comparisons; the default is NABGPU_RING_DEFAULT (2, the ring).
	// NAB builds 0: its frames are hundreds of small draws (PDA, HUD tiles), and on the Adreno 650 each glBufferSubData into the
	// ring the GPU is still reading cost so much that NAB fell from about 60 to 10 fps (scripts/build-gpuexec.sh).
	GLuint vaoR = 0, vboR = 0; size_t ringOff = 0; static const size_t RING_BYTES = 4u << 20;
	GLuint flashProg = 0; GLint uFlashColor = -1;
	GLuint presentProg = 0; GLint uPresentGamma = -1, uPresentOrigin = -1, uPresentTex = -1;
	bool gammaAtPresent = false;                       // NABGPU_FRAMEF_GAMMA_AT_PRESENT of the current frame
	NabGpuFog fog = {};                                // the distance fog in force (mode -1: none)
	NabGpuClip clip = {};                              // the clip planes in force (227)
	int fboW = 0, fboH = 0;
	// Multisampling: draws go to msFbo (multisampled renderbuffers) and are resolved into fbo at the frame's end.
	GLuint msFbo = 0, msColor = 0, msDepth = 0; int aaSamples = 1, wantAA = 1, maxSamples = 1;
	float gamma = 1.f, aniso = 1.f, maxAniso = 0.f;
	// Depth (set_depth_mode): reversed Z (NABGPU_EXECF_REVERSED_Z: float depth near/z, GEQUAL, cleared to 0) where clip control
	// exists and the frame does not ask for NABGPU_FRAMEF_XOPENGL_DEPTH; else XOpenGLDrv's (24-bit fixed, the frame's near plane, far
	// 65336, LEQUAL, cleared to 1). NABGPU_REVZ=off: never reversed.
	typedef void (*ClipControlFn)(GLenum origin, GLenum depth); ClipControlFn clipControl = nullptr;
	bool revZ = false; float depthNear = 0.5f; GLenum depthFormat = GL_DEPTH_COMPONENT24, depthFunc = GL_LEQUAL, targetDepthFormat = 0; float clearDepth = 1.f;
	std::string shmPath; bool midFrame = false;
	std::unordered_map<uint32_t, GLuint> tex; std::unordered_map<uint32_t, uint32_t> texFlags;     // NABGPU_TEXF_* of each texture

	// Frame state
	int engW = 0, engH = 0; float scale = 1.f; int surfW = 0, surfH = 0; bool wantBars = true;
	unsigned frameDraws = 0, frameVerts = 0, kindDraws[8] = {0}, kindVerts[8] = {0}; unsigned long long totalFrames = 0; double lastStat = 0;
};

static const char* kVS = R"(#version 300 es
layout(location=0) in vec3 aPos;
layout(location=1) in vec4 aUV01;
layout(location=2) in vec4 aUV23;
layout(location=3) in vec4 aCol;
layout(location=4) in vec4 aFog;
layout(location=5) in vec4 aNrm;
invariant gl_Position;    // the same depth to the last bit in every variant: decals and second passes lie on what another one drew
uniform vec2 uWin;        // engine frame size
#if NAB227BUMP
uniform int uFlags; uniform vec3 uTanView;
out mat3 vTBN; out vec3 vTanFrag; out vec3 vTanView;   // 227 mesh bump maps: XOpenGL's per-vertex tangent frame, interpolated
#endif
uniform vec4 uFrameA;     // ProjZ, FX15, FY15, XB
uniform vec4 uFrameB;     // YB, X, Y, unused
uniform int uKind;
out vec4 vUV01; out vec4 vUV23; out vec4 vCol; out vec4 vFog; out vec3 vPos; out vec3 vNrm;    // vNrm: mesh vertex normal (DF_NORMALS; else 0, 0, 1)
#if NAB227BUMP
out vec3 vCam;            // camera-space position, for 227's clip planes (2D draws: from window position and depth; z <= 0: none)
#endif
uniform vec4 uDepth;      // reversed Z (1/0), near, and the conventional mapping's ZA, ZB (set_depth_mode)
void main()
{
	vec4 p;
	if (uKind <= 1) {                                   // camera space: sx = X*ProjZ/Z + XB + FX15, clip w = Z
		float z = aPos.z, cx = uFrameA.y + uFrameA.w, cy = uFrameA.z + uFrameB.x;
		p.x = 2.0 * aPos.x * uFrameA.x / uWin.x + (2.0 * cx / uWin.x - 1.0) * z;
		p.y = -(2.0 * aPos.y * uFrameA.x / uWin.y + (2.0 * cy / uWin.y - 1.0) * z);
		p.z = uDepth.x > 0.5 ? uDepth.y : uDepth.z * z + uDepth.w; p.w = z;     // reversed: depth near/z (1 at the near plane, no far plane)
	} else {                                            // window pixels + depth Z (<= 0: nearest)
		p.x = 2.0 * aPos.x / uWin.x - 1.0; p.y = 1.0 - 2.0 * aPos.y / uWin.y; p.w = 1.0;
		if (uDepth.x > 0.5) p.z = aPos.z <= 0.0 ? 1.0 : clamp(uDepth.y / aPos.z, 0.0, 1.0);
		else p.z = aPos.z <= 0.0 ? -1.0 : clamp(uDepth.z + uDepth.w / aPos.z, -1.0, 1.0);
	}
	gl_Position = p; vUV01 = aUV01; vUV23 = aUV23; vCol = aCol; vFog = aFog; vPos = aPos; vNrm = aNrm.xyz;
#if NAB227BUMP
	if (uKind <= 1) vCam = aPos;
	else vCam = aPos.z > 0.0 ? vec3((aPos.x - uFrameA.w - uFrameA.y) * aPos.z / uFrameA.x, (aPos.y - uFrameB.x - uFrameA.z) * aPos.z / uFrameA.x, aPos.z) : vec3(0.0);
#endif
#if NAB227BUMP
	if (uKind == 1 && (uFlags & 64) != 0)       // mat3(T, B, N), untransposed as in XOpenGL's geometry shader
	{
		vTBN = mat3(vec3(aUV01.zw, aUV23.x), aUV23.yzw, normalize(aNrm.xyz));
		vTanFrag = vTBN * aPos; vTanView = vTBN * uTanView;
	}
	else { vTBN = mat3(1.0); vTanFrag = vec3(0.0); vTanView = vec3(0.0); }
#endif
}
)";

static const char* kFS = R"(#version 300 es
precision highp float;
precision highp int;
uniform sampler2D uTex0; uniform sampler2D uTex1; uniform sampler2D uTex2; uniform sampler2D uTex3; uniform sampler2D uTex4;
uniform sampler2D uTex5;
uniform int uKind; uniform int uBlend; uniform int uFlags; uniform int uHas; uniform vec4 uColor; uniform int uDebug; uniform int uDebugMat; uniform float uGamma;
#if NAB227BUMP
uniform vec4 uFrameB;                               // .w: the alpha factor of alpha-blended draws
uniform int uFogMode; uniform vec3 uFogParams; uniform vec4 uFogColor;   // 227 distance fog (NabGpuStream.h, NabGpuFog): start, end, density
#endif
uniform vec4 uMat;                                  // reflection strength, gloss exponent, metal tint, relief strength
uniform vec4 uLightA[16]; uniform vec4 uLightB[16]; uniform int uNumLights;    // camera-space position + reach (<= 0: no range), colour + brightness
#if NABPIX
// AX: meshes lit per pixel, as XOpenGLDrvEX (src/native/XOpenGLDrvEX/EXPixelLight_GLSL.h has the formula; keep the two alike). vCol is
// the zone's ambient light; uPixA: camera-space position, 1/radius; uPixB: colour; uPixP: wrap, hemisphere, highlight, fill; uPixUp: the world's up, w indirect.
uniform int uPixN; uniform int uPixF; uniform vec4 uPixA[8]; uniform vec4 uPixB[8]; uniform vec4 uPixP; uniform vec4 uPixUp;      // uPixF: 1 two-sided, 2 227's highlight
vec3 pixelLight(vec3 P, vec3 Nv, vec3 amb)
{
	vec3 N = Nv; float nn = dot(N, N);
	if (nn > 0.01) N *= inversesqrt(nn);
	else { N = normalize(cross(dFdx(P), dFdy(P))); if (dot(N, P) > 0.0) N = -N; }
	float K = (1.0 - uPixP.w) * 2.5 / ((2.0 + uPixP.x) * (2.0 + uPixP.x) - 1.5), KF = uPixP.w * 2.5 / (52.0 * 52.0 - 1.5);
	vec3 lit = amb * (1.0 + uPixP.y * dot(N, uPixUp.xyz));
	float nearD = 1e30; vec3 nearC = vec3(0.0), reachC = vec3(0.0);      // indirect light: the colour of the lights here (EXPixelLight_GLSL.h)
	float PP = max(dot(P, P), 0.0001);
	for (int i = 0; i < 8; ++i)
	{
		if (i >= uPixN) break;
		vec3 D = uPixA[i].xyz - P; float DD = max(dot(D, D), 0.0001), d = sqrt(DD), fall = 1.0 - d * uPixA[i].w;
		if (d < nearD) { nearD = d; nearC = uPixB[i].rgb; }
		if (fall <= 0.0) continue;
		reachC += uPixB[i].rgb * fall;
		float ND = dot(N, D), c = ((uPixF & 1) != 0 ? abs(ND) : ND) / d - uPixB[i].a, A = c + 1.0 + uPixP.x;      // .a: the zone's MinLightDot (227; 469: 0)
		float V = K * max(A * A - 1.5, 0.0) + KF * ((c + 51.0) * (c + 51.0) - 1.5);
		float S = (uPixF & 2) != 0 ? dot(uPixA[i].xyz - 2.0 * dot(N, uPixA[i].xyz) * N - P, P) : dot(D - 2.0 * ND * N, P);      // 227: its own form (EXPixelLight_GLSL.h)
		if (S > 0.0) V += uPixP.z * min(S * S * 6.0 / (PP * DD), 1.0);      // the highlight at most 1 per light (EXPixelLight_GLSL.h)
		lit += uPixB[i].rgb * (fall * V);
	}
	{
		const vec3 W3 = vec3(0.299, 0.587, 0.114);
		vec3 H = dot(reachC, W3) > 0.0001 ? reachC : (dot(nearC, W3) > 0.0001 ? nearC : amb);
		float HY = dot(H, W3);
		if (HY > 0.0001 && uPixUp.w > 0.0)
		{
			vec3 tint = clamp(H / HY, 0.0, 2.0);
			float Y = dot(lit, W3), T = max(1.0 - Y / (2.0 * uPixUp.w), 0.0);
			lit += tint * (uPixUp.w * T * T);
		}
	}
	vec3 over = max(lit - vec3(0.75), vec3(0.0));      // above 0.75 eased towards 1, not cut off (EXPixelLight_GLSL.h)
	return min(lit, vec3(0.75)) + 0.25 * (vec3(1.0) - exp(-over * 4.0));
}
#endif
in vec4 vUV01; in vec4 vUV23; in vec4 vCol; in vec4 vFog; in vec3 vPos; in vec3 vNrm;
#if NAB227BUMP
in vec3 vCam; uniform int uClipN; uniform vec4 uClip[8];      // 227 clip planes (NabGpuStream.h, NabGpuClip)
uniform mat3 uTBN; uniform vec3 uTanView;           // 227 bump maps: rows T, B, N of the facet's MapCoords, and TBN . unit(camera origin)
in mat3 vTBN; in vec3 vTanFrag; in vec3 vTanView;
#endif
out vec4 o;
vec4 smp(sampler2D t, vec2 texel) { return texture(t, texel / vec2(textureSize(t, 0))); }
// XOpenGLDrv's helpers (lolengine.net) and its detail textures: up to 3 layers, each 4.223x finer, faded in near the viewer.
vec3 rgb2hsv(vec3 c)
{
	vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
	vec4 p = c.g < c.b ? vec4(c.bg, K.wz) : vec4(c.gb, K.xy);
	vec4 q = c.r < p.x ? vec4(p.xyw, c.r) : vec4(c.r, p.yzx);
	float d = q.x - min(q.w, q.y), e = 1.0e-10;
	return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}
vec3 hsv2rgb(vec3 c)
{
	vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
	vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
	return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}
vec3 detail(vec3 c)
{
	float NearZ = vPos.z / 512.0, DetailScale = 1.0;
	int layers = int(uColor.a + 0.5);
	vec2 uv = vFog.xy / vec2(textureSize(uTex5, 0));
	for (int i = 0; i < 3; ++i)
	{
		if (i >= layers) break;
		if (i > 0) { NearZ *= 4.223; DetailScale *= 4.223; }
		float bNear = clamp(0.65 - NearZ, 0.0, 1.0);
		if (bNear > 0.0)
		{
			vec4 d = texture(uTex5, uv * DetailScale);
			vec3 hsv = rgb2hsv(d.rgb); hsv.b += (d.r - 0.1);
			c *= mix(vec3(1.0), hsv2rgb(hsv), bNear);
		}
	}
	return c;
}
vec4 gammaOut(vec4 o) { return uBlend == 2 ? o : vec4(pow(max(o.rgb, vec3(0.0)), vec3(1.0 / uGamma)), o.a); }    // not on modulated draws
// Materials (BSP surfaces and meshes with a normal map), as the patched XOpenGLDrv: relief = sum w (N.L - Nflat.L) / sum w Nflat.L
// (the denominator at least half the light weight: lights grazing the surface would magnify any tilt to the clamps; SoftDrv and the patch alike)
// with w = brightness x (1 - d/R)^2; reflections = the light-weighted average Blinn-Phong lobe, later multiplied by the light map
// (meshes: by the vertex light). The tangent frame comes from screen-space derivatives (BSP polygons are planar, so it is exact;
// mesh triangles: the triangle's, turned onto the interpolated vertex normal, so the shading stays smooth across triangles);
// the normal map is DXT5nm (x in alpha, y in green, flat = 128, 130).
#if NABMAT
void material(vec3 dp1, vec3 dp2, vec2 du1, vec2 du2, bool smoothN, inout vec3 c, out vec3 spec)
{
	vec4 nm = texture(uTex4, vUV01.xy / vec2(textureSize(uTex0, 0)));     // in the DIFFUSE texture's coordinates: normal maps can be 2x its size
	vec2 xy = (vec2(nm.a, nm.g) * 255.0 - vec2(128.0, 130.0)) / 127.0;
	if (dot(xy, xy) < 0.0001) xy = vec2(0.0);
	vec3 tn = vec3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0)));
	vec3 N = normalize(cross(dp1, dp2)); if (dot(N, vPos) > 0.0) N = -N;
	vec3 q2 = cross(dp2, N), q1 = cross(N, dp1);
	vec3 T = q2 * du1.x + q1 * du2.x, B = q2 * du1.y + q1 * du2.y;
	if (smoothN && dot(vNrm, vNrm) > 0.01)                              // meshes: the vertex normal (towards the triangle's side the viewer sees)
	{
		vec3 Nv = normalize(vNrm); if (dot(Nv, N) < 0.0) Nv = -Nv;
		N = Nv; T -= N * dot(N, T); B -= N * dot(N, B);
	}
	float im = inversesqrt(max(max(dot(T, T), dot(B, B)), 1e-30));
	vec3 n = normalize(T * (im * tn.x) + B * (im * tn.y) + N * tn.z);
	vec3 V = normalize(-vPos);
	float rel = 0.0, fl = 0.0, ws = 0.0, sp = 0.0;
	for (int i = 0; i < 16; i++)
	{
		if (i >= uNumLights) break;
		vec3 Lv = uLightA[i].xyz - vPos; float d = length(Lv), R = uLightA[i].w;
		if (R > 0.0 && d >= R) continue;
		vec3 L = Lv / max(d, 0.001);
		float fall = R > 0.0 ? (1.0 - d / R) * (1.0 - d / R) : 1.0, w = uLightB[i].a * fall;
		float diff = max(dot(n, L), 0.0), f = max(dot(N, L), 0.0);
		rel += w * (diff - f); fl += w * f; ws += w;
		if (uMat.x > 0.0) sp += w * f * pow(max(dot(n, normalize(L + V)), 0.0), uMat.y) * diff;
	}
	float relief = rel / max(max(fl, 0.5 * ws), 0.0001);
	float lum = dot(c, vec3(0.299, 0.587, 0.114));
	vec3 tint = mix(vec3(1.0), c / max(max(c.r, max(c.g, c.b)), 0.05), uMat.z);
	float mask = mix(clamp(0.35 + 1.3 * lum, 0.0, 1.2), 1.0, uMat.z);
	spec = vec3(uMat.x * sp / max(fl, 0.0001)) * tint * mask;
	c *= clamp(1.0 + relief * uMat.w, 0.4, 1.6);
	if (uDebugMat == 1) c = tn * 0.5 + 0.5;                                 // NAB_GPU_DEBUG_MAT: 1 decoded normal, 2 relief multiplier (0.5 = none), 3 flat term, 4/5 raw map, 6 base normal
	else if (uDebugMat == 2) c = vec3(clamp(1.0 + relief * uMat.w, 0.4, 1.6) * 0.5);
	else if (uDebugMat == 3) c = vec3(fl / max(ws, 0.0001));
	else if (uDebugMat == 4) c = vec3(nm.a);
	else if (uDebugMat == 5) c = nm.rgb;
	else if (uDebugMat == 6) c = N * 0.5 + 0.5;                             // 6: the base normal (meshes: the vertex normal, camera space)
}
#endif
#if NAB227BUMP
// 227 bump maps, as 227's XOpenGLDrv (DrawComplex_GLSL.cpp): added to the surface colour before the light map.
// Surfaces: Nt normalised, TBN = the facet's (rows T, B, N); meshes: Nt as sampled, TBN per vertex (see the vertex shader).
vec3 bump227(vec3 c, vec3 Nt, mat3 TBN, vec3 tanFrag, vec3 tanView)
{
	vec3 viewDir = normalize(tanView - tanFrag), sum = vec3(0.0);
	for (int i = 0; i < 16; i++)
	{
		if (i >= uNumLights) break;
		vec3 Lp = uLightA[i].xyz; float R = abs(uLightA[i].w); bool sun = uLightA[i].w < 0.0;
		float dist = distance(vPos, Lp);
		if (!sun && dist > R) continue;
		float b = R / (R * R * 0.05), att = R / (dist + b * dist * dist);
		vec3 ld = normalize(TBN * Lp - tanFrag);
		vec3 amb = 0.1 * c, dif = max(dot(ld, Nt), 0.0) * c;
		float sp = pow(max(dot(Nt, normalize(ld + viewDir)), 0.0), 8.0);
		sum += (amb + dif + vec3(uMat.x) * sp * uLightB[i].rgb * uLightB[i].a) * att;
	}
	return c + clamp(sum, 0.0, 1.0);
}
#endif
void main()
{
	if (uDebug == uKind) { o = vec4(1.0, 0.0, 1.0, 1.0); return; }
	vec3 dp1 = dFdx(vPos), dp2 = dFdy(vPos); vec2 du1 = dFdx(vUV01.xy), du2 = dFdy(vUV01.xy);     // before any discard
#if NAB227BUMP && !NABOPAQUE
	for (int i = 0; i < 8; i++)                                         // 227 clip planes: what lies behind one is not drawn
	{
		if (i >= uClipN) break;
		if (vCam.z > 0.0 && dot(uClip[i].xyz, vCam) - uClip[i].w < 0.0) discard;
	}
#endif
	if (uKind >= 3) { o = gammaOut(vec4(uColor.rgb, 1.0)); return; }     // lines, solid points
	vec4 t = smp(uTex0, vUV01.xy);
	float a = t.a;
#if !NABOPAQUE
#if NAB227BUMP
	if (uBlend == 4)                                                    // straight alpha blending (227), as XOpenGL's ApplyPolyFlags
	{
		a *= uFrameB.w; if (uKind == 1) a *= vCol.a;
		if ((uFlags & 32) != 0) { if (a < 0.5) discard; t.rgb /= a; } else if (a < 0.01) discard;
	}
	else
#endif
	if ((uFlags & 32) != 0 && t.a < 0.5) discard;
#endif
	vec3 c = t.rgb;
	if (uKind == 0) {                                                    // BSP surface: diffuse * macro (* relief) * lightmap (+ reflections x lightmap) + fog map
		if ((uHas & 16) != 0) c = detail(c);
		if ((uHas & 2) != 0) c *= smp(uTex2, vUV23.xy).rgb * 2.0;
		vec3 spec = vec3(0.0);
#if NABMAT
		if ((uHas & 8) != 0) material(dp1, dp2, du1, du2, false, c, spec);
#endif
#if NAB227BUMP
		if ((uHas & 32) != 0) c = bump227(c, normalize(texture(uTex4, vUV01.xy / vec2(textureSize(uTex0, 0))).rgb * 2.0 - 1.0), uTBN, uTBN * vPos, uTanView);
#endif
		if ((uHas & 1) != 0 && !(uDebugMat > 0 && (uHas & 8) != 0)) { vec3 lm = smp(uTex1, vUV01.zw).rgb * (510.0 / 127.0); c = c * lm + spec * lm; }
		if ((uHas & 4) != 0) c += smp(uTex3, vUV23.zw).rgb * 2.0;
	} else if (uKind == 1) {                                             // mesh: (relief) * vertex light (+ reflections x vertex light), then fog
		vec3 spec = vec3(0.0);
#if NABMAT
		if ((uHas & 8) != 0) material(dp1, dp2, du1, du2, true, c, spec);
#endif
		vec3 light = vCol.rgb;
#if NABPIX
		if ((uFlags & 256) != 0) light = pixelLight(vPos, vNrm, vCol.rgb);
#endif
		if ((uFlags & 16) == 0 && !(uDebugMat > 0 && (uHas & 8) != 0)) c = c * light + spec * light;
		if ((uFlags & 4) != 0) c = c * (1.0 - vFog.w) + vFog.rgb;
#if NAB227BUMP
		if ((uHas & 32) != 0) c = bump227(c, texture(uTex4, vUV01.xy / vec2(textureSize(uTex0, 0))).rgb * 2.0 - 1.0, vTBN, vTanFrag, vTanView);
#endif
	} else {                                                             // tile
		c *= uColor.rgb;
	}
	vec4 res = vec4(c, a);
#if NAB227BUMP
	if (uFogMode >= 0 && uKind <= 1)                                    // 227 distance fog, as XOpenGL's getFogFactor
	{
		float d = abs(vPos.z), f = 1.0;
		if (uFogMode == 0) f = (uFogParams.y - d) / (uFogParams.y - uFogParams.x);
		else if (uFogMode == 1) f = exp(-uFogParams.z * d);
		else if (uFogMode == 2) f = exp(-pow(uFogParams.z * d, 2.0));
		vec4 m = uBlend == 2 ? vec4(0.5, 0.5, 0.5, 0.0) : (uBlend == 1 ? vec4(0.0) : uFogColor);
		if (uFogColor.a < 0.0) m = uBlend == 2 ? res : (uBlend == 4 ? vec4(0.0, 0.0, 0.0, res.a) : (uBlend == 1 ? vec4(0.0) : vec4(uFogColor.rgb, 1.0)));     // 469's zones (NabDistFog.h): modulated none, blended to black
		res = mix(res, m, 1.0 - clamp(f, 0.0, 1.0));
	}
#endif
	o = gammaOut(res);
}
)";

static const char* kFlashFS = R"(#version 300 es
precision highp float;
uniform vec4 uFlashColor; out vec4 o;
void main() { o = vec4(uFlashColor.rgb, 1.0); }
)";
static const char* kFlashVS = R"(#version 300 es
void main() { vec2 p = vec2((gl_VertexID & 1) != 0 ? 1.0 : -1.0, (gl_VertexID & 2) != 0 ? 1.0 : -1.0); gl_Position = vec4(p, 0.0, 1.0); }
)";

// Presenting with gamma (NABGPU_FRAMEF_GAMMA_AT_PRESENT, XOpenGLDrv 227's post-process): the target 1:1 onto the screen, pow(c, 1/gamma).
static const char* kPresentFS = R"(#version 300 es
precision highp float;
uniform sampler2D uTex; uniform float uGamma; uniform ivec2 uOrigin; out vec4 o;
void main() { vec3 c = texelFetch(uTex, ivec2(gl_FragCoord.xy) - uOrigin, 0).rgb; o = vec4(pow(max(c, vec3(0.0)), vec3(1.0 / uGamma)), 1.0); }
)";

// The source with "#define NAB227BUMP <v>" after its #version line.
static std::string variant(const char* src, int v)
{
	std::string s = src; const size_t nl = s.find('\n');
	return s.substr(0, nl + 1) + "#define NAB227BUMP " + std::to_string(v & 1) + "\n#define NABOPAQUE " + std::to_string((v >> 1) & 1) + "\n#define NABMAT " + std::to_string(((v >> 2) & 1) ^ 1) + "\n#define NABPIX " + std::to_string((v >> 3) & 1) + "\n" +  s.substr(nl + 1);
}

// Reversed Z needs clip control (depth 0..1 in clip space: GL_EXT_clip_control on GLES, core in desktop GL 4.5); without it the
// mapping to -1..1 and back throws away the float's precision near 0.
static void find_clip_control(NabGpuExec* ex)
{
	const char* off = getenv("NABGPU_REVZ"); const char* e = (const char*)glGetString(GL_EXTENSIONS);
	ex->clipControl = nullptr; ex->revZ = false; ex->targetDepthFormat = 0;
	if (!(off && !strcmp(off, "off")) && e && strstr(e, "GL_EXT_clip_control")) ex->clipControl = (NabGpuExec::ClipControlFn)eglGetProcAddress("glClipControlEXT");
}
static void ensure_target(NabGpuExec* ex);
// The depth mode for a frame: reversed Z when possible and wanted, else XOpenGLDrv's with the given near plane. A change takes
// effect for the frame that asks for it (the depth buffer is made again when its format changes).
static void set_depth_mode(NabGpuExec* ex, bool wantRev, float xoNear)
{
	const bool rev = wantRev && ex->clipControl != nullptr; const float nearZ = rev ? 0.1f : (xoNear > 0.f ? xoNear : 0.5f);
	if (ex->targetDepthFormat && rev == ex->revZ && nearZ == ex->depthNear) return;
	if (ex->clipControl) { ex->clipControl(0x8CA1 /* GL_LOWER_LEFT */, rev ? 0x935F /* GL_ZERO_TO_ONE */ : 0x935E /* GL_NEGATIVE_ONE_TO_ONE */); }
	ex->revZ = rev; ex->depthNear = nearZ;
	ex->depthFormat = rev ? GL_DEPTH_COMPONENT32F : GL_DEPTH_COMPONENT24; ex->depthFunc = rev ? GL_GEQUAL : GL_LEQUAL; ex->clearDepth = rev ? 0.f : 1.f;
	const float F = 65336.f, za = (F + nearZ) / (F - nearZ), zb = -2.f * F * nearZ / (F - nearZ);
	for (NabGpuExec::Prog& P : ex->progs) { glUseProgram(P.p); glUniform4f(P.uDepth, rev ? 1.f : 0.f, nearZ, za, zb); }
	ex->dc.valid = false; glClearDepthf(ex->clearDepth);
	if (ex->fbo && ex->targetDepthFormat != ex->depthFormat) { ex->fboW = 0; ensure_target(ex); }
	ex->targetDepthFormat = ex->depthFormat;
	ex->hdr->exec_depth_near = nearZ;
	__atomic_store_n(&ex->hdr->exec_flags, rev ? (uint32_t)NABGPU_EXECF_REVERSED_Z : 0u, __ATOMIC_RELEASE);
	LOGI("depth: %s", rev ? "reversed Z, 32-bit float, near 0.1, no far plane" : (nearZ == 1.f ? "XOpenGLDrv's: 24-bit, near 1, far 65336" : "XOpenGLDrv's: 24-bit, near 0.5, far 65336"));
}

static GLuint compile(GLenum type, const char* src)
{
	GLuint s = glCreateShader(type); glShaderSource(s, 1, &src, nullptr); glCompileShader(s);
	GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { char log[2048]; glGetShaderInfoLog(s, sizeof log, nullptr, log); LOGI("shader compile failed: %s", log); glDeleteShader(s); return 0; }
	return s;
}
static GLuint make_program(const char* vs, const char* fs)
{
	GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs); if (!v || !f) return 0;
	GLuint p = glCreateProgram(); glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p); glDeleteShader(v); glDeleteShader(f);
	GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) { char log[2048]; glGetProgramInfoLog(p, sizeof log, nullptr, log); LOGI("program link failed: %s", log); return 0; }
	return p;
}

// The stream's memory (NabGpuShare.h): one region per process, created by the first executor and kept for the life of the process, so that
// the engine and every later executor (the app's screen comes and goes) find the same stream. Served to the engine on a socket.
static std::mutex g_shareLock; static int g_shareFd = -1; static unsigned char* g_shareMap = nullptr; static std::string g_sharePath;

static int make_region(size_t bytes)
{
#ifdef __ANDROID__
	return ASharedMemory_create("nabgpu-stream", bytes);
#else
	const int fd = (int)syscall(SYS_memfd_create, "nabgpu-stream", 1u /* MFD_CLOEXEC */);
	if (fd >= 0 && ftruncate(fd, (off_t)bytes) != 0) { close(fd); return -1; }
	return fd;
#endif
}

static void serve(int listener, int fd, uint64_t bytes)
{
	for (;;)
	{
		const int c = accept(listener, nullptr, nullptr);
		if (c < 0) { if (errno == EINTR || errno == ECONNABORTED) continue; LOGI("stream socket: accept failed (%s), no longer serving", strerror(errno)); return; }
		if (!nabgpu_share_send(c, fd, bytes)) LOGI("stream socket: could not hand over the stream (%s)", strerror(errno));
		else LOGI("stream handed to the engine");
		close(c);
	}
}

static unsigned char* shared_stream(const char* path, size_t bytes)
{
	std::lock_guard<std::mutex> lock(g_shareLock);
	if (g_shareMap) { if (g_sharePath != path) LOGI("the stream is served for %s; %s ignored", g_sharePath.c_str(), path); return g_shareMap; }
	const int fd = make_region(bytes);
	if (fd < 0) { LOGI("cannot create the stream's memory (%zu bytes): %s", bytes, strerror(errno)); return nullptr; }
	void* m = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED) { LOGI("cannot map the stream's memory: %s", strerror(errno)); close(fd); return nullptr; }
	NabGpuHeader* h = (NabGpuHeader*)m;                                    // valid before the engine can see it
	h->version = NABGPU_VERSION; h->capacity = NABGPU_RING_BYTES; __atomic_store_n(&h->magic, NABGPU_MAGIC, __ATOMIC_RELEASE);
	struct sockaddr_un a; const socklen_t len = nabgpu_share_addr(path, &a);
	if (a.sun_path[0]) unlink(a.sun_path);                                 // a previous run's socket
	const int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (s < 0 || bind(s, (struct sockaddr*)&a, len) != 0 || listen(s, 8) != 0)
	{
		LOGI("cannot serve the stream on %s%s: %s", a.sun_path[0] ? "" : "@", a.sun_path[0] ? a.sun_path : a.sun_path + 1, strerror(errno));
		if (s >= 0) close(s); munmap(m, bytes); close(fd); return nullptr;
	}
	g_shareFd = fd; g_shareMap = (unsigned char*)m; g_sharePath = path;
	std::thread(serve, s, fd, (uint64_t)bytes).detach();
	LOGI("stream in memory (%zu MB), served on %s%s", bytes >> 20, a.sun_path[0] ? "" : "@", a.sun_path[0] ? a.sun_path : a.sun_path + 1);
	return g_shareMap;
}

int nabgpu_stream_frame_size(int* w, int* h)
{
	std::lock_guard<std::mutex> lock(g_shareLock);
	if (!g_shareMap) return 0;
	const NabGpuHeader* hd = (const NabGpuHeader*)g_shareMap; *w = (int)hd->width; *h = (int)hd->height;
	return *w > 0 && *h > 0;
}

NabGpuExec* nabgpu_exec_create(const char* shm_path)
{
	NabGpuExec* ex = new NabGpuExec(); ex->fog.mode = -1;
	ex->mapBytes = NABGPU_HEADER + (size_t)NABGPU_RING_BYTES;
	unsigned char* m = shared_stream(shm_path, ex->mapBytes);
	if (!m) { delete ex; return nullptr; }
	ex->hdr = (NabGpuHeader*)m; ex->ring = m + NABGPU_HEADER; ex->shmPath = shm_path;
	ex->rpos = __atomic_load_n(&ex->hdr->wpos, __ATOMIC_ACQUIRE);                         // skip anything stale
	__atomic_store_n(&ex->hdr->rpos, ex->rpos, __ATOMIC_RELEASE);
	ex->hdr->frames_presented = ex->hdr->frames_submitted;
	__atomic_add_fetch(&ex->hdr->exec_epoch, 1, __ATOMIC_RELEASE);
	return ex;
}

int nabgpu_exec_init_gl(NabGpuExec* ex)
{
	LOGI("compiling the shaders");
	find_clip_control(ex);
	for (int v = 0; v < 16; v++) ex->progs[v].p = make_program(variant(kVS, v).c_str(), variant(kFS, v).c_str());
	ex->flashProg = make_program(kFlashVS, kFlashFS); ex->presentProg = make_program(kFlashVS, kPresentFS);
	for (NabGpuExec::Prog& Pr : ex->progs) if (!Pr.p) return 0;
	if (!ex->flashProg || !ex->presentProg) return 0;
	ex->uPresentGamma = glGetUniformLocation(ex->presentProg, "uGamma"); ex->uPresentOrigin = glGetUniformLocation(ex->presentProg, "uOrigin"); ex->uPresentTex = glGetUniformLocation(ex->presentProg, "uTex");
	LOGI("shaders compiled");
	for (NabGpuExec::Prog& P : ex->progs)
	{
		const GLuint p = P.p;
		P.uDepth = glGetUniformLocation(p, "uDepth"); P.uWin = glGetUniformLocation(p, "uWin"); P.uFrameA = glGetUniformLocation(p, "uFrameA"); P.uFrameB = glGetUniformLocation(p, "uFrameB");
		P.uKind = glGetUniformLocation(p, "uKind"); P.uBlend = glGetUniformLocation(p, "uBlend"); P.uFlags = glGetUniformLocation(p, "uFlags");
		P.uHas = glGetUniformLocation(p, "uHas"); P.uDebug = glGetUniformLocation(p, "uDebug"); P.uColor = glGetUniformLocation(p, "uColor");
		for (int i = 0; i < 6; i++) { char n[16]; snprintf(n, sizeof n, "uTex%d", i); P.uTex[i] = glGetUniformLocation(p, n); }
		P.uGamma = glGetUniformLocation(p, "uGamma");
		P.uDebugMat = glGetUniformLocation(p, "uDebugMat"); P.uMat = glGetUniformLocation(p, "uMat"); P.uLightA = glGetUniformLocation(p, "uLightA"); P.uLightB = glGetUniformLocation(p, "uLightB"); P.uNumLights = glGetUniformLocation(p, "uNumLights");
		P.uPixN = glGetUniformLocation(p, "uPixN"); P.uPixF = glGetUniformLocation(p, "uPixF"); P.uPixA = glGetUniformLocation(p, "uPixA"); P.uPixB = glGetUniformLocation(p, "uPixB"); P.uPixP = glGetUniformLocation(p, "uPixP"); P.uPixUp = glGetUniformLocation(p, "uPixUp");
		P.uTBN = glGetUniformLocation(p, "uTBN"); P.uTanView = glGetUniformLocation(p, "uTanView");
		P.uClipN = glGetUniformLocation(p, "uClipN"); P.uClip = glGetUniformLocation(p, "uClip");
		P.uFogMode = glGetUniformLocation(p, "uFogMode"); P.uFogParams = glGetUniformLocation(p, "uFogParams"); P.uFogColor = glGetUniformLocation(p, "uFogColor");
	}
	ex->uFlashColor = glGetUniformLocation(ex->flashProg, "uFlashColor");
	glGenVertexArrays(1, &ex->vao); glGenBuffers(1, &ex->vbo); glBindVertexArray(ex->vao); glBindBuffer(GL_ARRAY_BUFFER, ex->vbo);
	const GLsizei stride = sizeof(NabGpuVertex);
	glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void*)0);
	glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, (void*)12);
	glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, (void*)28);
	glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, (void*)44);
	glEnableVertexAttribArray(4); glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride, (void*)60);
	glGenBuffers(1, &ex->nbo); glDisableVertexAttribArray(5); glVertexAttrib4f(5, 0.f, 0.f, 1.f, 0.f);   // normals: only for mesh draws that carry them (DF_NORMALS, BUMP227; do_draw)
	glGenVertexArrays(1, &ex->vaoR); glGenBuffers(1, &ex->vboR); glBindVertexArray(ex->vaoR); glBindBuffer(GL_ARRAY_BUFFER, ex->vboR);   // the ring (do_draw)
	glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)NabGpuExec::RING_BYTES, nullptr, GL_STREAM_DRAW); ex->ringOff = 0;
	glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void*)0);
	glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, (void*)12);
	glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, (void*)28);
	glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, (void*)44);
	glEnableVertexAttribArray(4); glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride, (void*)60);
	glDisableVertexAttribArray(5);
	glBindVertexArray(ex->vao); glBindBuffer(GL_ARRAY_BUFFER, ex->vbo);
	glGenTextures(1, &ex->white); glBindTexture(GL_TEXTURE_2D, ex->white); const unsigned char w4[4] = { 255, 255, 255, 255 };
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, w4);
	glGenSamplers(1, &ex->sampSmooth); glSamplerParameteri(ex->sampSmooth, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); glSamplerParameteri(ex->sampSmooth, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glSamplerParameteri(ex->sampSmooth, GL_TEXTURE_WRAP_S, GL_REPEAT); glSamplerParameteri(ex->sampSmooth, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glGenSamplers(1, &ex->sampPoint); glSamplerParameteri(ex->sampPoint, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glSamplerParameteri(ex->sampPoint, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glSamplerParameteri(ex->sampPoint, GL_TEXTURE_WRAP_S, GL_REPEAT); glSamplerParameteri(ex->sampPoint, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glGetIntegerv(GL_MAX_SAMPLES, &ex->maxSamples); if (ex->maxSamples < 1) ex->maxSamples = 1;
	{ const char* e = (const char*)glGetString(GL_EXTENSIONS); if (e && strstr(e, "GL_EXT_texture_filter_anisotropic")) glGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */, &ex->maxAniso); }
	LOGI("GL ready: %s / %s (max %d samples, anisotropy %.0f)", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION), ex->maxSamples, ex->maxAniso);
	set_depth_mode(ex, true, 0.5f);
	return 1;
}

static void clear_textures(NabGpuExec* ex) { for (auto& kv : ex->tex) glDeleteTextures(1, &kv.second); ex->tex.clear(); ex->texFlags.clear(); }

// (Re)create the offscreen target: the largest rectangle with the engine's aspect ratio that fits the surface.
static void ensure_target(NabGpuExec* ex)
{
	if (ex->engW <= 0 || ex->engH <= 0 || ex->surfW <= 0 || ex->surfH <= 0) return;
	float s = (float)ex->surfW / ex->engW; const float s2 = (float)ex->surfH / ex->engH; if (s2 < s) s = s2;
	int w = (int)(ex->engW * s + 0.5f), h = (int)(ex->engH * s + 0.5f); if (w < 1) w = 1; if (h < 1) h = 1;
	int samples = ex->wantAA > ex->maxSamples ? ex->maxSamples : ex->wantAA; if (samples < 1) samples = 1;
	if (ex->fbo && w == ex->fboW && h == ex->fboH && samples == ex->aaSamples) { ex->scale = (float)w / ex->engW; return; }
	if (ex->fbo) { glDeleteFramebuffers(1, &ex->fbo); glDeleteTextures(1, &ex->fboColor); glDeleteRenderbuffers(1, &ex->fboDepth); ex->fbo = 0; }
	if (ex->msFbo) { glDeleteFramebuffers(1, &ex->msFbo); glDeleteRenderbuffers(1, &ex->msColor); glDeleteRenderbuffers(1, &ex->msDepth); ex->msFbo = 0; }
	ex->aaSamples = samples;
	if (samples > 1)
	{
		glGenRenderbuffers(1, &ex->msColor); glBindRenderbuffer(GL_RENDERBUFFER, ex->msColor); glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, w, h);
		glGenRenderbuffers(1, &ex->msDepth); glBindRenderbuffer(GL_RENDERBUFFER, ex->msDepth); glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, ex->depthFormat, w, h);
		glGenFramebuffers(1, &ex->msFbo); glBindFramebuffer(GL_FRAMEBUFFER, ex->msFbo);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, ex->msColor); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, ex->msDepth);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { LOGI("multisampled target incomplete: no AA"); glDeleteFramebuffers(1, &ex->msFbo); ex->msFbo = 0; ex->aaSamples = 1; }
		else { glDisable(GL_SCISSOR_TEST); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); }
	}
	glGenTextures(1, &ex->fboColor); glBindTexture(GL_TEXTURE_2D, ex->fboColor); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glGenRenderbuffers(1, &ex->fboDepth); glBindRenderbuffer(GL_RENDERBUFFER, ex->fboDepth); glRenderbufferStorage(GL_RENDERBUFFER, ex->depthFormat, w, h);
	glGenFramebuffers(1, &ex->fbo); glBindFramebuffer(GL_FRAMEBUFFER, ex->fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ex->fboColor, 0); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, ex->fboDepth);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) LOGI("offscreen target incomplete (%dx%d)", w, h);
	ex->fboW = w; ex->fboH = h; ex->scale = (float)w / ex->engW;
	glDisable(GL_SCISSOR_TEST); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	LOGI("offscreen target %dx%d for the %dx%d frame, %d samples", w, h, ex->engW, ex->engH, ex->aaSamples);
}

// The framebuffer draws go to (multisampled or not), and the resolve of a multisampled frame into fbo.
static GLuint draw_fbo(NabGpuExec* ex) { return ex->msFbo ? ex->msFbo : ex->fbo; }
static void resolve(NabGpuExec* ex)
{
	if (!ex->msFbo) return;
	glBindFramebuffer(GL_READ_FRAMEBUFFER, ex->msFbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ex->fbo); glDisable(GL_SCISSOR_TEST);
	glBlitFramebuffer(0, 0, ex->fboW, ex->fboH, 0, 0, ex->fboW, ex->fboH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

// A screenshot request (NabGpuStream.h): the last complete frame (fbo, resolved) to <stream>.shot, rows top to bottom.
static void serve_shot(NabGpuExec* ex)
{
	const uint32_t req = __atomic_load_n(&ex->hdr->shot_request, __ATOMIC_ACQUIRE);
	if (req == ex->hdr->shot_done || !ex->fbo || ex->midFrame) return;
	const int w = ex->fboW, h = ex->fboH; std::vector<unsigned char> px((size_t)w * h * 4), out((size_t)w * h * 4);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, ex->fbo); glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
	for (int y = 0; y < h; y++) memcpy(&out[(size_t)y * w * 4], &px[(size_t)(h - 1 - y) * w * 4], (size_t)w * 4);
	const std::string path = ex->shmPath + ".shot";
	if (FILE* f = fopen(path.c_str(), "wb")) { fwrite(out.data(), 1, out.size(), f); fclose(f); }
	ex->hdr->shot_w = w; ex->hdr->shot_h = h; __atomic_store_n(&ex->hdr->shot_done, req, __ATOMIC_RELEASE);
	LOGI("screenshot %dx%d", w, h);
}

static void set_blend(int blend)
{
	switch (blend)
	{
		case NABGPU_BLEND_TRANSLUCENT: glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR); break;        // out = src + dst * (1 - src)
		case NABGPU_BLEND_MODULATED:   glEnable(GL_BLEND); glBlendFunc(GL_DST_COLOR, GL_SRC_COLOR); break;              // out = 2 * src * dst
		case NABGPU_BLEND_HIGHLIGHTED: glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); break;          // premultiplied alpha
		case NABGPU_BLEND_ALPHA:       glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); break;    // straight alpha (227)
		default: glDisable(GL_BLEND); break;
	}
}

static void do_draw(NabGpuExec* ex, const NabGpuDraw* d)
{
	if (!ex->fbo || d->nverts == 0) return;
	static const bool dump = getenv("NAB_GPU_DUMP") != nullptr;
	if (dump && ex->totalFrames % 240 == 0 && d->kind == 0 && (d->tex[4] || d->tex[5])) LOGI("surface draw: normal map %u, detail %u (%.0f layers), %u lights", d->tex[4], d->tex[5], d->color[3], d->nlights);
	bool bigTile = false;                                                  // NAB_GPU_DUMP: also tiles that cover most of the frame (a few times a second)
	if (dump && d->kind == NABGPU_KIND_TILE && ex->totalFrames % 20 == 0)
	{
		const NabGpuVertex* v = (const NabGpuVertex*)(d + 1); float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
		for (unsigned i = 0; i < d->nverts; i++) { x0 = fminf(x0, v[i].pos[0]); x1 = fmaxf(x1, v[i].pos[0]); y0 = fminf(y0, v[i].pos[1]); y1 = fmaxf(y1, v[i].pos[1]); }
		bigTile = x1 - x0 >= d->frame[5] * 0.9f && y1 - y0 >= d->frame[6] * 0.9f;
		if (bigTile) LOGI("frame %llu: full-frame tile %.0f,%.0f-%.0f,%.0f blend %u flags 0x%x tex %u uv %.1f,%.1f-%.1f,%.1f color %.2f,%.2f,%.2f,%.2f", ex->totalFrames, x0, y0, x1, y1, d->blend, d->flags, d->tex[0],
			v[0].uv[0], v[0].uv[1], v[d->nverts - 1].uv[0], v[d->nverts - 1].uv[1], d->color[0], d->color[1], d->color[2], d->color[3]);
		bigTile = false;
	}
	if (dump && (bigTile || (ex->totalFrames % 240 == 0 && d->kind != 0)))
	{
		const NabGpuVertex* v = (const NabGpuVertex*)(d + 1);
		LOGI("draw kind %u blend %u flags 0x%x n %u tex %u/%u/%u/%u frame ProjZ %.1f FX15 %.1f FY15 %.1f XB %.0f YB %.0f X %.0f Y %.0f color %.2f,%.2f,%.2f | v0 pos %.2f,%.2f,%.2f uv %.2f,%.2f col %.2f,%.2f,%.2f",
			d->kind, d->blend, d->flags, d->nverts, d->tex[0], d->tex[1], d->tex[2], d->tex[3], d->frame[0], d->frame[1], d->frame[2], d->frame[3], d->frame[4], d->frame[5], d->frame[6], d->color[0], d->color[1], d->color[2],
			v[0].pos[0], v[0].pos[1], v[0].pos[2], v[0].uv[0], v[0].uv[1], v[0].col[0], v[0].col[1], v[0].col[2]);
	}
	NabGpuExec::DrawCache& C = ex->dc;
	if (!C.valid)                                                        // after any other command: everything is set again below
	{
		C.valid = true; C.fbo = 0; C.prog = -1; C.blend = -99; C.depthTest = C.depthMask = -1;
		for (int i = 0; i < 6; i++) C.tex[i] = C.samp[i] = 0xFFFFFFFFu;
		C.sc[0] = C.sc[1] = C.sc[2] = C.sc[3] = -1;
		glEnable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE);
	}
	const GLuint fb = draw_fbo(ex);
	if (C.fbo != fb) { C.fbo = fb; glBindFramebuffer(GL_FRAMEBUFFER, fb); glViewport(0, 0, ex->fboW, ex->fboH); }
	const float s = ex->scale;
	{
		const GLint sc[4] = { (GLint)(d->frame[3] * s + 0.5f), (GLint)((ex->engH - (d->frame[4] + d->frame[6])) * s + 0.5f), (GLint)(d->frame[5] * s + 0.5f), (GLint)(d->frame[6] * s + 0.5f) };
		if (memcmp(sc, C.sc, sizeof sc)) { memcpy(C.sc, sc, sizeof sc); glScissor(sc[0], sc[1], sc[2], sc[3]); }
	}
	const bool anyBump = (d->kind == NABGPU_KIND_SURFACE || d->kind == NABGPU_KIND_MESH) && d->tex[4] && d->nlights && ex->tex.count(d->tex[4]);
	const bool bump227 = anyBump && (d->flags & NABGPU_DF_BUMP227);
	const bool bump = anyBump && !bump227 && (d->kind == NABGPU_KIND_SURFACE || (d->flags & NABGPU_DF_NORMALS));     // materials (meshes: with their normals)
	const bool fog = ex->fog.mode >= 0 && d->kind <= NABGPU_KIND_MESH;
	const bool clipped = ex->clip.n > 0;
	const bool opaque = d->blend == NABGPU_BLEND_OPAQUE && d->kind <= NABGPU_KIND_MESH && !(d->flags & NABGPU_DF_MASKED) && !clipped;
	static const bool oneProg = getenv("NAB_GPU_ONE_PROGRAM") != nullptr;             // the two programs until 2026-12-01 (comparisons)
	const bool pix = d->kind == NABGPU_KIND_MESH && (d->flags & NABGPU_DF_PIXELLIT) && (d->flags & NABGPU_DF_NORMALS);      // AX
	const int pi = ((bump227 || fog || clipped || d->blend == NABGPU_BLEND_ALPHA) ? 1 : 0) | (oneProg ? 0 : (opaque ? 2 : 0) | (bump ? 0 : 4)) | (pix ? 8 : 0);
	NabGpuExec::Prog& P = ex->progs[pi];
	if (C.prog != pi) { C.prog = pi; glUseProgram(P.p); }                  // (uniforms below go to this program)
	if (!P.cv)                                                           // first draw with this program since the cache was cleared
	{
		P.cv = true; P.cKind = P.cBlend = P.cFlags = P.cHas = P.cDebug = P.cDebugMat = P.cFogMode = -12345; P.cGamma = -1.f;
		P.cWin[0] = P.cWin[1] = -1.f; for (int i = 0; i < 4; i++) P.cFrameA[i] = P.cFrameB[i] = P.cColor[i] = -12345.f;
		for (int i = 0; i < 6; i++) glUniform1i(P.uTex[i], i);
		if (P.uClipN >= 0)                                               // clip planes and fog change only between draws (other commands)
		{
			const int n = (int)(ex->clip.n < NABGPU_MAX_CLIP ? ex->clip.n : NABGPU_MAX_CLIP);
			glUniform1i(P.uClipN, n); if (n) glUniform4fv(P.uClip, n, &ex->clip.planes[0][0]);
		}
		if (P.uFogMode >= 0 && ex->fog.mode >= 0) { glUniform3f(P.uFogParams, ex->fog.start, ex->fog.end, ex->fog.density); glUniform4fv(P.uFogColor, 1, ex->fog.color); }
	}
	if (P.uFogMode >= 0) { const int fm = fog ? ex->fog.mode : -1; if (fm != P.cFogMode) { P.cFogMode = fm; glUniform1i(P.uFogMode, fm); } }
	if (P.cWin[0] != (float)ex->engW || P.cWin[1] != (float)ex->engH) { P.cWin[0] = (float)ex->engW; P.cWin[1] = (float)ex->engH; glUniform2f(P.uWin, P.cWin[0], P.cWin[1]); }
	if (memcmp(P.cFrameA, d->frame, 16)) { memcpy(P.cFrameA, d->frame, 16); glUniform4f(P.uFrameA, d->frame[0], d->frame[1], d->frame[2], d->frame[3]); }
	if (memcmp(P.cFrameB, d->frame + 4, 16)) { memcpy(P.cFrameB, d->frame + 4, 16); glUniform4f(P.uFrameB, d->frame[4], d->frame[5], d->frame[6], d->frame[7]); }
	{ static const char* dk = getenv("NAB_GPU_DEBUG_KIND"); const int v = dk ? atoi(dk) : -1; if (v != P.cDebug) { P.cDebug = v; glUniform1i(P.uDebug, v); } }
	{ static const char* dm = getenv("NAB_GPU_DEBUG_MAT"); const int v = dm ? atoi(dm) : 0; if (v != P.cDebugMat) { P.cDebugMat = v; glUniform1i(P.uDebugMat, v); } }
	if ((int)d->kind != P.cKind) { P.cKind = (int)d->kind; glUniform1i(P.uKind, P.cKind); }
	if ((int)d->blend != P.cBlend) { P.cBlend = (int)d->blend; glUniform1i(P.uBlend, P.cBlend); }
	if ((int)d->flags != P.cFlags) { P.cFlags = (int)d->flags; glUniform1i(P.uFlags, P.cFlags); }
	const bool det = d->kind == NABGPU_KIND_SURFACE && d->tex[5] && d->color[3] >= 1.f && ex->tex.count(d->tex[5]);
	const int has = (d->tex[1] ? 1 : 0) | (d->tex[2] ? 2 : 0) | (d->tex[3] ? 4 : 0) | (bump ? 8 : 0) | (det ? 16 : 0) | (bump227 ? 32 : 0);
	if (has != P.cHas) { P.cHas = has; glUniform1i(P.uHas, has); }
	if (memcmp(P.cColor, d->color, 16)) { memcpy(P.cColor, d->color, 16); glUniform4fv(P.uColor, 1, d->color); }
	{ const float g = ex->gammaAtPresent ? 1.f : ex->gamma; if (g != P.cGamma) { P.cGamma = g; glUniform1f(P.uGamma, g); } }
	if (bump227)
	{
		// rows T, B, N (GLSL matrices are column-major, so transpose on upload)
		glUniformMatrix3fv(P.uTBN, 1, GL_TRUE, d->tbn); glUniform3f(P.uTanView, d->tbn[9], d->tbn[10], d->tbn[11]);
	}
	if (pix)
	{
		float a[NABGPU_MAX_PIX * 4], b[NABGPU_MAX_PIX * 4]; const int n = (int)(d->npix < NABGPU_MAX_PIX ? d->npix : NABGPU_MAX_PIX);
		for (int i = 0; i < n; i++) { memcpy(a + 4 * i, d->pix[i], 16); memcpy(b + 4 * i, d->pix[i] + 4, 16); }
		glUniform1i(P.uPixN, n); glUniform1i(P.uPixF, (int)d->pad0); if (n) { glUniform4fv(P.uPixA, n, a); glUniform4fv(P.uPixB, n, b); }
		glUniform4fv(P.uPixP, 1, d->pixp); glUniform4fv(P.uPixUp, 1, d->pixp + 4);
	}
	if (bump || bump227)
	{
		float a[NABGPU_MAX_LIGHTS * 4], b[NABGPU_MAX_LIGHTS * 4]; const int n = (int)(d->nlights < NABGPU_MAX_LIGHTS ? d->nlights : NABGPU_MAX_LIGHTS);
		for (int i = 0; i < n; i++) { memcpy(a + 4 * i, d->lights[i], 16); memcpy(b + 4 * i, d->lights[i] + 4, 16); }
		glUniform4fv(P.uMat, 1, d->mat); glUniform4fv(P.uLightA, n, a); glUniform4fv(P.uLightB, n, b); glUniform1i(P.uNumLights, n);
	}
	for (int i = 0; i < 6; i++)
	{
		auto it = d->tex[i] ? ex->tex.find(d->tex[i]) : ex->tex.end();
		const GLuint name = it != ex->tex.end() ? it->second : ex->white;
		const GLuint smp = (d->flags & NABGPU_DF_POINT) && i == 0 ? ex->sampPoint : ex->sampSmooth;     // PF_NoSmooth point-samples the diffuse only (as XOpenGLDrv)
		if (C.tex[i] != name) { C.tex[i] = name; glActiveTexture(GL_TEXTURE0 + i); glBindTexture(GL_TEXTURE_2D, name); }
		if (C.samp[i] != smp) { C.samp[i] = smp; glBindSampler(i, smp); }
	}
	if ((int)d->blend != C.blend) { C.blend = (int)d->blend; set_blend((int)d->blend); }
	{
		const int dt = (d->flags & NABGPU_DF_NO_DEPTH_TEST) ? 0 : 1, dm = (d->flags & NABGPU_DF_DEPTH_WRITE) ? 1 : 0;
		if (dt != C.depthTest) { C.depthTest = dt; if (dt) { glEnable(GL_DEPTH_TEST); glDepthFunc(ex->depthFunc); } else glDisable(GL_DEPTH_TEST); }
		if (dm != C.depthMask) { C.depthMask = dm; glDepthMask(dm ? GL_TRUE : GL_FALSE); }
	}
	const bool normals = d->kind == NABGPU_KIND_MESH && (d->flags & (NABGPU_DF_BUMP227 | NABGPU_DF_NORMALS));     // the vertex normals follow the vertices (NabGpuStream.h)
	const GLenum mode = d->kind == NABGPU_KIND_LINES ? GL_LINES : GL_TRIANGLES;
	const size_t bytes = (size_t)d->nverts * sizeof(NabGpuVertex);
	static const int ringMode = getenv("NAB_GPU_RING") ? atoi(getenv("NAB_GPU_RING")) : NABGPU_RING_DEFAULT;    // (NabGpuExec::RING_BYTES)
	if (ringMode && !normals && bytes <= NabGpuExec::RING_BYTES)
	{
		glBindVertexArray(ex->vaoR); glBindBuffer(GL_ARRAY_BUFFER, ex->vboR);
		if (ex->ringOff + bytes > NabGpuExec::RING_BYTES) { glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)NabGpuExec::RING_BYTES, nullptr, GL_STREAM_DRAW); ex->ringOff = 0; }   // orphaned: the GPU keeps the old storage
		void* dst = ringMode != 1 ? nullptr : glMapBufferRange(GL_ARRAY_BUFFER, (GLintptr)ex->ringOff, (GLsizeiptr)bytes, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
		if (dst) { memcpy(dst, (const void*)(d + 1), bytes); glUnmapBuffer(GL_ARRAY_BUFFER); }
		else glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)ex->ringOff, (GLsizeiptr)bytes, (const void*)(d + 1));
		glDrawArrays(mode, (GLint)(ex->ringOff / sizeof(NabGpuVertex)), (GLsizei)d->nverts);
		ex->ringOff += bytes;                                            // (a whole number of vertices: draws start on vertex boundaries)
	}
	else
	{
		glBindVertexArray(ex->vao); glBindBuffer(GL_ARRAY_BUFFER, ex->vbo);
		glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, (const void*)(d + 1), GL_STREAM_DRAW);
		if (normals)
		{
			glBindBuffer(GL_ARRAY_BUFFER, ex->nbo);
			glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)d->nverts * 16, (const unsigned char*)(d + 1) + (size_t)d->nverts * sizeof(NabGpuVertex), GL_STREAM_DRAW);
			glEnableVertexAttribArray(5); glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, 16, (void*)0);
			glBindBuffer(GL_ARRAY_BUFFER, ex->vbo);
		}
		glDrawArrays(mode, 0, (GLsizei)d->nverts);
		if (normals) glDisableVertexAttribArray(5);
	}
	ex->frameDraws++; ex->frameVerts += d->nverts; if (d->kind < 8) { ex->kindDraws[d->kind]++; ex->kindVerts[d->kind] += d->nverts; }
}

static void do_flash(NabGpuExec* ex, const NabGpuFrameEnd* e)
{
	const float sx = e->flashScale[0], sy = e->flashScale[1], sz = e->flashScale[2];
	const bool scaleIdentity = sx == 0.5f && sy == 0.5f && sz == 0.5f, fogNone = e->flashFog[0] == 0.f && e->flashFog[1] == 0.f && e->flashFog[2] == 0.f;
	if (scaleIdentity && fogNone) return;
	glBindFramebuffer(GL_FRAMEBUFFER, draw_fbo(ex)); glViewport(0, 0, ex->fboW, ex->fboH); glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE);
	glUseProgram(ex->flashProg); glBindVertexArray(ex->vao);
	if (!scaleIdentity)                                                           // dst * 2 * scale  ==  src*dst + dst*src with src = scale
	{
		glEnable(GL_BLEND); glBlendFunc(GL_DST_COLOR, GL_SRC_COLOR); glUniform4f(ex->uFlashColor, sx, sy, sz, 1.f); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	}
	if (!fogNone)                                                                 // + fog
	{
		glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE); glUniform4f(ex->uFlashColor, e->flashFog[0], e->flashFog[1], e->flashFog[2], 1.f); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	}
	glDisable(GL_BLEND);
}

static void present(NabGpuExec* ex)
{
	if (!ex->fbo) return;
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0); glBindFramebuffer(GL_READ_FRAMEBUFFER, ex->fbo);
	glDisable(GL_SCISSOR_TEST); glViewport(0, 0, ex->surfW, ex->surfH);
	if (ex->wantBars) { glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); ex->wantBars = true; }
	const int ox = (ex->surfW - ex->fboW) / 2, oy = (ex->surfH - ex->fboH) / 2;
	if (ex->gammaAtPresent && ex->gamma != 1.f)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(ox, oy, ex->fboW, ex->fboH); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE);
		glUseProgram(ex->presentProg); glUniform1f(ex->uPresentGamma, ex->gamma); glUniform2i(ex->uPresentOrigin, ox, oy);
		glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, ex->fboColor); glBindSampler(0, 0); glUniform1i(ex->uPresentTex, 0);
		glBindVertexArray(ex->vao); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		return;
	}
	glBlitFramebuffer(0, 0, ex->fboW, ex->fboH, ox, oy, ox + ex->fboW, oy + ex->fboH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

int nabgpu_exec_step(NabGpuExec* ex, int surface_w, int surface_h, int present_to_screen)
{
	NabGpuHeader* h = ex->hdr;
	__atomic_add_fetch(&h->exec_heartbeat, 1, __ATOMIC_RELEASE);
	if (surface_w != ex->surfW || surface_h != ex->surfH) { ex->surfW = surface_w; ex->surfH = surface_h; if (ex->engW) ensure_target(ex); }
	uint64_t wpos = __atomic_load_n(&h->wpos, __ATOMIC_ACQUIRE);
	if (ex->rpos > wpos) { LOGI("engine restarted: resynchronising"); clear_textures(ex); ex->rpos = wpos; __atomic_store_n(&h->rpos, ex->rpos, __ATOMIC_RELEASE); return 0; }
	const uint64_t cap = h->capacity; int frames = 0;
	while (ex->rpos < wpos && !frames)
	{
		const NabGpuCmd* c = (const NabGpuCmd*)(ex->ring + (ex->rpos % cap));
		if (c->op != NABGPU_OP_DRAW) { ex->dc.valid = false; for (NabGpuExec::Prog& Pr : ex->progs) Pr.cv = false; }   // do_draw's state cache
		switch (c->op)
		{
			case NABGPU_OP_WRAP: break;
			case NABGPU_OP_FRAME_BEGIN:
			{
				const NabGpuFrameBegin* f = (const NabGpuFrameBegin*)c;
				ex->gamma = f->gamma > 0.05f ? f->gamma : 1.f; ex->gammaAtPresent = (f->flags & NABGPU_FRAMEF_GAMMA_AT_PRESENT) != 0;
				set_depth_mode(ex, !(f->flags & NABGPU_FRAMEF_XOPENGL_DEPTH), f->depthNear);
				const int aa = f->aaSamples > 1 ? (int)f->aaSamples : 1;
				if ((int)f->width != ex->engW || (int)f->height != ex->engH || aa != ex->wantAA) { ex->engW = f->width; ex->engH = f->height; ex->wantAA = aa; ensure_target(ex); }
				const float an = f->anisotropy < 1.f ? 1.f : (ex->maxAniso > 0.f && f->anisotropy > ex->maxAniso ? ex->maxAniso : f->anisotropy);
				if (ex->maxAniso > 0.f && an != ex->aniso) { ex->aniso = an; glSamplerParameterf(ex->sampSmooth, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, an); }
				ex->midFrame = true; ex->fog.mode = -1; ex->clip.n = 0;
				if (ex->fbo)
				{
					glBindFramebuffer(GL_FRAMEBUFFER, draw_fbo(ex)); glDisable(GL_SCISSOR_TEST); glDepthMask(GL_TRUE); glClearDepthf(ex->clearDepth);
					glClearColor(f->clearColor[0], f->clearColor[1], f->clearColor[2], 1.f); glClear(GL_DEPTH_BUFFER_BIT | (f->clear ? GL_COLOR_BUFFER_BIT : 0));
				}
				ex->frameDraws = ex->frameVerts = 0; for (int k = 0; k < 8; k++) ex->kindDraws[k] = ex->kindVerts[k] = 0;
				break;
			}
			case NABGPU_OP_FRAME_END:
				if (ex->fbo) { do_flash(ex, (const NabGpuFrameEnd*)c); resolve(ex); if (present_to_screen) present(ex); }
				frames = 1; ex->totalFrames++; ex->midFrame = false;
				break;
			case NABGPU_OP_TEX_CREATE:
			{
				const NabGpuTexCreate* t = (const NabGpuTexCreate*)c;
				auto it = ex->tex.find(t->id); GLuint name;
				if (it != ex->tex.end()) name = it->second; else { glGenTextures(1, &name); ex->tex[t->id] = name; }
				ex->texFlags[t->id] = t->flags;
				glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, name);
				GLint maxLevel = (GLint)t->mips - 1;
				if (t->flags & NABGPU_TEXF_AUTOMIP) { maxLevel = 0; for (uint32_t d = t->width > t->height ? t->width : t->height; d > 1; d >>= 1) maxLevel++; }   // the full chain, made below
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, maxLevel);
				break;
			}
			case NABGPU_OP_TEX_MIP:
			{
				const NabGpuTexMip* m = (const NabGpuTexMip*)c; auto it = ex->tex.find(m->id); if (it == ex->tex.end()) break;
				glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, it->second); glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
				if (ex->texFlags[m->id] & NABGPU_TEXF_RGB10A2)      // 227 HD light map, as XOpenGLDrv uploads it
					glTexImage2D(GL_TEXTURE_2D, (GLint)m->level, GL_RGB10_A2, (GLsizei)m->width, (GLsizei)m->height, 0, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, (const void*)(m + 1));
				else
					glTexImage2D(GL_TEXTURE_2D, (GLint)m->level, GL_RGBA8, (GLsizei)m->width, (GLsizei)m->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, (const void*)(m + 1));
				if (m->level == 0 && (ex->texFlags[m->id] & NABGPU_TEXF_AUTOMIP)) glGenerateMipmap(GL_TEXTURE_2D);       // a texture sent with one level
				{
					// a level the driver could not take (out of memory) leaves the texture incomplete, drawn black: said, the first few times
					static int texErrors = 0; const GLenum e = glGetError();
					if (e != GL_NO_ERROR && texErrors < 20) { texErrors++; LOGI("texture %u level %u (%ux%u): GL error 0x%x", m->id, m->level, m->width, m->height, (unsigned)e); }
				}
				break;
			}
			case NABGPU_OP_TEX_DELETE: { const NabGpuTexDelete* t = (const NabGpuTexDelete*)c; auto it = ex->tex.find(t->id); if (it != ex->tex.end()) { glDeleteTextures(1, &it->second); ex->tex.erase(it); ex->texFlags.erase(t->id); } break; }
			case NABGPU_OP_TEX_CLEAR_ALL: clear_textures(ex); break;
			case NABGPU_OP_FOG: ex->fog = *(const NabGpuFog*)c; break;
			case NABGPU_OP_CLIP: ex->clip = *(const NabGpuClip*)c; break;
			case NABGPU_OP_FLASH: if (ex->fbo) do_flash(ex, (const NabGpuFrameEnd*)c); break;      // (the same layout as FRAME_END's)
			case NABGPU_OP_CLEARZ: if (ex->fbo) { glBindFramebuffer(GL_FRAMEBUFFER, draw_fbo(ex)); glDisable(GL_SCISSOR_TEST); glDepthMask(GL_TRUE); glClear(GL_DEPTH_BUFFER_BIT); } break;
			case NABGPU_OP_DRAW: do_draw(ex, (const NabGpuDraw*)c); break;
			default: LOGI("unknown op %u (size %u): dropping the stream", c->op, c->size); ex->rpos = wpos; __atomic_store_n(&h->rpos, ex->rpos, __ATOMIC_RELEASE); return 0;
		}
		ex->rpos += c->size ? c->size : 8; __atomic_store_n(&h->rpos, ex->rpos, __ATOMIC_RELEASE);
	}
	serve_shot(ex);                                                            // at a frame boundary (also while waiting for the engine)
	if (frames)
	{
		const char* st = getenv("NAB_GPU_STATS");
		static unsigned noWorld = 0;                                           // NAB_GPU_STATS: also every run of frames without a single world surface
		if (st && ex->kindDraws[0] == 0) noWorld++;
		else if (st && noWorld) { LOGI("frames %llu-%llu: no world surfaces (%u frames)", ex->totalFrames - noWorld, ex->totalFrames - 1, noWorld); noWorld = 0; }
		if (st && ex->totalFrames % 120 == 0) LOGI("frame %llu: %u draws, %u vertices, %zu textures (surface %u/%u mesh %u/%u tile %u/%u lines %u/%u solid %u/%u)", ex->totalFrames, ex->frameDraws, ex->frameVerts, ex->tex.size(), ex->kindDraws[0], ex->kindVerts[0], ex->kindDraws[1], ex->kindVerts[1], ex->kindDraws[2], ex->kindVerts[2], ex->kindDraws[3], ex->kindVerts[3], ex->kindDraws[4], ex->kindVerts[4]);
	}
	return frames;
}

void nabgpu_exec_mark_presented(NabGpuExec* ex) { __atomic_add_fetch(&ex->hdr->frames_presented, 1, __ATOMIC_RELEASE); }

int nabgpu_exec_read_pixels(NabGpuExec* ex, unsigned char* rgba, int capacity, int* w, int* h)
{
	if (!ex->fbo || ex->midFrame || capacity < ex->fboW * ex->fboH * 4) return 0;     // only a complete frame (not one still being drawn)
	glBindFramebuffer(GL_READ_FRAMEBUFFER, ex->fbo); glBindFramebuffer(GL_FRAMEBUFFER, ex->fbo);
	glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels(0, 0, ex->fboW, ex->fboH, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	*w = ex->fboW; *h = ex->fboH; return 1;
}

void nabgpu_exec_destroy(NabGpuExec* ex) { delete ex; }                                  // the stream stays mapped and served (shared_stream)
