// R15: Dienst einrichten und entfernen gegen eine nachgebildete Dienstverwaltung; Wartezeiten vergehen sofort.
#define FAKEWIN_ACTIVE
#include "fakewin.h"
#define wmain svc_wmain
static NTSTATUS g_fsp = STATUS_SUCCESS;
#define FspLoad(x) g_fsp
#include "svc/main.cpp"
#undef wmain
using namespace t;

static int Run(const wchar_t* a, const wchar_t* b = nullptr)
{
    wchar_t* v[] = { (wchar_t*)L"RamDiskBoxSvc.exe", (wchar_t*)a, (wchar_t*)b };
    return svc_wmain(b ? 3 : 2, v);
}
static void IniOf(const wchar_t* key, const wchar_t* v) { WritePrivateProfileStringW(L"Service", key, v, ServicePath(kConfigFile).c_str()); }
static const std::wstring kRunning = L"ist eingerichtet und l";
static std::string Res(int rc, const std::wstring& out) { return "Code " + std::to_string(rc) + ", " + U8(out); }

TEST("R15", "Start mit langem Fortschritt (30 Minuten Image laden) gilt erst als Erfolg, wenn der Dienst laeuft")
{
    fw::scm.onQuery = [](fw::Scm& s) {
        if (s.state != SERVICE_START_PENDING) return;
        if (s.queries % 8 == 0) s.check++;                    // meldet alle zwei Sekunden Fortschritt
        if (s.queries > 30 * 60 * 4) s.state = SERVICE_RUNNING;
    };
    ULONGLONG t0 = fw::Tick();
    int rc = Run(L"install");
    std::wstring o = fw::Output();
    CHECKM(rc == 0 && o.find(kRunning) != std::wstring::npos, Res(rc, o));
    CHECK(fw::scm.state == SERVICE_RUNNING);
    CHECKM(fw::Tick() - t0 > 29 * 60000ull, std::to_string(fw::Tick() - t0));
}

TEST("R15", "Start ohne Fortschritt, sofort beendet, Status nicht lesbar: kein Erfolg, Grund in der Ausgabe")
{
    int rc = Run(L"install");   // bleibt fuer immer auf START_PENDING
    std::wstring o = fw::Output();
    CHECKM(rc == 5 && o.find(kRunning) == std::wstring::npos, Res(rc, o));

    fw::scm = {};
    fw::scm.onQuery = [](fw::Scm& s) { if (s.state == SERVICE_START_PENDING && s.queries > 5) { s.state = SERVICE_STOPPED; s.exitCode = ERROR_SERVICE_SPECIFIC_ERROR; } };
    rc = Run(L"install");
    o = fw::Output();
    CHECKM(rc == 5 && o.find(kRunning) == std::wstring::npos && o.find(L"beendet") != std::wstring::npos, Res(rc, o));

    fw::scm = {};
    fw::scm.onQuery = [](fw::Scm& s) { if (s.starts && s.queries > 3) s.queryErr = ERROR_ACCESS_DENIED; };
    rc = Run(L"install");
    o = fw::Output();
    CHECKM(rc == 5 && o.find(kRunning) == std::wstring::npos && o.find(Win32Message(ERROR_ACCESS_DENIED)) != std::wstring::npos, Res(rc, o));

    fw::scm = {};
    fw::scm.queryErr = ERROR_ACCESS_DENIED;   // schon die erste Abfrage scheitert
    rc = Run(L"install");
    o = fw::Output();
    CHECKM(rc == 5 && o.find(kRunning) == std::wstring::npos, Res(rc, o));

    fw::scm = {};
    fw::scm.startErr = ERROR_SERVICE_LOGON_FAILED;
    rc = Run(L"install");
    o = fw::Output();
    CHECKM(rc == 5 && o.find(Win32Message(ERROR_SERVICE_LOGON_FAILED)) != std::wstring::npos, Res(rc, o));
}

