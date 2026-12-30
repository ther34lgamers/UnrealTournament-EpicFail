/*
 * ousetup.c: the Windows setup library (see ousetup.h). Compiled into each game's launcher:
 *   i686-w64-mingw32-gcc -municode -mwindows -Os -s -static ... launcher.c ousetup.c -lwinhttp -lbcrypt -lshell32 -lole32 -lcomctl32 -luser32 -lgdi32
 * (the Windows 7 or later API: WinHTTP, CNG, the shell's folder browser).
 */
#define _WIN32_IE 0x0600
#define WINVER 0x0601
#define _WIN32_WINNT 0x0601
#include "ousetup.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <shellapi.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(s) ((s) >= 0)
#endif

/* ================================================================== the window */
static HWND gWnd, gStep, gDetail, gBar, gCancel;
static int gSteps, gStepNo;
static WCHAR gStepText[256];
static volatile BOOL gCancelled;
static HFONT gFont;
static BOOL gLines;      /* OuPrepare: progress lines on standard output in place of the window */

BOOL OuCancelled(void) { return gCancelled; }

static LRESULT CALLBACK WndProc(HWND H, UINT M, WPARAM W, LPARAM L)
{
	if (M == WM_COMMAND && LOWORD(W) == 2) { gCancelled = TRUE; EnableWindow(gCancel, FALSE); SetWindowTextW(gDetail, L"Cancelling ..."); return 0; }
	if (M == WM_CLOSE) { gCancelled = TRUE; return 0; }
	return DefWindowProcW(H, M, W, L);
}

void OuUiPump(void)
{
	MSG Msg;
	while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&Msg); DispatchMessageW(&Msg); }
}

static HWND Ctl(const WCHAR* Class, const WCHAR* Text, DWORD Style, int X, int Y, int W, int H, int Id)
{
	HWND C = CreateWindowExW(0, Class, Text, WS_CHILD | WS_VISIBLE | Style, X, Y, W, H, gWnd, (HMENU)(INT_PTR)Id, GetModuleHandleW(NULL), NULL);
	if (gFont) SendMessageW(C, WM_SETFONT, (WPARAM)gFont, TRUE);
	return C;
}

/* a line on standard output (Err: standard error), UTF-8 */
static void Say(BOOL Err, const WCHAR* Text)
{
	char B[4200]; DWORD N; int L = WideCharToMultiByte(CP_UTF8, 0, Text, -1, B, sizeof(B) - 1, NULL, NULL); HANDLE H = GetStdHandle(Err ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
	if (L <= 0 || !H || H == INVALID_HANDLE_VALUE) return;
	B[L - 1] = '\n'; WriteFile(H, B, L, &N, NULL);
}
static void SayProgress(int Percent, const WCHAR* Detail)
{
	static int Last = -1, LastStep = 0; int P; WCHAR B[600];
	P = ((gStepNo > 0 ? gStepNo - 1 : 0) * 100 + Percent) * 10 / (gSteps > 0 ? gSteps : 1); if (P < 10) P = 10; if (P > 990) P = 990;
	if (P < Last) P = Last;                       /* (never back: the checksum after a download counts from 0 again) */
	if (P == Last && gStepNo == LastStep) return;
	Last = P; LastStep = gStepNo; wsprintfW(B, L"progress 0.%03d %s%s%s%s", P, gStepText, Detail && *Detail ? L" (" : L"", Detail ? Detail : L"", Detail && *Detail ? L")" : L""); Say(FALSE, B);
}

void OuUiOpen(const WCHAR* Title)
{
	WNDCLASSW C; RECT R; int W = 520, H = 190, X, Y;
	INITCOMMONCONTROLSEX Cc = { sizeof(Cc), ICC_PROGRESS_CLASS };
	InitCommonControlsEx(&Cc);
	ZeroMemory(&C, sizeof(C));
	C.lpfnWndProc = WndProc; C.hInstance = GetModuleHandleW(NULL); C.lpszClassName = L"OuSetupWindow";
	C.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); C.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	C.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
	RegisterClassW(&C);
	gFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
	SystemParametersInfoW(SPI_GETWORKAREA, 0, &R, 0);
	X = R.left + (R.right - R.left - W) / 2; Y = R.top + (R.bottom - R.top - H) / 3;
	gWnd = CreateWindowExW(WS_EX_APPWINDOW, C.lpszClassName, Title, WS_CAPTION | WS_SYSMENU | WS_VISIBLE, X, Y, W, H, NULL, NULL, C.hInstance, NULL);
	gStep = Ctl(L"STATIC", L"", SS_LEFT, 16, 14, W - 48, 20, 10);
	gDetail = Ctl(L"STATIC", L"", SS_LEFT, 16, 40, W - 48, 20, 11);
	gBar = Ctl(PROGRESS_CLASSW, L"", 0, 16, 72, W - 48, 22, 12);
	SendMessageW(gBar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
	gCancel = Ctl(L"BUTTON", L"Cancel", BS_PUSHBUTTON, W - 16 - 90 - 16, 108, 90, 26, 2);
	gSteps = 0; gStepNo = 0; gCancelled = FALSE;
	OuUiPump();
}
void OuUiSteps(int Total) { gSteps = Total; gStepNo = 0; }
static void ShowStep(void)
{
	WCHAR B[400];
	if (gSteps > 0) wsprintfW(B, L"Step %d of %d: %s", gStepNo, gSteps, gStepText); else lstrcpynW(B, gStepText, 400);
	if (gStep) SetWindowTextW(gStep, B);
}
void OuUiStep(const WCHAR* Text)
{
	gStepNo++; lstrcpynW(gStepText, Text, 256);
	if (gLines) { SayProgress(0, NULL); return; }
	if (!gWnd) return;
	ShowStep(); SetWindowTextW(gDetail, L""); SendMessageW(gBar, PBM_SETPOS, 0, 0);
	OuUiPump();
}
void OuUiProgress(int Percent, const WCHAR* Detail)
{
	static DWORD Last;
	DWORD Now = GetTickCount();
	if (gLines) { SayProgress(Percent < 0 ? 0 : Percent > 100 ? 100 : Percent, Detail); return; }
	if (!gWnd) return;
	if (Now - Last < 40 && Percent > 0 && Percent < 100) return;      /* 25 repaints a second are enough */
	Last = Now;
	if (Percent < 0) Percent = 0; if (Percent > 100) Percent = 100;
	SendMessageW(gBar, PBM_SETPOS, Percent, 0);
	if (Detail) SetWindowTextW(gDetail, Detail);
	OuUiPump();
}
void OuUiClose(void)
{
	if (gWnd) { DestroyWindow(gWnd); gWnd = NULL; OuUiPump(); }
}

void OuError(const WCHAR* Title, const WCHAR* Text) { MessageBoxW(gWnd, Text, Title, MB_OK | MB_ICONEXCLAMATION | MB_SETFOREGROUND); }
BOOL OuAsk(const WCHAR* Title, const WCHAR* Text) { return MessageBoxW(gWnd, Text, Title, MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) == IDYES; }

/* ================================================================== paths and files */
void OuJoin(WCHAR* Out, const WCHAR* A, const WCHAR* B)
{
	int n = lstrlenW(A);
	if (n + 1 + lstrlenW(B) >= MAX_PATH) { Out[0] = 0; return; }
	lstrcpyW(Out, A);
	if (n && Out[n - 1] != L'\\') Out[n++] = L'\\';
	lstrcpyW(Out + n, B);
}
BOOL OuExists(const WCHAR* Dir, const WCHAR* Name)
{
	WCHAR P[MAX_PATH]; OuJoin(P, Dir, Name);
	return P[0] && GetFileAttributesW(P) != INVALID_FILE_ATTRIBUTES;
}
BOOL OuMakeDirs(const WCHAR* Path)
{
	WCHAR B[MAX_PATH], *P;
	if (lstrlenW(Path) >= MAX_PATH) return FALSE;
	lstrcpyW(B, Path);
	for (P = B + 3; *P; P++)
		if (*P == L'\\' || *P == L'/') { WCHAR C = *P; *P = 0; CreateDirectoryW(B, NULL); *P = C; }
	CreateDirectoryW(B, NULL);
	return GetFileAttributesW(B) != INVALID_FILE_ATTRIBUTES;
}
BOOL OuRemoveTree(const WCHAR* Dir)
{
	WCHAR Pat[MAX_PATH], P[MAX_PATH]; WIN32_FIND_DATAW F; HANDLE H;
	OuJoin(Pat, Dir, L"*"); if (!Pat[0]) return FALSE;
	if ((H = FindFirstFileW(Pat, &F)) != INVALID_HANDLE_VALUE)
	{
		do {
			if (!lstrcmpW(F.cFileName, L".") || !lstrcmpW(F.cFileName, L"..")) continue;
			OuJoin(P, Dir, F.cFileName); if (!P[0]) continue;
			if (F.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (!(F.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) OuRemoveTree(P); else RemoveDirectoryW(P); }
			else { SetFileAttributesW(P, FILE_ATTRIBUTE_NORMAL); DeleteFileW(P); }
		} while (FindNextFileW(H, &F));
		FindClose(H);
	}
	SetFileAttributesW(Dir, FILE_ATTRIBUTE_NORMAL);
	return RemoveDirectoryW(Dir);
}
BOOL OuReadText(const WCHAR* Path, char* Out, int Max)
{
	HANDLE H = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	DWORD N = 0; char* E;
	if (H == INVALID_HANDLE_VALUE) return FALSE;
	ReadFile(H, Out, Max - 1, &N, NULL); CloseHandle(H);
	Out[N] = 0;
	for (E = Out; *E; E++) if (*E == '\r' || *E == '\n') { *E = 0; break; }
	return TRUE;
}
BOOL OuWriteText(const WCHAR* Path, const char* Text)
{
	HANDLE H = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	DWORD N; char Nl[2] = { '\r', '\n' };
	if (H == INVALID_HANDLE_VALUE) return FALSE;
	WriteFile(H, Text, lstrlenA(Text), &N, NULL); WriteFile(H, Nl, 2, &N, NULL); CloseHandle(H);
	return TRUE;
}
static BOOL CopyOne(const WCHAR* From, const WCHAR* To)
{
	SetFileAttributesW(To, FILE_ATTRIBUTE_NORMAL);
	return CopyFileW(From, To, FALSE);
}
int OuCountFiles(const WCHAR* Dir)
{
	WCHAR Pat[MAX_PATH], P[MAX_PATH]; WIN32_FIND_DATAW F; HANDLE H; int N = 0;
	OuJoin(Pat, Dir, L"*"); if (!Pat[0] || (H = FindFirstFileW(Pat, &F)) == INVALID_HANDLE_VALUE) return 0;
	do {
		if (!lstrcmpW(F.cFileName, L".") || !lstrcmpW(F.cFileName, L"..")) continue;
		if (F.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { OuJoin(P, Dir, F.cFileName); if (P[0]) N += OuCountFiles(P); } else N++;
	} while (FindNextFileW(H, &F));
	FindClose(H); return N;
}
static BOOL gTooLong;      /* CopyRec left a file out: its path does not fit */
static BOOL CopyRec(const WCHAR* From, const WCHAR* To, void (*Progress)(int, int), int* Done, int Total)
{
	WCHAR Pat[MAX_PATH], A[MAX_PATH], B[MAX_PATH]; WIN32_FIND_DATAW F; HANDLE H; BOOL Ok = TRUE;
	OuMakeDirs(To);
	OuJoin(Pat, From, L"*"); if (!Pat[0] || (H = FindFirstFileW(Pat, &F)) == INVALID_HANDLE_VALUE) return TRUE;
	do {
		if (!lstrcmpW(F.cFileName, L".") || !lstrcmpW(F.cFileName, L"..")) continue;
		OuJoin(A, From, F.cFileName); OuJoin(B, To, F.cFileName); if (!A[0] || !B[0]) { Ok = FALSE; gTooLong = TRUE; continue; }
		if (F.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (!CopyRec(A, B, Progress, Done, Total)) Ok = FALSE; }
		else { if (!CopyOne(A, B)) Ok = FALSE; (*Done)++; if (Progress) Progress(*Done, Total); }
		if (gCancelled) { Ok = FALSE; break; }
	} while (FindNextFileW(H, &F));
	FindClose(H); return Ok;
}
BOOL OuCopyTree(const WCHAR* From, const WCHAR* To, void (*Progress)(int, int))
{
	int Done = 0; return CopyRec(From, To, Progress, &Done, OuCountFiles(From));
}
BOOL OuDataDir(const WCHAR* Name, WCHAR* Out)
{
	WCHAR B[MAX_PATH];
	if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, B))) return FALSE;
	OuJoin(Out, B, Name); if (!Out[0]) return FALSE;
	return OuMakeDirs(Out);
}

