// RamDiskBox - Setup und Deinstallation in einer EXE
//
// Zwei Installationsarten, passend zu den Betriebsarten des Programms:
//   Fuer alle Benutzer (Standard, Administratorrechte): %ProgramFiles%\RamDiskBox, Windows-Dienst.
//     Die Markierungsdatei RamDiskBox.machine schaltet das Programm auf "installiert": Dienstdaten
//     (INI, Protokoll, Images) liegen in %ProgramData%\RamDiskBox, Programm- und Datenordner sind nur
//     fuer SYSTEM/Administratoren schreibbar (der Dienst laeuft als SYSTEM und vertraut beiden).
//     Eintrag unter HKLM; das Setup startet sich dafuer mit UAC-Rueckfrage erhoeht neu (/elevated).
//   Nur fuer mich (ohne Adminrechte): %LOCALAPPDATA%\Programs\RamDiskBox, ohne Dienst; der
//     Hintergrundprozess laeuft, solange der Benutzer angemeldet ist (Autostart der Oberflaeche).
//     Daten neben den Programmen wie bei der portablen Fassung, Eintrag unter HKCU.
// Der Deinstaller ist eine Kopie dieser EXE (Uninstall.exe); er arbeitet aus einer Temp-Kopie, damit er
// den Programmordner samt sich selbst entfernen kann. Laufwerks-Einstellungen und Images bleiben nur
// auf Wunsch nicht erhalten.
//
// Befehlszeile:
//   /quiet               ohne Dialog (vorhandene Installation wird aktualisiert)
//   /user                nur fuer den angemeldeten Benutzer (sonst fuer alle Benutzer)
//   /dir=PFAD            Zielordner
//   /desktop             Desktop-Verknuepfung        /nostartmenu   keine Startmenue-Verknuepfung
//   /autostart=0|1       Oberflaeche mit Windows starten
//   /launch              nach stiller Installation oeffnen
//   /lang=de|en          Sprache (sonst Windows-Anzeigesprache)
//   /uninstall [/quiet] [/purge]   entfernen; /purge loescht auch Einstellungen, Protokoll und Images
// Intern: /elevated, /confirmed, /waitpid=N, /startmenu=0|1, /desktop=0|1, /delgui=PFAD, /keepgui
// Exitcodes: 0 ok, 1 Fehler, 2 abgebrochen, 3 WinFsp fehlt
#include "../common/common.h"
#include "../common/version.h"
#include "../gui/theme.h"
#include "setup_res.h"
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <sddl.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwctype>
#include <cstring>
#include <string>
#include <vector>

using namespace rdb;
using namespace gui;
using std::wstring;

namespace {

const wchar_t kUninstName[] = L"Uninstall.exe";
const wchar_t kLinkName[] = L"RamDiskBox.lnk";
const wchar_t kTempPrefix[] = L"RamDiskBox-Uninstall-";
const wchar_t kUninstKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\RamDiskBox";
const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t kPublisher[] = L"justbox";
const UINT kCmdExitGui = 40017;   // CMD_EXIT der Oberflaeche (seit 1.0 unveraendert)

enum { EXIT_OK = 0, EXIT_FAILED = 1, EXIT_CANCELLED = 2, EXIT_NOWINFSP = 3 };

struct PayloadFile { int id; const wchar_t* name; };
const PayloadFile kFiles[] = {
    { IDR_FILE_GUI, kGuiExe }, { IDR_FILE_SVC, kSvcExe }, { IDR_FILE_CTL, L"rdbctl.exe" },
    { IDR_FILE_LIESMICH, L"LIESMICH.md" }, { IDR_FILE_README, L"README.md" }, { IDR_FILE_LICENSE, L"LICENSE" },
    { IDR_FILE_LIC_LZ4, L"LICENSE-lz4.txt" }, { IDR_FILE_LIC_ZSTD, L"LICENSE-zstd.txt" },
};
// Daten der Installation "nur fuer mich" (liegen neben den Programmen)
const wchar_t* const kUserDataFiles[] = { kConfigFile, kGuiConfigFile, kLogFile, L"RamDiskBox.log.1" };

struct Options {
    wstring dir, lang, delGui;
    bool allUsers = true, startMenu = true, desktop = false, autostart = false, autostartSet = false;
    bool launch = true, launchSet = false, quiet = false, uninstall = false, elevated = false, confirmed = false, purge = false;
    bool userSet = false, keepGui = false;
    DWORD waitPid = 0;
};

struct Installed {
    bool found = false, allUsers = false, startMenu = true, desktop = false;
    wstring dir, version;
};

HINSTANCE g_inst;
bool g_quiet;
Options* g_opt;
bool g_guiWasRunning = false, g_guiHidden = false;   // Oberflaechen, die das Setup beendet hat
wstring g_guiExe;
std::vector<BYTE> g_self;   // Inhalt dieser EXE (wird zu Uninstall.exe)

// ----------------------------------------------------------------------- Hilfen

wstring Title() { return TrF(L"RamDiskBox %s – Setup", L"RamDiskBox %s Setup", RDB_VERSION_W); }

int Box(HWND owner, const wstring& text, UINT flags)
{
    if (IsDark())
        return DarkMessageBox(owner, text, Title().c_str(), flags, Tr(L"&Ja", L"&Yes"), Tr(L"&Nein", L"&No"), L"OK", Tr(L"Abbrechen", L"Cancel"));
    return MessageBoxW(owner, text.c_str(), Title().c_str(), flags | MB_SETFOREGROUND);
}

bool RetryBox(HWND owner, const wstring& text)
{
    if (IsDark())
        return DarkMessageBox(owner, text, Title().c_str(), MB_OKCANCEL | MB_ICONWARNING, nullptr, nullptr,
                              Tr(L"&Wiederholen", L"&Retry"), Tr(L"Abbrechen", L"Cancel")) == IDOK;
    return MessageBoxW(owner, text.c_str(), Title().c_str(), MB_RETRYCANCEL | MB_ICONWARNING | MB_SETFOREGROUND) == IDRETRY;
}

wstring Join(const wstring& a, const wstring& b) { return a.empty() || a.back() == L'\\' ? a + b : a + L"\\" + b; }
wstring ParentDir(const wstring& p) { size_t i = p.find_last_of(L'\\'); return i == wstring::npos ? wstring() : p.substr(0, i); }
bool Exists(const wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool SamePath(const wstring& a, const wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }
bool InDir(const wstring& p, const wstring& dir)
{
    return p.size() > dir.size() + 1 && _wcsnicmp(p.c_str(), dir.c_str(), dir.size()) == 0 && p[dir.size()] == L'\\';
}

wstring KnownFolder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p))) s = p;
    CoTaskMemFree(p);
    return s;
}

wstring DefaultDir(bool allUsers) { return Join(KnownFolder(allUsers ? FOLDERID_ProgramFiles : FOLDERID_UserProgramFiles), kAppName); }
wstring MachineDataDir() { return Join(KnownFolder(FOLDERID_ProgramData), kAppName); }
wstring UserGuiDir() { return Join(KnownFolder(FOLDERID_RoamingAppData), kAppName); }

wstring SelfPath()
{
    wchar_t b[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, b, ARRAYSIZE(b));
    return wstring(b, n);
}