TEST("R15", "vorhandener Dienst: umstellen scheitert, laeuft schon, startet gerade, wird gerade beendet")
{
    fw::scm.exists = true;
    fw::scm.changeErr = ERROR_ACCESS_DENIED;
    int rc = Run(L"install");
    std::wstring o = fw::Output();
    CHECKM(rc == 4 && fw::scm.starts == 0, Res(rc, o));

    fw::scm = {};
    fw::scm.exists = true;
    fw::scm.state = SERVICE_RUNNING;
    rc = Run(L"install");
    o = fw::Output();
    CHECKM(rc == 0 && fw::scm.starts == 0 && o.find(kRunning) != std::wstring::npos, Res(rc, o));

    fw::scm = {};
    fw::scm.exists = true;
    fw::scm.state = SERVICE_START_PENDING;
    fw::scm.onQuery = [](fw::Scm& s) { if (s.queries > 20) s.state = SERVICE_RUNNING; };
    rc = Run(L"install");
    o = fw::Output();
    CHECKM(rc == 0 && fw::scm.starts == 0, Res(rc, o));

    fw::scm = {};
    fw::scm.exists = true;
    fw::scm.state = SERVICE_STOP_PENDING;
    fw::scm.onQuery = [](fw::Scm& s) {
        if (s.state == SERVICE_STOP_PENDING && s.queries > 20) s.state = SERVICE_STOPPED;
        if (s.state == SERVICE_START_PENDING && s.queries > 3) s.state = SERVICE_RUNNING;
    };
    rc = Run(L"install");
    o = fw::Output();
    CHECKM(rc == 0 && fw::scm.starts == 1 && fw::scm.state == SERVICE_RUNNING, Res(rc, o));
}

TEST("R15", "anlegen scheitert, WinFsp fehlt")
{
    fw::scm.createErr = ERROR_ACCESS_DENIED;
    int rc = Run(L"install");
    std::wstring o = fw::Output();
    CHECKM(rc == 4 && o.find(Win32Message(ERROR_ACCESS_DENIED)) != std::wstring::npos, Res(rc, o));
    fw::scm = {};
    g_fsp = STATUS_DLL_NOT_FOUND;
    rc = Run(L"install");
    g_fsp = STATUS_SUCCESS;
    CHECKM(rc == 2 && !fw::scm.exists, Res(rc, fw::Output()));
}

TEST("R15", "portable Instanz: Dienst wird erst eingerichtet, wenn sie wirklich beendet ist")
{
    const std::wstring img = Work() + L"\\O.img";
    HostProc inst({ L"O=" + img });
    REQUIRE(inst.Running());
    fw::pipe = RealPipe;
    CreateDirectoryW(img.c_str(), nullptr);   // laesst sich nicht speichern: Sie laeuft weiter, kein Dienst
    int rc = Run(L"install");
    std::wstring o = fw::Output();
    CHECKM(rc != 0 && !fw::scm.exists, Res(rc, o));
    CHECK(inst.Running() && HostProc::List(L'O')[L"files"] == L"1");
    RemoveDirectoryW(img.c_str());
    bool ended = false;
    fw::scm.onStart = [&](fw::Scm& m) { ended = HostProc::Finished() && ExistsFile(img); m.state = SERVICE_RUNNING; };
    rc = Run(L"install");
    CHECKM(rc == 0 && ended, Res(rc, fw::Output()));
}

#ifndef RDB_BASELINE
TEST("R15", "portable Instanz: fehlen die Rechte zum Einrichten, laeuft sie ungestoert weiter")
{
    HostProc inst({ L"O=" });
    REQUIRE(inst.Running());
    fw::pipe = RealPipe;
    fw::scm.mgrErr = ERROR_ACCESS_DENIED;
    const int rc = Run(L"install");
    CHECKM(rc == 3 && !fw::scm.exists, Res(rc, fw::Output()));
    CHECK(inst.Running() && HostProc::List(L'O')[L"state"] == L"mounted");
}
#endif

TEST("R15", "Entfernen: langes Speichern mit Fortschritt, Ende nicht bestaetigt, Dienst startet noch")
{
    fw::scm.exists = true;
    fw::scm.state = SERVICE_RUNNING;
    fw::scm.onQuery = [](fw::Scm& s) {
        if (s.state != SERVICE_STOP_PENDING) return;
        if (s.queries % 8 == 0) s.check++;
        if (s.queries > 20 * 60 * 4) s.state = SERVICE_STOPPED;   // 20 Minuten
    };
    int rc = Run(L"uninstall");
    std::wstring o = fw::Output();
    CHECKM(rc == 0 && fw::scm.deleted && fw::scm.state == SERVICE_STOPPED && o.find(L"wurde entfernt") != std::wstring::npos, Res(rc, o));

    fw::scm = {};
    fw::scm.exists = true;
    fw::scm.state = SERVICE_RUNNING;   // reagiert nach dem Anhalten nie wieder
    rc = Run(L"uninstall");
    o = fw::Output();
    CHECKM(rc != 0 && o.find(L"wurde entfernt") == std::wstring::npos, Res(rc, o));

    fw::scm = {};
    fw::scm.exists = true;
    fw::scm.state = SERVICE_START_PENDING;
    fw::scm.onQuery = [](fw::Scm& s) {
        if (s.state == SERVICE_START_PENDING && s.queries > 5) s.state = SERVICE_RUNNING;
        if (s.state == SERVICE_STOP_PENDING && s.queries > 5) s.state = SERVICE_STOPPED;
    };
    rc = Run(L"uninstall");
    o = fw::Output();
    CHECKM(rc == 0 && fw::scm.stops == 1, Res(rc, o));
}

