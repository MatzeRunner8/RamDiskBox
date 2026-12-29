#define HOOK_IMPL
#include "hooks.h"
#include <cstdlib>
#pragma comment(lib, "netapi32.lib")

namespace hook {

Fault block, dctx, writeFile, readFile, flushFile, createFile, moveFile, iniWrite, shareInfo;
DWORD readError = ERROR_CRC, createError = ERROR_SHARING_VIOLATION, shareFlags = 0;
std::wstring createMatch;
std::atomic<int> readDelayMs{ 0 }, writeDelayMs{ 0 };

bool Fault::Hit()
{
    long a = after.load();
    if (a < 0) return false;
    if (a > 0) { after--; return false; }
    if (count.load() <= 0) return false;
    count--;
    hits++;
    return true;
}

static thread_local long t_newAfter = -1;
static thread_local size_t t_newMin = 0;
static thread_local long t_newHits = 0;
std::atomic<int> newStorm{ 0 };
static thread_local bool t_calm = false;
static thread_local unsigned t_rand = 0;
Calm::Calm() : was(t_calm) { t_calm = true; }
Calm::~Calm() { t_calm = was; }
void FailNew(long a, size_t minSize) { t_newHits = 0; t_newMin = minSize; t_newAfter = a; }
void NewOff() { t_newAfter = -1; }
long NewHits() { return t_newHits; }
NewPause::NewPause() : a(t_newAfter) { t_newAfter = -1; }
NewPause::~NewPause() { t_newAfter = a; }
static bool NewFails(size_t n)
{
    if (int s = newStorm.load(std::memory_order_relaxed); s && !t_calm) {
        if (!t_rand) t_rand = GetCurrentThreadId() * 2654435761u + 1;
        t_rand = t_rand * 1103515245 + 12345;
        if ((int)((t_rand >> 12) % 1000) < s) return true;
    }
    if (t_newAfter < 0 || n < t_newMin) return false;
    if (t_newAfter > 0) { t_newAfter--; return false; }
    t_newAfter = -1;   // genau einmal
    t_newHits++;
    return true;
}

LPVOID WINAPI VAlloc(LPVOID a, SIZE_T n, DWORD t, DWORD p) { return block.Hit() ? nullptr : VirtualAlloc(a, n, t, p); }
LPVOID WINAPI HAlloc(HANDLE h, DWORD f, SIZE_T n) { return block.Hit() ? nullptr : HeapAlloc(h, f, n); }
ZSTD_DCtx* ZCreateDCtx() { return dctx.Hit() ? nullptr : ZSTD_createDCtx(); }

BOOL WINAPI Write(HANDLE h, LPCVOID p, DWORD n, LPDWORD w, LPOVERLAPPED o)
{
    if (int d = writeDelayMs.load()) Sleep(d);
    if (writeFile.Hit()) { if (w) *w = 0; SetLastError(ERROR_DISK_FULL); return FALSE; }
    return WriteFile(h, p, n, w, o);
}
BOOL WINAPI Read(HANDLE h, LPVOID p, DWORD n, LPDWORD r, LPOVERLAPPED o)
{
    if (int d = readDelayMs.load()) Sleep(d);
    if (readFile.Hit()) { if (r) *r = 0; SetLastError(readError); return FALSE; }
    return ReadFile(h, p, n, r, o);
}
BOOL WINAPI FlushF(HANDLE h)
{
    if (flushFile.Hit()) { SetLastError(ERROR_IO_DEVICE); return FALSE; }
    return FlushFileBuffers(h);
}
HANDLE WINAPI Create(LPCWSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    if ((createMatch.empty() || wcsstr(n, createMatch.c_str())) && createFile.Hit()) {
        SetLastError(createError);
        return INVALID_HANDLE_VALUE;
    }
    return CreateFileW(n, a, s, sa, c, f, t);
}
BOOL WINAPI Move(LPCWSTR a, LPCWSTR b, DWORD f)
{
    if (moveFile.Hit()) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return MoveFileExW(a, b, f);
}
BOOL WINAPI IniWrite(LPCWSTR s, LPCWSTR k, LPCWSTR v, LPCWSTR f)
{
    if (iniWrite.Hit()) { SetLastError(ERROR_WRITE_FAULT); return FALSE; }
    return WritePrivateProfileStringW(s, k, v, f);
}
NET_API_STATUS NET_API_FUNCTION ShareGetInfo(LMSTR, LMSTR, DWORD level, LPBYTE* buf)
{
    *buf = nullptr;
    if (shareInfo.Hit()) return RPC_S_SERVER_TOO_BUSY;
    if (level != 1005) return NERR_NetNameNotFound;
    NetApiBufferAllocate(sizeof(SHARE_INFO_1005), (LPVOID*)buf);
    ((SHARE_INFO_1005*)*buf)->shi1005_flags = shareFlags;
    return NERR_Success;
}

static const wchar_t kFakeLetters[] = L"OPQTXY";
DWORD WINAPI Drives()
{
    DWORD m = GetLogicalDrives();
    for (const wchar_t* l = kFakeLetters; *l; l++) m &= ~(1u << (*l - L'A'));
    return m;
}
DWORD WINAPI DosDevice(LPCWSTR dev, LPWSTR target, DWORD n)
{
    if (dev && wcschr(kFakeLetters, dev[0]) && dev[0]) { SetLastError(ERROR_FILE_NOT_FOUND); return 0; }
    return QueryDosDeviceW(dev, target, n);
}

} // namespace hook

void* operator new(size_t n)
{
    if (hook::NewFails(n)) throw std::bad_alloc();
    void* p = malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { free(p); }
void operator delete(void* p, size_t) noexcept { free(p); }
