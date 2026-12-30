/*
 * "Unreal Tournament.exe": the double-click launcher of the Windows release package (scripts/package-release.sh).
 *
 * The package holds our files only (the folder payload\ beside this program: UTPad, our XOpenGLDrv, the read-me): none of OldUnreal's. The
 * first start (packaging/setup/ousetup.c, OuEnsure)
 *   1. asks for the player's Unreal Tournament folder with a folder browser (remembered in %LOCALAPPDATA%\UnrealTournament-469e), unless
 *      this program already sits in one;
 *   2. downloads OldUnreal's 469e patch from github.com/OldUnreal, checks its SHA-256 against the pinned value, installs it into that
 *      folder as OldUnreal's installer does, lays payload\ over it and deletes the download, in a window that shows each step;
 *   3. later starts only compare the stamp (OldUnreal-port-setup.txt in the game folder) and go on.
 * Then, as before, it
 *   a. turns the gamepad on in the settings file System\UnrealTournament.ini (made from 469e's Default.ini when there is none
 *      yet, or only a stub without the engine's own settings, which is kept as .bak): [Engine.Engine] Console=UTPad.UTPadConsole, and [WinDrv.WindowsClient] UseJoystick=False, so the engine does not
 *      read the pad a second time as a joystick. Only these keys are written, and only when they differ. --no-gamepad as the
 *      first argument puts the game's own console back (UTMenu.UTConsole) instead;
 *   b. decompresses the maps the folder holds only compressed (Maps\*.unr.uz without their .unr, as the CDs and the bonus packs
 *      ship them) with the engine's own "UCC.exe decompress", once, in a console window that shows the progress;
 *   c. starts System\UnrealTournament.exe with the remaining arguments (a map or URL, engine options).
 *
 * RecompLauncher (recomplauncher.json) runs "--prepare --game-dir=<folder>" once, without a window (OuPrepare): the game is then set up
 * in the data folder it gives, from a copy of the player's files and OldUnreal's patch, downloaded after the player's tick, with the
 * settings made and the maps decompressed. Play starts that one and waits for it to end. Without RecompLauncher and without --prepare
 * nothing of this applies.
 *
 * Build (scripts/package-release.sh does it): clang-cl + lld-link + the xwin CRT/SDK as the Windows modules
 * (scripts/build-native.sh), 32-bit as 469e's Windows build, the C runtime linked in (/MT).
 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include "ousetup.h"
#include "ou-manifest.h"        /* generated: OldUnreal's downloads (packaging/setup/gen-manifest-h.py) */
#ifndef PORT_ID
#define PORT_ID L"dev"
#endif

#define TITLE L"Unreal Tournament"
#define PAD_CONSOLE L"UTPad.UTPadConsole"
#define OWN_CONSOLE L"UTMenu.UTConsole"

static WCHAR Root[MAX_PATH], Sys[MAX_PATH], Maps[MAX_PATH], Ini[MAX_PATH];

static void Join(WCHAR* Out, const WCHAR* A, const WCHAR* B) { OuJoin(Out, A, B); }
static BOOL Exists(const WCHAR* Dir, const WCHAR* Name)
{
	WCHAR P[MAX_PATH]; Join(P, Dir, Name);
	return P[0] && GetFileAttributesW(P) != INVALID_FILE_ATTRIBUTES;
}
static int Fail(const WCHAR* Text) { MessageBoxW(NULL, Text, TITLE, MB_OK | MB_ICONEXCLAMATION); return 1; }

/* The command line after the program name, as typed. */
static const WCHAR* ExtraArgs(void)
{
	const WCHAR* C = GetCommandLineW();
	if (*C == L'"') { C++; while (*C && *C != L'"') C++; if (*C) C++; }
	else while (*C && *C != L' ' && *C != L'\t') C++;
	while (*C == L' ' || *C == L'\t') C++;
	return C;
}
static BOOL StartsWithWord(const WCHAR* S, const WCHAR* Word)
{
	int n = lstrlenW(Word);
	return CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, S, lstrlenW(S) < n ? lstrlenW(S) : n, Word, n) == CSTR_EQUAL
		&& (S[n] == 0 || S[n] == L' ' || S[n] == L'\t');
}

