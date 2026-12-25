Unreal Tournament on OldUnreal's 469e patch, for Linux (@ARCH@)
================================================================

There are no game files in here, and none of OldUnreal's either. You need your own Unreal Tournament: CD, GOG or Steam, Game of the Year edition or the original, the folder with System, Maps, Textures, Sounds and Music, as a Windows install or the CDs have it. The 469e patch gets downloaded on the first start.

Start
-----
1. Extract the zip and run UnrealTournament.sh (or double-click "Unreal Tournament.desktop"). The AppImage is the same thing in one file: make it executable and run it.
2. The first start asks for your Unreal Tournament folder and remembers it. Put the folder beside the extracted one, named UnrealTournament, and it's found without asking.
3. Then the setup runs, in a progress window (or in the terminal, if you started it from one). It downloads OldUnreal's 469e patch from github.com/OldUnreal (about 72 MB), checks it against the checksum OldUnreal published, unpacks it into ~/.local/share/UnrealTournament-469e/package with our files on top, deletes the download, and decompresses the maps your copy holds as .unr.uz. That last part takes a minute or two.

The setup needs curl (or wget), tar, bzip2 and an internet connection, once; a newer package of ours downloads the patch again. Your game folder is only read. Settings, logs, the decompressed maps and anything else the game writes go to ~/.local/share/UnrealTournament-469e (the settings: run/System/UnrealTournament.ini and User.ini).

Options
-------
    ./UnrealTournament.sh DM-Deck16][              start a map
    ./UnrealTournament.sh --game-dir=FOLDER        use the game in FOLDER (remembered)
    ./UnrealTournament.sh --choose-game-dir        ask for the folder again
    ./UnrealTournament.sh --renderer=xopengl       or opengl, vulkan (also in Options > Preferences > Video)
    ./UnrealTournament.sh --no-gamepad             the original console, without the gamepad
    ./UnrealTournament.sh --reset-settings         fresh settings from the defaults
    ./UnrealTournament.sh --where                  print the folders in use

What's in it
------------
* OldUnreal's Unreal Tournament patch 469e for Linux, downloaded at the first start. It isn't part of this package; its LICENSE.md, ReleaseNotes.md and Help arrive with it.
* UTPad: gamepad support (stick layouts, button mapping, aim assist, rumble, a menu cursor). Settings under Mod > Gamepad.
* HD textures, if you have a pack: put its folder in your game folder as HDTextures, and its packages are used instead of the original's.

Requirements
------------
@REQUIRES@
SDL 2 and OpenAL from your distribution:
    Debian/Ubuntu: sudo apt install libsdl2-2.0-0 libopenal1
    Fedora:        sudo dnf install SDL2 openal-soft
    Arch:          sudo pacman -S sdl2 openal
@RENDERER@
