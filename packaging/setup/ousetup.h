/*
 * ousetup: the Windows setup library of the desktop packages (compiled into each game's launcher, packaging/setup/ousetup.c).
 *
 * Our packages carry none of OldUnreal's files. The first start asks for the player's game folder (a folder browser), downloads
 * OldUnreal's patch (Unreal 227k or Unreal Tournament 469e) from OldUnreal's release page over HTTPS, checks its SHA-256 against
 * the value pinned in the launcher, unpacks it into the game folder as OldUnreal's own installer does, lays our files over it,
 * runs the game's patch step and deletes what is left over. A window shows every step and its progress.
 *
 * Windows 7 or later (WinHTTP with TLS 1.2: Windows 7 needs its update KB3140245; Windows 10 and 11 need nothing). No other
 * program is needed: the zip is unpacked by this code (stored and deflated entries, CRC checked).
 */
#ifndef OUSETUP_H
#define OUSETUP_H
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>

/* One OldUnreal download (the manifest's line; the launcher's table is generated from packaging/setup/oldunreal.manifest). */
typedef struct {
	const WCHAR* Key;      /* "469e-windows-x86", "227k-windows" */
	const WCHAR* File;
	const char*  Sha256;   /* lower-case hex */
	unsigned long long Size;
	int          Entries;
	const WCHAR* Url;
} OuAsset;

/* ---- the window */
void OuUiOpen(const WCHAR* Title);            /* the progress window (idle until the first step) */
void OuUiSteps(int Total);                    /* "Step 2 of 5" */
void OuUiStep(const WCHAR* Text);             /* begins the next step; progress back to 0 */
void OuUiProgress(int Percent, const WCHAR* Detail);    /* 0..100, or -1 for "working" (marquee); Detail may be NULL */
void OuUiClose(void);
void OuUiPump(void);                          /* lets the window repaint and answer; the library calls it while it works */
BOOL OuCancelled(void);                       /* the player pressed Cancel: every long call returns FALSE soon after */

/* ---- messages (modal): Ask is Yes/No */
void OuError(const WCHAR* Title, const WCHAR* Text);
BOOL OuAsk(const WCHAR* Title, const WCHAR* Text);

/* ---- folders and files */
BOOL OuPickFolder(const WCHAR* Title, const WCHAR* Prompt, const WCHAR* Start, WCHAR* Out /* MAX_PATH */);
void OuJoin(WCHAR* Out, const WCHAR* A, const WCHAR* B);          /* Out = A\B (MAX_PATH; empty when too long) */
BOOL OuExists(const WCHAR* Dir, const WCHAR* Name);
BOOL OuMakeDirs(const WCHAR* Path);           /* creates every missing folder of the path */
BOOL OuRemoveTree(const WCHAR* Dir);          /* deletes a folder and everything in it */
BOOL OuReadText(const WCHAR* Path, char* Out, int Max);           /* the first line of a small file (ASCII/UTF-8); FALSE when missing */
BOOL OuWriteText(const WCHAR* Path, const char* Text);
BOOL OuCopyTree(const WCHAR* From, const WCHAR* To, void (*Progress)(int Done, int Total));   /* copies folder contents over To, replacing */
int  OuCountFiles(const WCHAR* Dir);

/* ---- the download: Url -> Dest (resumable, retried), then the SHA-256 against the asset's. FALSE with Err set. */
BOOL OuDownload(const OuAsset* A, const WCHAR* Dest, WCHAR* Err /* 512 */);
BOOL OuSha256File(const WCHAR* Path, char Hex[65], void (*Progress)(int Percent));

/* ---- the zip: every entry for which Map returns a destination (relative to DestDir; NULL skips it) is written. Map gets the entry's
 * name with forward slashes. Progress is reported to the window by uncompressed bytes. */
typedef const WCHAR* (*OuMapFn)(const WCHAR* Name, void* User, WCHAR* Buf /* MAX_PATH to build in */);
BOOL OuUnzip(const WCHAR* Zip, const WCHAR* DestDir, OuMapFn Map, void* User, WCHAR* Err);

/* ---- a program: run with Cmd (a full command line) in Cwd, wait, pumping the window. Each line it prints is given to Line (may be
 * NULL), e.g. "PROGRESS 40 text". Returns the exit code, or -1 when it could not be started. */
