#pragma once
// Ersatz fuer Registry, Dienstverwaltung, Meldungsfenster, Shell und Pipe: Damit laufen Dialoge, Setup und
// Diensteinrichtung im Testprogramm, ohne den PC zu veraendern. Die Testdateien binden die Quelldatei des
// Programms direkt ein, nachdem FAKEWIN_ACTIVE gesetzt und dieser Kopf eingebunden ist.
#include "harness.h"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <dwmapi.h>
#include <winioctl.h>
#include <windowsx.h>

namespace fw {

void Reset();   // vor jedem Test

// ---------------------------------------------------------------- Uhr: Sleep vergeht sofort
ULONGLONG WINAPI Tick();
void WINAPI Nap(DWORD ms);

// ---------------------------------------------------------------- Meldungsfenster
extern std::vector<std::wstring> boxes;   // Texte in Reihenfolge
extern std::deque<int> answers;           // vorgegebene Antworten, sonst Ja/OK
int WINAPI Box(HWND, LPCWSTR text, LPCWSTR, UINT flags);
bool Said(const std::wstring& part);

// ---------------------------------------------------------------- Registry (im Speicher)
struct RegVal { DWORD type = 0; std::vector<BYTE> data; };
extern std::map<std::wstring, std::map<std::wstring, RegVal>> reg;   // "HKCU\pfad" -> name -> Wert, alles klein
extern long failSetAfter, failDelAfter;   // 0 = der naechste Aufruf scheitert, -1 = aus
void RegPut(const wchar_t* key, const wchar_t* name, const std::wstring& v, DWORD type = REG_SZ);
std::wstring RegText(const wchar_t* key, const wchar_t* name, DWORD* type = nullptr);
bool RegHas(const wchar_t* key, const wchar_t* name);
LSTATUS WINAPI ROpen(HKEY root, LPCWSTR sub, DWORD, REGSAM, PHKEY out);
LSTATUS WINAPI RCreate(HKEY root, LPCWSTR sub, DWORD, LPWSTR, DWORD, REGSAM, const LPSECURITY_ATTRIBUTES, PHKEY out, LPDWORD);
LSTATUS WINAPI RQuery(HKEY k, LPCWSTR name, LPDWORD, LPDWORD type, LPBYTE data, LPDWORD size);
LSTATUS WINAPI RGet(HKEY k, LPCWSTR sub, LPCWSTR name, DWORD flags, LPDWORD type, PVOID data, LPDWORD size);
LSTATUS WINAPI RSet(HKEY k, LPCWSTR name, DWORD, DWORD type, const BYTE* data, DWORD size);
LSTATUS WINAPI RDelVal(HKEY k, LPCWSTR name);
LSTATUS WINAPI RDelKey(HKEY root, LPCWSTR sub, REGSAM, DWORD);
LSTATUS WINAPI RClose(HKEY k);

// ---------------------------------------------------------------- Dienstverwaltung
struct Scm {
    bool exists = false, deleted = false;
    DWORD state = SERVICE_STOPPED, check = 0, exitCode = 0;
    DWORD mgrErr = 0, openErr = 0, createErr = 0, changeErr = 0, startErr = 0, controlErr = 0, queryErr = 0;
    int starts = 0, stops = 0, queries = 0;
    std::function<void(Scm&)> onQuery;    // vor jeder Statusabfrage: Zustand weiterdrehen
    std::function<void(Scm&)> onStart, onStop;
};
extern Scm scm;
SC_HANDLE WINAPI SOpenManager(LPCWSTR, LPCWSTR, DWORD);
SC_HANDLE WINAPI SOpen(SC_HANDLE, LPCWSTR, DWORD);
SC_HANDLE WINAPI SCreate(SC_HANDLE, LPCWSTR, LPCWSTR, DWORD, DWORD, DWORD, DWORD, LPCWSTR, LPCWSTR, LPDWORD, LPCWSTR, LPCWSTR, LPCWSTR);
BOOL WINAPI SChange(SC_HANDLE, DWORD, DWORD, DWORD, LPCWSTR, LPCWSTR, LPDWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR);
BOOL WINAPI SChange2(SC_HANDLE, DWORD, LPVOID);
BOOL WINAPI SQuery(SC_HANDLE, LPSERVICE_STATUS);
BOOL WINAPI SStart(SC_HANDLE, DWORD, LPCWSTR*);
BOOL WINAPI SControl(SC_HANDLE, DWORD, LPSERVICE_STATUS);
BOOL WINAPI SDelete(SC_HANDLE);
BOOL WINAPI SClose(SC_HANDLE);
BOOL WINAPI SSecurity(SC_HANDLE, SECURITY_INFORMATION, PSECURITY_DESCRIPTOR);

// ---------------------------------------------------------------- Shell, Ressourcen, Prozesse
extern int broadcasts;
LRESULT WINAPI SendTimeout(HWND, UINT, WPARAM, LPARAM, UINT, UINT, PDWORD_PTR);
void WINAPI ChangeNotify(LONG, UINT, LPCVOID, LPCVOID);
extern std::vector<std::wstring> opened;     // mit ShellExecuteW geoeffnet: "Datei Argumente"
HINSTANCE WINAPI ShellEx(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
extern std::function<HANDLE(const std::wstring& file, const std::wstring& args)> shell;   // liefert den Prozess; leer oder nullptr = abgelehnt (UAC)
BOOL WINAPI ShellExEx(SHELLEXECUTEINFOW*);
HRESULT WINAPI KnownFolderPath(REFKNOWNFOLDERID id, DWORD, HANDLE, PWSTR* out);   // Unterordner von Work()
HANDLE WINAPI Snapshot(DWORD, DWORD);                                             // keine Prozesse
bool Protect(const std::wstring&);
extern std::function<std::wstring(const std::wstring&)> process;   // ersetzt die Befehlszeile; leer = nicht starten
BOOL WINAPI CreateProc(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);
int Helper(int argc, wchar_t** argv);        // Hilfsprozess: rdbtests.exe --hilf ... ; -1 = nicht gemeint
std::wstring HelperCmd(const std::wstring& args);
HANDLE StartHelper(const std::wstring& args);   // sofort starten; liefert den Prozess
HANDLE WINAPI StdHandle(DWORD);              // Ausgabe in eine Datei in Work()
std::wstring Output();

// ---------------------------------------------------------------- Dienst hinter der Pipe
extern std::function<bool(const rdb::Message&, rdb::Message&, std::wstring*)> pipe;

// Freier Laufwerksbuchstabe, der auf einen Ordner zeigt (wie subst), nur fuer die Dauer des Tests
struct Drive {
    wchar_t letter = 0;
    std::wstring dir;
    HANDLE mutex = nullptr;
    explicit Drive(const std::wstring& folder);
    ~Drive();
    std::wstring Path(const std::wstring& rel) const { return std::wstring(1, letter) + L":\\" + rel; }
};
void DropDrives();   // vor einem Abbruch des Testprogramms

} // namespace fw

bool FakePipe(const rdb::Message& req, rdb::Message& resp, std::wstring* err, DWORD timeoutMs = 60000);

#ifdef FAKEWIN_ACTIVE
#undef MessageBoxW
#undef RegOpenKeyExW
#undef CreateProcessW
#define Sleep fw::Nap
#define GetTickCount64 fw::Tick
#define MessageBoxW fw::Box
#define RegOpenKeyExW fw::ROpen
#define RegCreateKeyExW fw::RCreate
#define RegQueryValueExW fw::RQuery
#define RegGetValueW fw::RGet
#define RegSetValueExW fw::RSet
#define RegDeleteValueW fw::RDelVal
#define RegDeleteKeyExW fw::RDelKey
#define RegCloseKey fw::RClose
#define OpenSCManagerW fw::SOpenManager
#define OpenServiceW fw::SOpen
#define CreateServiceW fw::SCreate
#define ChangeServiceConfigW fw::SChange
#define ChangeServiceConfig2W fw::SChange2
#define QueryServiceStatus fw::SQuery
#define StartServiceW fw::SStart
#define ControlService fw::SControl
#define DeleteService fw::SDelete
#define CloseServiceHandle fw::SClose
#define SetServiceObjectSecurity fw::SSecurity
#define SendMessageTimeoutW fw::SendTimeout
#define SHChangeNotify fw::ChangeNotify
#define ShellExecuteW fw::ShellEx
#define ShellExecuteExW fw::ShellExEx
#define SHGetKnownFolderPath fw::KnownFolderPath
#define CreateToolhelp32Snapshot fw::Snapshot
#define CreateProcessW fw::CreateProc
#define GetStdHandle fw::StdHandle
#define PipeCall FakePipe
#endif