// Liegt TEMP auf einem RAM-Laufwerk, startet z. B. winget dieses Setup von dort, und mit dem Dienst verschwindet das
// Laufwerk samt dieser EXE. Von ihr laesst sich dann nichts mehr nachladen: vorher alles im Arbeitsspeicher festhalten.
void HoldImage()
{
    const HANDLE self = GetCurrentProcess();
    HANDLE token;
    if (OpenProcessToken(self, TOKEN_ADJUST_PRIVILEGES, &token)) {
        TOKEN_PRIVILEGES p{ 1, { { {}, SE_PRIVILEGE_ENABLED } } };
        if (LookupPrivilegeValueW(nullptr, SE_INC_WORKING_SET_NAME, &p.Privileges[0].Luid)) AdjustTokenPrivileges(token, FALSE, &p, 0, nullptr, nullptr);
        CloseHandle(token);
    }
    BYTE* const base = (BYTE*)GetModuleHandleW(nullptr);
    const size_t size = ((IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfImage;
    SIZE_T lo = 0, hi = 0;
    if (GetProcessWorkingSetSize(self, &lo, &hi)) SetProcessWorkingSetSize(self, lo + size + (4 << 20), std::max<SIZE_T>(hi, lo + size + (16 << 20)));
    MEMORY_BASIC_INFORMATION mi;
    for (BYTE* p = base; p < base + size && VirtualQuery(p, &mi, sizeof mi); p = (BYTE*)mi.BaseAddress + mi.RegionSize) {
        if (mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) continue;
        if (VirtualLock(mi.BaseAddress, mi.RegionSize)) continue;
        for (size_t i = 0; i < mi.RegionSize; i += 4096) (void)((volatile BYTE*)mi.BaseAddress)[i];   // wenigstens einmal laden
    }
}

bool ReadSelf()
{
    HANDLE h = CreateFileW(SelfPath().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    std::vector<BYTE> data(GetFileSize(h, nullptr));
    DWORD n = 0;
    const bool ok = ReadFile(h, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size() && n;
    const DWORD e = GetLastError();
    CloseHandle(h);
    if (ok) g_self = std::move(data);
    SetLastError(e);
    return ok;
}

// Datei im Temp-Ordner des Benutzers auf dem Systemlaufwerk. %TEMP% taugt dafuer nicht: Das kann auf einem
// RAM-Laufwerk liegen, das gleich verschwindet.
wstring LocalTemp(const wstring& name)
{
    const wstring dir = Join(KnownFolder(FOLDERID_LocalAppData), L"Temp");
    CreateDirectoryW(dir.c_str(), nullptr);
    return Join(dir, name);
}

bool IsElevated()
{
    HANDLE t;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    bool r = GetTokenInformation(t, TokenElevation, &e, sizeof e, &n) && e.TokenIsElevated;
    CloseHandle(t);
    return r;
}

// Vollstaendiger, absoluter Ordnerpfad (Laufwerk oder UNC), kein Laufwerksstamm.
bool NormalizeDir(wstring& d)
{
    d = Trim(d);
    if (d.size() >= 2 && d.front() == L'"' && d.back() == L'"') d = d.substr(1, d.size() - 2);
    if (d.empty() || d.find_first_of(L"\"<>|*?") != wstring::npos || PathIsRelativeW(d.c_str())) return false;
    bool drive = d.size() >= 3 && iswalpha(d[0]) && d[1] == L':' && d[2] == L'\\';
    if (!drive && d.rfind(L"\\\\", 0) != 0) return false;
    wchar_t full[MAX_PATH];
    DWORD n = GetFullPathNameW(d.c_str(), ARRAYSIZE(full), full, nullptr);
    if (!n || n >= ARRAYSIZE(full)) return false;
    d = full;
    while (d.size() > 3 && d.back() == L'\\') d.pop_back();
    return !PathIsRootW(d.c_str()) && d.size() < MAX_PATH - 40;
}

bool WinFspInstalled()
{
    wchar_t buf[MAX_PATH];
    DWORD sz = sizeof buf;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\WinFsp", L"InstallDir", RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS)
        return false;
    return Exists(wstring(buf) + L"bin\\winfsp-x64.dll");
}

void OpenUrl(const wchar_t* url) { ShellExecuteW(nullptr, L"open", L"explorer.exe", url, nullptr, SW_SHOWNORMAL); }

// ----------------------------------------------------------------------- laufende Teile

// Prozesse, deren Programmdatei im Ordner liegt (ausser diesem Setup und dem Prozess except)
std::vector<wstring> ProcessesIn(const wstring& dir, DWORD except = 0)
{
    std::vector<wstring> r;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return r;
    PROCESSENTRY32W pe{ sizeof pe };
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId() || pe.th32ProcessID == except) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!p) continue;
        wchar_t path[MAX_PATH * 4];
        DWORD n = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(p, 0, path, &n) && InDir(path, dir)) r.push_back(pe.szExeFile);
        CloseHandle(p);
    }
    CloseHandle(snap);
    return r;
}

bool WaitNotRunning(const wstring& dir, HWND owner, DWORD except = 0)
{
    for (;;) {
        std::vector<wstring> run = ProcessesIn(dir, except);
        if (run.empty()) return true;
        if (g_quiet) {   // still: kurz warten, dann aufgeben
            for (int i = 0; i < 40 && !ProcessesIn(dir, except).empty(); i++) Sleep(250);
            return ProcessesIn(dir, except).empty();
        }
        wstring list;
        for (auto& n : run) list += L"\n  " + n;
        if (!RetryBox(owner, TrF(L"Aus %s laufen noch Programme:%s\n\nBitte beenden und dann „Wiederholen“ wählen.",
                                 L"Programs from %s are still running:%s\n\nPlease close them, then choose \"Retry\".", dir.c_str(), list.c_str())))
            return false;
    }
}

// Oberflaechen (dieser Sitzung) beenden; onlyDir: nur solche aus diesem Ordner. true = es lief eine.
bool CloseGuis(const wstring& onlyDir)
{
    struct Ctx { wstring cls, dir; std::vector<HWND> found; } ctx{ L"RamDiskBoxMainWnd" + InstanceSuffix(), onlyDir, {} };
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        Ctx& c = *(Ctx*)lp;
        wchar_t cls[128];
        if (!GetClassNameW(h, cls, 128) || _wcsicmp(cls, c.cls.c_str()) != 0) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        wchar_t path[MAX_PATH * 4];
        DWORD n = ARRAYSIZE(path);
        const bool known = p && QueryFullProcessImageNameW(p, 0, path, &n);
        if (p) CloseHandle(p);
        if (!c.dir.empty() && !(known && InDir(path, c.dir))) return TRUE;
        if (known && g_guiExe.empty()) {
            g_guiExe = path;
            g_guiHidden = !IsWindowVisible(h);
        }
        c.found.push_back(h);
        return TRUE;
    }, (LPARAM)&ctx);
    for (HWND h : ctx.found) PostMessageW(h, WM_COMMAND, kCmdExitGui, 0);
    for (int i = 0; i < 40; i++) {
        bool any = false;
        for (HWND h : ctx.found) if (IsWindow(h)) any = true;
        if (!any) break;
        Sleep(125);
    }
    return !ctx.found.empty();
}

// Nichts installiert bzw. entfernt: beendete Oberflaeche wieder oeffnen, wie sie war
void ReopenGui()
{
    if (!g_guiExe.empty() && Exists(g_guiExe))
        ShellExecuteW(nullptr, nullptr, g_guiExe.c_str(), g_guiHidden ? L"/tray" : nullptr, ParentDir(g_guiExe).c_str(), SW_SHOWNORMAL);
    g_guiExe.clear();
}

// silent: laeuft, gibt aber keine Auskunft (antwortet nicht oder verweigert sie)
struct HostInfo { bool running = false, service = false, silent = false; wstring version, exe; int mounted = 0; };

HostInfo QueryHost()
{
    HostInfo h;
    Message req, resp;
    req.cmd = L"LIST";
    if (!PipeCall(req, resp, nullptr, 5000)) {
        h.silent = GetLastError() != ERROR_FILE_NOT_FOUND;
        return h;
    }
    h.running = true;
    h.service = resp.Get(L"mode") == L"service";
    h.version = resp.Get(L"version");
    h.exe = resp.Get(L"exe");
    for (auto& [name, kv] : resp.sections) {
        auto it = kv.find(L"state");
        if (it != kv.end() && it->second != L"dismounted") h.mounted++;
    }
    return h;
}

int AskLose(HWND owner, const wstring& why)
{
    return Box(owner, TrF(L"%s\n\nTrotzdem fortfahren? Nicht gespeicherter Inhalt geht dann verloren.",
                          L"%s\n\nContinue anyway? Contents that are not saved will then be lost.", why.c_str()),
               MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
}

// Portablen Hintergrundprozess geordnet beenden (haengt aus und speichert Images wie eingestellt). Laesst sich ein
// Image nicht speichern, laeuft er weiter, ausser der Benutzer nimmt den Verlust in Kauf. false = laeuft noch.
bool QuitPortable(HWND owner, wstring& err)
{
    return QuitHost([owner](const wstring& why) { return !g_quiet && AskLose(owner, why) == IDYES; }, err);
}

// Dienst: ebenso, solange er noch laeuft. false = abgebrochen (Grund ist angezeigt), die Laufwerke sind wieder da
bool UnmountDrives(HWND owner)
{
    wstring err;
    if (UnmountBeforeStop([owner](const wstring& why) { return !g_quiet && AskLose(owner, why) == IDYES; }, err)) return true;
    if (!g_quiet) Box(owner, err + L"\n\n" + Tr(L"Der Vorgang wurde abgebrochen.", L"The operation was cancelled."), MB_OK | MB_ICONWARNING);
    return false;
}

bool ServiceExists()
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE s = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
    if (s) CloseServiceHandle(s);
    CloseServiceHandle(scm);
    return s != nullptr;
}

// Dienst anhalten (er haengt die Laufwerke aus und speichert die Images). Solange er Fortschritt meldet, bis zu
// einer Stunde, sonst eine Minute. true = er ist beendet oder nicht eingerichtet; wasRunning = er lief vorher.
bool StopService(bool* wasRunning = nullptr)
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE s = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
    bool stopped = !s && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST;
    if (s) {
        SERVICE_STATUS ss{};
        if (wasRunning) *wasRunning = QueryServiceStatus(s, &ss) && ss.dwCurrentState != SERVICE_STOPPED;
        bool asked = false;
        DWORD state = 0, check = 0;
        unsigned long long end = GetTickCount64() + 60 * 60000, quietEnd = GetTickCount64() + 60000;
        for (;;) {
            if (!asked) asked = ControlService(s, SERVICE_CONTROL_STOP, &ss) != FALSE;   // beim Starten nimmt er noch nichts an
            if (!QueryServiceStatus(s, &ss)) break;
            if (ss.dwCurrentState == SERVICE_STOPPED) { stopped = true; break; }
            const unsigned long long now = GetTickCount64();
            if (ss.dwCurrentState != state || ss.dwCheckPoint != check) {
                state = ss.dwCurrentState;
                check = ss.dwCheckPoint;
                quietEnd = now + 60000;
            }
            if (now >= end || now >= quietEnd) break;
            Sleep(250);
        }
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    return stopped;
}