/* ================================================================== the folder browser */
static const WCHAR* gStart;
static int CALLBACK BrowseCb(HWND H, UINT M, LPARAM L, LPARAM D)
{
	(void)L; (void)D;
	if (M == BFFM_INITIALIZED && gStart && *gStart) SendMessageW(H, BFFM_SETSELECTIONW, TRUE, (LPARAM)gStart);
	return 0;
}
BOOL OuPickFolder(const WCHAR* Title, const WCHAR* Prompt, const WCHAR* Start, WCHAR* Out)
{
	BROWSEINFOW B; LPITEMIDLIST Id; BOOL Ok = FALSE; WCHAR Name[MAX_PATH];
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	ZeroMemory(&B, sizeof(B));
	B.hwndOwner = gWnd; B.pszDisplayName = Name; B.lpszTitle = Prompt;
	B.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX | BIF_USENEWUI;
	B.lpfn = BrowseCb; gStart = Start;
	(void)Title;
	if ((Id = SHBrowseForFolderW(&B)) != NULL) { Ok = SHGetPathFromIDListW(Id, Out); CoTaskMemFree(Id); }
	return Ok;
}

/* ================================================================== SHA-256 (CNG) */
BOOL OuSha256File(const WCHAR* Path, char Hex[65], void (*Progress)(int))
{
	BCRYPT_ALG_HANDLE A = NULL; BCRYPT_HASH_HANDLE Hh = NULL; HANDLE F; static unsigned char Buf[1 << 20]; unsigned char Dig[32];
	DWORD N; LARGE_INTEGER Sz; unsigned long long Done = 0; int I; BOOL Ok = FALSE;
	F = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
	if (F == INVALID_HANDLE_VALUE) return FALSE;
	GetFileSizeEx(F, &Sz);
	if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&A, BCRYPT_SHA256_ALGORITHM, NULL, 0))) goto done;
	if (!NT_SUCCESS(BCryptCreateHash(A, &Hh, NULL, 0, NULL, 0, 0))) goto done;
	while (ReadFile(F, Buf, sizeof(Buf), &N, NULL) && N)
	{
		if (!NT_SUCCESS(BCryptHashData(Hh, Buf, N, 0))) goto done;
		Done += N; if (Progress && Sz.QuadPart) Progress((int)(Done * 100 / (unsigned long long)Sz.QuadPart));
		OuUiPump(); if (gCancelled) goto done;
	}
	if (!NT_SUCCESS(BCryptFinishHash(Hh, Dig, 32, 0))) goto done;
	for (I = 0; I < 32; I++) { static const char X[] = "0123456789abcdef"; Hex[I * 2] = X[Dig[I] >> 4]; Hex[I * 2 + 1] = X[Dig[I] & 15]; }
	Hex[64] = 0; Ok = TRUE;
done:
	if (Hh) BCryptDestroyHash(Hh);
	if (A) BCryptCloseAlgorithmProvider(A, 0);
	CloseHandle(F);
	return Ok;
}