#ifndef RDB_BASELINE
TEST("R03", "Entfernen des Dienstes: laesst sich ein Image nicht speichern, bleibt alles, ausser mit discard")
{
    HostRun h(true);   // echter Dienstteil hinter der echten Pipe dieser Testinstanz
    REQUIRE(h.ok);
    const std::wstring img = Work() + L"\\t.img";
    REQUIRE(h.Create(L'T', { { L"image", img }, { L"saveimage", L"1" }, { L"cache", L"0" } }));
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\a.txt", Fill(1000, 1))));
    fw::scm.exists = true;
    fw::scm.state = SERVICE_RUNNING;
    fw::scm.onQuery = [](fw::Scm& s) { if (s.state == SERVICE_STOP_PENDING) s.state = SERVICE_STOPPED; };
    hook::moveFile.Arm(0, 1000);
    int rc = Run(L"uninstall");
    CHECKM(rc == 7 && !fw::scm.deleted && fw::scm.stops == 0, Res(rc, fw::Output()));
    std::vector<BYTE> d;
    REQUIRE(h.Fs(L'T') != nullptr);
    CHECK(NT_SUCCESS(GetFile(*h.Fs(L'T'), L"\\a.txt", d)) && d == Fill(1000, 1));
    rc = Run(L"uninstall", L"discard");
    CHECKM(rc == 0 && fw::scm.deleted, Res(rc, fw::Output()));
    hook::moveFile.Off();
    // speichern geht wieder: ohne discard, Image wird geschrieben
    fw::scm = {};
    fw::scm.exists = true;
    fw::scm.state = SERVICE_RUNNING;
    fw::scm.onQuery = [](fw::Scm& s) { if (s.state == SERVICE_STOP_PENDING) s.state = SERVICE_STOPPED; };
    rc = Run(L"uninstall");
    CHECKM(rc == 0 && ExistsFile(img), Res(rc, fw::Output()));
    CHECK(h.List(L'T')[L"state"] == L"dismounted");
}