// Dienst nach einer gescheiterten Aktualisierung wieder starten (ohne darauf zu warten)
void StartServiceAgain()
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    SC_HANDLE s = scm ? OpenServiceW(scm, kServiceName, SERVICE_START) : nullptr;
    if (s) {
        StartServiceW(s, 0, nullptr);
        CloseServiceHandle(s);
    }
    if (scm) CloseServiceHandle(scm);
}

// Frist fuer "RamDiskBoxSvc install/uninstall"; das Programm begrenzt seine Wartezeiten selbst
constexpr DWORD kSvcToolMs = 150 * 60000;

// Befehl ausfuehren und Ausgabe (UTF-8 oder Konsole) einsammeln; Rueckgabe Exitcode oder -1. timeoutMs gilt fuer
// Ausgabe und Programm zusammen; danach laeuft es weiter (es speichert vielleicht noch), out nennt den Grund.
int RunCapture(const wstring& cmdLine, wstring& out, DWORD timeoutMs)
{
    SECURITY_ATTRIBUTES sa{ sizeof sa, nullptr, TRUE };
    HANDLE rd = nullptr, wr = nullptr;
    out.clear();
    if (!CreatePipe(&rd, &wr, &sa, 0)) { out = Win32Message(GetLastError()); return -1; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{ sizeof si };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    wstring cmd = cmdLine;
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    DWORD err = GetLastError();
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); out = Win32Message(err); return -1; }
    std::string bytes;
    const unsigned long long end = GetTickCount64() + timeoutMs;
    bool ended = false, timeout = false;
    for (;;) {   // nie blockierend lesen: Ein weiterer Prozess kann die Ausgabe geerbt haben und offen halten
        char buf[4096];
        DWORD avail = 0, n = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
            if (ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &n, nullptr) && n) { bytes.append(buf, n); continue; }
        }
        if (ended) break;
        if (GetTickCount64() >= end) { timeout = true; break; }
        ended = WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0;   // danach noch einmal lesen, was uebrig ist
    }
    CloseHandle(rd);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    int wl = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    out.assign(wl, L'\0');
    if (wl) MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), out.data(), wl);
    out = Trim(out);
    if (timeout) {
        out += wstring(out.empty() ? L"" : L"\n") + Tr(L"Keine Antwort innerhalb der Frist.", L"No answer within the time limit.");
        return -1;
    }
    return (int)code;
}

// ----------------------------------------------------------------------- Dateien

// Programmdatei schreiben (ueber .new und Umbenennen). Ist die alte Datei in Benutzung (z. B. eine
// Oberflaeche in einer anderen Sitzung), wird sie beiseite umbenannt; Windows erlaubt das bei laufenden EXEs.
bool WriteProgram(const void* data, DWORD size, const wstring& target, DWORD& err)
{
    wstring tmp = target + L".new";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { err = GetLastError(); return false; }
    DWORD wr = 0;
    bool ok = WriteFile(h, data, size, &wr, nullptr) && wr == size && FlushFileBuffers(h);
    err = ok ? 0 : GetLastError();
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); if (!err) err = ERROR_WRITE_FAULT; return false; }
    if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    err = GetLastError();
    wstring old = TrF(L"%s.old-%llu", L"%s.old-%llu", target.c_str(), GetTickCount64());
    if (Exists(target) && MoveFileExW(target.c_str(), old.c_str(), 0)) {
        if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) {
            if (!DeleteFileW(old.c_str())) MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            return true;
        }
        err = GetLastError();
        MoveFileExW(old.c_str(), target.c_str(), 0);
    }
    DeleteFileW(tmp.c_str());
    return false;
}

bool ExtractFile(int id, const wstring& target, DWORD& size, DWORD& err)
{
    HRSRC r = FindResourceW(g_inst, MAKEINTRESOURCEW(id), RT_RCDATA);
    HGLOBAL g = r ? LoadResource(g_inst, r) : nullptr;
    const void* data = g ? LockResource(g) : nullptr;
    size = r ? SizeofResource(g_inst, r) : 0;
    if (!data || !size) { err = ERROR_RESOURCE_DATA_NOT_FOUND; return false; }
    return WriteProgram(data, size, target, err);
}

// Steht hier schon RamDiskBox? Nur dann gehoert der Ordner uns.
bool HasProgram(const wstring& dir) { return Exists(Join(dir, kGuiExe)) && Exists(Join(dir, kSvcExe)); }

// Reste frueherer Aktualisierungen entfernen: nur <eigenes Programm>.old-<Ziffern>, wie WriteProgram sie anlegt
void CleanOldFiles(const wstring& dir)
{
    if (!HasProgram(dir)) return;
    for (const wchar_t* name : { kGuiExe, kSvcExe, L"rdbctl.exe", kUninstName }) {
        const wstring prefix = wstring(name) + L".old-";
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW(Join(dir, prefix + L"*").c_str(), &fd);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            const wstring n = fd.cFileName;   // der Treffer kann auch ueber den 8.3-Namen zustande kommen
            if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || n.size() <= prefix.size() ||
                _wcsnicmp(n.c_str(), prefix.c_str(), prefix.size()) != 0 ||
                n.find_first_not_of(L"0123456789", prefix.size()) != wstring::npos) continue;
            DeleteFileW(Join(dir, n).c_str());
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
}

bool DeleteTree(const wstring& dir)
{
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(Join(dir, L"*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            wstring p = Join(dir, fd.cFileName);
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) DeleteTree(p);
            else {
                SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(p.c_str());   // Verknuepfung, nicht folgen
                else DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    return RemoveDirectoryW(dir.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

// ----------------------------------------------------------------------- Verknuepfungen, Autostart

wstring LinkPath(bool allUsers, bool desktop)
{
    REFKNOWNFOLDERID id = desktop ? (allUsers ? FOLDERID_PublicDesktop : FOLDERID_Desktop)
                                  : (allUsers ? FOLDERID_CommonPrograms : FOLDERID_Programs);
    wstring dir = KnownFolder(id);
    return dir.empty() ? wstring() : Join(dir, kLinkName);
}

bool MakeShortcut(const wstring& lnk, const wstring& target, const wstring& workDir)
{
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return false;
    sl->SetPath(target.c_str());
    sl->SetWorkingDirectory(workDir.c_str());
    sl->SetIconLocation(target.c_str(), 0);
    sl->SetDescription(Tr(L"RAM-Laufwerke verwalten", L"Manage RAM drives"));
    IPersistFile* pf = nullptr;
    HRESULT hr = sl->QueryInterface(IID_PPV_ARGS(&pf));
    if (SUCCEEDED(hr)) { hr = pf->Save(lnk.c_str(), TRUE); pf->Release(); }
    sl->Release();
    return SUCCEEDED(hr);
}

wstring ShortcutTarget(const wstring& lnk)
{
    wstring r;
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return r;
    IPersistFile* pf = nullptr;
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) {
        wchar_t path[MAX_PATH];
        if (SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ)) && SUCCEEDED(sl->GetPath(path, MAX_PATH, nullptr, SLGP_RAWPATH))) r = path;
        pf->Release();
    }
    sl->Release();
    return r;
}

void ApplyShortcut(bool want, const wstring& lnk, const wstring& exe, const wstring& dir)
{
    if (lnk.empty()) return;
    if (want) MakeShortcut(lnk, exe, dir);
    else if (Exists(lnk) && SamePath(ShortcutTarget(lnk), exe)) DeleteFileW(lnk.c_str());
}

wstring RunValue()
{
    wchar_t buf[2048];
    DWORD sz = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) return L"";
    return buf;
}

// Autostart der Oberflaeche (wie die Einstellung im Programm, HKCU des angemeldeten Benutzers)
void SetAutostart(const wstring& exe, bool on)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        wstring v = L"\"" + exe + L"\" /tray";
        RegSetValueExW(k, kAppName, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else if (Lower(RunValue()).find(Lower(exe)) != wstring::npos) {
        RegDeleteValueW(k, kAppName);   // nur unseren eigenen Eintrag
    }
    RegCloseKey(k);
}

// ----------------------------------------------------------------------- Registrierung

