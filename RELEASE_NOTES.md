## Changes

- **RecompLauncher (Windows, Linux and macOS):** [RecompLauncher](https://recomplauncher.com) can now set the game up and start it. Pick your Unreal Tournament folder and tick the download of OldUnreal's 469e patch, which is required and comes straight from OldUnreal. Your game folder is only read; settings, saves and logs stay in the launcher's folder for the game. The renderer, anti-aliasing and V-Sync can be set in the launcher. This is a separate copy: it doesn't take over settings or saves from a game you set up without the launcher. Without it, the packages work as before.
- **Cloud saves on Android:** RecompLauncher on Android can now back up the app's saved games and ladder progress (with your player name and controls). Only RecompLauncher can read them. Phone and computer keep separate copies.

## Requirements

- Your own **Unreal Tournament** (CD, GOG or Steam; Game of the Year edition or the original): the folder with System, Maps, Textures, Sounds and Music, and for Windows also Help (without its `Logo.bmp` the engine stops at the start). No download contains game files or any of OldUnreal's files: the first start downloads OldUnreal's 469e patch from OldUnreal (an internet connection, once).
- **Windows:** Windows 7 or newer (the 32-bit engine runs on 64-bit Windows) with an OpenGL or Direct3D 9/11 graphics driver; the game folder must be writable (not under `Program Files`).
- **Linux x86-64:** glibc 2.14 or newer, a graphics driver with OpenGL 3.3 (or Vulkan), SDL2 and OpenAL (Debian/Ubuntu: `sudo apt install libsdl2-2.0-0 libopenal1`), and for the first start curl or wget, tar and bzip2.
- **Linux ARM64:** glibc 2.17 or newer, SDL2 and OpenAL, and the same tools for the first start.
- **macOS:** macOS 11 or newer on Apple silicon or Intel, an internet connection for the first start, and your Unreal Tournament folder (System, Maps, Textures, Sounds; from the CDs, GOG or Steam, copied from a PC).

## Installation

### Windows

1. Download the Windows zip of this release.
2. Extract the zip anywhere (or into your Unreal Tournament folder) and start `Unreal Tournament.exe`.
3. Follow the steps in the window; it needs an internet connection once. Later starts go straight into the game. The zip's `README.txt` has the details.

### Linux

1. Download the zip or the AppImage for your CPU.
2. Extract the zip (or make the AppImage executable) and start it.
3. Follow the steps in the window (or the terminal); it needs an internet connection once. The AppImage without FUSE: `--appimage-extract-and-run`. The zip's `README.txt` has the details.

### macOS

1. Download the disk image (`-macos.dmg`; the `-macos.zip` is for RecompLauncher), open it and drag "Unreal Tournament" to Applications (or anywhere).
2. The first time, macOS says it cannot check the app for malicious software (it is not signed by a registered Apple developer): open System Settings > Privacy & Security, scroll to the message about "Unreal Tournament" and click "Open Anyway".
3. At the first start the app sets the game's engine up, once, in a window that shows each step: it needs an internet connection.
4. Then it asks for your Unreal Tournament folder (System, Maps, Textures, Sounds; from the CDs, GOG or Steam, copied from a PC), unless that folder is beside the app, named "UnrealTournament". The folder is only read. The first start also decompresses the maps your install holds compressed (.unr.uz), once.

The disk image's `README.txt` has the details; `open -a "Unreal Tournament" --args --choose-game-dir` asks for the game folder again.

### Android

1. Copy your Unreal Tournament's System, Maps, Textures, Sounds and Music folders to the device, by default to /sdcard/UnrealTournament.
2. Install UnrealTournament-v0.1.10-android-arm64-x86_64.apk.
3. Open Unreal Tournament: tap Grant "All files access", hit the button to browse to the data folder if it is not /sdcard/UnrealTournament, tap Save location and check data (it should say READY), then Play.
4. On an Intel or AMD Chromebook (also ARM ones): turn on Android apps, copy the folder into Play files in the Files app (Android sees it as /sdcard), turn on Settings > About ChromeOS > Developers > Linux development environment > Develop Android apps > Enable ADB debugging, and install the APK from the Linux terminal with adb install <apk>.


## Known issues

- **The Mac zip for RecompLauncher** was set up, updated and played on one Mac (Apple silicon, macOS 27) with the commands RecompLauncher runs, but not yet from RecompLauncher's own window. On Android, RecompLauncher's backups and restores of the saves were tried on a Retroid handheld, but not the upload to its cloud. Reports are welcome.
- **The Mac app was tested on one Mac,** an M1 with macOS 27, natively (arm64), not on an Intel Mac or under Rosetta, nor on macOS 11 to 26. Its Cancel button and an update from one release to the next were not tried on a Mac. Reports are welcome.
- The Mac app is signed ad hoc, not notarized: macOS asks once (step 2 above).
- **The first start has not been run on a real Windows PC or on Linux ARM64 / 32-bit x86 hardware:** Windows was run under Wine, the Linux ARM64 and x86 packages are built the same way but were not started. The zenity and kdialog progress dialogs were not looked at (the terminal output was). Reports are welcome.
- **The download is from OldUnreal:** if their release page moves or changes a file, the first start stops at the checksum and says so; the package then needs an update.
- **Intel and AMD Chromebooks have not been tried:** the x86-64 build was checked on Android's x86-64 emulator and on a PC (see Changes), not on a real Chromebook. Reports are welcome.
