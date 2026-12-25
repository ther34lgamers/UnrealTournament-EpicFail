# Render devices

The ports use OldUnreal's engines (Unreal Tournament 469e, Unreal 227k) unchanged and add render devices as separate modules. Which of them a game carries depends on the platform; the player picks one in the game's video settings (or the ini). Each is built from the sources in `src/native/`; `BUILD.md` says how.

| Module | Platform | What it is |
|---|---|---|
| **XOpenGLDrv** (patched) | Windows, Linux | OldUnreal's XOpenGLDrv built from the engine SDK's own sources with a patch (`tools/patch_xopengl*.py`, `scripts/build-xopengl*.sh`) that draws the games' materials: relief from normal maps, reflections, 8x anisotropic filtering. |
| **XOpenGLDrvEX** ("XOpenGL EX") | Windows, Linux, macOS | The same driver with per-pixel lighting of meshes (characters, weapons, items), as its own package so a game can keep the stock driver beside it. On Unreal 227 it also draws relief and reflections as the 469 driver does. Source: `src/native/XOpenGLDrvEX`, patch tool `tools/patch_xopenglex.py`. |
| **NabGpuDrv** | Android | A render device that records each frame as a command stream (`src/native/common/NabGpuStream.h`) in a shared-memory ring; the app's executor (`src/native/NabGpuExec`) replays it with OpenGL ES 3. This is needed because the engine runs as a glibc process inside the app and cannot load Android's GPU drivers. |
| **AXOpenGLDrv** | Android | NabGpuDrv with the per-pixel mesh lighting of XOpenGLDrvEX, and its own executor (`src/native/AXOpenGLExec`). The default GPU renderer on Android. |
| **SoftDrv** / **SoftDrv227** | Linux, Android, Windows (469) | A software renderer: a port of the original `SoftDrv.dll` to portable C++ (SSE2 on x86, NEON on ARM64), checked routine by routine against the original's machine code. Unreal 227 for Linux ships no software renderer; this one supplies it. It is licensed separately (`src/native/SoftDrv/LICENSE`), and every package carries its source archive as that license requires. |

## Per-pixel mesh lighting (XOpenGLDrvEX, AXOpenGLDrv)

The engine lights meshes per vertex with the level's lights. The two drivers hook the engine's light manager, collect the lights that reach each mesh and shade per pixel with the same lights. Options (ini section `[XOpenGLDrvEX.XOpenGLRenderDevice]`, or AXOpenGLDrv's):

| Option | Meaning | XOpenGLDrvEX default |
|---|---|---|
| `PixelLighting` | per-pixel lighting on or off (off: the engine's per-vertex lighting) | on |
| `PixelWrap` | how far light wraps around a surface turned away from it | 0.8 |
| `PixelFill` | a fill so surfaces facing away from every light are not black | 0.15 |
| `PixelHemisphere` | sky/ground hemisphere ambient | 0.175 |
| `PixelHighlight` | strength of the specular highlight | 0.3 |
| `PixelIndirect` | light bounced off the surroundings, for dark characters in dark rooms | 0.15 |

Per-pixel lighting needs the hook to read the engine's light records: it works with 64-bit Linux engines (and Android); on Windows and 32-bit Linux 227 meshes keep the engine's per-vertex lighting.

## Materials

Games that have a materials layer (see `MATERIALS.md`) store a normal map for a texture as its `BumpMap`; the patched XOpenGLDrv and the EX/AX drivers read it for relief and take specular strength, gloss and metalness from the normal map's own properties. The normal maps are generated on the player's computer from the player's own textures and are never part of a package.