void RegStr(HKEY k, const wchar_t* name, const wstring& v)
{
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}
void RegDw(HKEY k, const wchar_t* name, DWORD v) { RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof v); }
wstring RegGetStr(HKEY k, const wchar_t* name)
{
    wchar_t buf[1024];
    DWORD size = sizeof buf;
    return RegGetValueW(k, nullptr, name, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS ? buf : L"";
}
DWORD RegGetDw(HKEY k, const wchar_t* name, DWORD def)
{
    DWORD v = 0, size = sizeof v;
    return RegGetValueW(k, nullptr, name, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : def;
}

Installed FindInstalled()
{
    Installed r;
    for (int all = 1; all >= 0 && !r.found; --all) {
        HKEY k;
        if (RegOpenKeyExW(all ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, kUninstKey, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k)) continue;
        r.dir = RegGetStr(k, L"InstallLocation");
        r.version = RegGetStr(k, L"DisplayVersion");
        r.startMenu = RegGetDw(k, L"StartMenuShortcut", 1) != 0;
        r.desktop = RegGetDw(k, L"DesktopShortcut", 0) != 0;
        RegCloseKey(k);
        r.found = !r.dir.empty();
        r.allUsers = all != 0;
    }
    return r;
}

// Legt RamDiskBox etwas mit diesem Namen in seinem Ordner an? Auch Reste einer Aktualisierung (.new, .old-...)
bool OwnName(const wstring& name)
{
    const wstring n = name.substr(0, std::min(name.rfind(L".old-"), name.rfind(L".new")));
    for (auto& f : kFiles) if (SamePath(n, f.name)) return true;
    for (auto f : kUserDataFiles) if (SamePath(n, f)) return true;
    return SamePath(n, kUninstName) || SamePath(n, kMachineMarker) || SamePath(n, L"Images");
}

// Zielordner fuer die Installation. RamDiskBox bekommt ihn fuer sich allein, denn bei "alle Benutzer" aendert das Setup
// seine Rechte: Es bleibt bei dem Ordner der eingetragenen Installation, dem Standardordner, einem neuen oder leeren und
// einem, in dem nur RamDiskBox liegt (auch bloss dessen Daten). Bei fremdem Inhalt kommt ein eigener Unterordner dazu.
wstring OwnDir(const wstring& dir, bool allUsers)
{
    const Installed inst = FindInstalled();
    if ((inst.found && SamePath(inst.dir, dir)) || SamePath(dir, DefaultDir(allUsers))) return dir;
    bool any = false, foreign = false;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(Join(dir, L"*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            any = true;
            foreign |= !OwnName(fd.cFileName);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    const bool known = HasProgram(dir) || Exists(Join(dir, kConfigFile)) || SamePath(dir.substr(dir.find_last_of(L'\\') + 1), kAppName);
    if (!any || (known && !foreign) || (HasProgram(dir) && !allUsers)) return dir;
    return OwnDir(Join(dir, kAppName), allUsers);
}

LSTATUS Register(const Options& o, DWORD sizeKb)
{
    HKEY k;
    LSTATUS s = RegCreateKeyExW(o.allUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, kUninstKey, 0, nullptr, 0,
                                KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &k, nullptr);
    if (s != ERROR_SUCCESS) return s;
    wstring un = L"\"" + Join(o.dir, kUninstName) + L"\" /uninstall";
    SYSTEMTIME t;
    GetLocalTime(&t);
    RegStr(k, L"DisplayName", kAppName);
    RegStr(k, L"DisplayVersion", RDB_VERSION_W);
    RegStr(k, L"Publisher", kPublisher);
    RegStr(k, L"DisplayIcon", Join(o.dir, kGuiExe) + L",0");
    RegStr(k, L"InstallLocation", o.dir);
    RegStr(k, L"UninstallString", un);
    RegStr(k, L"QuietUninstallString", un + L" /quiet");
    RegStr(k, L"InstallDate", TrF(L"%04u%02u%02u", L"%04u%02u%02u", t.wYear, t.wMonth, t.wDay));
    RegStr(k, L"Comments", Tr(L"RAM-Laufwerke für Windows (benötigt WinFsp)", L"RAM drives for Windows (requires WinFsp)"));
    RegDw(k, L"NoModify", 1);
    RegDw(k, L"NoRepair", 1);
    RegDw(k, L"EstimatedSize", sizeKb);
    RegDw(k, L"StartMenuShortcut", o.startMenu);
    RegDw(k, L"DesktopShortcut", o.desktop);
    RegCloseKey(k);
    return ERROR_SUCCESS;
}

// ----------------------------------------------------------------------- Installieren

int Fail(HWND owner, const wstring& what, DWORD err)
{
    if (!g_quiet)
        Box(owner, TrF(L"Die Installation ist fehlgeschlagen:\n%s\n\n%s", L"Installation failed:\n%s\n\n%s", what.c_str(), Win32Message(err).c_str()),
            MB_OK | MB_ICONERROR);
    return EXIT_FAILED;
}

// Die eigentliche Arbeit; bei "alle Benutzer" im erhoehten Prozess
int DoInstall(const Options& o, HWND owner)
{
    if (g_self.empty() && !ReadSelf()) return Fail(owner, SelfPath(), GetLastError());
    struct Restart {
        bool on = false;
        ~Restart() { if (on) StartServiceAgain(); }
    } restart;   // scheitert es unterwegs, laeuft der Dienst danach wieder
    if (o.allUsers) {   // Aktualisierung: Dienst gibt Laufwerke und Programmdatei frei
        if (!UnmountDrives(owner)) return EXIT_CANCELLED;
        if (!StopService(&restart.on)) {
            if (!g_quiet)
                Box(owner, Tr(L"Der RamDiskBox-Dienst ließ sich nicht beenden, vielleicht speichert er noch ein großes Image. "
                              L"Es wurde nichts installiert. Bitte später noch einmal versuchen.",
                              L"The RamDiskBox service could not be stopped, it may still be saving a large image. "
                              L"Nothing was installed. Please try again later."), MB_OK | MB_ICONERROR);
            return EXIT_FAILED;
        }
    }
    int r = SHCreateDirectoryExW(nullptr, o.dir.c_str(), nullptr);
    if (r != ERROR_SUCCESS && r != ERROR_ALREADY_EXISTS && r != ERROR_FILE_EXISTS) return Fail(owner, o.dir, r);
    // Der Dienst laeuft als SYSTEM aus diesem Ordner: Benutzer duerfen ihn nicht veraendern koennen
    // (wichtig bei einem eigenen Zielordner ausserhalb von "Programme").
    if (o.allUsers && !ProtectDir(o.dir)) return Fail(owner, o.dir, GetLastError() ? GetLastError() : ERROR_ACCESS_DENIED);
    CleanOldFiles(o.dir);
    DWORD total = 0;
    for (auto& f : kFiles) {
        DWORD size = 0, err = 0;
        wstring target = Join(o.dir, f.name);
        if (!ExtractFile(f.id, target, size, err)) return Fail(owner, target, err);
        total += size;
    }
    wstring un = Join(o.dir, kUninstName);
    DWORD err = 0;
    if (!SamePath(SelfPath(), un) && !WriteProgram(g_self.data(), (DWORD)g_self.size(), un, err)) return Fail(owner, un, err);
    total += (DWORD)g_self.size();

    bool serviceOk = true;
    wstring marker = Join(o.dir, kMachineMarker);
    if (o.allUsers) {
        HANDLE h = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return Fail(owner, marker, GetLastError());
        const char txt[] = "RamDiskBox: Installation fuer alle Benutzer. Daten in %ProgramData%\\RamDiskBox,\r\n"
                           "Einstellungen der Oberflaeche in %APPDATA%\\RamDiskBox. Nicht loeschen.\r\n";
        DWORD w;
        WriteFile(h, txt, (DWORD)strlen(txt), &w, nullptr);
        CloseHandle(h);
        wstring data = MachineDataDir();
        CreateDirectoryW(data.c_str(), nullptr);
        if (!ProtectDir(data)) return Fail(owner, data, GetLastError() ? GetLastError() : ERROR_ACCESS_DENIED);
        CreateDirectoryW(Join(data, L"Images").c_str(), nullptr);
        // Dienst einrichten bzw. auf diesen Ordner umstellen und starten
        restart.on = false;
        wstring out;
        int code = RunCapture(L"\"" + Join(o.dir, kSvcExe) + L"\" install", out, kSvcToolMs);
        if (code != 0) {   // Eintrag unter "Apps" trotzdem anlegen, damit sich alles wieder entfernen laesst
            serviceOk = false;
            if (!g_quiet)
                Box(owner, TrF(L"Die Programme sind installiert, der Windows-Dienst läuft aber nicht (Code %d).\n\n%s",
                               L"The programs are installed, but the Windows service is not running (code %d).\n\n%s", code, out.c_str()),
                    MB_OK | MB_ICONERROR);
        }
    } else {
        DeleteFileW(marker.c_str());
    }
    wstring exe = Join(o.dir, kGuiExe);
    ApplyShortcut(o.startMenu, LinkPath(o.allUsers, false), exe, o.dir);
    ApplyShortcut(o.desktop, LinkPath(o.allUsers, true), exe, o.dir);
    LSTATUS s = Register(o, total / 1024);
    if (s != ERROR_SUCCESS) return Fail(owner, wstring(o.allUsers ? L"HKLM\\" : L"HKCU\\") + kUninstKey, s);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return serviceOk ? EXIT_OK : EXIT_FAILED;
}

// Startet diese EXE (oder eine Kopie) und wartet auf ihr Ende (Fenster bleibt bedienbar gezeichnet) oder, wenn
// angegeben, auf das Zeichen done; Ergebnis ist der Exitcode bzw. 0. -1 = nicht gestartet (z. B. UAC abgelehnt)
int RunSelf(const wstring& exe, const wstring& args, bool elevate, HANDLE done, HWND owner)
{
    SHELLEXECUTEINFOW sei{ sizeof sei };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.hwnd = owner;
    sei.lpVerb = elevate ? L"runas" : nullptr;
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) return -1;
    HANDLE hs[2] = { sei.hProcess, done };
    const DWORD n = done ? 2 : 1;
    while (MsgWaitForMultipleObjects(n, hs, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + n) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    DWORD code = 0;
    if (!done || WaitForSingleObject(done, 0) != WAIT_OBJECT_0) GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    return (int)code;
}

int InstallWithElevation(HWND owner, const Options& o)
{
    if (!o.allUsers || IsElevated()) return DoInstall(o, owner);
    wstring args = L"/elevated /dir=\"" + o.dir + L"\" /startmenu=" + (o.startMenu ? L"1" : L"0") +
                   L" /desktop=" + (o.desktop ? L"1" : L"0") + L" /lang=" + LangCode(CurrentLanguage());
    if (g_quiet) args += L" /quiet";
    wstring exe = SelfPath(), copy;
    if (!Exists(exe)) {   // lag auf einem RAM-Laufwerk der eben beendeten portablen Instanz
        copy = exe = LocalTemp(L"RamDiskBox-Setup-" + std::to_wstring(GetCurrentProcessId()) + L".exe");
        DWORD err = ERROR_FILE_NOT_FOUND;
        if (g_self.empty() || !WriteProgram(g_self.data(), (DWORD)g_self.size(), copy, err)) return Fail(owner, copy, err);
    }
    int r = RunSelf(exe, args, true, nullptr, owner);
    if (!copy.empty()) DeleteFileW(copy.c_str());
    if (r == -1) return EXIT_CANCELLED;
    if ((r < 0 || r > EXIT_NOWINFSP) && !g_quiet)   // abgestuerzt oder von aussen beendet
        Box(owner, TrF(L"Die Installation wurde unerwartet beendet (Code 0x%08X).", L"The installation ended unexpectedly (code 0x%08X).", r), MB_OK | MB_ICONERROR);
    return r;
}

// Vorpruefungen ohne Rechte (Rueckfragen hier, nicht im erhoehten Prozess). false = nicht installieren.
bool Prepare(const Options& o, HWND owner, int& exitCode)
{
    exitCode = EXIT_CANCELLED;
    if (!WinFspInstalled()) {
        exitCode = EXIT_NOWINFSP;
        if (!g_quiet && Box(owner, Tr(L"WinFsp ist nicht installiert.\n\nRamDiskBox braucht WinFsp (kostenlos, Open Source) als Dateisystem-Treiber. "
                                      L"Bitte zuerst WinFsp installieren und danach dieses Setup erneut ausführen.\n\nDie WinFsp-Downloadseite jetzt öffnen?",
                                      L"WinFsp is not installed.\n\nRamDiskBox needs WinFsp (free, open source) as file system driver. "
                                      L"Please install WinFsp first, then run this setup again.\n\nOpen the WinFsp download page now?"),
                           MB_YESNO | MB_ICONWARNING) == IDYES)
            OpenUrl(L"https://winfsp.dev/rel/");
        return false;
    }
    Installed inst = FindInstalled();
    if (inst.found && inst.allUsers != o.allUsers) {
        if (!g_quiet)
            Box(owner, TrF(L"RamDiskBox ist bereits %s installiert (%s).\n\nBitte dieselbe Installationsart wählen oder die vorhandene Installation zuerst entfernen.",
                           L"RamDiskBox is already installed %s (%s).\n\nPlease choose the same installation type or remove the existing installation first.",
                           inst.allUsers ? Tr(L"für alle Benutzer", L"for all users") : Tr(L"nur für einen Benutzer", L"for a single user"),
                           inst.dir.c_str()), MB_OK | MB_ICONWARNING);
        return false;
    }
    if (!o.allUsers && ServiceExists()) {
        if (!g_quiet)
            Box(owner, Tr(L"RamDiskBox ist auf diesem PC bereits als Windows-Dienst eingerichtet. Eine zusätzliche Installation nur für dich würde damit kollidieren.\n\n"
                          L"Bitte „Für alle Benutzer“ wählen oder den Dienst zuerst entfernen.",
                          L"RamDiskBox is already set up as a Windows service on this PC. An additional installation just for you would conflict with it.\n\n"
                          L"Please choose \"For all users\" or remove the service first."), MB_OK | MB_ICONWARNING);
        return false;
    }
    HostInfo h = QueryHost();
    if (h.silent) {
        if (!g_quiet && Box(owner, Tr(L"RamDiskBox läuft, gibt aber gerade keine Auskunft über seine Laufwerke. Für die Installation wird es beendet: "
                                      L"Die RAM-Laufwerke werden ausgehängt, Images wie eingestellt gespeichert. "
                                      L"Inhalte ohne Image-Datei gehen verloren.\n\nFortfahren?",
                                      L"RamDiskBox is running, but currently gives no information about its drives. It is stopped for the installation: "
                                      L"the RAM drives are unmounted, images are saved as configured. "
                                      L"Contents without an image file are lost.\n\nContinue?"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return false;
    } else if (h.running && !h.service) {
        if (!g_quiet && Box(owner, TrF(L"Es läuft bereits ein RamDiskBox-Hintergrundprozess ohne Dienst (Version %s, %d Laufwerk(e) eingehängt).\n\n"
                                       L"Er wird für die Installation beendet: Die RAM-Laufwerke werden ausgehängt, Images wie eingestellt gespeichert. "
                                       L"Inhalte ohne Image-Datei gehen verloren.\n\nFortfahren?",
                                       L"A RamDiskBox background process without service is already running (version %s, %d drive(s) mounted).\n\n"
                                       L"It is stopped for the installation: the RAM drives are unmounted, images are saved as configured. "
                                       L"Contents without an image file are lost.\n\nContinue?",
                                       h.version.c_str(), h.mounted), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return false;
    } else if (h.running && h.service && o.allUsers && h.mounted > 0) {
        if (!g_quiet && Box(owner, TrF(L"Der RamDiskBox-Dienst läuft mit %d eingehängten Laufwerk(en). Für die Aktualisierung wird er kurz beendet: "
                                       L"Die Laufwerke werden ausgehängt (Images wie eingestellt gespeichert) und danach wieder eingehängt. "
                                       L"Inhalte ohne Image-Datei gehen dabei verloren.\n\nFortfahren?",
                                       L"The RamDiskBox service is running with %d mounted drive(s). It is stopped briefly for the update: "
                                       L"the drives are unmounted (images saved as configured) and mounted again afterwards. "
                                       L"Contents without an image file are lost.\n\nContinue?", h.mounted), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return false;
    }
    if ((h.running && !h.service) || (h.silent && !ServiceExists())) {
        g_guiWasRunning |= CloseGuis(L"");
        wstring err;
        if (!QuitPortable(owner, err)) {
            if (!g_quiet) Box(owner, TrF(L"Der laufende Hintergrundprozess ließ sich nicht beenden.\n\n%s", L"The running background process could not be stopped.\n\n%s",
                                         err.c_str()), MB_OK | MB_ICONERROR);
            exitCode = EXIT_FAILED;
            return false;
        }
    }
    g_guiWasRunning |= CloseGuis(o.dir);
    if (!o.allUsers && !WaitNotRunning(o.dir, owner)) return false;
    exitCode = EXIT_OK;
    return true;
}

void Finish(const Options& o)
{
    wstring exe = Join(o.dir, kGuiExe);
    SetAutostart(exe, o.autostart);   // HKCU des angemeldeten (nicht erhoehten) Benutzers
    if (!g_quiet)
        Box(nullptr, TrF(L"RamDiskBox %s ist installiert.", L"RamDiskBox %s has been installed.", RDB_VERSION_W) + L"\n\n" +
                     (o.allUsers ? Tr(L"Der Windows-Dienst läuft. RAM-Laufwerke legst du in der Oberfläche an (Startmenü: RamDiskBox).",
                                      L"The Windows service is running. Create RAM drives in the user interface (Start menu: RamDiskBox).")
                                 : Tr(L"RAM-Laufwerke legst du in der Oberfläche an (Startmenü: RamDiskBox). Sie gibt es, solange du angemeldet bist.",
                                      L"Create RAM drives in the user interface (Start menu: RamDiskBox). They exist while you are signed in.")),
            MB_OK | MB_ICONINFORMATION);
    // Eine vorher laufende Oberflaeche wieder oeffnen, ausser es wurde ausdruecklich /launch=0 verlangt
    if (o.launch || (g_guiWasRunning && !o.launchSet)) ShellExecuteW(nullptr, nullptr, exe.c_str(), nullptr, o.dir.c_str(), SW_SHOWNORMAL);
}

// ----------------------------------------------------------------------- Dialog

wstring ItemText(HWND h, int id)
{
    HWND c = GetDlgItem(h, id);
    int n = GetWindowTextLengthW(c);
    std::vector<wchar_t> b(n + 1);
    GetWindowTextW(c, b.data(), n + 1);
    return b.data();
}

bool Checked(HWND h, int id) { return IsDlgButtonChecked(h, id) == BST_CHECKED; }
void Check(HWND h, int id, bool on) { CheckDlgButton(h, id, on ? BST_CHECKED : BST_UNCHECKED); }

void UpdateShield(HWND h) { SendDlgItemMessageW(h, IDOK, BCM_SETSHIELD, 0, Checked(h, IDC_ALLUSERS) && !IsElevated()); }

void UpdateStatus(HWND h)
{
    SetDlgItemTextW(h, IDC_STATUS, WinFspInstalled() ? Tr(L"WinFsp ist installiert.", L"WinFsp is installed.")
                                                     : Tr(L"WinFsp fehlt noch (Dateisystem-Treiber, kostenlos).", L"WinFsp is missing (file system driver, free)."));
}

void Browse(HWND h)
{
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    DWORD f = 0;
    d->GetOptions(&f);
    d->SetOptions(f | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    d->SetTitle(Tr(L"Zielordner wählen", L"Choose destination folder"));
    wstring cur = ItemText(h, IDC_DIR);
    while (!cur.empty() && !Exists(cur)) cur = ParentDir(cur);
    IShellItem* start = nullptr;
    if (!cur.empty() && SUCCEEDED(SHCreateItemFromParsingName(cur.c_str(), nullptr, IID_PPV_ARGS(&start)))) {
        d->SetFolder(start);
        start->Release();
    }
    IShellItem* res = nullptr;
    if (SUCCEEDED(d->Show(h)) && SUCCEEDED(d->GetResult(&res))) {
        PWSTR p = nullptr;
        if (SUCCEEDED(res->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
            wstring dir = p;
            CoTaskMemFree(p);
            wstring leaf = dir.substr(dir.find_last_of(L'\\') + 1);   // eigenen Unterordner anhaengen
            if (!SamePath(leaf, kAppName) && !Exists(Join(dir, kGuiExe))) dir = Join(dir, kAppName);
            SetDlgItemTextW(h, IDC_DIR, dir.c_str());
        }
        res->Release();
    }
    d->Release();
}

void EnableControls(HWND h, bool on)
{
    for (int id : { IDC_ALLUSERS, IDC_JUSTME, IDC_DIR, IDC_BROWSE, IDC_STARTMENU, IDC_DESKTOP, IDC_AUTOSTART, IDC_LAUNCH, IDOK, IDCANCEL })
        EnableWindow(GetDlgItem(h, id), on);
}

void OnInstall(HWND h)
{
    Options& o = *g_opt;
    o.dir = ItemText(h, IDC_DIR);
    if (!NormalizeDir(o.dir)) {
        Box(h, Tr(L"Bitte einen vollständigen Ordnerpfad angeben, z. B. C:\\Programme\\RamDiskBox.",
                  L"Please enter a full folder path, e.g. C:\\Program Files\\RamDiskBox."), MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(h, IDC_DIR));
        return;
    }
    o.allUsers = Checked(h, IDC_ALLUSERS);
    o.dir = OwnDir(o.dir, o.allUsers);
    SetDlgItemTextW(h, IDC_DIR, o.dir.c_str());
    o.startMenu = Checked(h, IDC_STARTMENU);
    o.desktop = Checked(h, IDC_DESKTOP);
    o.autostart = Checked(h, IDC_AUTOSTART);
    o.launch = Checked(h, IDC_LAUNCH);
    int code;
    if (!Prepare(o, h, code)) { UpdateStatus(h); return; }
    EnableControls(h, false);
    SetDlgItemTextW(h, IDC_STATUS, Tr(L"Wird installiert …", L"Installing …"));
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    int r = InstallWithElevation(h, o);
    SetCursor(old);
    if (r == EXIT_OK) { EndDialog(h, EXIT_OK); return; }
    EnableControls(h, true);
    UpdateStatus(h);
    SetForegroundWindow(h);
}

INT_PTR CALLBACK SetupProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    INT_PTR themed;
    if (ThemeDialogMessage(h, m, wp, lp, &themed)) return themed;
    switch (m) {
    case WM_INITDIALOG: {
        Options& o = *g_opt;
        Installed inst = FindInstalled();
        SetWindowTextW(h, Title().c_str());
        HICON big = nullptr, smallIcon = nullptr;
        LoadIconWithScaleDown(g_inst, MAKEINTRESOURCEW(IDI_APP), GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), &big);
        LoadIconWithScaleDown(g_inst, MAKEINTRESOURCEW(IDI_APP), GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), &smallIcon);
        SendMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)big);
        SendMessageW(h, WM_SETICON, ICON_SMALL, (LPARAM)smallIcon);
        RECT rc;
        GetClientRect(GetDlgItem(h, IDC_LOGO), &rc);
        HICON logo = nullptr;
        if (SUCCEEDED(LoadIconWithScaleDown(g_inst, MAKEINTRESOURCEW(IDI_APP), rc.right, rc.bottom, &logo)))
            SendDlgItemMessageW(h, IDC_LOGO, STM_SETICON, (WPARAM)logo, 0);
        {   // Ueberschrift fett
            LOGFONTW lf{};
            GetObjectW((HFONT)SendMessageW(h, WM_GETFONT, 0, 0), sizeof lf, &lf);
            lf.lfWeight = FW_BOLD;
            SendDlgItemMessageW(h, IDC_TITLE, WM_SETFONT, (WPARAM)CreateFontIndirectW(&lf), FALSE);
        }
        bool update = inst.found;
        SetDlgItemTextW(h, IDC_TITLE, (update ? TrF(L"RamDiskBox auf Version %s aktualisieren", L"Update RamDiskBox to version %s", RDB_VERSION_W)
                                              : TrF(L"RamDiskBox %s installieren", L"Install RamDiskBox %s", RDB_VERSION_W)).c_str());
        wstring intro = Tr(L"RAM-Laufwerke für Windows: Ein Teil des Arbeitsspeichers wird zu einem sehr schnellen Laufwerk, dessen Inhalt in einer Image-Datei gesichert werden kann.",
                           L"RAM drives for Windows: part of the memory becomes a very fast drive whose contents can be kept in an image file.");
        if (update) intro = TrF(L"Installiert ist Version %s in %s. Laufwerke und Einstellungen bleiben erhalten.",
                                L"Version %s is installed in %s. Drives and settings are kept.", inst.version.c_str(), inst.dir.c_str());
        SetDlgItemTextW(h, IDC_INTRO, intro.c_str());
        SetDlgItemTextW(h, IDC_G_TYPE, Tr(L"Installationsart", L"Installation type"));
        SetDlgItemTextW(h, IDC_ALLUSERS, Tr(L"Für alle Benutzer, mit Windows-Dienst (empfohlen)", L"For all users, with Windows service (recommended)"));
        SetDlgItemTextW(h, IDC_ALLUSERS_HINT, Tr(L"Laufwerke stehen schon vor der Anmeldung bereit und werden beim Herunterfahren gesichert. Braucht Administratorrechte.",
                                                 L"Drives are available before sign-in and saved at shutdown. Requires administrator rights."));
        SetDlgItemTextW(h, IDC_JUSTME, Tr(L"Nur für mich, ohne Dienst", L"Just for me, without service"));
        SetDlgItemTextW(h, IDC_JUSTME_HINT, Tr(L"Laufwerke gibt es, solange du angemeldet bist. Keine Administratorrechte nötig.",
                                               L"Drives exist while you are signed in. No administrator rights required."));
        SetDlgItemTextW(h, IDC_L_DIR, Tr(L"Zielordner:", L"Destination folder:"));
        SetDlgItemTextW(h, IDC_STARTMENU, Tr(L"Verknüpfung im Startmenü", L"Start menu shortcut"));
        SetDlgItemTextW(h, IDC_DESKTOP, Tr(L"Verknüpfung auf dem Desktop", L"Desktop shortcut"));
        SetDlgItemTextW(h, IDC_AUTOSTART, Tr(L"Oberfläche mit Windows starten (im Infobereich)", L"Start the user interface with Windows (notification area)"));
        SetDlgItemTextW(h, IDC_LAUNCH, Tr(L"RamDiskBox nach der Installation öffnen", L"Open RamDiskBox after installation"));
        SetDlgItemTextW(h, IDOK, update ? Tr(L"Aktualisieren", L"Update") : Tr(L"Installieren", L"Install"));
        SetDlgItemTextW(h, IDCANCEL, Tr(L"Abbrechen", L"Cancel"));
        if (o.dir.empty() && inst.found) {   // Aktualisierung: bisherigen Ort und Auswahl uebernehmen
            o.dir = inst.dir;
            o.allUsers = inst.allUsers;
            o.startMenu = inst.startMenu;
            o.desktop = inst.desktop;
        }
        if (!o.autostartSet) {   // Autostart vorbelegen: ohne Dienst noetig, damit die Laufwerke wiederkommen
            wstring run = RunValue();
            o.autostart = !o.allUsers || (inst.found && Lower(run).find(Lower(Join(inst.dir, kGuiExe))) != wstring::npos);
        }
        if (o.dir.empty()) o.dir = DefaultDir(o.allUsers);
        SetDlgItemTextW(h, IDC_DIR, o.dir.c_str());
        SHAutoComplete(GetDlgItem(h, IDC_DIR), SHACF_FILESYS_DIRS);
        Check(h, IDC_ALLUSERS, o.allUsers);
        Check(h, IDC_JUSTME, !o.allUsers);
        Check(h, IDC_STARTMENU, o.startMenu);
        Check(h, IDC_DESKTOP, o.desktop);
        Check(h, IDC_AUTOSTART, o.autostart);
        Check(h, IDC_LAUNCH, o.launch);
        if (inst.found) {   // Installationsart einer vorhandenen Installation nicht wechseln
            EnableWindow(GetDlgItem(h, inst.allUsers ? IDC_JUSTME : IDC_ALLUSERS), FALSE);
            ThemeEnableLabel(GetDlgItem(h, inst.allUsers ? IDC_JUSTME_HINT : IDC_ALLUSERS_HINT), false);
        }
        UpdateShield(h);
        UpdateStatus(h);
        SetForegroundWindow(h);
        SetFocus(GetDlgItem(h, IDOK));
        return FALSE;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) UpdateStatus(h);   // z. B. nachdem WinFsp installiert wurde
        break;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_ALLUSERS:
        case IDC_JUSTME: {
            bool all = Checked(h, IDC_ALLUSERS);   // Standardordner mitwechseln, eigenen Ordner lassen
            if (SamePath(ItemText(h, IDC_DIR), DefaultDir(!all))) SetDlgItemTextW(h, IDC_DIR, DefaultDir(all).c_str());
            Check(h, IDC_AUTOSTART, !all);
            UpdateShield(h);
            return TRUE;
        }
        case IDC_BROWSE: Browse(h); return TRUE;
        case IDOK: OnInstall(h); return TRUE;
        case IDCANCEL: EndDialog(h, EXIT_CANCELLED); return TRUE;
        }
        break;
    }
    return FALSE;
}

// ----------------------------------------------------------------------- Deinstallieren

void SelfDeleteTempCopy()
{
    wstring self = SelfPath();
    wstring name = self.substr(self.find_last_of(L'\\') + 1);
    if (_wcsnicmp(name.c_str(), kTempPrefix, wcslen(kTempPrefix)) != 0) return;
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    wstring cmd = TrF(L"\"%s\\cmd.exe\" /d /c ping -n 3 127.0.0.1 >nul & del /f /q \"%s\"", L"\"%s\\cmd.exe\" /d /c ping -n 3 127.0.0.1 >nul & del /f /q \"%s\"",
                      sys, self.c_str());
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (IsElevated()) MoveFileExW(self.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

// Zeichen von Schritt 2 an Schritt 1 (Prozess pid)
wstring DoneName(DWORD pid) { return L"Local\\RamDiskBox-Uninstall-" + std::to_wstring(pid); }

int Uninstall(Options& o)
{
    wstring self = SelfPath();
    if (o.dir.empty()) o.dir = ParentDir(self);
    if (!NormalizeDir(o.dir)) return EXIT_FAILED;
    o.allUsers = Exists(Join(o.dir, kMachineMarker));
    wstring exe = Join(o.dir, kGuiExe);

    if (!o.confirmed) {   // Schritt 1 (Uninstall.exe, ohne Rechte): fragen, dann aus einer Temp-Kopie weiter
        if (!g_quiet && Box(nullptr, TrF(L"RamDiskBox entfernen?\n\nEingehängte RAM-Laufwerke werden ausgehängt, Images wie eingestellt gespeichert. "
                                         L"Inhalte ohne Image-Datei gehen verloren.",
                                         L"Remove RamDiskBox?\n\nMounted RAM drives are unmounted, images are saved as configured. "
                                         L"Contents without an image file are lost."), MB_YESNO | MB_ICONQUESTION) != IDYES)
            return EXIT_CANCELLED;
        // Zeigen TEMP oder Programm-Caches noch auf ein RAM-Laufwerk? Das weiss die Oberflaeche.
        wstring out;
        const int redirects = Exists(exe) ? RunCapture(L"\"" + exe + L"\" /redirects", out, 15000) : 0;
        o.keepGui = redirects != 0;   // darin steht, was vorher eingestellt war
        if (!g_quiet && (redirects < 0 || redirects > 3)) {
            if (Box(nullptr, Tr(L"Es ließ sich nicht feststellen, ob TEMP/TMP oder der Cache von Programmen noch auf ein RAM-Laufwerk umgeleitet sind. "
                                L"Ohne RamDiskBox fehlte dieses Ziel; zurücksetzen lässt es sich in RamDiskBox unter „Extras“.\n\nTrotzdem jetzt entfernen?",
                                L"It could not be determined whether TEMP/TMP or program caches are still redirected to a RAM drive. "
                                L"Without RamDiskBox this target would be missing; it can be reset in RamDiskBox under \"Tools\".\n\nRemove it now anyway?"),
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
                return EXIT_CANCELLED;
        } else if (!g_quiet && redirects) {
            const bool temp = (redirects & 1) != 0, cache = (redirects & 2) != 0;
            if (Box(nullptr, TrF(L"%s noch auf ein RAM-Laufwerk umgeleitet. Ohne RamDiskBox fehlt dieses Ziel.\n\n"
                                 L"Bitte zuerst in RamDiskBox unter „Extras“ zurücksetzen. Trotzdem jetzt entfernen?",
                                 L"%s still redirected to a RAM drive. Without RamDiskBox this target is missing.\n\n"
                                 L"Please reset this in RamDiskBox under \"Tools\" first. Remove it now anyway?",
                                 temp && cache ? Tr(L"TEMP/TMP und der Cache von Programmen sind", L"TEMP/TMP and program caches are")
                                 : temp ? Tr(L"TEMP/TMP ist", L"TEMP/TMP is") : Tr(L"Der Cache von Programmen ist", L"The cache of some programs is")),
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
                return EXIT_CANCELLED;
        }
        wstring data = o.allUsers ? MachineDataDir() : o.dir;
        bool haveData = o.allUsers ? Exists(data) : (Exists(Join(o.dir, kConfigFile)) || Exists(Join(o.dir, L"Images")));
        if (!g_quiet && haveData)
            o.purge = Box(nullptr, TrF(L"Auch die Laufwerks-Einstellungen, das Protokoll und die Image-Dateien löschen?\n\n%s\n\n"
                                       L"Bei „Nein“ bleiben sie für eine spätere Installation erhalten.",
                                       L"Also delete the drive settings, the log and the image files?\n\n%s\n\n"
                                       L"With \"No\" they are kept for a later installation.", data.c_str()),
                          MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
        const wstring name = kTempPrefix + std::to_wstring(GetCurrentProcessId()) + L".exe";
        wstring copy = LocalTemp(name);
        if (!CopyFileW(self.c_str(), copy.c_str(), FALSE)) {
            wchar_t tmp[MAX_PATH];
            GetTempPathW(MAX_PATH, tmp);
            copy = Join(tmp, name);
            if (!CopyFileW(self.c_str(), copy.c_str(), FALSE)) {
                if (!g_quiet) Box(nullptr, copy + L"\n" + Win32Message(GetLastError()), MB_OK | MB_ICONERROR);
                return EXIT_FAILED;
            }
        }
        // Ob wirklich entfernt wird, entscheidet sich erst in Schritt 2 (Laufwerke speichern, Dienst beenden). Er gibt dann
        // dieses Zeichen und wartet auf das Ende von Schritt 1, dessen EXE im Programmordner liegt.
        SECURITY_ATTRIBUTES sa{ sizeof sa };
        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr);
        HANDLE done = CreateEventW(&sa, TRUE, FALSE, DoneName(GetCurrentProcessId()).c_str());
        const DWORD doneErr = GetLastError();
        LocalFree(sa.lpSecurityDescriptor);
        if (!done) {
            DeleteFileW(copy.c_str());
            if (!g_quiet) Box(nullptr, Win32Message(doneErr), MB_OK | MB_ICONERROR);
            return EXIT_FAILED;
        }
        CloseGuis(o.dir);
        wstring args = L"/uninstall /confirmed /dir=\"" + o.dir + L"\" /waitpid=" + std::to_wstring(GetCurrentProcessId()) +
                       L" /lang=" + LangCode(CurrentLanguage());
        if (g_quiet) args += L" /quiet";
        if (o.purge) {
            args += L" /purge";
            if (o.keepGui) args += L" /keepgui";
            else if (o.allUsers && Exists(UserGuiDir())) args += L" /delgui=\"" + UserGuiDir() + L"\"";
        }
        const int r = RunSelf(copy, args, o.allUsers && !IsElevated(), done, nullptr);
        CloseHandle(done);
        if (r == EXIT_OK) {
            SetAutostart(exe, false);   // Autostart des angemeldeten Benutzers
            return EXIT_OK;
        }
        if (r == -1) DeleteFileW(copy.c_str());
        ReopenGui();
        return r == -1 ? EXIT_CANCELLED : r;
    }

    // Schritt 2 (Temp-Kopie, bei "alle Benutzer" erhoeht)
    std::vector<wstring> failed;
    if (o.allUsers) {
        // Dienst beenden (haengt aus und speichert) und entfernen
        if (!UnmountDrives(nullptr)) { SelfDeleteTempCopy(); return EXIT_CANCELLED; }
        wstring out;
        int code = RunCapture(L"\"" + Join(o.dir, kSvcExe) + L"\" uninstall discard", out, kSvcToolMs);
        if (code != 0 && ServiceExists()) failed.push_back(TrF(L"Dienst %s: %s", L"Service %s: %s", kServiceName, out.c_str()));
    } else {
        HostInfo h = QueryHost();
        bool ours = h.running && !h.service && (h.exe.empty() ? !ProcessesIn(o.dir).empty() : InDir(h.exe, o.dir));
        wstring err;
        if (ours && !QuitPortable(nullptr, err)) {
            if (!g_quiet) Box(nullptr, TrF(L"Der laufende Hintergrundprozess ließ sich nicht beenden. Es wurde nichts entfernt.\n\n%s",
                                           L"The running background process could not be stopped. Nothing was removed.\n\n%s", err.c_str()), MB_OK | MB_ICONERROR);
            SelfDeleteTempCopy();
            return EXIT_FAILED;
        }
    }
    CloseGuis(o.dir);
    if (!WaitNotRunning(o.dir, nullptr, o.waitPid)) { SelfDeleteTempCopy(); return EXIT_CANCELLED; }
    if (o.waitPid) {   // ab hier wird entfernt: Schritt 1 darf enden, und Uninstall.exe wird frei
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, o.waitPid);
        if (HANDLE done = OpenEventW(EVENT_MODIFY_STATE, FALSE, DoneName(o.waitPid).c_str())) { SetEvent(done); CloseHandle(done); }
        if (p) { WaitForSingleObject(p, 15000); CloseHandle(p); }
    }
    auto remove = [&](const wstring& f) {
        if (!DeleteFileW(f.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND)
            failed.push_back(f);
    };
    CleanOldFiles(o.dir);   // solange die Programme noch zeigen, dass der Ordner uns gehoert
    for (auto& f : kFiles) remove(Join(o.dir, f.name));
    remove(Join(o.dir, kUninstName));
    remove(Join(o.dir, kMachineMarker));
    for (int all = 0; all < 2; ++all)
        for (int desk = 0; desk < 2; ++desk) {
            wstring lnk = LinkPath(all != 0, desk != 0);
            if (!lnk.empty() && Exists(lnk) && SamePath(ShortcutTarget(lnk), exe)) remove(lnk);
        }
    for (int all = 0; all < 2; ++all) {   // nur den Eintrag dieser Installation
        HKEY root = all ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, k;
        if (RegOpenKeyExW(root, kUninstKey, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k)) continue;
        wstring loc = RegGetStr(k, L"InstallLocation");
        RegCloseKey(k);
        if (!SamePath(loc, o.dir)) continue;
        LSTATUS s = RegDeleteKeyExW(root, kUninstKey, KEY_WOW64_64KEY, 0);
        if (s != ERROR_SUCCESS && s != ERROR_FILE_NOT_FOUND) failed.push_back(wstring(all ? L"HKLM\\" : L"HKCU\\") + kUninstKey);
    }
    wstring kept;
    if (o.allUsers) {
        wstring data = MachineDataDir();
        if (o.purge) { if (Exists(data) && !DeleteTree(data)) failed.push_back(data); }
        else if (Exists(data)) kept = data;
        // Einstellungen der Oberflaeche: nur ein ausdruecklich uebergebener Ordner namens RamDiskBox
        wstring gui = o.delGui;
        if (o.purge && !gui.empty() && NormalizeDir(gui) && SamePath(gui.substr(gui.find_last_of(L'\\') + 1), kAppName) && Exists(gui))
            DeleteTree(gui);
    } else if (o.purge) {
        for (auto f : kUserDataFiles) if (!o.keepGui || wcscmp(f, kGuiConfigFile) != 0) remove(Join(o.dir, f));
        wstring img = Join(o.dir, L"Images");
        if (Exists(img) && !DeleteTree(img)) failed.push_back(img);
    }
    if (!RemoveDirectoryW(o.dir.c_str()) && (!o.purge || o.keepGui) && Exists(o.dir)) kept = o.dir;   // fremde oder eigene Daten bleiben
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    if (!g_quiet) {
        if (failed.empty()) {
            wstring msg = Tr(L"RamDiskBox wurde entfernt.", L"RamDiskBox has been removed.");
            if (!kept.empty()) msg += L"\n\n" + TrF(L"Einstellungen und Images blieben erhalten in:\n%s", L"Settings and images were kept in:\n%s", kept.c_str());
            msg += L"\n\n";
            msg += Tr(L"WinFsp bleibt installiert; es lässt sich bei Bedarf unter „Apps“ entfernen.",
                      L"WinFsp stays installed; it can be removed under \"Apps\" if no longer needed.");
            Box(nullptr, msg, MB_OK | MB_ICONINFORMATION);
        } else {
            wstring list;
            for (auto& f : failed) list += L"\n" + f;
            Box(nullptr, TrF(L"Einiges konnte nicht entfernt werden:%s", L"Some items could not be removed:%s", list.c_str()), MB_OK | MB_ICONWARNING);
        }
    }
    SelfDeleteTempCopy();
    return failed.empty() ? EXIT_OK : EXIT_FAILED;
}

// ----------------------------------------------------------------------- Start

bool Arg(const wstring& a, const wchar_t* name, wstring* val = nullptr)
{
    size_t n = wcslen(name);
    if (a.size() < n + 1 || (a[0] != L'/' && a[0] != L'-') || _wcsnicmp(a.c_str() + 1, name, n) != 0) return false;
    if (a.size() == n + 1) { if (val) val->clear(); return true; }
    if (a[n + 1] != L'=' || !val) return false;
    *val = a.substr(n + 2);
    return true;
}

Options ParseArgs()
{
    Options o;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
        wstring a = argv[i], v;
        if (Arg(a, L"S") || Arg(a, L"quiet") || Arg(a, L"silent")) o.quiet = true;
        else if (Arg(a, L"dir", &v) || Arg(a, L"D", &v)) o.dir = v;
        else if (Arg(a, L"user") || Arg(a, L"currentuser")) { o.allUsers = false; o.userSet = true; }
        else if (Arg(a, L"allusers")) { o.allUsers = true; o.userSet = true; }
        else if (Arg(a, L"nostartmenu")) o.startMenu = false;
        else if (Arg(a, L"startmenu", &v)) o.startMenu = v != L"0";
        else if (Arg(a, L"desktop", &v)) o.desktop = v != L"0";
        else if (Arg(a, L"autostart", &v)) { o.autostart = v != L"0"; o.autostartSet = true; }
        else if (Arg(a, L"noautostart")) { o.autostart = false; o.autostartSet = true; }
        else if (Arg(a, L"launch", &v)) { o.launch = v != L"0"; o.launchSet = true; }
        else if (Arg(a, L"uninstall")) o.uninstall = true;
        else if (Arg(a, L"purge")) o.purge = true;
        else if (Arg(a, L"keepgui")) o.keepGui = true;
        else if (Arg(a, L"elevated")) o.elevated = true;
        else if (Arg(a, L"confirmed")) o.confirmed = true;
        else if (Arg(a, L"waitpid", &v)) o.waitPid = wcstoul(v.c_str(), nullptr, 10);
        else if (Arg(a, L"delgui", &v)) o.delGui = v;
        else if (Arg(a, L"lang", &v)) o.lang = v;
    }
    if (argv) LocalFree(argv);
    if (o.quiet && !o.launchSet) o.launch = false;
    return o;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    g_inst = inst;
    HoldImage();
    ReadSelf();   // misslingt es, meldet DoInstall den Grund
    wchar_t sys[MAX_PATH];
    if (GetSystemDirectoryW(sys, MAX_PATH)) SetCurrentDirectoryW(sys);   // sonst haelt das Setup den Ordner offen, aus dem es startet
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc{ sizeof icc, ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    Options o = ParseArgs();
    g_opt = &o;
    g_quiet = o.quiet;
    Lang lang = DefaultLanguage();
    if (!o.lang.empty()) ParseLang(o.lang, lang);
    SetProcessLanguage(lang);
    ThemeInit(ThemeMode::System);
    int r;
    if (o.uninstall) {
        r = Uninstall(o);
    } else if (o.elevated) {   // vom Dialog mit runas gestartet: nur installieren, Ergebnis als Exitcode
        o.allUsers = true;
        r = EXIT_FAILED;
        if (NormalizeDir(o.dir)) {
            o.dir = OwnDir(o.dir, true);
            r = DoInstall(o, nullptr);
        }
    } else if (o.quiet) {
        Installed found = FindInstalled();
        if (found.found && !o.userSet) o.allUsers = found.allUsers;
        if (o.dir.empty() && found.found && found.allUsers == o.allUsers) o.dir = found.dir;
        if (o.dir.empty()) o.dir = DefaultDir(o.allUsers);
        // Autostart: ohne Dienst noetig; bei einer Aktualisierung den bisherigen Zustand behalten
        if (!o.autostartSet)
            o.autostart = !o.allUsers || Lower(RunValue()).find(Lower(Join(o.dir, kGuiExe))) != wstring::npos;
        if (!NormalizeDir(o.dir)) { CoUninitialize(); return EXIT_FAILED; }
        o.dir = OwnDir(o.dir, o.allUsers);
        if (Prepare(o, nullptr, r)) r = InstallWithElevation(nullptr, o);
        if (r == EXIT_OK) Finish(o); else ReopenGui();
    } else {
        r = (int)DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_SETUP), nullptr, SetupProc, 0);
        if (r == EXIT_OK) Finish(o); else ReopenGui();
    }
    CoUninitialize();
    return r;
}
