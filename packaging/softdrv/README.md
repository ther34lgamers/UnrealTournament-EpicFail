# Unreal-SoftDrv

Unreal's original software renderer (`SoftDrv.dll`, the `SoftDrv.SoftwareRenderDevice` render device) reimplemented as portable C++ for **OldUnreal Unreal Tournament 469** engines: Linux x86-64, Linux ARM64 and 32-bit Windows, and Android through the NAB RePumped Android app. **SoftDrv227** is the same renderer for **OldUnreal Unreal 227** (Unreal Gold on 227k): Linux x86-64 and ARM64 (the engine the Unreal 227 Android app runs). See "Unreal 227" below.

The port was reverse-engineered from the Windows `SoftDrv.dll` that ships with OldUnreal 469e, routine by routine. Each routine is checked against the original machine code, which runs in a CPU emulator, and must give **byte-identical** results. Whole frames match the original running under Wine: 99.96% of the pixels are identical on a static scene.

Every rendering path of the original is ported:
- 32-bit, 16-bit (5-6-5) and 15-bit (5-5-5) colour, each with the original's MMX code and its plain ("Pentium") code;
- BSP surfaces (light maps, fog maps, texture smoothing), meshes, tiles and fonts, and lines;
- the editor's hit testing.

The MMX arithmetic runs on SSE2 (x86) or NEON (ARM64).

It was developed for NAB RePumped (Nerf Arena Blast on the 469 engine). There it ships in the Linux install zips and the Android app, and this repository is updated from there. Apart from the relief described under Options, nothing in it depends on that game.

## Contents

| Path | What |
|---|---|
| `src/SoftDrv/` | the render device. `SoftDrv.cpp` is the engine glue; the other files are the ported drawing code, which is engine-independent (see the header comment of `SoftDrv.cpp`) |
| `src/SoftDrv227/` | the Unreal 227 render device: `SoftDrv227.cpp`, the 227 engine glue, built together with the drawing code of `src/SoftDrv/` |
| `src/common/` | `NabFrameSink.h` (presenting, see below), `NabVideoModes.h` (resolution list), `NabMaterials.h` + `NabTexDecode.h` (optional relief from normal maps), `NabGlibcCompat.h` (old-glibc builds) |
| `build.sh` | builds `SoftDrv.so` / `SoftDrv.dll` (instructions in the file) |
| `tools/` | `win32_sdk_headers.py` and `winstubs/core_inline_statics.cpp`, used by the 32-bit Windows build with clang-cl |
| `LICENSE` | the license (see below) |
| `docs/RENDERERS.md` | the development record: which original routine became which function, how each part was verified, the original's quirks (kept on purpose), and platform findings. Its paths refer to the NAB RePumped repository, where the verification suite lives. |

## Building

You need the OldUnreal 469 SDK (headers, plus the import libraries for Windows) and, for Linux, the engine's `Core.so` and `Engine.so` to link against.

    # Linux x86-64, native compiler
    OLDUNREAL_SDK=~/sdk ENGINE_DIR=~/ut/System64 ./build.sh linux-amd64
    # Linux ARM64 from x86-64, or any Linux build against an old-glibc sysroot (clang + lld)
    SYSROOT=~/sysroot-arm64 LLD_DIR=/usr/bin STATIC_CXX=1 OLDUNREAL_SDK=~/sdk ENGINE_DIR=~/ut/SystemARM64 ./build.sh linux-arm64
    # 32-bit Windows from Linux: clang-cl + lld-link, with the MSVC CRT and Windows SDK unpacked by xwin
    XWIN_DIR=~/xwin-splat LLD_DIR=/usr/bin OLDUNREAL_SDK=~/sdk ./build.sh windows-x86

    # Unreal 227 (Linux only): the 227 SDK and engine
    ENGINE=227 OLDUNREAL_SDK=~/sdk227 ENGINE_DIR=~/unreal/System64 ./build.sh linux-amd64
    ENGINE=227 SYSROOT=~/sysroot-arm64 LLD_DIR=/usr/bin STATIC_CXX=1 OLDUNREAL_SDK=~/sdk227 ENGINE_DIR=~/unreal/SystemARM64 ./build.sh linux-arm64

The output goes to `out/<platform>/` (227: `out/227/<platform>/`).
- **Linux:** built against Ubuntu 20.04 sysroots, the module needs no newer glibc than the 469e engine itself: 2.14 on x86-64, 2.17 on ARM64.
- **Windows:** the build avoids three clang-cl pitfalls. They are explained in `build.sh` and in `docs/RENDERERS.md` under "Environment findings".

## Installing

