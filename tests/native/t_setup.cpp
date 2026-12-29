// R10 (fremde Dateien), R15 (Programmaufruf mit Frist, Dienst anhalten, Ergebnis der Installation)
#define FAKEWIN_ACTIVE
#include "fakewin.h"
#define wWinMain setup_wWinMain
#define ProtectDir(x) fw::Protect(x)
#define FindResourceW(a, b, c) ((HRSRC)1)
#define LoadResource(a, b) ((HGLOBAL)1)
#define LockResource(a) ((void*)"Testprogramm")
#define SizeofResource(a, b) (DWORD)12
#define ServiceReachable() false
#include "setup/setup.cpp"
#undef wWinMain
#include <psapi.h>
using namespace t;

static const wchar_t kUn[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\RamDiskBox";

namespace {
// Ordner mit Programmen, echten Resten frueherer Aktualisierungen und fremden Dateien, die aehnlich heissen
const wchar_t* const kOurs[] = { L"RamDiskBox.exe.old-123456", L"RamDiskBoxSvc.exe.old-99", L"rdbctl.exe.old-7" };
const wchar_t* const kForeign[] = { L"Projekt.old-2025", L"RamDiskBox.exe.old-sicherung", L"RamDiskBox.exe.old-", L"RamDiskBox.exe.old-12a",
                                    L"notizen.old-1.txt", L"rdbctl.exe.old", L"MeinRamDiskBox.exe.old-5" };
void Populate(const std::wstring& dir, bool program)
{
    CreateDirectoryW(dir.c_str(), nullptr);
    if (program) for (const wchar_t* f : { L"RamDiskBox.exe", L"RamDiskBoxSvc.exe", L"rdbctl.exe" }) WriteBytes(dir + L"\\" + f, { 1 });
    for (auto f : kOurs) WriteBytes(dir + L"\\" + f, { 2 });
    for (auto f : kForeign) WriteBytes(dir + L"\\" + f, { 3 });
    CreateDirectoryW((dir + L"\\RamDiskBox.exe.old-55").c_str(), nullptr);   // Ordner, der zufaellig passt
}
void CheckForeign(const std::wstring& dir, const char* when)
{
    for (auto f : kForeign) CHECKM(ReadBytes(dir + L"\\" + f) == std::vector<BYTE>{ 3 }, U8(f) + " " + when);
    CHECK(ExistsFile(dir + L"\\RamDiskBox.exe.old-55"));
}
Options UserInstall(const std::wstring& dir)
{
    Options o;
    o.dir = dir;
    o.allUsers = false;
    o.startMenu = o.desktop = false;
    o.quiet = g_quiet = true;
    g_opt = nullptr;
    return o;
}
}

TEST("R10", "Aktualisierung: eigene Reste verschwinden, fremde Dateien bleiben")
{
    const std::wstring dir = Work() + L"\\prog";
    Populate(dir, true);
    int rc = DoInstall(UserInstall(dir), nullptr);
    CHECKM(rc == EXIT_OK, std::to_string(rc));
    for (auto f : kOurs) CHECKM(!ExistsFile(dir + L"\\" + f), U8(f));
    CheckForeign(dir, "nach Aktualisierung");
    CHECK(fw::RegText((std::wstring(L"HKCU\\") + kUn).c_str(), L"InstallLocation") == dir);
}

TEST("R10", "Entfernen: eigene Dateien und Reste verschwinden, fremde Dateien und der Ordner bleiben")
{
    const std::wstring dir = Work() + L"\\prog";
    Populate(dir, true);
    fw::RegPut((std::wstring(L"HKCU\\") + kUn).c_str(), L"InstallLocation", dir);
    Options o = UserInstall(dir);
    o.uninstall = o.confirmed = true;
    int rc = Uninstall(o);
    CHECKM(rc == EXIT_OK, std::to_string(rc));
    for (auto f : kOurs) CHECKM(!ExistsFile(dir + L"\\" + f), U8(f));
    CHECK(!ExistsFile(dir + L"\\RamDiskBox.exe") && !ExistsFile(dir + L"\\RamDiskBoxSvc.exe"));
    CheckForeign(dir, "nach Entfernen");
    CHECK(!fw::reg.count(L"hkcu\\software\\microsoft\\windows\\currentversion\\uninstall\\ramdiskbox"));
}

TEST("R10", "erste Installation in einen fremden Ordner: dort wird nichts geloescht")
{
    const std::wstring dir = Work() + L"\\fremd";
    Populate(dir, false);
    int rc = DoInstall(UserInstall(dir), nullptr);
    CHECKM(rc == EXIT_OK, std::to_string(rc));
    CheckForeign(dir, "nach Installation");
    for (auto f : kOurs) CHECKM(ExistsFile(dir + L"\\" + f), U8(f));   // ohne Programm im Ordner sind auch das nicht unsere
}

#ifndef RDB_BASELINE
TEST("R10", "Zielordner: RamDiskBox bekommt ihn fuer sich allein, fremde Ordner bekommen einen Unterordner")
{
    const std::wstring w = Work();
    auto is = [&](const wchar_t* dir, bool all, const wchar_t* want) {
        const std::wstring got = OwnDir(w + dir, all);
        CHECKM(got == w + want, U8(dir) + (all ? " (alle)" : " (nur ich)") + " -> " + U8(got.substr(w.size())));
    };
    auto put = [&](const wchar_t* dir, std::initializer_list<const wchar_t*> files) {
        CreateDirectoryW((w + dir).c_str(), nullptr);
        for (auto f : files) WriteBytes(w + dir + L"\\" + f, { 1 });
    };
    put(L"\\leer", {});
    Populate(w + L"\\fremd", false);
    Populate(w + L"\\prog", true);                                  // Programme zwischen fremden Dateien
    put(L"\\nur", { L"RamDiskBox.exe", L"RamDiskBoxSvc.exe", L"rdbctl.exe", L"LICENSE", L"RamDiskBox.ini" });
    put(L"\\daten", { L"RamDiskBox.ini", L"RamDiskBox.log" });        // nach dem Entfernen behalten
    CreateDirectoryW((w + L"\\daten\\Images").c_str(), nullptr);
    put(L"\\liesmich", { L"README.md" });                            // koennte jedem gehoeren
    put(L"\\ramdiskbox", { L"src.txt", L"README.md" });               // heisst nur so, z. B. ein Quellordner
    put(L"\\rest", {});
    put(L"\\rest\\RamDiskBox", { L"RamDiskBox.exe.old-123", L"LICENSE" });
    for (bool all : { false, true }) {
        is(L"\\gibtsnicht", all, L"\\gibtsnicht");
        is(L"\\leer", all, L"\\leer");
        is(L"\\fremd", all, L"\\fremd\\RamDiskBox");
        is(L"\\prog", all, all ? L"\\prog\\RamDiskBox" : L"\\prog");   // fuer alle wuerden sich die Rechte des Ordners aendern
        is(L"\\nur", all, L"\\nur");
        is(L"\\daten", all, L"\\daten");
        is(L"\\liesmich", all, L"\\liesmich\\RamDiskBox");
        is(L"\\ramdiskbox", all, L"\\ramdiskbox\\RamDiskBox");
        is(L"\\rest\\RamDiskBox", all, L"\\rest\\RamDiskBox");
    }
    for (bool all : { false, true }) {   // der Standardordner gehoert RamDiskBox, auch wenn dort fremde Dateien liegen blieben
        Populate(DefaultDir(all), false);
        CHECK(OwnDir(DefaultDir(all), all) == DefaultDir(all));
    }
    fw::RegPut((std::wstring(L"HKLM\\") + kUn).c_str(), L"InstallLocation", w + L"\\prog");
    is(L"\\prog", true, L"\\prog");                                 // eingetragene Installation: bleibt, wo sie ist
}
#endif

TEST("R15", "Programmaufruf: Ausgabe und Exitcode vollstaendig, Frist gilt auch bei offener Ausgabe")
{
    fw::process = [](const std::wstring& c) { return fw::HelperCmd(c); };
    std::wstring out;
    int rc = RunCapture(L"3 1000000 0", out, 20000);
    CHECKM(rc == 3 && out.size() > 900000 && out.find(L"Umlaut ä") != std::wstring::npos, std::to_string(rc) + " " + std::to_string(out.size()));
    rc = RunCapture(L"0 0 0", out, 20000);
    CHECK(rc == 0 && out.empty());

    ULONGLONG t0 = ::GetTickCount64();   // haengt ohne Ausgabe
    rc = RunCapture(L"0 30 6000", out, 700);
    ULONGLONG ms = ::GetTickCount64() - t0;
    CHECKM(rc == -1 && ms < 3000, std::to_string(rc) + " nach " + std::to_string(ms) + " ms");

    t0 = ::GetTickCount64();   // fertig, aber ein weiterer Prozess haelt die Ausgabe noch offen
    rc = RunCapture(L"5 30 0 kind 6000", out, 20000);
    ms = ::GetTickCount64() - t0;
    CHECKM(rc == 5 && ms < 3000, std::to_string(rc) + " nach " + std::to_string(ms) + " ms");

    fw::process = nullptr;   // laesst sich nicht starten
    CHECK(RunCapture(L"0 0 0", out, 1000) == -1);
}

TEST("R15", "Installation fuer alle: nur ein bestaetigter Dienststart ist ein Erfolg")
{
    for (int code : { 0, 5 }) {
        const std::wstring dir = Work() + L"\\alle" + std::to_wstring(code);
        CreateDirectoryW(dir.c_str(), nullptr);
        Options o = UserInstall(dir);
        o.allUsers = true;
        std::wstring called;
        fw::process = [&](const std::wstring& c) { called = c; return fw::HelperCmd(std::to_wstring(code) + L" 20 0"); };
        fw::boxes.clear();
        g_quiet = false;
        SetProcessLanguage(Lang::De);
        int rc = DoInstall(o, nullptr);
        g_quiet = true;
        CHECKM(rc == (code ? EXIT_FAILED : EXIT_OK), std::to_string(rc));
        CHECK(called.find(L"RamDiskBoxSvc.exe\" install") != std::wstring::npos);
        CHECK(fw::boxes.size() == (code ? 1u : 0u));
        // auch nach einem Fehlschlag laesst sich alles ueber "Apps" wieder entfernen
        CHECK(fw::RegText((std::wstring(L"HKLM\\") + kUn).c_str(), L"InstallLocation") == dir);
        fw::reg.clear();
    }
}

#ifndef RDB_BASELINE
TEST("R15", "Dienst anhalten: mit Fortschritt bis zum Ende, ohne Fortschritt keine Installation")
{
    fw::scm.exists = true;
    fw::scm.state = SERVICE_RUNNING;
    fw::scm.onQuery = [](fw::Scm& s) {
        if (s.state != SERVICE_STOP_PENDING) return;
        if (s.queries % 8 == 0) s.check++;
        if (s.queries > 10 * 60 * 4) s.state = SERVICE_STOPPED;
    };
    CHECK(StopService());
    fw::scm = {};
    CHECK(StopService());   // nicht eingerichtet
    fw::scm.exists = true;
    fw::scm.state = SERVICE_RUNNING;
    CHECK(!StopService());
    fw::scm.state = SERVICE_RUNNING;
    const std::wstring dir = Work() + L"\\alle";
    Options o = UserInstall(dir);
    o.allUsers = true;
    CHECK(DoInstall(o, nullptr) == EXIT_FAILED);
    CHECK(!ExistsFile(dir + L"\\RamDiskBox.exe"));
}
#endif

#ifndef RDB_BASELINE
TEST("R15", "Aktualisierung scheitert, nachdem der Dienst beendet ist: er wird wieder gestartet")
{
    fw::scm.exists = true;
    fw::scm.state = SERVICE_RUNNING;
    fw::scm.onQuery = [](fw::Scm& s) { if (s.state == SERVICE_STOP_PENDING) s.state = SERVICE_STOPPED; };
    WriteBytes(Work() + L"\\datei", { 1 });
    Options o = UserInstall(Work() + L"\\datei\\ziel");   // laesst sich nicht anlegen
    o.allUsers = true;
    CHECK(DoInstall(o, nullptr) == EXIT_FAILED && fw::scm.stops == 1 && fw::scm.starts == 1);
    // lief er vorher nicht, bleibt er aus; gelingt alles, startet ihn erst "RamDiskBoxSvc install"
    fw::scm.state = SERVICE_STOPPED;
    fw::scm.starts = 0;
    CHECK(DoInstall(o, nullptr) == EXIT_FAILED && fw::scm.starts == 0);
    fw::scm.state = SERVICE_RUNNING;
    fw::process = [](const std::wstring&) { return fw::HelperCmd(L"0 0 0"); };
    o.dir = Work() + L"\\ziel";
    CHECK(DoInstall(o, nullptr) == EXIT_OK && fw::scm.starts == 0);
    CHECK(ReadBytes(o.dir + L"\\Uninstall.exe") == ReadBytes(SelfPath()));
}

TEST("R15", "Setup auf einem verschwindenden Laufwerk: die eigene EXE liegt vollstaendig im Arbeitsspeicher")
{
    HoldImage();
    EmptyWorkingSet(GetCurrentProcess());   // verdraengt alles, was nicht festgehalten wird
    BYTE* const base = (BYTE*)GetModuleHandleW(nullptr);
    const size_t size = ((IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfImage;
    size_t pages = 0, missing = 0;
    MEMORY_BASIC_INFORMATION mi;
    for (BYTE* p = base; p < base + size && VirtualQuery(p, &mi, sizeof mi); p = (BYTE*)mi.BaseAddress + mi.RegionSize) {
        if (mi.State != MEM_COMMIT) continue;
        std::vector<PSAPI_WORKING_SET_EX_INFORMATION> w(mi.RegionSize / 4096);
        for (size_t i = 0; i < w.size(); i++) w[i].VirtualAddress = (BYTE*)mi.BaseAddress + i * 4096;
        REQUIRE(QueryWorkingSetEx(GetCurrentProcess(), w.data(), (DWORD)(w.size() * sizeof w[0])));
        for (auto& x : w) { pages++; missing += !x.VirtualAttributes.Valid || !x.VirtualAttributes.Locked; }
    }
    CHECKM(pages > 100 && !missing, std::to_string(missing) + " von " + std::to_string(pages) + " Seiten nicht festgehalten");
}

TEST("R15", "Setup: laufendes RamDiskBox ohne Auskunft wird nicht ohne Rueckfrage beendet")
{
    CreateDirectoryW((Work() + L"\\fsp").c_str(), nullptr);
    CreateDirectoryW((Work() + L"\\fsp\\bin").c_str(), nullptr);
    WriteBytes(Work() + L"\\fsp\\bin\\winfsp-x64.dll", { 1 });
    fw::RegPut(L"HKLM\\SOFTWARE\\WOW6432Node\\WinFsp", L"InstallDir", Work() + L"\\fsp\\");
    fw::pipe = [](const Message&, Message&, std::wstring*) { SetLastError(ERROR_TIMEOUT); return false; };
    fw::scm.exists = true;
    Options o = UserInstall(Work() + L"\\ziel");
    o.allUsers = true;
    g_quiet = false;
    int code = -5;
    fw::answers = { IDNO };
    CHECK(!Prepare(o, nullptr, code) && code == EXIT_CANCELLED);
    CHECK(fw::boxes.size() == 1 && fw::Said(L"keine Auskunft"));
    CHECK(Prepare(o, nullptr, code) && code == EXIT_OK);
    fw::pipe = nullptr;   // laeuft gar nicht: keine Frage
    fw::boxes.clear();
    CHECK(Prepare(o, nullptr, code) && fw::boxes.empty());
    g_quiet = true;
}

// Entfernen, Schritt 1: fragt, startet die Temp-Kopie und wartet, bis feststeht, dass wirklich entfernt wird
namespace {
const wchar_t kRun[] = L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";
Options Installed1(const std::wstring& dir, bool machine)
{
    Populate(dir, true);
    WriteBytes(dir + L"\\Uninstall.exe", { 1 });
    if (machine) WriteBytes(dir + L"\\" + kMachineMarker, { 1 });
    fw::RegPut(kRun, kAppName, L"\"" + dir + L"\\RamDiskBox.exe\" /tray");
    fw::process = [](const std::wstring&) { return fw::HelperCmd(L"0 0 0"); };   // nichts umgeleitet
    Options o = UserInstall(dir);
    o.uninstall = true;
    return o;
}
size_t Copies() { size_t n = 0; for (auto& f : Files(LocalTemp(L""))) n += f.find(kTempPrefix) != std::wstring::npos; return n; }
}
TEST("R15", "Entfernen: Ergebnis und Autostart richten sich nach dem, was Schritt 2 wirklich tut")
{
    const std::wstring dir = Work() + L"\\prog";
    Options o = Installed1(dir, true);
    std::wstring args;
    CHECK(Uninstall(o) == EXIT_CANCELLED && fw::RegHas(kRun, kAppName));            // UAC abgelehnt
    CHECK(Copies() == 0);

    fw::shell = [&](const std::wstring&, const std::wstring& a) { args = a; return fw::StartHelper(L"2 0 200"); };
    o = Installed1(dir, true);
    CHECK(Uninstall(o) == EXIT_CANCELLED && fw::RegHas(kRun, kAppName));            // dort abgebrochen
    CHECKM(args.find(L"/waitpid=" + std::to_wstring(GetCurrentProcessId())) != std::wstring::npos && args.find(L"/keepgui") == std::wstring::npos, U8(args));

    fw::shell = [&](const std::wstring&, const std::wstring&) {                     // gibt das Zeichen und arbeitet weiter
        HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, DoneName(GetCurrentProcessId()).c_str());
        CHECK(e != nullptr);
        SetEvent(e);
        CloseHandle(e);
        return fw::StartHelper(L"1 0 5000");
    };
    o = Installed1(dir, true);
    const ULONGLONG t0 = ::GetTickCount64();
    CHECK(Uninstall(o) == EXIT_OK && ::GetTickCount64() - t0 < 4000);
    CHECK(!fw::RegHas(kRun, kAppName));

    // Umleitungen nicht feststellbar: nachfragen und die Sicherung der alten Werte behalten
    fw::shell = [&](const std::wstring&, const std::wstring& a) { args = a; return fw::StartHelper(L"2 0 0"); };
    const std::wstring own = Work() + L"\\nurich";
    o = Installed1(own, false);
    WriteBytes(own + L"\\RamDiskBox.ini", { 1 });
    fw::process = nullptr;
    fw::boxes.clear();
    g_quiet = false;
    CHECK(Uninstall(o) == EXIT_CANCELLED);
    g_quiet = true;
    CHECKM(fw::Said(L"nicht feststellen") && args.find(L"/purge /keepgui") != std::wstring::npos, U8(args));
}
TEST("R15", "Entfernen, Schritt 2: das Zeichen kommt erst, wenn Laufwerke und Dienst beendet sind")
{
    const std::wstring dir = Work() + L"\\prog", img = Work() + L"\\t.img";
    HANDLE first = fw::StartHelper(L"0 0 1500");                                     // Schritt 1, wartet auf das Zeichen
    REQUIRE(first);
    const DWORD pid = GetProcessId(first);
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, DoneName(pid).c_str());
    HostRun h(true);
    REQUIRE(h.ok && h.Create(L'T', { { L"image", img }, { L"cache", L"0" } }));
    CreateDirectoryW(img.c_str(), nullptr);                                         // laesst sich nicht speichern
    Options o = Installed1(dir, true);
    o.confirmed = true;
    o.waitPid = pid;
    CHECK(Uninstall(o) == EXIT_CANCELLED);
    CHECK(WaitForSingleObject(done, 0) == WAIT_TIMEOUT && ExistsFile(dir + L"\\RamDiskBox.exe") && h.List(L'T')[L"state"] == L"mounted");
    RemoveDirectoryW(img.c_str());
    CHECK(Uninstall(o) == EXIT_OK);
    CHECK(WaitForSingleObject(done, 0) == WAIT_OBJECT_0 && WaitForSingleObject(first, 0) == WAIT_OBJECT_0);
    CHECK(!ExistsFile(dir + L"\\RamDiskBox.exe") && !ExistsFile(dir + L"\\Uninstall.exe") && ExistsFile(img));
    CloseHandle(done);
    CloseHandle(first);
}
#endif
