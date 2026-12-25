# Unreal Tournament 469e for Linux and Windows, with the gamepad

The desktop packages are OldUnreal's 469e patch for one platform as published, plus our gamepad package (UTPad) and a launcher. They hold no game files: the player supplies their own Unreal Tournament (CD, GOG or Steam; original or Game of the Year).

    scripts/package-release.sh <tag> [--no-build] [--no-appimage] [--stock-xopengl] [linux-amd64] [linux-arm64] [windows-x86]
    scripts/release-test.sh <zip or AppImage> [seconds] [name] [map]

`package-release.sh` builds, unless `--no-build`:

* UTPad.so for x86-64 and ARM64 against the release sysroots, and UTPad.dll (32-bit: clang-cl + lld-link + xwin);
* UTPad.u;
* XOpenGLDrv for all three from 469e's SDK source with the material shading (`scripts/build-xopengl.sh`);
* the Windows launcher.

It then writes `build/ut/release/<tag>/`: three zips, two AppImages (`scripts/make-appimage.sh`, profile `packaging/appimage/ut.conf`) and SHA256SUMS. The script checks:

* exactly 8 files are added to the Linux patch and 6 to the Windows patch;
* the patch has no Maps, Sounds or Music folder;
* UTPad.so is for the right CPU and needs no newer glibc than the engine's Core.so;
* UTPad.dll and the launcher are 32-bit x86 PE.

| package | added to the patch | launcher |
|---|---|---|
| Linux zip (top folder `UnrealTournament-469e/`) | System/UTPad.u, UTPad.int; System64 or SystemARM64/UTPad.so; UnrealTournament.sh; `Unreal Tournament.desktop`; UnrealTournament.png (plain letters, `tools/make_icon.py`); README.txt; UTRelease.txt | `desktop/linux/UnrealTournament.sh`: finds the install, builds `~/.local/share/UnrealTournament-469e/run` from links, decompresses the `.unr.uz` maps once, turns the gamepad on, starts the engine; the install is only read |
| Linux AppImage | the zip's folder; AppRun finds the install and hands it to the launcher as UT_DIR | as the zip |
| Windows zip (no top folder: extracted into the player's UT folder, as OldUnreal's patch is) | System/UTPad.u, UTPad.int, UTPad.dll; `Unreal Tournament.exe`; README-469e-Gamepad.txt; UTRelease.txt | `desktop/windows/launcher.c`: checks the folder; makes System/UnrealTournament.ini from Default.ini if there is none, or only the CD's 232-byte stub (kept as .bak); sets `Console=UTPad.UTPadConsole` and `UseJoystick=False`; decompresses the maps; starts System/UnrealTournament.exe; `--no-gamepad` puts UTMenu.UTConsole back |

469e for Windows is 32-bit (OldUnreal publishes no other build); it runs on 64-bit Windows. The HD texture pack goes into `<install>/HDTextures` (Linux launcher: linked into run/Textures and run/System) or by `scripts/hd-install.sh` (Windows: the ini's Paths).

## Tested (2026-12-03, tag test3, commit 30f81f7: UTPad with the slider readouts and fractional slider steps)

Sizes: Linux x86-64 zip 77,895,044 bytes (1,610 files: 1,602 of the patch + 8), AppImage 70,699,512; Linux ARM64 zip 77,096,760 (1,609 = 1,601 + 8), AppImage 70,150,664; Windows zip 106,240,304 (1,671 = 1,665 + 6). The three zips carry the same `UTPad.u` (md5 `737a53b8…`) as the build whose sliders were checked on the Linux desktop (PARITY.md, menus row). The earlier tag test2 (commit 84b1525) passed the same checks. The glibc needed is 2.14 (x86-64) and 2.17 (ARM64): the same as the engine's own Core.so.

`release-test.sh` unpacks each package into a fresh folder with its own HOME and a private display (Xvfb, Mesa software GL). It uses the install `~/Games/UnrealTournament` and plays DM-Deck16][. Results:

| package | checks | picture |
|---|---|---|
| Linux x86-64 zip | 8/8 PASS: no dangling link; Bound to UTPad.so; map loaded; 0 Critical; UTPad console and UseJoystick=False in the settings; install unchanged (1,019 entries: path, size, time); the player's own ~/.local/share/UnrealTournament-469e untouched | the level drawn (XOpenGL) |
| Linux x86-64 AppImage | 7/7 PASS (the same, without the link check) | the level drawn |
| Windows zip (Wine, own prefix) | 7/7 PASS: Bound to UTPad.dll, map loaded, 0 Critical, settings, install unchanged | the level drawn (469e's default renderer) |
| Linux ARM64 zip (qemu-user) | 8/8 PASS; the engine stops at the render device (the qemu root has no libGL), as expected | none (no GL under qemu) |
| Linux ARM64 AppImage (qemu-user, image unpacked) | 7/7 PASS, the same stop at the render device | none |

The pictures of DM-Deck16][ show some surfaces fully black (pixel value 0). They are the map's own: XOpenGLDrv on Mesa and NabGpuDrv on the desktop GPU give the same black at the same 4 stops (`scripts/gpu-parity.sh ut DM-Deck16][ 4`: 0-1% of pixels off; a 12,420-pixel box in one such surface is 0 in both), the Android tour's picture has them too, and the engine logs no missing texture.

Not tested: a real Windows PC, a real ARM64 Linux computer with a GPU, a real gamepad on the desktop (UTPad's backends are SDL's game controller on Linux and XInput / DirectInput on Windows; tested on Android with the same script package).