int OuRun(WCHAR* Cmd, const WCHAR* Cwd, void (*Line)(const char* Text, void* User), void* User);

/* the Windows folder where per-user data goes (%LOCALAPPDATA%\Name), created */
BOOL OuDataDir(const WCHAR* Name, WCHAR* Out);

/* the player's game folder (OU_GAME_DIR, the remembered one, next to the launcher, else the folder browser); remembered for next time */
BOOL OuChooseGame(const WCHAR* AppName, const WCHAR* AppId, BOOL (*IsGameFolder)(const WCHAR* Dir), const WCHAR* GameHint, WCHAR* Target /* MAX_PATH */);
/* runs a program that prints "== step text" and "PROGRESS n text" lines (a Python script of ours); shows them in the window, which opens at
 * the first one. Returns its exit code; Last gets the other lines it printed last (for an error message). */
int OuRunSteps(WCHAR* Cmd, const WCHAR* Cwd, const WCHAR* Title, char* Last, int LastMax);

/* ---- the whole first start in one call: the game folder, the download, the unpacking, our files, the patch, the clean-up.
 * Everything is described by an OuGame; the launcher's later code finds the finished folder in Target. FALSE: the player cancelled or
 * it failed (the player has been told). */
typedef struct {
	const WCHAR* AppName;       /* "Unreal Tournament": the window titles */
	const WCHAR* AppId;         /* "UnrealTournament-469e": the folder in %LOCALAPPDATA% (the download, the remembered game folder) */
	const OuAsset* Engine;      /* OldUnreal's zip */
	const WCHAR* EngineWhat;    /* "OldUnreal's Unreal Tournament patch 469e" */
	OuMapFn Map;                /* which entries of the zip to unpack and where (NULL: all, as they are) */
	void* MapUser;
	BOOL OwnFolder;             /* TRUE: the engine goes beside the launcher (the launcher's folder is the install); FALSE: into the game folder the player chooses */
	BOOL (*IsGameFolder)(const WCHAR* Dir);       /* the player's game: for the folder question */
	const WCHAR* GameHint;      /* "the folder with System, Maps, Textures, Sounds" */
	const WCHAR* PayloadDir;    /* our files, a folder beside the launcher (laid over the engine, replacing) */
	const WCHAR* PayloadId;     /* tag and commit: a different one lays the payload and the patch again (no new download) */
	BOOL (*Patch)(const WCHAR* Target, WCHAR* Err);   /* after the engine and the payload: the game's own changes; idempotent; may use OuUiProgress and OuRun */
	int FinishSteps;            /* OuPrepare: the steps its Finish shows itself (0: none) */
	const WCHAR* StampFile;     /* in the target: what was installed (readable by the player), e.g. L"OldUnreal-port-setup.txt" */
} OuGame;
BOOL OuEnsure(const OuGame* G, WCHAR* Target /* MAX_PATH */);
BOOL OuSelfDir(WCHAR* Out);   /* the launcher's own folder */

/* ---- under RecompLauncher (recomplauncher.json). It gives one folder for everything the game writes (RECOMPLAUNCHER_DATA): the player's
 * game folder is then only read, and the game is set up in <data>\game from a copy of it. Only the setup step downloads, never Play. */
BOOL OuLauncherData(WCHAR* Out /* MAX_PATH */);        /* the folder it gives; FALSE: not started by it */
/* the setup step (--prepare --game-dir=<folder>): no window and no question, "progress <0-1> <text>" lines on standard output. OldUnreal's
 * patch is downloaded only with --download-patch --accept-oldunreal-license, which the player's tick in the launcher gives. After it is set up, Finish makes what is left (the settings file). Returns the exit code. */
int OuPrepare(const OuGame* G, void (*Finish)(const WCHAR* Target));
/* Play: the folder the setup step made, FALSE when it has not run for this package (said on standard error) */
BOOL OuPrepared(const OuGame* G, WCHAR* Target /* MAX_PATH */);
/* the value of a --name=value argument (Name with its dashes and the equals sign); FALSE when it is not there or empty */
BOOL OuArg(const WCHAR* Name, WCHAR* Out, int Max);
BOOL OuHasArg(const WCHAR* Name);     /* the argument --name is there */


#endif
