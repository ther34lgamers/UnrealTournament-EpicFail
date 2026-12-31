# Unreal Tournament 469e - Release #2 of the EpicFail Collection

Unreal Tournament (1999) on OldUnreal's 469e patch, for Windows, Linux, macOS and Android. The patch is used exactly as OldUnreal publishes it; the port adds gamepad support, a few renderers, the Mac and Android apps, and a setup that fetches everything it needs on the first start. By the real gamers.

You need your own copy of Unreal Tournament (1999). Nothing of the original is in this repository or in any download, and nothing of OldUnreal's either: they don't allow redistributing their patch, so the first start downloads it straight from OldUnreal's GitHub page, checks it against a pinned SHA-256 and sets it up. That needs an internet connection, once.

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

## Downloads

On the Releases page; `RELEASE_NOTES.md` has the notes of the latest release.

* **Windows:** `UnrealTournament-469e-<version>-windows-x86.zip`
* **Linux:** `UnrealTournament-469e-<version>-linux-amd64.zip` and `-linux-arm64.zip`, or the same as `.AppImage`
* **macOS:** `UnrealTournament-469e-<version>-macos.dmg` (Apple silicon and Intel). The `-macos.zip` is the same app for RecompLauncher.
* **Android:** `UnrealTournament-<version>-android-arm64-x86_64.apk` (64-bit ARM, and Intel or AMD Chromebooks)

## What it adds

* **UTPad:** gamepad support in the original's menus and in play, on every platform.
* **Renderers:** XOpenGL, **XOpenGL EX** (XOpenGL with per-pixel lighting of players and weapons), and the original software renderer ported to Linux and Android. The Android app has GPU renderers of its own (NabGpuDrv, AXOpenGLDrv).
* **HD textures and materials:** a texture pack in the game folder named `HDTextures` is used ahead of the original's textures. Normal maps and reflections, made on your computer from the original's textures or from the free community HD set, come with it (`MATERIALS.md`).
* **Android:** the 469e engine on phones, tablets and Chromebooks, with touch controls and a folder picker.

## Installing

### Windows

Extract the zip anywhere and run `Unreal Tournament.exe`. The first start asks for your UT folder (unless the program already sits in one), downloads OldUnreal's 469e patch (about 101 MB), installs it into that folder the way OldUnreal's own installer would, and adds our files. The folder has to be writable, so copy it out of `Program Files` first, and work on a copy if you want to keep the original as it is. 469e for Windows is 32-bit and runs fine on 64-bit Windows.

### Linux

Needs a few things from your distribution (Debian and Ubuntu names):

```
sudo apt install libsdl2-2.0-0 libopenal1 curl bzip2
```

Extract the zip and run `UnrealTournament.sh` (or double-click `Unreal Tournament.desktop`), or make the AppImage executable and run that. The first start asks for your UT folder (only read, and remembered), downloads OldUnreal's 469e patch (about 72 MB), sets it up in `~/.local/share/UnrealTournament-469e` and decompresses the compressed maps (`.unr.uz`) once. Settings and saves live there too. `--game-dir=DIR` names the folder, `--choose-game-dir` asks again, `--where` prints the folders in use.

### macOS

macOS 11 or newer, Apple silicon or Intel. Open the disk image and drag "Unreal Tournament" to Applications (or anywhere). The app isn't notarized, so the first time macOS refuses to open it: System Settings > Privacy & Security, scroll down to "Unreal Tournament", **Open Anyway**. That's once.

The first start downloads OldUnreal's 469e patch for macOS (about 94 MB), builds the game's app from it in `~/Library/Application Support/UT469e Engine` and signs it there, in a window with a progress bar. It then asks for your UT folder (not if it sits beside the app, named `UnrealTournament`) and only reads it. The first start also decompresses the compressed maps once. Settings, saves and logs are in `~/Library/Application Support/UT469e`; `open -a "Unreal Tournament" --args --choose-game-dir` asks for the folder again.

### Android

Android 10 or newer on 64-bit ARM, or an Intel or AMD Chromebook; OpenGL ES 3 for the GPU renderers. Install the APK, copy the original's `System`, `Maps`, `Textures`, `Sounds` and `Music` folders to the device (by default `/sdcard/UnrealTournament`), start the app and point it at the folder (**Choose folder...**; it asks for "All files access" so it can read it). The engine comes with the app.

### RecompLauncher

On Windows, Linux and macOS, [RecompLauncher](https://recomplauncher.com) can set the game up (`recomplauncher.json` in the packages). It asks for your UT folder, which is only read, and for a tick to download [OldUnreal's 469e patch](https://github.com/OldUnreal/UnrealTournamentPatches/releases/tag/v469e) under OldUnreal's license. The patch is required: OldUnreal is the only one who distributes it, so it comes straight from their GitHub page and is checked against the same pinned SHA-256. Settings, saves and logs are then in `recompdata/game` inside the launcher's folder for the game. On Windows the setup copies your game files there; on Linux and a Mac the game keeps reading your UT folder, so leave it where it is. On Linux it needs the same packages as above. RecompLauncher on Android can keep the app's saved games and ladder progress in its cloud saves; no other app can read them. Phone and computer keep separate copies.

### Updating

Extract a newer zip over the old one, drag the newer app over the old one, or install the newer APK over the app. Settings and saves stay.

## Building and docs

* `BUILD.md`: every package from a fresh clone, with one command.
* `MATERIALS.md`: normal maps and reflections from your own textures, and where they go.
* `docs/RENDERERS.md`: the renderers the packages carry.

## Licences

The port's own work is under `LICENSE` (noncommercial, attribution). OldUnreal's patch keeps its own terms; its notices arrive with the download. The renderer and engine sources we build carry their own licenses, which travel with them. No game content belongs in this repository, ever: not the original's files, and not anything made from them.
