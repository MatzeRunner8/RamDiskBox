#pragma once
// Wird im Testprogramm jeder Quelldatei des Dienstes vorangestellt (/FI). Der Programmcode selbst bleibt
// unveraendert; er ruft hier nur Ersatzfunktionen auf, die Fehler vortaeuschen koennen.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
typedef long* PNTSTATUS;   // fehlt in den Windows-Headern, winfsp.h braucht es mit WINFSP_DLL_INTERNAL
#include <winfsp/winfsp.h>
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <lm.h>
#include <compressapi.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include "../../src/third_party/zstd/zstd.h"

namespace hook {

// Fehlerschalter. failAfter zaehlt passende Aufrufe herunter: 0 = der naechste schlaegt fehl, -1 = aus.
struct Fault {
    std::atomic<long> after{ -1 };
    std::atomic<long> count{ 0 };        // so viele Aufrufe schlagen hintereinander fehl
    std::atomic<long> hits{ 0 };
    void Arm(long a = 0, long n = 1) { hits = 0; count = n; after = a; }
    void Off() { after = -1; count = 0; }
    bool Hit();
};
extern Fault block;        // VirtualAlloc/HeapAlloc der Datenbloecke
extern Fault dctx;         // ZSTD_createDCtx
extern Fault writeFile, readFile, flushFile, createFile, moveFile, iniWrite;
extern Fault shareInfo;    // NetShareGetInfo
extern DWORD readError;    // Fehlercode fuer readFile
extern DWORD createError;
extern std::wstring createMatch;   // createFile trifft nur Pfade, die diesen Text enthalten
extern std::atomic<int> readDelayMs, writeDelayMs;
extern DWORD shareFlags;

// operator new: nur im aktuellen Thread, nur ab minSize Bytes
void FailNew(long after, size_t minSize = 0);
void NewOff();
long NewHits();
// ... oder in allen Threads: so viele von 1000 Anforderungen scheitern, ausser in Threads mit Calm
extern std::atomic<int> newStorm;
struct Calm { bool was; Calm(); ~Calm(); };
struct NewPause { long a; Calm c; NewPause(); ~NewPause(); };   // Ersatzfunktionen selbst sollen nicht scheitern

LPVOID WINAPI VAlloc(LPVOID a, SIZE_T n, DWORD t, DWORD p);
LPVOID WINAPI HAlloc(HANDLE h, DWORD f, SIZE_T n);
ZSTD_DCtx* ZCreateDCtx();
BOOL WINAPI Write(HANDLE h, LPCVOID p, DWORD n, LPDWORD w, LPOVERLAPPED o);
BOOL WINAPI Read(HANDLE h, LPVOID p, DWORD n, LPDWORD r, LPOVERLAPPED o);
BOOL WINAPI FlushF(HANDLE h);
HANDLE WINAPI Create(LPCWSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t);
BOOL WINAPI Move(LPCWSTR a, LPCWSTR b, DWORD f);
BOOL WINAPI IniWrite(LPCWSTR s, LPCWSTR k, LPCWSTR v, LPCWSTR f);
NET_API_STATUS NET_API_FUNCTION ShareGetInfo(LMSTR srv, LMSTR name, DWORD level, LPBYTE* buf);
// Echte Laufwerke auf den Buchstaben der vorgetaeuschten sind unsichtbar (andere Tests laufen gleichzeitig)
DWORD WINAPI Drives();
DWORD WINAPI DosDevice(LPCWSTR dev, LPWSTR target, DWORD n);

} // namespace hook

#ifndef HOOK_IMPL
#define VirtualAlloc hook::VAlloc
#define HeapAlloc hook::HAlloc
#define ZSTD_createDCtx hook::ZCreateDCtx
#define WriteFile hook::Write
#define ReadFile hook::Read
#define FlushFileBuffers hook::FlushF
#undef CreateFileW
#define CreateFileW hook::Create
#undef MoveFileExW
#define MoveFileExW hook::Move
#undef WritePrivateProfileStringW
#define WritePrivateProfileStringW hook::IniWrite
#define NetShareGetInfo hook::ShareGetInfo
#define GetLogicalDrives hook::Drives
#undef QueryDosDeviceW
#define QueryDosDeviceW hook::DosDevice
// Ab hier: Interna der eigenen Klassen fuer die Tests zugaenglich. Alle Standard-Header sind oben schon
// eingebunden und bleiben dadurch unberuehrt.
#define private public
#endif
