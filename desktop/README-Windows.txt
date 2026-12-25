Unreal Tournament on OldUnreal's 469e patch, with gamepad support, for Windows
=============================================================================

There are no game files in here. You need your own Unreal Tournament: CD, GOG or Steam, Game of the Year edition or the original, the folder with System, Maps, Textures, Sounds and Music.

Install
-------
1. Extract the zip anywhere (into your Unreal Tournament folder works too) and double-click "Unreal Tournament.exe".
2. If it isn't sitting in an Unreal Tournament folder, the first start asks for yours and remembers it. The folder has to be writable, and one under "Program Files" isn't: copy it somewhere like C:\Games\UnrealTournament first.
3. Then it sets the engine up, in a window that shows each step. OldUnreal's files can't be redistributed, so none are in this zip. The setup downloads OldUnreal's 469e patch from github.com/OldUnreal (about 101 MB), checks it against its checksum, installs it into your Unreal Tournament folder the way OldUnreal's own installer does, adds our files and deletes the download. The patch's newer System, Textures and Help files replace the old ones, so work on a copy if you want to keep the original as it is.
4. That needs an internet connection, once. After that, "Unreal Tournament.exe" goes straight into the game (use that one, not the one in System). A newer package of ours only adds its own files again, without a new download.

"Unreal Tournament.exe" switches the gamepad on in the settings (System\UnrealTournament.ini), decompresses maps that only exist as .unr.uz (once) and starts the game. Anything after it on the command line goes to the game, a map for example:

    "Unreal Tournament.exe" DM-Deck16][

The gamepad
-----------
UTPad: stick layouts, button mapping, aim assist, rumble and a menu cursor; settings under Mod > Gamepad. Xbox pads and anything Windows lists as a game controller work.

To play without it, start once with --no-gamepad:

    "Unreal Tournament.exe" --no-gamepad

That puts the original console back in the settings, so System\UnrealTournament.exe starts without the gamepad too. Starting "Unreal Tournament.exe" without the option switches it on again.

What's in it
------------
* OldUnreal's Unreal Tournament patch 469e for Windows, downloaded at the first start. It isn't part of this zip; its LICENSE.md, ReleaseNotes.md and Help arrive with it. It's the 32-bit build OldUnreal publishes, and it runs on 64-bit Windows.
* UTPad: System\UTPad.u, UTPad.int and UTPad.dll.
* Unreal Tournament.exe: the launcher described above.

Requirements
------------
Windows 7 or newer and a graphics driver with OpenGL or Direct3D 9/11. The renderer is whatever your settings say (469e's default: OpenGL); Options > Preferences > Video changes it.

Removing it
-----------
Start once with --no-gamepad, then delete "Unreal Tournament.exe", the payload folder, README-469e-Gamepad.txt, UTRelease.txt, OldUnreal-port-setup.txt and System\UTPad.u, UTPad.int and UTPad.dll. The 469e patch itself stays.