TEST("R03", "vor dem Anhalten: offene Dateien stoeren nicht, ein Abbruch haengt schon ausgehaengte Laufwerke wieder ein")
{
    HostRun h(true);
    REQUIRE(h.ok);
    for (wchar_t l : { L'O', L'P' })
        REQUIRE(h.Create(l, { { L"image", Work() + L"\\" + l + L".img" }, { L"saveimage", L"1" }, { L"cache", L"0" }, { L"loadimage", L"1" } }));
    REQUIRE(h.Create(L'T'));   // ohne Image: bleibt unberuehrt
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'O'), L"\\o.txt", Fill(100, 1))));
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'P'), L"\\p.txt", Fill(100, 2))));
    std::wstring err;
    {
        Open o(*h.Fs(L'P'), L"\\p.txt");
        REQUIRE(NT_SUCCESS(o.st));
        CHECKM(UnmountBeforeStop(nullptr, err), U8(err));
        CHECK(h.List(L'O')[L"state"] == L"dismounted" && h.List(L'P')[L"state"] == L"mounted" && h.List(L'T')[L"state"] == L"mounted");
        CHECK(ExistsFile(Work() + L"\\P.img"));
    }
    h.Do(Msg(L"MOUNT", { { L"letter", L"O" } }));
    PutFile(*h.Fs(L'P'), L"\\neu.txt", Fill(10, 3));
    DeleteFileW((Work() + L"\\P.img").c_str());
    CreateDirectoryW((Work() + L"\\P.img").c_str(), nullptr);   // P laesst sich nicht speichern
    std::vector<std::wstring> asked;
    CHECK(!UnmountBeforeStop([&](const std::wstring& w) { asked.push_back(w); return false; }, err));
    CHECKM(asked.size() == 1 && err.rfind(L"P: ", 0) == 0, U8(err));
    CHECK(h.List(L'O')[L"state"] == L"mounted" && h.List(L'P')[L"state"] == L"mounted");
    std::vector<BYTE> d;
    CHECK(NT_SUCCESS(GetFile(*h.Fs(L'O'), L"\\o.txt", d)) && d == Fill(100, 1));
    CHECK(UnmountBeforeStop([&](const std::wstring&) { return true; }, err));
    RemoveDirectoryW((Work() + L"\\P.img").c_str());
}
TEST("R03", "vor dem Anhalten: Laufwerke ohne \"beim Einhaengen laden\" werden nur gespeichert und nie leer zurueckgebracht")
{
    HostRun h(true);
    REQUIRE(h.ok);
    const std::wstring o = Work() + L"\\O.img", p = Work() + L"\\P.img", q = Work() + L"\\Q.img";
    REQUIRE(h.Create(L'O', { { L"image", o }, { L"cache", L"0" }, { L"loadimage", L"0" } }));
    REQUIRE(h.Create(L'P', { { L"image", p }, { L"cache", L"0" } }));
    REQUIRE(h.Create(L'Q', { { L"image", q }, { L"cache", L"0" } }));
    for (wchar_t l : { L'O', L'P', L'Q' }) REQUIRE(NT_SUCCESS(PutFile(*h.Fs(l), L"\\a.txt", Fill(1000, (BYTE)l))));
    CreateDirectoryW(q.c_str(), nullptr);   // Q laesst sich nicht speichern -> Abbruch
    std::wstring err;
    auto no = [&](const std::wstring&) { fake::failMount = 1; return false; };   // ... und P nicht wieder einhaengen
    CHECK(!UnmountBeforeStop(no, err));
    CHECKM(err.find(L"P: ist gespeichert, ließ sich aber nicht wieder einhängen") != std::wstring::npos, U8(err));
    std::vector<BYTE> d;
    REQUIRE(h.Fs(L'O') && h.Fs(L'Q'));
    CHECK(NT_SUCCESS(GetFile(*h.Fs(L'O'), L"\\a.txt", d)) && d == Fill(1000, (BYTE)L'O'));
    CHECK(ExistsFile(o) && h.List(L'P')[L"state"] != L"mounted");
    CHECK(h.Do(Msg(L"MOUNT", { { L"letter", L"P" } })).IsOk());
    CHECK(NT_SUCCESS(GetFile(*h.Fs(L'P'), L"\\a.txt", d)) && d == Fill(1000, (BYTE)L'P'));
    RemoveDirectoryW(q.c_str());
    CHECK(UnmountBeforeStop(nullptr, err));
    CHECK(h.List(L'O')[L"state"] == L"mounted" && h.List(L'P')[L"state"] == L"dismounted" && h.List(L'Q')[L"state"] == L"dismounted");
}
TEST("R03", "vor dem Anhalten: Dienst laeuft, gibt aber keine Auskunft -> fragen statt weitermachen")
{
    std::wstring err;
    CHECK(UnmountBeforeStop(nullptr, err) && err.empty());   // kein Dienst: nichts zu tun
    if (IsUserAnAdmin()) { Note("Rest uebersprungen: Testprogramm laeuft mit Administratorrechten"); return; }
    IniOf(L"AllowUser", L"0");
    HostRun h(true);
    REQUIRE(h.ok);
    int asked = 0;
    CHECK(!UnmountBeforeStop(nullptr, err) && !err.empty());
    CHECK(!UnmountBeforeStop([&](const std::wstring& w) { asked += !w.empty(); return false; }, err));
    CHECK(UnmountBeforeStop([&](const std::wstring& w) { asked += !w.empty(); return true; }, err));
    CHECK(asked == 2);
}
TEST("R03", "Entfernen des Dienstes ohne die noetigen Rechte: Laufwerke bleiben eingehaengt")
{
    HostRun h(true);
    REQUIRE(h.ok);
    REQUIRE(h.Create(L'T', { { L"image", Work() + L"\\t.img" } }));
    fw::scm.exists = true;
    fw::scm.state = SERVICE_RUNNING;
    fw::scm.openErr = ERROR_ACCESS_DENIED;
    int rc = Run(L"uninstall");
    CHECKM(rc == 4 && fw::scm.stops == 0, Res(rc, fw::Output()));
    CHECK(h.List(L'T')[L"state"] == L"mounted");
}
TEST("R03", "Beenden: laesst sich kein Hilfsthread anlegen, wird trotzdem gespeichert")
{
    hook::FailNew(0);
    { PendingPing p(SERVICE_STOP_PENDING); }
    CHECK(hook::NewHits() == 1);
    hook::NewOff();
}
#endif