/* ================================================================== the download */
static void MB(WCHAR* Out, unsigned long long Have, unsigned long long Total)
{
	wsprintfW(Out, L"%u.%u of %u.%u MB", (unsigned)(Have >> 20), (unsigned)((Have & 0xFFFFF) * 10 >> 20), (unsigned)(Total >> 20), (unsigned)((Total & 0xFFFFF) * 10 >> 20));
}
static void ShaProgress(int P) { WCHAR B[64]; wsprintfW(B, L"checking the checksum: %d%%", P); OuUiProgress(P, B); }

/* file:///C:/x/y.zip (an offline mirror, and the tests): copied */
static BOOL FetchFile(const WCHAR* Url, const WCHAR* Part, unsigned long long Size)
{
	WCHAR Src[MAX_PATH], *C; HANDLE In, Out; static unsigned char Buf[1 << 18]; DWORD N, W; unsigned long long Done = 0; WCHAR T[96];
	lstrcpynW(Src, Url + 8, MAX_PATH);
	for (C = Src; *C; C++) if (*C == L'/') *C = L'\\';
	In = CreateFileW(Src, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (In == INVALID_HANDLE_VALUE) return FALSE;
	Out = CreateFileW(Part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (Out == INVALID_HANDLE_VALUE) { CloseHandle(In); return FALSE; }
	while (ReadFile(In, Buf, sizeof(Buf), &N, NULL) && N)
	{
		WriteFile(Out, Buf, N, &W, NULL); Done += N;
		MB(T, Done, Size); OuUiProgress((int)(Done * 100 / (Size ? Size : 1)), T); if (gCancelled) break;
	}
	CloseHandle(In); CloseHandle(Out);
	return !gCancelled;
}

static BOOL FetchHttp(const OuAsset* A, const WCHAR* Part, WCHAR* Err)
{
	URL_COMPONENTSW U; WCHAR Host[256], Path[2048]; HINTERNET S = NULL, C = NULL, R = NULL; BOOL Ok = FALSE;
	LARGE_INTEGER Have = { 0 }; HANDLE F; DWORD Status = 0, Len = sizeof(Status), N, W; static unsigned char Buf[1 << 16];
	WCHAR Hdr[64], T[96]; unsigned long long Done;
	ZeroMemory(&U, sizeof(U)); U.dwStructSize = sizeof(U);
	U.lpszHostName = Host; U.dwHostNameLength = 256; U.lpszUrlPath = Path; U.dwUrlPathLength = 2048;
	if (!WinHttpCrackUrl(A->Url, 0, 0, &U)) { lstrcpyW(Err, L"The download address is not valid."); return FALSE; }
	S = WinHttpOpen(L"OldUnrealPortSetup/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);
	if (!S) { lstrcpyW(Err, L"WinHTTP could not start."); return FALSE; }
	{ DWORD Tls = 0x00000A80; WinHttpSetOption(S, WINHTTP_OPTION_SECURE_PROTOCOLS, &Tls, sizeof(Tls)); }      /* TLS 1.1 + 1.2 */
	{ DWORD Rd = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS; WinHttpSetOption(S, WINHTTP_OPTION_REDIRECT_POLICY, &Rd, sizeof(Rd)); }
	F = CreateFileW(Part, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (F == INVALID_HANDLE_VALUE) { lstrcpyW(Err, L"Could not write the download (is the disk full?)."); goto done; }
	GetFileSizeEx(F, &Have);
	if ((unsigned long long)Have.QuadPart >= A->Size) { SetFilePointerEx(F, (LARGE_INTEGER){{0,0}}, NULL, FILE_BEGIN); SetEndOfFile(F); Have.QuadPart = 0; }
	C = WinHttpConnect(S, Host, U.nPort, 0);
	R = C ? WinHttpOpenRequest(C, L"GET", Path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, U.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : NULL;
	if (!R) { lstrcpyW(Err, L"Could not connect."); goto done; }
	if (Have.QuadPart > 0) { wsprintfW(Hdr, L"Range: bytes=%u-", (unsigned)Have.QuadPart); WinHttpAddRequestHeaders(R, Hdr, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD); }
	if (!WinHttpSendRequest(R, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(R, NULL))
	{ wsprintfW(Err, L"The connection to %s failed (error %u). Check the internet connection.", Host, (unsigned)GetLastError()); goto done; }
	WinHttpQueryHeaders(R, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &Status, &Len, NULL);
	if (Status == 206) SetFilePointerEx(F, Have, NULL, FILE_BEGIN);
	else if (Status == 200) { SetFilePointerEx(F, (LARGE_INTEGER){{0,0}}, NULL, FILE_BEGIN); SetEndOfFile(F); Have.QuadPart = 0; }
	else { wsprintfW(Err, L"The server answered %u for %s.", (unsigned)Status, A->File); goto done; }
	Done = (unsigned long long)Have.QuadPart;
	for (;;)
	{
		if (!WinHttpReadData(R, Buf, sizeof(Buf), &N)) { lstrcpyW(Err, L"The connection was lost. Start again: the download continues where it stopped."); goto done; }
		if (!N) break;
		if (!WriteFile(F, Buf, N, &W, NULL) || W != N) { lstrcpyW(Err, L"Could not write the download (is the disk full?)."); goto done; }
		Done += N; MB(T, Done, A->Size); OuUiProgress((int)(Done * 100 / (A->Size ? A->Size : 1)), T);
		if (gCancelled) { lstrcpyW(Err, L"Cancelled."); goto done; }
	}
	Ok = TRUE;
done:
	if (F != INVALID_HANDLE_VALUE) CloseHandle(F);
	if (R) WinHttpCloseHandle(R); if (C) WinHttpCloseHandle(C); if (S) WinHttpCloseHandle(S);
	return Ok;
}

BOOL OuDownload(const OuAsset* A, const WCHAR* Dest, WCHAR* Err)
{
	WCHAR Part[MAX_PATH + 8]; char Hex[65]; char Want[65]; int Try; BOOL Got = FALSE; int I;
	Err[0] = 0;
	if (lstrlenW(Dest) + 6 >= MAX_PATH) { lstrcpyW(Err, L"The path is too long."); return FALSE; }
	lstrcpyW(Part, Dest); lstrcatW(Part, L".part");
	for (I = 0; I < 64; I++) Want[I] = A->Sha256[I]; Want[64] = 0;
	/* a finished download that still matches */
	if (GetFileAttributesW(Dest) != INVALID_FILE_ATTRIBUTES && OuSha256File(Dest, Hex, NULL) && !lstrcmpA(Hex, Want)) return TRUE;
	DeleteFileW(Dest);
	for (Try = 0; Try < 3 && !Got; Try++)
	{
		WCHAR Local[MAX_PATH];
		/* OU_LOCAL_DIR: a folder that already holds the download (the private full packages are made from the pinned archives; tests) */
		if (GetEnvironmentVariableW(L"OU_LOCAL_DIR", Local, MAX_PATH) && lstrlenW(Local) + lstrlenW(A->File) + 2 < MAX_PATH)
		{
			lstrcatW(Local, L"\\"); lstrcatW(Local, A->File);
			Got = CopyFileW(Local, Part, FALSE);
			if (!Got) { lstrcpyW(Err, L"OU_LOCAL_DIR has no such file."); return FALSE; }
		}
		else if (!_wcsnicmp(A->Url, L"file:///", 8)) Got = FetchFile(A->Url, Part, A->Size);
		else Got = FetchHttp(A, Part, Err);
		if (gCancelled) { lstrcpyW(Err, L"Cancelled."); return FALSE; }
		if (!Got) Sleep(1500);
	}
	if (!Got) { if (!Err[0]) lstrcpyW(Err, L"The download failed."); return FALSE; }
	OuUiProgress(0, L"checking the checksum");
	if (!OuSha256File(Part, Hex, ShaProgress) || lstrcmpA(Hex, Want))
	{
		DeleteFileW(Part);
		wsprintfW(Err, L"The download of %s does not match OldUnreal's published checksum. It was deleted; start again.", A->File);
		return FALSE;
	}
	if (!MoveFileExW(Part, Dest, MOVEFILE_REPLACE_EXISTING)) { lstrcpyW(Err, L"Could not store the download."); return FALSE; }
	return TRUE;
}

/* ================================================================== inflate (RFC 1951): the canonical decoder after zlib's puff.c */
typedef struct { const unsigned char* In; size_t InLen, InPos; unsigned long Bits; int Cnt; unsigned char* Out; size_t OutLen, OutPos; int Err; } InfState;
typedef struct { short Count[16]; short Symbol[288]; } Huff;

static int GetBits(InfState* S, int Need)
{
	long Val = (long)S->Bits;
	while (S->Cnt < Need)
	{
		if (S->InPos >= S->InLen) { S->Err = 1; return 0; }
		Val |= (long)S->In[S->InPos++] << S->Cnt; S->Cnt += 8;
	}
	S->Bits = (unsigned long)(Val >> Need); S->Cnt -= Need;
	return (int)(Val & ((1L << Need) - 1));
}
static int Decode(InfState* S, const Huff* H)
{
	int Len, Code = 0, First = 0, Count, Index = 0;
	for (Len = 1; Len <= 15; Len++)
	{
		Code |= GetBits(S, 1); if (S->Err) return -1;
		Count = H->Count[Len];
		if (Code - Count < First) return H->Symbol[Index + (Code - First)];
		Index += Count; First += Count; First <<= 1; Code <<= 1;
	}
	return -1;
}
static int Construct(Huff* H, const short* Length, int N)
{
	int Sym, Len, Left; short Offs[16];
	for (Len = 0; Len <= 15; Len++) H->Count[Len] = 0;
	for (Sym = 0; Sym < N; Sym++) H->Count[Length[Sym]]++;
	if (H->Count[0] == N) return 0;
	Left = 1;
	for (Len = 1; Len <= 15; Len++) { Left <<= 1; Left -= H->Count[Len]; if (Left < 0) return Left; }
	Offs[1] = 0; for (Len = 1; Len < 15; Len++) Offs[Len + 1] = Offs[Len] + H->Count[Len];
	for (Sym = 0; Sym < N; Sym++) if (Length[Sym] != 0) H->Symbol[Offs[Length[Sym]]++] = (short)Sym;
	return Left;
}
static const short LBase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const short LExt[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const short DBase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const short DExt[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

static int Codes(InfState* S, const Huff* Lc, const Huff* Dc)
{
	int Sym, Len; unsigned Dist;
	for (;;)
	{
		Sym = Decode(S, Lc); if (Sym < 0) return -1;
		if (Sym < 256) { if (S->OutPos >= S->OutLen) return -2; S->Out[S->OutPos++] = (unsigned char)Sym; }
		else if (Sym == 256) return 0;
		else
		{
			Sym -= 257; if (Sym >= 29) return -3;
			Len = LBase[Sym] + GetBits(S, LExt[Sym]);
			Sym = Decode(S, Dc); if (Sym < 0 || Sym >= 30) return -4;
			Dist = DBase[Sym] + GetBits(S, DExt[Sym]);
			if (S->Err || Dist > S->OutPos || S->OutPos + Len > S->OutLen) return -5;
			{ unsigned char* D = S->Out + S->OutPos; const unsigned char* Src = D - Dist; int I; for (I = 0; I < Len; I++) D[I] = Src[I]; }
			S->OutPos += Len;
		}
	}
}
static Huff gFixL, gFixD; static int gFixed;
static int InflateBlock(InfState* S, int Type)
{
	if (Type == 1)
	{
		if (!gFixed)
		{
			short L[288]; int I;
			for (I = 0; I < 144; I++) L[I] = 8; for (; I < 256; I++) L[I] = 9; for (; I < 280; I++) L[I] = 7; for (; I < 288; I++) L[I] = 8;
			Construct(&gFixL, L, 288); for (I = 0; I < 30; I++) L[I] = 5; Construct(&gFixD, L, 30); gFixed = 1;
		}
		return Codes(S, &gFixL, &gFixD);
	}
	else
	{
		static const short Order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
		int NLen = GetBits(S, 5) + 257, NDist = GetBits(S, 5) + 1, NCode = GetBits(S, 4) + 4, I, Err; short Lengths[320]; Huff Lc, Dc;
		if (S->Err || NLen > 286 || NDist > 30) return -10;
		for (I = 0; I < NCode; I++) Lengths[Order[I]] = (short)GetBits(S, 3);
		for (; I < 19; I++) Lengths[Order[I]] = 0;
		if (Construct(&Lc, Lengths, 19) != 0) return -11;
		I = 0;
		while (I < NLen + NDist)
		{
			int Sym = Decode(S, &Lc), Rep, V = 0;
			if (Sym < 0) return -12;
			if (Sym < 16) Lengths[I++] = (short)Sym;
			else
			{
				if (Sym == 16) { if (I == 0) return -13; V = Lengths[I - 1]; Rep = 3 + GetBits(S, 2); }
				else if (Sym == 17) Rep = 3 + GetBits(S, 3); else Rep = 11 + GetBits(S, 7);
				if (I + Rep > NLen + NDist) return -14;
				while (Rep--) Lengths[I++] = (short)V;
			}
			if (S->Err) return -12;
		}
		if (Lengths[256] == 0) return -15;
		Err = Construct(&Lc, Lengths, NLen); if (Err < 0 || (Err > 0 && NLen - Lc.Count[0] != 1)) return -16;
		Err = Construct(&Dc, Lengths + NLen, NDist); if (Err < 0 || (Err > 0 && NDist - Dc.Count[0] != 1)) return -17;
		return Codes(S, &Lc, &Dc);
	}
}
/* raw deflate stream In -> Out (exactly OutLen bytes); 0 when it worked */
static int Inflate(const unsigned char* In, size_t InLen, unsigned char* Out, size_t OutLen)
{
	InfState S; int Last, Type, Err;
	ZeroMemory(&S, sizeof(S)); S.In = In; S.InLen = InLen; S.Out = Out; S.OutLen = OutLen;
	do {
		Last = GetBits(&S, 1); Type = GetBits(&S, 2); if (S.Err) return -20;
		if (Type == 0)
		{
			unsigned Len, NLen;
			S.Bits = 0; S.Cnt = 0;
			if (S.InPos + 4 > S.InLen) return -21;
			Len = S.In[S.InPos] | (S.In[S.InPos + 1] << 8); NLen = S.In[S.InPos + 2] | (S.In[S.InPos + 3] << 8); S.InPos += 4;
			if (Len != (~NLen & 0xFFFF)) return -22;
			if (S.InPos + Len > S.InLen || S.OutPos + Len > S.OutLen) return -23;
			memcpy(S.Out + S.OutPos, S.In + S.InPos, Len); S.InPos += Len; S.OutPos += Len; Err = 0;
		}
		else if (Type == 3) return -24;
		else Err = InflateBlock(&S, Type);
		if (Err) return Err;
	} while (!Last);
	return S.OutPos == OutLen ? 0 : -25;
}

/* ================================================================== the zip */
static unsigned gCrcTab[256]; static int gCrcInit;
static unsigned Crc32(unsigned Crc, const unsigned char* P, size_t N)
{
	size_t I;
	if (!gCrcInit) { unsigned K, J, C; for (K = 0; K < 256; K++) { C = K; for (J = 0; J < 8; J++) C = (C & 1) ? 0xEDB88320u ^ (C >> 1) : C >> 1; gCrcTab[K] = C; } gCrcInit = 1; }
	Crc = ~Crc; for (I = 0; I < N; I++) Crc = gCrcTab[(Crc ^ P[I]) & 255] ^ (Crc >> 8);
	return ~Crc;
}
static unsigned Le16(const unsigned char* P) { return P[0] | (P[1] << 8); }
static unsigned Le32(const unsigned char* P) { return P[0] | (P[1] << 8) | ((unsigned)P[2] << 16) | ((unsigned)P[3] << 24); }

BOOL OuUnzip(const WCHAR* Zip, const WCHAR* DestDir, OuMapFn Map, void* User, WCHAR* Err)
{
	HANDLE F, M = NULL; const unsigned char* B = NULL; LARGE_INTEGER Sz; size_t E, Eocd = 0, Cd, Count, I; BOOL Ok = FALSE;
	unsigned long long Total = 0, Done = 0; int Pass; WCHAR Rel[MAX_PATH], Name[MAX_PATH], Dst[MAX_PATH], Dir[MAX_PATH], T[96]; unsigned char* Out = NULL; size_t OutCap = 0;
	Err[0] = 0;
	F = CreateFileW(Zip, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (F == INVALID_HANDLE_VALUE) { lstrcpyW(Err, L"Could not open the downloaded file."); return FALSE; }
	GetFileSizeEx(F, &Sz);
	M = CreateFileMappingW(F, NULL, PAGE_READONLY, 0, 0, NULL);
	B = M ? (const unsigned char*)MapViewOfFile(M, FILE_MAP_READ, 0, 0, 0) : NULL;
	if (!B) { lstrcpyW(Err, L"Could not read the downloaded file."); goto done; }
	for (E = (size_t)Sz.QuadPart - 22; ; E--) { if (Le32(B + E) == 0x06054b50) { Eocd = E; break; } if (E == 0 || (size_t)Sz.QuadPart - E > 70000) break; }
	if (!Eocd) { lstrcpyW(Err, L"The downloaded file is not a zip."); goto done; }
	Count = Le16(B + Eocd + 10); Cd = Le32(B + Eocd + 16);
	for (Pass = 0; Pass < 2; Pass++)       /* 0: how many bytes will be written; 1: write them */
	{
		size_t P = Cd;
		for (I = 0; I < Count; I++)
		{
			unsigned Method, Nlen, Elen, Clen; unsigned long long Csize, Usize; unsigned Crc, Lho; char Raw[MAX_PATH * 3]; const WCHAR* To; int N, K;
			if (P + 46 > (size_t)Sz.QuadPart || Le32(B + P) != 0x02014b50) { lstrcpyW(Err, L"The zip's directory is damaged."); goto done; }
			Method = Le16(B + P + 10); Crc = Le32(B + P + 16); Csize = Le32(B + P + 20); Usize = Le32(B + P + 24);
			Nlen = Le16(B + P + 28); Elen = Le16(B + P + 30); Clen = Le16(B + P + 32); Lho = Le32(B + P + 42);
			if (Csize == 0xFFFFFFFFu || Usize == 0xFFFFFFFFu) { lstrcpyW(Err, L"The zip uses a format (zip64) this setup does not read."); goto done; }
			if (Nlen >= sizeof(Raw)) { P += 46 + Nlen + Elen + Clen; continue; }
			memcpy(Raw, B + P + 46, Nlen); Raw[Nlen] = 0;
			P += 46 + Nlen + Elen + Clen;
			N = MultiByteToWideChar(CP_UTF8, 0, Raw, -1, Name, MAX_PATH); if (!N) continue;
			for (K = 0; Name[K]; K++) if (Name[K] == L'\\') Name[K] = L'/';
			To = Map(Name, User, Rel); if (!To || !*To) continue;
			if (Pass == 0) { Total += Usize; continue; }
			OuJoin(Dst, DestDir, To); if (!Dst[0]) { wsprintfW(Err, L"The path is too long: %s", To); goto done; }
			for (K = 0; Dst[K]; K++) if (Dst[K] == L'/') Dst[K] = L'\\';
			if (Name[lstrlenW(Name) - 1] == L'/') { OuMakeDirs(Dst); continue; }
			{ /* the folder, then the file */
				int L2; lstrcpyW(Dir, Dst); for (L2 = lstrlenW(Dir); L2 > 0 && Dir[L2 - 1] != L'\\'; L2--); if (L2 > 0) Dir[L2 - 1] = 0; OuMakeDirs(Dir);
			}
			if (Lho + 30 > (size_t)Sz.QuadPart || Le32(B + Lho) != 0x04034b50) { lstrcpyW(Err, L"The zip is damaged."); goto done; }
			{
				const unsigned char* Data = B + Lho + 30 + Le16(B + Lho + 26) + Le16(B + Lho + 28); HANDLE O; DWORD W; const unsigned char* Src = Data;
				if (Data + Csize > B + Sz.QuadPart) { lstrcpyW(Err, L"The zip is truncated."); goto done; }
				if (Method == 8)
				{
					if (Usize > OutCap) { if (Out) VirtualFree(Out, 0, MEM_RELEASE); OutCap = (size_t)Usize + 1; Out = (unsigned char*)VirtualAlloc(NULL, OutCap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); if (!Out) { OutCap = 0; lstrcpyW(Err, L"Not enough memory."); goto done; } }
					if (Inflate(Data, (size_t)Csize, Out, (size_t)Usize) != 0) { wsprintfW(Err, L"%s is damaged in the download.", Name); goto done; }
					Src = Out;
				}
				else if (Method != 0) { wsprintfW(Err, L"%s uses a compression this setup does not read.", Name); goto done; }
				if (Crc32(0, Src, (size_t)Usize) != Crc) { wsprintfW(Err, L"%s does not match its checksum.", Name); goto done; }
				SetFileAttributesW(Dst, FILE_ATTRIBUTE_NORMAL);
				O = CreateFileW(Dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
				if (O == INVALID_HANDLE_VALUE) { wsprintfW(Err, L"Could not write %s (is it in use, or the folder read-only?).", Dst); goto done; }
				if (Usize) { if (!WriteFile(O, Src, (DWORD)Usize, &W, NULL) || W != Usize) { CloseHandle(O); lstrcpyW(Err, L"Could not write a file (is the disk full?)."); goto done; } }
				CloseHandle(O);
			}
			Done += Usize;
			wsprintfW(T, L"%u of %u MB", (unsigned)(Done >> 20), (unsigned)(Total >> 20));
			OuUiProgress(Total ? (int)(Done * 100 / Total) : 100, T);
			if (gCancelled) { lstrcpyW(Err, L"Cancelled."); goto done; }
		}
	}
	OuUiProgress(100, NULL);
	Ok = TRUE;
done:
	if (Out) VirtualFree(Out, 0, MEM_RELEASE);
	if (B) UnmapViewOfFile(B); if (M) CloseHandle(M); CloseHandle(F);
	return Ok;
}

/* ================================================================== a program */
int OuRun(WCHAR* Cmd, const WCHAR* Cwd, void (*Line)(const char*, void*), void* User)
{
	STARTUPINFOW Si; PROCESS_INFORMATION Pi; HANDLE Rd = NULL, Wr = NULL; SECURITY_ATTRIBUTES Sa; char Buf[4096], Ln[1024]; int Ll = 0; DWORD N, Code = (DWORD)-1;
	ZeroMemory(&Si, sizeof(Si)); Si.cb = sizeof(Si);
	Sa.nLength = sizeof(Sa); Sa.lpSecurityDescriptor = NULL; Sa.bInheritHandle = TRUE;
	if (Line && CreatePipe(&Rd, &Wr, &Sa, 0))
	{
		SetHandleInformation(Rd, HANDLE_FLAG_INHERIT, 0);
		Si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; Si.wShowWindow = SW_HIDE; Si.hStdOutput = Wr; Si.hStdError = Wr; Si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	}
	if (!CreateProcessW(NULL, Cmd, NULL, NULL, Rd != NULL, Rd ? CREATE_NO_WINDOW : 0, NULL, Cwd, &Si, &Pi)) { if (Rd) { CloseHandle(Rd); CloseHandle(Wr); } return -1; }
	if (Wr) CloseHandle(Wr);
	for (;;)
	{
		DWORD Avail = 0;
		if (Rd && PeekNamedPipe(Rd, NULL, 0, NULL, &Avail, NULL) && Avail)
		{
			DWORD I;
			if (ReadFile(Rd, Buf, sizeof(Buf), &N, NULL))
				for (I = 0; I < N; I++)
				{
					if (Buf[I] == '\n' || Buf[I] == '\r') { if (Ll) { Ln[Ll] = 0; Line(Ln, User); Ll = 0; } }
					else if (Ll < (int)sizeof(Ln) - 1) Ln[Ll++] = Buf[I];
				}
			continue;
		}
		if (MsgWaitForMultipleObjects(1, &Pi.hProcess, FALSE, 100, QS_ALLINPUT) == WAIT_OBJECT_0)
		{
			if (Rd && PeekNamedPipe(Rd, NULL, 0, NULL, &Avail, NULL) && Avail) continue;       /* the rest of the output first */
			break;
		}
		OuUiPump();
		if (gCancelled) { TerminateProcess(Pi.hProcess, 1); }
	}
	if (Ll) { Ln[Ll] = 0; if (Line) Line(Ln, User); }
	GetExitCodeProcess(Pi.hProcess, &Code);
	CloseHandle(Pi.hThread); CloseHandle(Pi.hProcess); if (Rd) CloseHandle(Rd);
	return (int)Code;
}

/* ================================================================== the first start */
BOOL OuSelfDir(WCHAR* Out)
{
	WCHAR* C; WCHAR* Slash = NULL;
	if (!GetModuleFileNameW(NULL, Out, MAX_PATH)) return FALSE;
	for (C = Out; *C; C++) if (*C == L'\\' || *C == L'/') Slash = C;
	if (!Slash) return FALSE;
	*Slash = 0; return TRUE;
}
static char* Narrow(const WCHAR* W, char* Out, int Max) { WideCharToMultiByte(CP_UTF8, 0, W, -1, Out, Max, NULL, NULL); return Out; }
/* the value of a "name: value" line of the stamp */
static BOOL StampValue(const WCHAR* Stamp, const char* Name, char* Out, int Max)
{
	HANDLE H = CreateFileW(Stamp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL); static char B[4096]; DWORD N = 0; char *P, *E; int L = lstrlenA(Name);
	if (H == INVALID_HANDLE_VALUE) return FALSE;
	ReadFile(H, B, sizeof(B) - 1, &N, NULL); CloseHandle(H); B[N] = 0;
	for (P = B; *P; )
	{
		if (!strncmp(P, Name, L) && P[L] == ':') { P += L + 1; while (*P == ' ') P++; for (E = P; *E && *E != '\r' && *E != '\n'; E++); if ((int)(E - P) >= Max) return FALSE; memcpy(Out, P, E - P); Out[E - P] = 0; return TRUE; }
		while (*P && *P != '\n') P++; if (*P) P++;
	}
	return FALSE;
}
static void CopyProgress(int Done, int Total) { WCHAR B[64]; wsprintfW(B, L"%d of %d files", Done, Total); OuUiProgress(Total ? Done * 100 / Total : 100, B); }

/* the player's game folder: --game-dir=<folder>, OU_GAME_DIR (scripts, tests), the one remembered, the launcher's own folder or its parent, else the folder browser */
BOOL OuChooseGame(const WCHAR* AppName, const WCHAR* AppId, BOOL (*IsGameFolder)(const WCHAR* Dir), const WCHAR* GameHint, WCHAR* Target)
{
	WCHAR Self[MAX_PATH], Data[MAX_PATH], Rem[MAX_PATH], Try[MAX_PATH], Up[MAX_PATH], Msg[1400]; char Mb[MAX_PATH * 3];
	if (!OuSelfDir(Self) || !OuDataDir(AppId, Data)) { OuError(AppName, L"Could not find the program's folders."); return FALSE; }
	OuJoin(Rem, Data, L"game-dir.txt"); Target[0] = 0;
	{	/* --game-dir=<folder> on the command line, as the read-mes say (it was only passed on to the game, and the first start still asked) */
		int N = 0, I; WCHAR** A = CommandLineToArgvW(GetCommandLineW(), &N);
		for (I = 1; A && I < N && !Target[0]; I++)
			if (!wcsncmp(A[I], L"--game-dir=", 11) && A[I][11] && IsGameFolder(A[I] + 11)) lstrcpynW(Target, A[I] + 11, MAX_PATH);
		if (A) LocalFree(A);
	}
	if (!Target[0] && GetEnvironmentVariableW(L"OU_GAME_DIR", Try, MAX_PATH) && IsGameFolder(Try)) lstrcpyW(Target, Try);       /* (for scripts and tests) */
	if (!Target[0] && OuReadText(Rem, Mb, sizeof(Mb))) { MultiByteToWideChar(CP_UTF8, 0, Mb, -1, Try, MAX_PATH); if (IsGameFolder(Try)) lstrcpyW(Target, Try); }
	if (!Target[0] && IsGameFolder(Self)) lstrcpyW(Target, Self);                      /* the launcher sits in the game's folder (the old way) */
	if (!Target[0]) { lstrcpyW(Up, Self); { WCHAR* S = wcsrchr(Up, L'\\'); if (S) { *S = 0; if (IsGameFolder(Up)) lstrcpyW(Target, Up); } } }
	while (!Target[0])
	{
		wsprintfW(Msg, L"%s needs your own copy of the game, which this package does not contain.\n\nChoose the folder of your installed game (%s).", AppName, GameHint);
		MessageBoxW(NULL, Msg, AppName, MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
		if (!OuPickFolder(AppName, Msg, NULL, Try)) return FALSE;
		if (IsGameFolder(Try)) lstrcpyW(Target, Try);
		else { wsprintfW(Msg, L"That folder is not %s (%s).\n\nChoose another folder?", AppName, GameHint); if (!OuAsk(AppName, Msg)) return FALSE; }
	}
	OuWriteText(Rem, Narrow(Target, Mb, sizeof(Mb)));
	return TRUE;
}

/* a program that makes something and says so: lines "== text" are steps, "PROGRESS n text" progress; the window opens at the first of them
 * and closes at the end. The last lines it printed go to Last (for the error message). */
typedef struct { BOOL Open; WCHAR Title[200]; char Last[600]; } StepsState;
static void StepsLine(const char* L, void* U)
{
	StepsState* S = (StepsState*)U; WCHAR W[400]; int N, P = 0;
	if (!strncmp(L, "== ", 3) || !strncmp(L, "PROGRESS ", 9))
	{
		if (!S->Open) { OuUiOpen(S->Title); OuUiSteps(0); S->Open = TRUE; }
		if (L[0] == '=') { MultiByteToWideChar(CP_UTF8, 0, L + 3, -1, W, 400); OuUiStep(W); OuUiProgress(-1, NULL); }
		else
		{
			const char* Q = L + 9; while (*Q >= '0' && *Q <= '9') P = P * 10 + (*Q++ - '0'); while (*Q == ' ') Q++;
			MultiByteToWideChar(CP_UTF8, 0, Q, -1, W, 400); OuUiProgress(P, W[0] ? W : NULL);
		}
		return;
	}
	N = lstrlenA(L); if (N > 200) N = 200;
	{ int Keep = (int)sizeof(S->Last) - 1 - N - 1; int Have = lstrlenA(S->Last); if (Have > Keep) { memmove(S->Last, S->Last + (Have - Keep), Keep + 1); } lstrcatA(S->Last, "\n"); lstrcpynA(S->Last + lstrlenA(S->Last), L, N + 1); }
}
int OuRunSteps(WCHAR* Cmd, const WCHAR* Cwd, const WCHAR* Title, char* Last, int LastMax)
{
	StepsState S; int Code;
	ZeroMemory(&S, sizeof(S)); lstrcpynW(S.Title, Title, 200);
	Code = OuRun(Cmd, Cwd, StepsLine, &S);
	if (S.Open) OuUiClose();
	if (Last && LastMax > 0) lstrcpynA(Last, S.Last, LastMax);
	return Code;
}

static BOOL EnsureOnce(const OuGame* G, WCHAR* Target)
{
	WCHAR Self[MAX_PATH], Data[MAX_PATH], Rem[MAX_PATH], Stamp[MAX_PATH], Payload[MAX_PATH], Err[512] = L"", Dl[MAX_PATH], Msg[1400];
	char Have[600], Cur[600], Want[600], Id[300], Eng[300]; BOOL NeedEngine, NeedPayload; int Steps; WCHAR Try2[8];
	if (!OuSelfDir(Self) || !OuDataDir(G->AppId, Data)) { OuError(G->AppName, L"Could not find the program's folders."); return FALSE; }
	OuJoin(Rem, Data, L"game-dir.txt");

	/* ---- the folder */
	if (G->OwnFolder) lstrcpyW(Target, Self);
	else if (!OuChooseGame(G->AppName, G->AppId, G->IsGameFolder, G->GameHint, Target)) return FALSE;

	/* ---- what is installed */
	OuJoin(Stamp, Target, G->StampFile);
	WideCharToMultiByte(CP_UTF8, 0, G->Engine->Key, -1, Eng, sizeof(Eng), NULL, NULL);
	wsprintfA(Want, "%s %s", Eng, G->Engine->Sha256);
	WideCharToMultiByte(CP_UTF8, 0, G->PayloadId, -1, Id, sizeof(Id), NULL, NULL);
	NeedEngine = !(StampValue(Stamp, "engine", Have, sizeof(Have)) && !lstrcmpA(Have, Want));
	NeedPayload = NeedEngine || !(StampValue(Stamp, "port", Cur, sizeof(Cur)) && !lstrcmpA(Cur, Id));
	if (!NeedPayload) return TRUE;

	OuJoin(Payload, Self, G->PayloadDir);
	if (!OuExists(Self, G->PayloadDir)) { OuError(G->AppName, L"The port's files (the folder next to this program) were not found: extract the whole zip and start again."); return FALSE; }

	if (NeedEngine)
	{
		if (G->OwnFolder)
			wsprintfW(Msg, L"%s sets up its engine now:\n\n  - downloads %s from github.com/OldUnreal (about %u MB) and checks it against OldUnreal's published checksum\n  - unpacks it into %s\n  - adds this port's files, changes what the port needs changed and deletes the download\n\nContinue?",
				G->AppName, G->EngineWhat, (unsigned)(G->Engine->Size >> 20), Target);
		else
			wsprintfW(Msg, L"%s sets up its engine now:\n\n  - downloads %s from github.com/OldUnreal (about %u MB) and checks it against OldUnreal's published checksum\n  - installs it into your game folder, as OldUnreal's own installer does (its files replace the game's older ones):\n      %s\n  - adds this port's files, changes what the port needs changed and deletes the download\n\nMake a copy of the folder first if you want to keep the original.\n\nContinue?",
				G->AppName, G->EngineWhat, (unsigned)(G->Engine->Size >> 20), Target);
		if (!GetEnvironmentVariableW(L"OU_ASSUME_YES", Try2, 8) && !OuAsk(G->AppName, Msg)) return FALSE;      /* (OU_ASSUME_YES: no question; for scripts and tests) */
	}

	wsprintfW(Msg, L"%s: setting up", G->AppName);
	OuUiOpen(Msg); Steps = NeedEngine ? 5 : 2; OuUiSteps(Steps);
	if (NeedEngine)
	{
		OuJoin(Dl, Data, L"download"); OuMakeDirs(Dl);
		{ WCHAR Zip[MAX_PATH]; wsprintfW(Msg, L"Downloading %s", G->EngineWhat); OuUiStep(Msg); OuJoin(Zip, Dl, G->Engine->File);
		  if (!Zip[0] || !OuDownload(G->Engine, Zip, Err)) { OuUiClose(); OuError(G->AppName, Err[0] ? Err : L"The download failed."); return FALSE; }
		  OuUiStep(L"Unpacking"); if (!OuUnzip(Zip, Target, G->Map, G->MapUser, Err)) { OuUiClose(); OuError(G->AppName, Err); return FALSE; }
		  DeleteFileW(Zip); }
	}
	OuUiStep(L"Adding this port's files");
	if (!OuCopyTree(Payload, Target, CopyProgress)) { OuUiClose(); OuError(G->AppName, L"Could not copy the port's files into the game folder (is it read-only, or a program running from it?)."); return FALSE; }
	if (NeedEngine)
	{
		OuUiStep(L"Changing the engine files the port needs changed");
		if (G->Patch && !G->Patch(Target, Err)) { OuUiClose(); OuError(G->AppName, Err[0] ? Err : L"The patch step failed."); return FALSE; }
		OuUiProgress(100, NULL);
		OuUiStep(L"Cleaning up");
		OuRemoveTree(Dl); OuUiProgress(100, NULL);
	}
	else if (G->Patch && !G->Patch(Target, Err)) { OuUiClose(); OuError(G->AppName, Err[0] ? Err : L"The patch step failed."); return FALSE; }
	{
		char S[1500]; wsprintfA(S, "This folder was set up by the %s port's first start.\r\nengine: %s\r\nport: %s", "OldUnreal", Want, Id);
		OuWriteText(Stamp, S);
	}
	OuUiClose();
	return TRUE;
}

/* ================================================================== under RecompLauncher (ousetup.h) */
BOOL OuLauncherData(WCHAR* Out)
{
	DWORD N = GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", Out, MAX_PATH);
	return N > 0 && N < MAX_PATH;
}
BOOL OuArg(const WCHAR* Name, WCHAR* Out, int Max)
{
	int N = 0, I, L = lstrlenW(Name); BOOL Ok = FALSE; WCHAR** A = CommandLineToArgvW(GetCommandLineW(), &N);
	for (I = 1; A && I < N && !Ok; I++)
		if (!wcsncmp(A[I], Name, L) && A[I][L] && lstrlenW(A[I] + L) < Max) { lstrcpyW(Out, A[I] + L); Ok = TRUE; }
	if (A) LocalFree(A);
	return Ok;
}
BOOL OuHasArg(const WCHAR* Name)
{
	int N = 0, I; BOOL Ok = FALSE; WCHAR** A = CommandLineToArgvW(GetCommandLineW(), &N);
	for (I = 1; A && I < N; I++) if (!lstrcmpW(A[I], Name)) Ok = TRUE;
	if (A) LocalFree(A);
	return Ok;
}
static void WantOf(const OuGame* G, char* Want /* 600 */, char* Id /* 300 */)
{
	char Eng[300];
	wsprintfA(Want, "%s %s", Narrow(G->Engine->Key, Eng, sizeof(Eng)), G->Engine->Sha256); Narrow(G->PayloadId, Id, 300);
}
/* the player's files the game needs, From -> To: the data folders, and of System only packages and their text (as the Linux package's view) */
static BOOL CopyPlayer(const WCHAR* From, const WCHAR* To)
{
	static const WCHAR* Dirs[] = { L"Maps", L"Music", L"Sounds", L"Textures", L"HDTextures", L"Help" };
	static const WCHAR* Exts[] = { L"*.u", L"*.int", L"*.det", L"*.est", L"*.frt", L"*.itt", L"*.rut", L"*.utx", L"*.uax", L"*.umx", L"*.usx" };
	WCHAR A[MAX_PATH], B[MAX_PATH], P[MAX_PATH], S[MAX_PATH], D[MAX_PATH]; int I, Done = 0, Total = 0; WIN32_FIND_DATAW F; HANDLE H;
	for (I = 0; I < 6; I++) { OuJoin(A, From, Dirs[I]); if (A[0]) Total += OuCountFiles(A); }
	for (I = 0; I < 6; I++)
	{
		OuJoin(A, From, Dirs[I]); OuJoin(B, To, Dirs[I]); if (!A[0] || !B[0]) return FALSE;
		if (OuExists(From, Dirs[I]) && !CopyRec(A, B, CopyProgress, &Done, Total)) return FALSE;
	}
	OuJoin(A, From, L"System"); OuJoin(B, To, L"System"); if (!A[0] || !B[0] || !OuMakeDirs(B)) return FALSE;
	for (I = 0; I < (int)(sizeof(Exts) / sizeof(Exts[0])); I++)
	{
		OuJoin(P, A, Exts[I]); if (!P[0] || (H = FindFirstFileW(P, &F)) == INVALID_HANDLE_VALUE) continue;
		do {
			if (F.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
			OuJoin(S, A, F.cFileName); OuJoin(D, B, F.cFileName);
			if (!S[0] || !D[0] || !CopyOne(S, D)) { FindClose(H); return FALSE; }
		} while (FindNextFileW(H, &F));
		FindClose(H);
	}
	return TRUE;
}
/* the retail game's texts in System that the patch has newer ones of in SystemLocalized: the engine would take the old ones (OldUnreal's installer
 * deletes them too) */
static void DropOldTexts(const WCHAR* Target)
{
	WCHAR Loc[MAX_PATH], Sys[MAX_PATH], P[MAX_PATH]; WIN32_FIND_DATAW F; HANDLE H;
	OuJoin(Loc, Target, L"SystemLocalized\\int"); OuJoin(Sys, Target, L"System"); if (!Loc[0] || !Sys[0]) return;
	OuJoin(P, Loc, L"*.int"); if (!P[0] || (H = FindFirstFileW(P, &F)) == INVALID_HANDLE_VALUE) return;
	do { OuJoin(P, Sys, F.cFileName); if (P[0]) DeleteFileW(P); } while (FindNextFileW(H, &F));
	FindClose(H);
}
/* two spellings of one folder count as one: a trailing backslash, upper and lower case */
static BOOL SameFolder(const char* A, const char* B)
{
	int La = lstrlenA(A), Lb = lstrlenA(B);
	while (La > 3 && A[La - 1] == '\\') La--; while (Lb > 3 && B[Lb - 1] == '\\') Lb--;
	return La == Lb && !_strnicmp(A, B, La);
}
static int PrepareFailed(const WCHAR* Text) { Say(TRUE, gTooLong ? L"This folder's path is too long: move the game to a shorter one." : Text); return 1; }

int OuPrepare(const OuGame* G, void (*Finish)(const WCHAR* Target))
{
	WCHAR Self[MAX_PATH], Data[MAX_PATH], Target[MAX_PATH], Stamp[MAX_PATH], DoneFile[MAX_PATH], Payload[MAX_PATH], Game[MAX_PATH], Cache[MAX_PATH], Zip[MAX_PATH], Err[512] = L"", Msg[1400];
	char Have[600], Cur[600], Want[600], Id[300], Copy[MAX_PATH * 3] = "", From[MAX_PATH * 3] = "", S[2600]; BOOL HasGame, NeedEngine, NeedPayload;
	gLines = TRUE; Say(FALSE, L"progress 0.01 Checking what is set up");
	if (!OuSelfDir(Self) || !OuLauncherData(Data)) return PrepareFailed(L"--prepare is RecompLauncher's setup step: it needs the folder to set up in (RECOMPLAUNCHER_DATA).");
	OuJoin(Target, Data, L"game"); OuJoin(DoneFile, Data, L"setup-done.txt"); OuJoin(Payload, Self, G->PayloadDir);
	OuJoin(Cache, Data, L"cache"); if (Cache[0]) OuJoin(Zip, Cache, G->Engine->File); else Zip[0] = 0;
	if (Target[0]) OuJoin(Stamp, Target, G->StampFile); else Stamp[0] = 0;
	if (!Stamp[0] || !Zip[0] || !DoneFile[0] || !Payload[0]) return PrepareFailed(L"This folder's path is too long: move the game to a shorter one.");
	HasGame = OuArg(L"--game-dir=", Game, MAX_PATH);
	if (HasGame && !G->IsGameFolder(Game))
	{
		wsprintfW(Msg, L"wrong-input game That folder is not %s. Choose %s.", G->AppName, G->GameHint); Say(FALSE, Msg);
		return PrepareFailed(Msg + 17);
	}

	/* ---- what is installed */
	WantOf(G, Want, Id); if (HasGame) Narrow(Game, From, sizeof(From));
	NeedEngine = !(StampValue(Stamp, "engine", Have, sizeof(Have)) && !lstrcmpA(Have, Want) && StampValue(Stamp, "copy", Copy, sizeof(Copy)) && (!HasGame || SameFolder(Copy, From)));
	NeedPayload = NeedEngine || !(StampValue(Stamp, "port", Cur, sizeof(Cur)) && !lstrcmpA(Cur, Id));
	if (NeedPayload)
	{
		if (!OuExists(Self, G->PayloadDir)) return PrepareFailed(L"The port's files (the folder next to this program) were not found: install the game again.");
		if (NeedEngine)
		{
			if (!HasGame) return PrepareFailed(L"The game folder is needed: choose it and set the game up again.");
			if (!OuHasArg(L"--download-patch") || !OuHasArg(L"--accept-oldunreal-license"))
			{
				wsprintfW(Msg, L"%s is needed, and only OldUnreal distributes it: tick its download in the setup (--download-patch --accept-oldunreal-license).", G->EngineWhat);
				return PrepareFailed(Msg);
			}
		}
		DeleteFileW(DoneFile);
		if (NeedEngine) DeleteFileW(Stamp);                 /* a setup that is cut short starts over */
		OuUiSteps((NeedEngine ? 5 : 2) + G->FinishSteps);
		if (NeedEngine)
		{
			wsprintfW(Msg, L"Downloading %s", G->EngineWhat); OuUiStep(Msg);
			if (!OuMakeDirs(Cache) || !OuDownload(G->Engine, Zip, Err)) return PrepareFailed(Err[0] ? Err : L"The download failed.");
			OuUiStep(L"Copying your game's files");
			if (!OuMakeDirs(Target) || !CopyPlayer(Game, Target)) return PrepareFailed(L"Could not copy your game's files (is the disk full?).");
			wsprintfW(Msg, L"Unpacking %s", G->EngineWhat); OuUiStep(Msg);
			if (!OuUnzip(Zip, Target, G->Map, G->MapUser, Err)) return PrepareFailed(Err);
			OuRemoveTree(Cache); DropOldTexts(Target);
		}
		OuUiStep(L"Adding this port's files");
		if (!OuCopyTree(Payload, Target, CopyProgress)) return PrepareFailed(L"Could not copy the port's files (is the game still running, or the disk full?).");
		OuUiStep(L"Changing the engine files the port needs changed");
		if (G->Patch && !G->Patch(Target, Err)) return PrepareFailed(Err[0] ? Err : L"The patch step failed.");
		wsprintfA(S, "This folder was set up by the OldUnreal port's setup step.\r\nengine: %s\r\nport: %s\r\n", Want, Id);
		lstrcatA(S, "copy: "); lstrcatA(S, NeedEngine ? From : Copy);
		if (!OuWriteText(Stamp, S)) return PrepareFailed(L"Could not write into the game's folder (is the disk full?).");
	}
	else if (G->FinishSteps) OuUiSteps(G->FinishSteps);
	if (Finish) Finish(Target);
	if (!OuWriteText(DoneFile, Id)) return PrepareFailed(L"Could not write into the game's folder (is the disk full?).");
	Say(FALSE, NeedPayload ? L"progress 1 Ready to play" : L"progress 1 Already built");
	return 0;
}

BOOL OuPrepared(const OuGame* G, WCHAR* Target)
{
	WCHAR Data[MAX_PATH], Stamp[MAX_PATH]; char Have[600], Want[600], Id[300];
	if (OuLauncherData(Data))
	{
		OuJoin(Target, Data, L"game"); if (Target[0]) OuJoin(Stamp, Target, G->StampFile); else Stamp[0] = 0;
		WantOf(G, Want, Id);
		if (Stamp[0] && StampValue(Stamp, "engine", Have, sizeof(Have)) && !lstrcmpA(Have, Want) && StampValue(Stamp, "port", Have, sizeof(Have)) && !lstrcmpA(Have, Id)) return TRUE;
	}
	Say(TRUE, L"The game is not set up yet, or was updated. Set it up in RecompLauncher (Easy Setup).");
	return FALSE;
}

/* OU_SETUP_ONLY=1 (the private full packages are made from what this sets up: scripts/make-full-packages.sh): stop once the engine is in place */
BOOL OuEnsure(const OuGame* G, WCHAR* Target)
{
	WCHAR Only[8];
	if (!EnsureOnce(G, Target)) return FALSE;
	if (GetEnvironmentVariableW(L"OU_SETUP_ONLY", Only, 8) && Only[0] == L'1') ExitProcess(0);
	return TRUE;
}
