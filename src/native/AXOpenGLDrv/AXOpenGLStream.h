// AXOpenGLDrv's command stream: the fork of src/native/common/NabGpuStream.h (docs/RENDERERS.md). The names are NabGpuStream.h's, so that
// changes carry over between the two drivers; the magic differs, so a driver and an executor of different families refuse each other.
// The GPU command stream: how the engine's render device (AXOpenGLDrv) hands a frame to the executor (AXOpenGLExec), which replays it with GLES 3.
// Shared memory holds a 4096-byte header and a byte ring of commands: the executor creates it and hands it to the engine over a Unix socket
// named after NAB_GPU_SHM (NabGpuShare.h); no file on storage holds it. Plain C: no engine headers, shared by both sides.
//
//   engine (glibc process)                     executor (the Android app via JNI, or the desktop test harness)
//   NabGpuDrv writes commands, bumps wpos  ->  reads rpos..wpos, draws, bumps rpos; presents; bumps frames_presented
//
// Pacing: the engine waits in Unlock while frames_submitted - frames_presented > MAX_FRAMES_AHEAD, so it never runs ahead of the display.
// Attach: the executor increments exec_epoch when it starts (and sets rpos = wpos); the engine then forgets which textures it has sent and resends them.
// Liveness: the executor increments exec_heartbeat while it runs; with no executor the engine writes nothing and renders nothing.
#ifndef NAB_GPU_STREAM_H
#define NAB_GPU_STREAM_H
#include <stdint.h>

#define NABGPU_MAGIC          0x4C475841u          // 'AXGL' (NabGpuDrv: 'NABG')
#define NABGPU_VERSION        14u                   // 2: bump map, material values and a light set per draw (materials layer); 3: gamma, MSAA, anisotropy, detail textures, screenshots
                                                    // 4: frame flags (gamma when presenting, for 227); 5: 227 bump maps (surfaces: tangent frame per draw;
                                                    //    meshes: tangent per triangle, normal per vertex); 6: straight alpha blending (227)
                                                    // 7: distance fog (227: OP_FOG); 8: HD light maps (227: TEXF_RGB10A2); 9: clip planes (227: OP_CLIP)
                                                    // 10: materials on meshes (DF_NORMALS: vertex normals follow the vertices)
                                                    // 11: OP_FLASH: the screen flash where the engine calls EndFlash (after the world, before
                                                    //     the HUD and the menus: they are not flashed, as with the engine's own devices)
                                                    // 12: the depth modes: exec_flags, exec_depth_near, FRAMEF_XOPENGL_DEPTH, FrameBegin.depthNear
                                                    // 13: the stream in memory from the executor (NabGpuShare.h), no longer a mapped file
                                                    // 14 (AXOpenGLDrv only): meshes lit per pixel (DF_PIXELLIT, NabGpuDraw.npix, pixp, pix)
#define NABGPU_HEADER         4096u
#define NABGPU_RING_BYTES     (96u << 20)           // shared memory: pages cost RAM once touched
#define NABGPU_MAX_FRAMES_AHEAD 2

typedef struct NabGpuHeader
{
	volatile uint32_t magic, version;
	volatile uint32_t exec_epoch, exec_heartbeat;
	volatile uint64_t capacity;                     // ring size in bytes
	volatile uint64_t wpos, rpos;                   // monotonic byte counters; ring offset = pos % capacity
	volatile uint32_t frames_submitted, frames_presented;
	volatile uint32_t width, height;                // engine frame size (informational)
	// Screenshots (the engine's ReadPixels): the engine increments shot_request and waits; the executor, at a frame boundary, writes the
	// last complete frame to <stream path>.shot (shot_w x shot_h RGBA8, rows top to bottom) and sets shot_done = shot_request.
	volatile uint32_t shot_request, shot_done, shot_w, shot_h;
	// The depth mode the executor draws with (NABGPU_EXECF_*) and its near plane, set when it changes; the engine only reads them.
	volatile uint32_t exec_flags; volatile float exec_depth_near;
} NabGpuHeader;
// REVERSED_Z: a 32-bit float depth buffer holding near/z (clip control 0..1, no far plane): about 24 bits of precision relative to the
// distance at any distance (one step about 1.2e-7 z). Without it, XOpenGLDrv's: 24-bit fixed, the frame's near plane, far 65336, where
// one step is about z^2 / (near 2^24).
enum { NABGPU_EXECF_REVERSED_Z = 1 };

// Every command starts with this; size is the total command size in bytes, a multiple of 8.
typedef struct NabGpuCmd { uint32_t op, size; } NabGpuCmd;