1. Copy `SoftDrv.so` (or `SoftDrv.dll`) next to the engine's binaries.
2. In the game's ini, set `GameRenderDevice` and `WindowedRenderDevice` under `[Engine.Engine]` to `SoftDrv.SoftwareRenderDevice`.

**Linux:** start the game with `-NoForceSDLDrv`. Without it, 469's launcher replaces `SoftDrv` with OpenGLDrv. The same flag also stops the launcher from correcting a `WinDrv` viewport, so `[Engine.Engine] ViewportManager` must be `SDLDrv.SDLClient`.

**Windows:** OldUnreal already ships the original `SoftDrv.dll`. The port draws the same picture, and replaces it if you want the extras below.

## Unreal 227

OldUnreal's 227 for Linux has no software renderer; 227 for Windows ships `SoftDrv.dll`, and that DLL (227k_15) is what SoftDrv227 is checked against. It is the same renderer as 469e's, built from the same source, with a few 227 changes the port reproduces: `DrawTile` clamps tiles to the screen, treats a tile within 0.0005 of its texture size (or flagged `PF_RenderHint`) as 1:1 and draws `PF_AlphaBlend` / `PF_Highlighted` tiles with the alpha blitter; screen coordinates are floored where 469e rounds `x - 0.5`; shallow lines going left reach their end column; BSP surfaces neither wrap the texture origin nor keep a fractional light-map origin; meshes apply the texture's coordinate `Modifier`. The drawing code is shared with the 469 device and switches on `FSoftTarget::Engine`. Each 227 routine gives byte-identical results against 227k's DLL in the emulator (DrawTile, meshes, BSP surfaces, lines at every pixel format and on both the MMX and the plain path).

Install: copy `SoftDrv.so` into `System64` (or `SystemARM64`); set `GameRenderDevice` and `WindowedRenderDevice` to `SoftDrv.SoftwareRenderDevice` and `ViewportManager` to `SDLDrv.SDLClient` under `[Engine.Engine]`, and start with `-NoForceSDLDrv` (227's launcher otherwise replaces SoftDrv with OpenGLDrv). 227's SDLDrv gives the device a frame buffer of its own and shows it. Not taken over from the original: its 2048x1200 resolution limit.

## Presenting

The device draws into its own buffer. When the engine unlocks the frame, `src/common/NabFrameSink.h` shows it in the first of these that applies:

- **The viewport's own frame buffer (WinDrv).** The device asks for a DIB section in a window and DirectDraw in fullscreen, as the original does. It copies the frame there, and the viewport displays it.
- **The SDL2 window of an SDLDrv viewport** (469). The frame is scaled to the window. SDL is looked up at run time in the library SDLDrv already loaded, so the module has no SDL dependency. (227's SDLDrv hands out a frame buffer, the first case.)
- **A shared-memory file** (`NAB_SOFT_SHM`), which an embedding app maps. NAB RePumped's Android app uses this.

## Options

Options go in `[SoftDrv.SoftwareRenderDevice]`.

- **The original's four:** `HighResTextureSmooth`, `LowResTextureSmooth`, `FastTranslucency` and `DetailBias`.
- **`ColorBits=32|16|15`:** the pixel format. The original took it from the display mode.
- **`UseMMX=True|False`:** the original's MMX code or its plain code. The original chose by CPU.
- **`BumpIntensity`** (469 only; default 1.5, 0 = off): relief from a texture's `BumpMap` normal map, lit by the level's static lights. Only on the 32-bit MMX path.

The environment variables `NAB_SOFT_COLORBITS` and `NAB_SOFT_MMX=0|1` override `ColorBits` and `UseMMX`, and `NAB_SOFT_PROFILE=1` logs the time spent per drawing stage each second.

Unlike the original, the 469 device sets `NeedsMaskedFonts`, so 469's anti-aliased fonts draw correctly (227's own `PF_AlphaBlend` handling covers them there).

## Speed

On a paused 640x360 scene on an x86-64 desktop, the 32-bit MMX path (SSE2) runs at about 1,100 fps. On a Snapdragon 8 Gen 2 Android handheld (NEON), a full NAB match at 1280x960 runs at about 90 fps.

## License

The **Unreal-SoftDrv Noncommercial Source License** (`LICENSE`), in short:
- **Noncommercial only:** no selling, no fees, and no use in paid or revenue-earning products or services.
- **Source with every copy:** any distribution, including a compiled `SoftDrv.so`/`SoftDrv.dll` inside a larger package, must include an archive of the complete source (with your changes) and the license. A link is not enough.
- **Same license for changes:** modifications stay under the same license.

The license covers this port only. The original renderer, Unreal and the OldUnreal SDK belong to their owners.
