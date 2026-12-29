#include "fakewin.h"
#undef GetLogicalDrives   // hier zaehlen die echten Laufwerke des PCs
#undef QueryDosDeviceW
using namespace rdb;

namespace fw {

static std::wstring Low(std::wstring s) { for (auto& c : s) c = (wchar_t)towlower(c); return s; }

// ---------------------------------------------------------------- Uhr
static std::atomic<ULONGLONG> g_skip{ 0 };
ULONGLONG WINAPI Tick() { return ::GetTickCount64() + g_skip; }
void WINAPI Nap(DWORD ms) { g_skip += ms; ::Sleep(0); }

// ---------------------------------------------------------------- Meldungsfenster
std::vector<std::wstring> boxes;
std::deque<int> answers;
int WINAPI Box(HWND, LPCWSTR text, LPCWSTR, UINT flags)
{
    boxes.push_back(text);
    if (!answers.empty()) { int a = answers.front(); answers.pop_front(); return a; }
    const UINT type = flags & MB_TYPEMASK;
    return type == MB_YESNO || type == MB_YESNOCANCEL ? IDYES : IDOK;
}
bool Said(const std::wstring& part)
{
    for (auto& b : boxes) if (b.find(part) != std::wstring::npos) return true;
    return false;
}

// ---------------------------------------------------------------- Registry
std::map<std::wstring, std::map<std::wstring, RegVal>> reg;
long failSetAfter = -1, failDelAfter = -1;
static std::map<HKEY, std::wstring> g_keys;
static ULONG_PTR g_nextKey = 0x1000;

static std::wstring PathOf(HKEY k)
{
    if (k == HKEY_CURRENT_USER) return L"hkcu";
    if (k == HKEY_LOCAL_MACHINE) return L"hklm";
    auto it = g_keys.find(k);
    return it == g_keys.end() ? L"?" : it->second;
}
static HKEY NewKey(const std::wstring& p) { HKEY k = (HKEY)(g_nextKey += 16); g_keys[k] = p; return k; }
void RegPut(const wchar_t* key, const wchar_t* name, const std::wstring& v, DWORD type)
{
    RegVal r{ type, {} };
    r.data.assign((const BYTE*)v.c_str(), (const BYTE*)(v.c_str() + v.size() + 1));
    reg[Low(key)][Low(name)] = r;
}
bool RegHas(const wchar_t* key, const wchar_t* name)
{
    auto k = reg.find(Low(key));
    return k != reg.end() && k->second.count(Low(name)) != 0;
}
std::wstring RegText(const wchar_t* key, const wchar_t* name, DWORD* type)
{
    if (type) *type = 0;
    if (!RegHas(key, name)) return L"";
    RegVal& v = reg[Low(key)][Low(name)];
    if (type) *type = v.type;
    std::wstring s((const wchar_t*)v.data.data(), v.data.size() / 2);
    while (!s.empty() && !s.back()) s.pop_back();
    return s;
}
LSTATUS WINAPI ROpen(HKEY root, LPCWSTR sub, DWORD, REGSAM, PHKEY out)
{
    std::wstring p = PathOf(root) + L"\\" + Low(sub);
    if (!reg.count(p)) return ERROR_FILE_NOT_FOUND;
    *out = NewKey(p);
    return ERROR_SUCCESS;
}
LSTATUS WINAPI RCreate(HKEY root, LPCWSTR sub, DWORD, LPWSTR, DWORD, REGSAM, const LPSECURITY_ATTRIBUTES, PHKEY out, LPDWORD)
{
    std::wstring p = PathOf(root) + L"\\" + Low(sub);
    reg[p];
    *out = NewKey(p);
    return ERROR_SUCCESS;
}
LSTATUS WINAPI RQuery(HKEY k, LPCWSTR name, LPDWORD, LPDWORD type, LPBYTE data, LPDWORD size)
{
    auto& vals = reg[PathOf(k)];
    auto it = vals.find(Low(name));
    if (it == vals.end()) return ERROR_FILE_NOT_FOUND;
    if (type) *type = it->second.type;
    const DWORD need = (DWORD)it->second.data.size(), have = size ? *size : 0;
    if (size) *size = need;
    if (!data) return ERROR_SUCCESS;
    if (have < need) return ERROR_MORE_DATA;
    memcpy(data, it->second.data.data(), need);
    return ERROR_SUCCESS;
}
LSTATUS WINAPI RGet(HKEY k, LPCWSTR sub, LPCWSTR name, DWORD flags, LPDWORD type, PVOID data, LPDWORD size)
{
    HKEY o = k;
    if (sub && *sub) { LSTATUS s = ROpen(k, sub, 0, 0, &o); if (s) return s; }
    DWORD t = 0;
    LSTATUS s = RQuery(o, name, nullptr, &t, nullptr, nullptr);
    if (s == ERROR_SUCCESS) {
        const bool ok = (t == REG_SZ && (flags & RRF_RT_REG_SZ)) || (t == REG_EXPAND_SZ && (flags & RRF_RT_REG_EXPAND_SZ)) ||
                        (t == REG_DWORD && (flags & RRF_RT_REG_DWORD));
        if (type) *type = t;
        s = ok ? RQuery(o, name, nullptr, nullptr, (LPBYTE)data, size) : ERROR_UNSUPPORTED_TYPE;
    }
    if (o != k) RClose(o);
    return s;
}
LSTATUS WINAPI RSet(HKEY k, LPCWSTR name, DWORD, DWORD type, const BYTE* data, DWORD size)
{
    if (failSetAfter >= 0 && failSetAfter-- == 0) return ERROR_ACCESS_DENIED;
    reg[PathOf(k)][Low(name)] = { type, std::vector<BYTE>(data, data + size) };
    return ERROR_SUCCESS;
}
LSTATUS WINAPI RDelVal(HKEY k, LPCWSTR name)
{
    if (failDelAfter >= 0 && failDelAfter-- == 0) return ERROR_ACCESS_DENIED;
    return reg[PathOf(k)].erase(Low(name)) ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
}
LSTATUS WINAPI RDelKey(HKEY root, LPCWSTR sub, REGSAM, DWORD) { return reg.erase(PathOf(root) + L"\\" + Low(sub)) ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND; }
LSTATUS WINAPI RClose(HKEY k) { g_keys.erase(k); return ERROR_SUCCESS; }

// ---------------------------------------------------------------- Dienstverwaltung
Scm scm;
static const SC_HANDLE kMgr = (SC_HANDLE)0x100, kSvc = (SC_HANDLE)0x200;
static BOOL Err(DWORD e) { SetLastError(e); return e == 0; }
static void Fill(LPSERVICE_STATUS s)
{
    *s = {};
    s->dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    s->dwCurrentState = scm.state;
    s->dwCheckPoint = scm.check;
    s->dwWin32ExitCode = scm.exitCode;
}
SC_HANDLE WINAPI SOpenManager(LPCWSTR, LPCWSTR, DWORD) { if (scm.mgrErr) { SetLastError(scm.mgrErr); return nullptr; } return kMgr; }
SC_HANDLE WINAPI SOpen(SC_HANDLE, LPCWSTR, DWORD) { if (scm.openErr) { SetLastError(scm.openErr); return nullptr; } if (!scm.exists) { SetLastError(ERROR_SERVICE_DOES_NOT_EXIST); return nullptr; } return kSvc; }
SC_HANDLE WINAPI SCreate(SC_HANDLE, LPCWSTR, LPCWSTR, DWORD, DWORD, DWORD, DWORD, LPCWSTR, LPCWSTR, LPDWORD, LPCWSTR, LPCWSTR, LPCWSTR)
{
    if (scm.createErr) { SetLastError(scm.createErr); return nullptr; }
    if (scm.exists) { SetLastError(ERROR_SERVICE_EXISTS); return nullptr; }
    scm.exists = true;
    return kSvc;
}
BOOL WINAPI SChange(SC_HANDLE, DWORD, DWORD, DWORD, LPCWSTR, LPCWSTR, LPDWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR) { return Err(scm.changeErr); }
BOOL WINAPI SChange2(SC_HANDLE, DWORD, LPVOID) { return TRUE; }
BOOL WINAPI SQuery(SC_HANDLE, LPSERVICE_STATUS s)
{
    scm.queries++;
    if (scm.onQuery) scm.onQuery(scm);
    if (scm.queryErr) return Err(scm.queryErr);
    Fill(s);
    return TRUE;
}
BOOL WINAPI SStart(SC_HANDLE, DWORD, LPCWSTR*)
{
    if (scm.startErr) return Err(scm.startErr);
    if (scm.state != SERVICE_STOPPED) return Err(ERROR_SERVICE_ALREADY_RUNNING);
    scm.starts++;
    scm.state = SERVICE_START_PENDING;
    scm.queries = 0;
    if (scm.onStart) scm.onStart(scm);
    return TRUE;
}
BOOL WINAPI SControl(SC_HANDLE, DWORD, LPSERVICE_STATUS s)
{
    if (scm.controlErr) return Err(scm.controlErr);
    if (scm.state == SERVICE_STOPPED) return Err(ERROR_SERVICE_NOT_ACTIVE);
    if (scm.state != SERVICE_RUNNING) return Err(ERROR_SERVICE_CANNOT_ACCEPT_CTRL);
    scm.stops++;
    scm.state = SERVICE_STOP_PENDING;
    scm.queries = 0;
    if (scm.onStop) scm.onStop(scm);
    Fill(s);
    return TRUE;
}
BOOL WINAPI SDelete(SC_HANDLE) { scm.deleted = true; if (scm.state == SERVICE_STOPPED) scm.exists = false; return TRUE; }
BOOL WINAPI SClose(SC_HANDLE) { return TRUE; }
BOOL WINAPI SSecurity(SC_HANDLE, SECURITY_INFORMATION, PSECURITY_DESCRIPTOR) { return TRUE; }

// ---------------------------------------------------------------- Shell, Ressourcen, Prozesse
int broadcasts = 0;
LRESULT WINAPI SendTimeout(HWND, UINT, WPARAM, LPARAM, UINT, UINT, PDWORD_PTR) { broadcasts++; return 1; }
void WINAPI ChangeNotify(LONG, UINT, LPCVOID, LPCVOID) {}
std::vector<std::wstring> opened;
HINSTANCE WINAPI ShellEx(HWND, LPCWSTR, LPCWSTR file, LPCWSTR args, LPCWSTR, INT)
{
    opened.push_back(std::wstring(file ? file : L"") + L" " + (args ? args : L""));
    return (HINSTANCE)42;
}
std::function<HANDLE(const std::wstring&, const std::wstring&)> shell;
BOOL WINAPI ShellExEx(SHELLEXECUTEINFOW* s)
{
    s->hProcess = shell ? shell(s->lpFile, s->lpParameters ? s->lpParameters : L"") : nullptr;
    if (s->hProcess) return TRUE;
    SetLastError(ERROR_CANCELLED);
    return FALSE;
}
HRESULT WINAPI KnownFolderPath(REFKNOWNFOLDERID id, DWORD, HANDLE, PWSTR* out)
{
    wchar_t name[16];
    swprintf_s(name, L"KF%08lX", id.Data1);
    std::wstring p = t::Work() + L"\\" + name;
    CreateDirectoryW(p.c_str(), nullptr);
    return SHStrDupW(p.c_str(), out);
}
HANDLE WINAPI Snapshot(DWORD, DWORD) { SetLastError(ERROR_NOT_SUPPORTED); return INVALID_HANDLE_VALUE; }
bool Protect(const std::wstring&) { return true; }
std::function<std::wstring(const std::wstring&)> process;
std::wstring HelperCmd(const std::wstring& args)
{
    wchar_t b[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, b, ARRAYSIZE(b));
    return std::wstring(L"\"") + b + L"\" --hilf " + args;
}
HANDLE StartHelper(const std::wstring& args)
{
    std::wstring c = HelperCmd(args);
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
BOOL WINAPI CreateProc(LPCWSTR, LPWSTR cmd, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL inherit, DWORD flags, LPVOID, LPCWSTR,
                       LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi)
{
    std::wstring c = process ? process(cmd) : std::wstring();
    if (c.empty()) { SetLastError(ERROR_FILE_NOT_FOUND); return FALSE; }
    return CreateProcessW(nullptr, c.data(), nullptr, nullptr, inherit, flags, nullptr, nullptr, si, pi);
}
// --hilf <Exitcode> <Bytes Ausgabe> <ms warten> [kind <ms>]   kind = weiterer Prozess, der die Ausgabe erbt
int Helper(int argc, wchar_t** argv)
{
    if (argc < 5 || wcscmp(argv[1], L"--hilf") != 0) return -1;
    HANDLE o = GetStdHandle(STD_OUTPUT_HANDLE);
    if (argc >= 7) {
        std::wstring c = HelperCmd(L"0 0 " + std::wstring(argv[6]));
        STARTUPINFOW si{ sizeof si };
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = si.hStdError = o;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    std::string line = "Zeile mit Umlaut \xC3\xA4\r\n";
    long long left = _wtoi64(argv[3]);
    while (left > 0) {
        DWORD w, n = (DWORD)std::min<long long>(left, (long long)line.size());
        if (!::WriteFile(o, line.data(), n, &w, nullptr)) break;
        left -= n;
    }
    ::Sleep(_wtoi(argv[4]));
    return _wtoi(argv[2]);
}
static HANDLE g_out = INVALID_HANDLE_VALUE;
static std::wstring g_outPath;
HANDLE WINAPI StdHandle(DWORD)
{
    if (g_out == INVALID_HANDLE_VALUE) {
        g_outPath = t::Work() + L"\\ausgabe.txt";
        g_out = CreateFileW(g_outPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    }
    return g_out;
}
std::wstring Output()
{
    if (g_out != INVALID_HANDLE_VALUE) { CloseHandle(g_out); g_out = INVALID_HANDLE_VALUE; }
    auto d = t::ReadBytes(g_outPath);
    std::wstring s(MultiByteToWideChar(CP_UTF8, 0, (char*)d.data(), (int)d.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, (char*)d.data(), (int)d.size(), s.data(), (int)s.size());
    return s;
}

std::function<bool(const Message&, Message&, std::wstring*)> pipe;

// ---------------------------------------------------------------- Laufwerke
static std::vector<Drive*> g_drives;
Drive::Drive(const std::wstring& folder) : dir(folder)
{
    CreateDirectoryW(dir.c_str(), nullptr);
    // andere Buchstaben als die Laufwerke der Host-Tests: die Gruppen laufen gleichzeitig in eigenen Prozessen
    for (wchar_t l : { L'N', L'M', L'L', L'K', L'J' }) {
        std::wstring dev = std::wstring(1, l) + L":";
        wchar_t cur[1024] = {};
        if (QueryDosDeviceW(dev.c_str(), cur, 1000)) {   // Rest eines abgebrochenen Testlaufs?
            if (!wcsstr(cur, L"\\build\\test-native\\")) continue;
        }
        HANDLE m = CreateMutexW(nullptr, TRUE, (L"RamDiskBoxTestLetter" + dev.substr(0, 1)).c_str());
        if (!m || GetLastError() == ERROR_ALREADY_EXISTS) { if (m) CloseHandle(m); continue; }
        if (cur[0]) DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_NO_BROADCAST_SYSTEM, dev.c_str(), nullptr);
        if (GetLogicalDrives() & (1u << (l - L'A')) || !DefineDosDeviceW(DDD_NO_BROADCAST_SYSTEM, dev.c_str(), dir.c_str())) { CloseHandle(m); continue; }
        letter = l;
        mutex = m;
        g_drives.push_back(this);
        return;
    }
}
Drive::~Drive()
{
    if (!letter) return;
    std::wstring dev = std::wstring(1, letter) + L":";
    DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_EXACT_MATCH_ON_REMOVE | DDD_NO_BROADCAST_SYSTEM, dev.c_str(), dir.c_str());
    CloseHandle(mutex);
    std::erase(g_drives, this);
}
void DropDrives()
{
    for (Drive* d : g_drives)
        DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_EXACT_MATCH_ON_REMOVE | DDD_NO_BROADCAST_SYSTEM,
                         (std::wstring(1, d->letter) + L":").c_str(), d->dir.c_str());
}

void Reset()
{
    if (g_out != INVALID_HANDLE_VALUE) { CloseHandle(g_out); g_out = INVALID_HANDLE_VALUE; }
    boxes.clear();
    answers.clear();
    reg.clear();
    reg[L"hkcu\\environment"];
    failSetAfter = failDelAfter = -1;
    scm = Scm();
    broadcasts = 0;
    opened.clear();
    shell = nullptr;
    process = nullptr;
    pipe = nullptr;
}

} // namespace fw

bool FakePipe(const Message& req, Message& resp, std::wstring* err, DWORD)
{
    if (fw::pipe) return fw::pipe(req, resp, err);
    if (err) *err = L"(Test: kein Dienst)";
    SetLastError(ERROR_FILE_NOT_FOUND);
    return false;
}