enum
{
	NABGPU_OP_WRAP = 0,          // padding to the end of the ring (size = bytes to the end)
	NABGPU_OP_FRAME_BEGIN,       // NabGpuFrameBegin
	NABGPU_OP_FRAME_END,         // NabGpuFrameEnd: flash, then present
	NABGPU_OP_TEX_CREATE,        // NabGpuTexCreate: allocate (or replace) texture id; mips follow as TEX_MIP
	NABGPU_OP_TEX_MIP,           // NabGpuTexMip + RGBA8 pixels
	NABGPU_OP_TEX_DELETE,        // NabGpuTexDelete
	NABGPU_OP_TEX_CLEAR_ALL,
	NABGPU_OP_CLEARZ,
	NABGPU_OP_DRAW,              // NabGpuDraw + vertices
	NABGPU_OP_FOG,               // NabGpuFog: distance fog for the following surface and mesh draws (227); off again at each frame's start
	NABGPU_OP_CLIP,              // NabGpuClip: the clip planes for the following draws (227); none again at each frame's start
	NABGPU_OP_FLASH              // NabGpuFrameEnd's layout: the screen flash now, on what is drawn so far (EndFlash)
};

typedef struct NabGpuFrameBegin
{
	NabGpuCmd c; uint32_t width, height, clear; float clearColor[4];
	float gamma;                                     // colour = pow(colour, 1/gamma) (XOpenGLDrv's brightness): per draw or at present, see flags
	uint32_t aaSamples;                              // multisampling of the offscreen target (0/1 = off)
	float anisotropy;                                // anisotropic filtering of filtered textures (<= 1 = off)
	uint32_t flags;                                  // NABGPU_FRAMEF_*
	float depthNear;                                 // the near plane of XOpenGLDrv's depth (FRAMEF_XOPENGL_DEPTH or no reversed Z)
	uint32_t pad;
} NabGpuFrameBegin;
// GAMMA_AT_PRESENT: the draws get no gamma; the whole frame gets it when it is presented, and screenshots are the frame before it
// (XOpenGLDrv on 227). Without it, every draw but modulated ones gets gamma and screenshots include it (XOpenGLDrv on 469).
// XOPENGL_DEPTH: XOpenGLDrv's depth buffer even where reversed Z is possible (the device's PreciseDepth off).
enum { NABGPU_FRAMEF_GAMMA_AT_PRESENT = 1, NABGPU_FRAMEF_XOPENGL_DEPTH = 2 };
typedef struct NabGpuFrameEnd { NabGpuCmd c; float flashScale[4], flashFog[4]; } NabGpuFrameEnd;
typedef struct NabGpuTexCreate { NabGpuCmd c; uint32_t id, width, height, mips, flags; uint32_t pad; } NabGpuTexCreate;
typedef struct NabGpuTexMip { NabGpuCmd c; uint32_t id, level, width, height; } NabGpuTexMip;     // followed by width*height RGBA8
typedef struct NabGpuSimple { NabGpuCmd c; uint32_t pad[2]; } NabGpuSimple;      // CLEAR_ALL, CLEARZ
typedef struct NabGpuTexDelete { NabGpuCmd c; uint32_t id, pad; } NabGpuTexDelete;
// 227's distance fog (FFogSurf), as XOpenGLDrv applies it: colour = mix(colour, C, f) with depth d = the camera-space Z and
// f = 1 - clamp(mode 0: (end - d) / (end - start); 1: exp(-density d); 2: exp(-(density d)^2)), C = color (opaque, masked, highlighted,
// alpha-blended), (0.5, 0.5, 0.5, 0) (modulated) or 0 (translucent); alpha is mixed too. mode -1: off.
typedef struct NabGpuFog { NabGpuCmd c; int32_t mode; float start, end, density; float color[4]; } NabGpuFog;
// 227's clip planes (PushClipPlane / PopClipPlane): the planes in force for the following draws, camera space; a point P is kept
// where dot(plane.xyz, P) - plane.w >= 0 (XOpenGLDrv's gl_ClipDistance). n = 0: none. Cleared at each frame's start.
#define NABGPU_MAX_CLIP 8
typedef struct NabGpuClip { NabGpuCmd c; uint32_t n, pad; float planes[NABGPU_MAX_CLIP][4]; } NabGpuClip;

// RGB10A2: the mips are 227's HD light maps as the engine has them (TEXF_RGB10A2_LM, 32 bits a texel: R bits 0-9, G 10-19, B 20-29,
// A 30-31), uploaded as GL_RGB10_A2; sampled and scaled as 8-bit light maps (the value 127/255 is 1x).
enum { NABGPU_TEXF_LIGHTMAP = 1, NABGPU_TEXF_RGB10A2 = 2,
       NABGPU_TEXF_AUTOMIP = 4 };   // the texture came with one level: the executor makes the mip chain after each upload of level 0

