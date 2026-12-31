# Unreal Tournament on Android (469e)

The app (`android`, package `org.realgamers.ut99`) runs OldUnreal's 469e Linux ARM64 engine inside the APK with a glibc userland, as the DS9 The Fallen app does (its code is the base). Rendering: NabGpuDrv (command stream to a GLES 3 executor in the app) or SoftDrv. The game's data is the player's own install, copied as it is to `/sdcard/UnrealTournament`.

## Build

```
scripts/build-gpudrv.sh 469 linux-arm64 && scripts/build-gpudrv.sh android      # when the render device changed
scripts/build-axopengl.sh 469 linux-arm64                              # AXOpenGLDrv, the GPU renderer with per-pixel lighting (android_payload.py needs it)
PLATFORM=linux-arm64 scripts/build-native.sh                           # UTPad.so (the gamepad natives)
scripts/build-native.sh && scripts/build-scripts.sh           # UTPad.u (compiled by the x86-64 ucc, needs its UTPad.so)
scripts/android-libs.sh                                                # glibc, the shim, the executor
scripts/android-build.sh [--install <adb serial>]...                   # payload, clean debug build, library check
scripts/android-release.sh <tag> <version code>                        # signed release APK in build/release
```

The release key is `~/.config/ut99-android/release.jks` (password in `release.pass` beside it; alias `ut99`). Every published APK needs this key and a higher version code than the one before. Keep a copy of both files: without them no update can be published.

## What is in the APK

* `lib/arm64-v8a`: the engine's modules and executables under `lib*.so` names (Android only unpacks those), glibc, the shim `libnabexe.so`, the executor `libnabgpu.so`, NabGpuDrv, SoftDrv, `UTPad.so`. `assets/ut-payload.txt` maps the names back.
* `assets/patch.zip`: the 469e patch's `System` packages, `Textures`, `SystemLocalized`, `Help`, `Web`, and our `UTPad.u`/`UTPad.int`. These are OldUnreal's files, not the game's; the original's files are never in the APK.

## On the device

* `GameLayout`: `files/game/{System,Textures,Maps,...}` are link farms over the patch files and the player's install (the patch wins; a folder `HDTextures` in the data folder comes first in the textures). Settings: `files/config/UnrealTournament.ini`, `User.ini`. Saved games: `files/game/Save`.
* `SaveDoor`: cloud saves in RecompLauncher. A content provider at `<package>.recompsaves` that answers only RecompLauncher (package name and signing certificate) and gives it the files of `files/game/Save` (place 0) and `files/config/User.ini`, which has the ladder progress (place 1). Backups match the places by number, so their order has to stay. It is our own code for the "save door" interface in RecompLauncher's `docs/DEVELOPERS.md`: their `RecompSaveDoor.java` is GPL-3 and does not go with this app's license. If they ever change their signing certificate, `SaveDoor.CERT` has to follow.
* `MapUnpack`: the retail CDs ship some maps as `.unr.uz`; they are decompressed once with the engine's own `ucc decompress` into `files/maps`.
* `EngineActivity`: a new ini gets the screen's shape at 720 lines, the GPU render device, the console class `UTPad.UTPadConsole`, and the menus at 1.5x (as on 640x480). Without a map argument the game starts as on a PC (the intro, then the menu).
* Setup screen (`MainActivity`): data check, renderer, resolution, Play, and "Reset settings to defaults" (the next Play starts from fresh inis; the game data is not touched).

## Input

* The gamepad package `UTPad` (see `docs/GAMEPAD.md`) reads the pad state the app writes to `files/input/pad.txt`: physical controllers and the on-screen pad are the same to the game. The on-screen buttons take their labels from the bindings in `User.ini` `[UTPad.UTPad]`.
* Menus: a touch is the mouse (`files/input/touch.log`, read by the shim). `UTPadConsole` takes the mouse position again before every click (UWindow reads it once a frame, a tap moves and clicks at once) and drops the click that would close a menu-bar menu its own touch just opened.
* The pencil button opens the system keyboard for text fields.

## Tests

`scripts/device-tour.sh <serial>` starts every map of the install on the device and records load, frame rate and a picture (`build/ut/device-tour/`). Device tests end with `am force-stop org.realgamers.ut99`.

* Setup screen, "Choose folder..." (2026-12-20, branch setup-folder-browser, checked on the Lenovo with a debug build installed beside the player's app (access off -> the access screen, back -> the dialog opens at the saved folder with "The game files are here.", Use this folder -> the check: UT 83 maps and 21 compressed maps, READY)): a dialog over the device's storage (internal, SD card, USB drive; `FolderBrowser`) that fills the data location and runs the check. The engine opens files by path, so it lists paths (the system folder picker answers with document addresses). It asks for "All files access" first and opens when the player is back. Choosing a `System` folder takes the folder above it.