/* Sets Key in Section unless it already has that value (the file is not rewritten then). */
static void SetKey(const WCHAR* Section, const WCHAR* Key, const WCHAR* Value)
{
	WCHAR Have[256];
	GetPrivateProfileStringW(Section, Key, L"", Have, 256, Ini);
	if (lstrcmpiW(Have, Value) != 0) WritePrivateProfileStringW(Section, Key, Value, Ini);
}

static DWORD RunExit;           /* the exit code of the last program Run waited for */
/* Runs a program in System and waits for it; FALSE when it could not be started. */
static BOOL Run(WCHAR* Cmd, BOOL Wait, DWORD Flags)
{
	STARTUPINFOW Si; PROCESS_INFORMATION Pi;
	ZeroMemory(&Si, sizeof(Si)); Si.cb = sizeof(Si);
	if (!CreateProcessW(NULL, Cmd, NULL, NULL, FALSE, Flags, NULL, Sys, &Si, &Pi)) return FALSE;
	if (Wait) { WaitForSingleObject(Pi.hProcess, INFINITE); GetExitCodeProcess(Pi.hProcess, &RunExit); }
	CloseHandle(Pi.hThread); CloseHandle(Pi.hProcess);
	return TRUE;
}

static void Say(const WCHAR* Text)
{
	DWORD Done; HANDLE H = GetStdHandle(STD_OUTPUT_HANDLE);
	if (H && H != INVALID_HANDLE_VALUE) WriteConsoleW(H, Text, lstrlenW(Text), &Done, NULL);
}

static BOOL Preparing;          /* the setup step: progress lines, no console window */