// Draw kinds
enum { NABGPU_KIND_SURFACE = 0, NABGPU_KIND_MESH = 1, NABGPU_KIND_TILE = 2, NABGPU_KIND_LINES = 3, NABGPU_KIND_SOLID = 4 };
// Blend modes (the engine's PF_ flags resolved the way the software device's Write() does)
// ALPHA (227's PF_AlphaBlend): out = src x a + dst x (1 - a), a = texture alpha x frame[7] (x the vertex light's alpha on meshes);
// texels with a < 0.01 are discarded (masked: a < 0.5, and the colour is divided by a), as 227's XOpenGLDrv does.
enum { NABGPU_BLEND_OPAQUE = 0, NABGPU_BLEND_TRANSLUCENT, NABGPU_BLEND_MODULATED, NABGPU_BLEND_HIGHLIGHTED, NABGPU_BLEND_ALPHA };
enum { NABGPU_DF_DEPTH_WRITE = 1, NABGPU_DF_POINT = 2, NABGPU_DF_FOG = 4, NABGPU_DF_NO_DEPTH_TEST = 8, NABGPU_DF_UNLIT = 16, NABGPU_DF_MASKED = 32,   // MASKED: discard alpha < 0.5
       NABGPU_DF_BUMP227 = 64,     // BUMP227: tex[4] is a 227 bump map (RGB normal map), shaded as 227's XOpenGLDrv; see NabGpuDraw.tbn
       NABGPU_DF_NORMALS = 128,    // NORMALS (meshes): the draw's vertices are followed by nverts vertex normals (BUMP227 meshes always set it)
       NABGPU_DF_PIXELLIT = 256 }; // PIXELLIT (meshes, with NORMALS): the vertex colour is the ambient light only; the executor adds the draw's
                                   // pix lights per pixel (src/native/XOpenGLDrvEX/EXPixelLight.h, EXPixelLight_GLSL.h: the same formula)

// One vertex. 3D kinds (surface, mesh): pos = camera-space (X right, Y down, Z forward); the executor projects with sx = X*ProjZ/Z + XB + FX15.
// 2D kinds (tile, lines, solid): pos = window pixels (x, y) and depth Z (<= 0: nearest).
// uv[0..1] diffuse, [2..3] lightmap, [4..5] macro, [6..7] fog map, all in texels. col: mesh light (rgb) / tile colour; fog: mesh fog (rgb, w = amount);
// on BSP surfaces fog[0..1] carries the detail texture's coordinates (texels) instead.
// Meshes with BUMP227: uv[2..4] = the triangle's tangent, uv[5..7] its bitangent (camera space, unit). Meshes with DF_NORMALS (BUMP227
// and materials): the draw's vertices are followed by nverts vertex normals (camera space, float[4] each; zero = none, use the
// triangle's; only these draws carry them, so other vertices stay 76 bytes).
typedef struct NabGpuVertex { float pos[3]; float uv[8]; float col[4]; float fog[4]; } NabGpuVertex;

#define NABGPU_MAX_LIGHTS 16
#define NABGPU_MAX_PIX 8

typedef struct NabGpuDraw
{
	NabGpuCmd c;
	uint32_t kind, blend, flags, nverts;
	uint32_t tex[6];                                 // diffuse, lightmap, macro, fog map, normal map (materials), detail texture; 0 = none
	float frame[8];                                  // ProjZ, FX15, FY15, XB, YB, X, Y, alpha factor (BLEND_ALPHA; 0 otherwise)
	float color[4];                                  // uniform colour (tile, lines, solid)
	float mat[4];                                    // with a normal map (surfaces; meshes: DF_NORMALS without BUMP227): reflection strength (x SpecularIntensity), gloss exponent, metal tint, relief strength (BumpIntensity)
	                                                 // (BUMP227: mat[0] = the bump map's specular factor)
	float tbn[12];                                   // BUMP227 surfaces: tangent frame T, B, N (camera space, unit: the facet's MapCoords axes), then T,B,N . unit(camera origin)
	                                                 // BUMP227 meshes: [9..11] = unit(camera origin) (XOpenGL's view position, as is)
	uint32_t npix, pad0;                             // PIXELLIT: the actor's lights (the engine's own, as it lit the vertices with); pad0: their shader flags (1 two-sided, 2 227's highlight; AXOpenGLDrv)
	float pixp[8];                                   // wrap, hemisphere, highlight, fill; the world's up in camera space (x, y, z); indirect
	float pix[NABGPU_MAX_PIX][8];                    // camera-space position, 1/radius, colour R, G, B (x the engine's scale), 0
	// -- everything above is the batch state (draws merge when it is equal); the light set below is merged across a batch --
	uint32_t nlights, pad1;
	float lights[NABGPU_MAX_LIGHTS][8];              // camera-space position, reach (<= 0: sunlight, no range), colour R, G, B, brightness
	                                                 // (BUMP227: reach = NormalLightRadius, negative for sunlight; brightness = LightBrightness / 255)
} NabGpuDraw;                                         // followed by nverts NabGpuVertex (triangles, or line pairs) [and, BUMP227 meshes, nverts normals]

#endif