/* Maps\<Name>.unr.uz without Maps\<Name>.unr: "UCC decompress" writes <Name>.unr into System, from where it is moved to Maps. */
static void DecompressMaps(void)
{
	WCHAR Pat[MAX_PATH], Unr[MAX_PATH], Src[MAX_PATH], Made[MAX_PATH], Dst[MAX_PATH], Cmd[MAX_PATH * 2 + 64], Line[64];
	WIN32_FIND_DATAW F; HANDLE H; int Pass, Total = 0, Done = 0; BOOL Console = FALSE;
	Join(Pat, Maps, L"*.unr.uz");
	for (Pass = 0; Pass < 2; Pass++)               /* 0: count, 1: decompress */
	{
		if (Pass == 1 && Total == 0) return;
		if (Pass == 1 && Preparing) OuUiStep(L"Decompressing the maps");
		else if (Pass == 1) { Console = AllocConsole(); SetConsoleTitleW(TITLE); Say(L"Decompressing the maps (once) ...\r\n"); }
		if ((H = FindFirstFileW(Pat, &F)) == INVALID_HANDLE_VALUE) return;
		do {
			int n = lstrlenW(F.cFileName);
			if ((F.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || n < 8 || n >= MAX_PATH) continue;
			lstrcpyW(Unr, F.cFileName); Unr[n - 3] = 0;                 /* <Name>.unr */
			if (Exists(Maps, Unr)) continue;
			if (Pass == 0) { Total++; continue; }
			Join(Src, Maps, F.cFileName); Join(Made, Sys, Unr); Join(Dst, Maps, Unr);
			if (!Src[0] || !Made[0] || !Dst[0]) continue;
			if (lstrlenW(Sys) + lstrlenW(Src) + 32 >= MAX_PATH * 2 + 64) continue;
			wsprintfW(Cmd, L"\"%s\\UCC.exe\" decompress \"%s\"", Sys, Src);     /* (the full path: CreateProcess does not look in the child's folder) */
			Done++; wsprintfW(Line, L"  %d of %d: ", Done, Total); Say(Line); Say(Unr); Say(L"\r\n");
			if (Preparing) { wsprintfW(Line, L"%d of %d", Done, Total); OuUiProgress((Done - 1) * 100 / Total, Line); }
			DeleteFileW(Made);
			if (Run(Cmd, TRUE, Preparing ? CREATE_NO_WINDOW : 0)) MoveFileW(Made, Dst);
		} while (FindNextFileW(H, &F));
		FindClose(H);
	}
	if (Console) FreeConsole();
}

/* The player's Unreal Tournament: System with Botpack.u, and Maps, Sounds, Textures (CD, GOG and Steam installs alike). */
static BOOL IsGameFolder(const WCHAR* Dir)
{
	WCHAR S[MAX_PATH];
	Join(S, Dir, L"System");
	return S[0] && OuExists(S, L"Botpack.u") && OuExists(Dir, L"Maps") && OuExists(Dir, L"Sounds") && OuExists(Dir, L"Textures");
}
/* Everything of OldUnreal's patch except UnrealEd's resources (the port has no editor). */
static const WCHAR* MapEntry(const WCHAR* Name, void* User, WCHAR* Buf)
{
	(void)User; (void)Buf;
	if (!_wcsnicmp(Name, L"System/editorres/", 17)) return NULL;
	return Name;
}

/* the folders of the finished game; FALSE when its path is too long */
static BOOL SetFolders(void)
{
	Join(Sys, Root, L"System"); Join(Maps, Root, L"Maps"); Join(Ini, Sys, L"UnrealTournament.ini");
	return Sys[0] && Maps[0] && Ini[0];
}
/* System\UnrealTournament.ini: made from 469e's Default.ini when there is no whole one, and the gamepad's keys in it; FALSE when it cannot be made */
static BOOL MakeSettings(BOOL Pad)
{
	WCHAR Have[256], Src[MAX_PATH];
	/* A settings file that is no whole one (a folder copied from the CD has a 232-byte UnrealTournament.ini with only the bonus
	 * packs' ServerPackages; the game's installer would have merged it into Default.ini): the engine stops on it with "Can't find
	 * ini:Engine.Engine.GameEngine". It is kept as UnrealTournament.ini.bak and the settings start from 469e's Default.ini. */
	if (Exists(Sys, L"UnrealTournament.ini"))
	{
		GetPrivateProfileStringW(L"Engine.Engine", L"GameEngine", L"", Have, 256, Ini);
		if (!Have[0])
		{
			Join(Src, Sys, L"UnrealTournament.ini.bak");
			if (Src[0]) MoveFileExW(Ini, Src, MOVEFILE_REPLACE_EXISTING);
		}
	}
	if (!Exists(Sys, L"UnrealTournament.ini"))
	{
		Join(Src, Sys, L"Default.ini");
		if (!CopyFileW(Src, Ini, TRUE) && !Exists(Sys, L"UnrealTournament.ini"))
			return FALSE;
		SetFileAttributesW(Ini, FILE_ATTRIBUTE_NORMAL);
	}
	if (Pad)
	{
		SetKey(L"Engine.Engine", L"Console", PAD_CONSOLE);
		SetKey(L"WinDrv.WindowsClient", L"UseJoystick", L"False");
	}
	else
	{
		GetPrivateProfileStringW(L"Engine.Engine", L"Console", L"", Have, 256, Ini);
		if (lstrcmpiW(Have, PAD_CONSOLE) == 0) WritePrivateProfileStringW(L"Engine.Engine", L"Console", OWN_CONSOLE, Ini);
	}
	WritePrivateProfileStringW(NULL, NULL, NULL, Ini);            /* written out before the engine reads it */
	return TRUE;
}
/* the setup step's end: the settings file, so that a launcher can write settings into it, and the maps */
static void FinishSetup(const WCHAR* Target)
{
	WCHAR Save[MAX_PATH]; BOOL New;
	lstrcpynW(Root, Target, MAX_PATH); if (!SetFolders()) return;
	New = !Exists(Sys, L"UnrealTournament.ini");
	/* (FirstRun: the engine's version, as its own first-start dialog leaves it. The launcher has the renderer setting, so Play opens the game and not that dialog) */
	if (MakeSettings(TRUE) && New) { WritePrivateProfileStringW(L"FirstRun", L"FirstRun", L"469", Ini); WritePrivateProfileStringW(NULL, NULL, NULL, Ini); }
	Join(Save, Root, L"Save"); if (Save[0]) OuMakeDirs(Save);
	DecompressMaps();
}
/* past a leading --game-dir=... (this program's, not the engine's) */
static const WCHAR* SkipGameDir(const WCHAR* C)
{
	while (!wcsncmp(C + (*C == L'"'), L"--game-dir=", 11))
	{
		BOOL Q = FALSE;
		for (; *C && (Q || (*C != L' ' && *C != L'\t')); C++) if (*C == L'"') Q = !Q;
		while (*C == L' ' || *C == L'\t') C++;
	}
	return C;
}

int WINAPI wWinMain(HINSTANCE Inst, HINSTANCE Prev, LPWSTR CmdLine, int Show)
{
	static WCHAR Cmd[32768];
	const WCHAR* Args = ExtraArgs(); WCHAR Data[MAX_PATH];
	BOOL Pad = TRUE, Launcher = OuLauncherData(Data);
	int Code;
	OuGame G;

	ZeroMemory(&G, sizeof(G));
	G.AppName = TITLE; G.AppId = L"UnrealTournament-469e"; G.Engine = OuFind(L"469e-windows-x86"); G.EngineWhat = L"OldUnreal's Unreal Tournament patch 469e";
	G.Map = MapEntry; G.OwnFolder = FALSE; G.IsGameFolder = IsGameFolder; G.GameHint = L"the one with System, Maps, Textures and Sounds";
	G.PayloadDir = L"payload"; G.PayloadId = PORT_ID; G.StampFile = L"OldUnreal-port-setup.txt";
	if (!G.Engine) return Fail(L"This program has no download for 469e.");
	G.FinishSteps = 1;
	if (OuHasArg(L"--prepare")) { Preparing = TRUE; return OuPrepare(&G, FinishSetup); }
	if (Launcher) { if (!OuPrepared(&G, Root)) return 20; Args = SkipGameDir(Args); }
	else if (!OuEnsure(&G, Root)) return 1;
	if (!SetFolders()) return Fail(L"This folder's path is too long: move the game to a shorter one.");
	if (!Exists(Sys, L"UnrealTournament.exe") || !Exists(Sys, L"UTPad.dll") || !Exists(Sys, L"Default.ini"))
		return Fail(L"The engine's files are not in the game folder (System\\UnrealTournament.exe, System\\UTPad.dll). Delete OldUnreal-port-setup.txt in the game folder and start again to set it up again.");

	if (StartsWithWord(Args, L"--no-gamepad")) { Pad = FALSE; Args += 12; while (*Args == L' ' || *Args == L'\t') Args++; }
	if (!MakeSettings(Pad))
		return Fail(L"Could not create System\\UnrealTournament.ini: is the game folder writable?\n\n"
			L"(A game under \"Program Files\" is not: copy the folder somewhere else, for example C:\\Games.)");

	if (!Launcher) DecompressMaps();                              /* (under RecompLauncher the setup step did) */

	wsprintfW(Cmd, L"\"%s\\UnrealTournament.exe\" ", Sys);
	if (lstrlenW(Cmd) + lstrlenW(Args) >= 32760) return Fail(L"The command line is too long.");
	lstrcatW(Cmd, Args);
	if (!Run(Cmd, Launcher, 0))                                   /* (RecompLauncher follows this program: play time, crashes) */
	{
		Code = (int)GetLastError(); wsprintfW(Cmd, L"Could not start System\\UnrealTournament.exe (error %d).", Code);
		return Fail(Cmd);
	}
	return Launcher ? (int)RunExit : 0;
}
