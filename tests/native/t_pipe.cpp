// R12: Pipe mit Fristen, langsamen und stummen Gegenstellen.
#include "harness.h"
#include "common/version.h"
#include <shlobj.h>
using namespace rdb;
using namespace t;

static HANDLE Connect()
{
    for (int i = 0; i < 50; i++) {
        HANDLE h = CreateFileW(PipeName(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD mode = PIPE_READMODE_MESSAGE;
            SetNamedPipeHandleState(h, &mode, nullptr, nullptr);
            return h;
        }
        Sleep(20);
    }
    return INVALID_HANDLE_VALUE;
}
static bool Ping(DWORD ms = 2000) { Message r; return PipeCall(Msg(L"PING"), r, nullptr, ms) && r.Get(L"version") == RDB_VERSION_W; }
static bool Send(HANDLE h, const Message& m)
{
    std::wstring s = m.Serialize();
    DWORD w;
    return WriteFile(h, s.data(), (DWORD)(s.size() * 2), &w, nullptr);
}


TEST("R12", "gewoehnliche Aufrufe, 8 Clients gleichzeitig, lange Antwort")
{
    HostRun h;
    REQUIRE(h.ok);
    CHECK(Ping());
    CHECK(ServiceReachable());
    std::atomic<int> bad{ 0 };
    std::vector<std::thread> th;
    for (int i = 0; i < 8; i++) th.emplace_back([&] { for (int k = 0; k < 60; k++) if (!Ping(5000)) bad++; });
    for (auto& x : th) x.join();
    CHECKM(bad == 0, std::to_string(bad));
    // LIST mit ueber 256 KiB: sechs Laufwerke mit langen Ordnerlisten
    std::wstring folders;
    while (folders.size() < 31000) folders += (folders.empty() ? L"" : L";") + std::wstring(200, L'o') + std::to_wstring(folders.size());
    for (wchar_t l : { L'O', L'P', L'Q', L'T', L'X', L'Y' }) REQUIRE(h.Create(l, { { L"folders", folders } }));
    Message r;
    std::wstring err;
    bool ok = PipeCall(Msg(L"LIST"), r, &err, 5000);
    CHECKM(ok, U8(err));
    CHECK(r.sections.size() == 6 && r.sections[5].second[L"folders"] == folders);
}
TEST("R12", "verzoegerte Antwort: der Aufrufer kehrt nach seiner Frist zurueck, der Auftrag laeuft weiter")
{
    HostRun h;
    REQUIRE(h.ok);
    fake::mountDelayMs = 1500;
    Message r;
    std::wstring err;
    unsigned long long t0 = GetTickCount64();
    bool ok = PipeCall(Msg(L"CREATE", { { L"letter", L"T" }, { L"size", U64(64ull << 20) } }), r, &err, 400);
    unsigned long long ms = GetTickCount64() - t0;
    CHECK(!ok);
    CHECKM(ms < 900, std::to_string(ms) + " ms");
    Note("%llu ms: %s", ms, U8(err).c_str());
    CHECK(Ping());   // andere Clients warten nicht mit
    for (int i = 0; i < 40 && !h.Fs(L'T'); i++) Sleep(100);
    CHECK(h.Fs(L'T') != nullptr);
}
TEST("R12", "stumme Clients und nicht abgeholte Antworten blockieren weder andere noch das Beenden")
{
    HostRun h;
    REQUIRE(h.ok);
    std::vector<HANDLE> c;
    for (int i = 0; i < 6; i++) c.push_back(Connect());                       // sagen nichts
    for (int i = 0; i < 4; i++) { c.push_back(Connect()); Send(c.back(), Msg(L"LIST")); }   // holen nichts ab
    HANDLE gone = Connect();                                                  // legt mittendrin auf
    Send(gone, Msg(L"LIST"));
    CloseHandle(gone);
    for (HANDLE x : c) CHECK(x != INVALID_HANDLE_VALUE);
    CHECK(Ping());
    unsigned long long t0 = GetTickCount64();
    h.Stop();
    unsigned long long ms = GetTickCount64() - t0;
    CHECKM(ms < 4000, std::to_string(ms) + " ms");
    Note("Beenden: %llu ms", ms);
    for (HANDLE x : c) CloseHandle(x);
}
TEST("R12", "Beenden waehrend einer laufenden Anfrage: sie wird fertig und beantwortet, dann erst Schluss")
{
    HostRun h;
    REQUIRE(h.ok);
    fake::mountDelayMs = 1200;
    bool ok = false;
    std::wstring err;
    std::thread th([&] { Message r; ok = PipeCall(Msg(L"CREATE", { { L"letter", L"T" }, { L"size", U64(64ull << 20) } }), r, &err, 8000); });
    Sleep(300);
    h.Stop();
    th.join();
    CHECKM(ok, U8(err));
    CHECK(!fake::Mounted(L'T'));   // danach ordentlich ausgehaengt
}
TEST("R12", "QUIT ueber die Pipe: Antwort kommt an")
{
    for (int i = 0; i < 20; i++) {
        HostRun h;
        REQUIRE(h.ok);
        std::wstring err;
        Message r;
        bool ok = false;
        std::thread th([&] { WaitForSingleObject(h.h->StopEvent(), 5000); h.Stop(); });
        ok = PipeCall(Msg(L"QUIT"), r, &err, 3000);
        th.join();
        CHECKM(ok, U8(err));
    }
}
TEST("R12", "kaputte und uebergrosse Anfragen")
{
    HostRun h;
    REQUIRE(h.ok);
    HANDLE a = Connect();
    DWORD w;
    WriteFile(a, "\x01", 1, &w, nullptr);
    HANDLE b = Connect();
    std::vector<wchar_t> big(300 * 1024, L'x');
    WriteFile(b, big.data(), (DWORD)(big.size() * 2), &w, nullptr);
    std::vector<wchar_t> buf(65536);
    DWORD n = 0;
    ReadFile(b, buf.data(), (DWORD)buf.size() * 2, &n, nullptr);
    CHECK(Ping());
    CloseHandle(a);
    CloseHandle(b);
    CHECK(Ping());
}
TEST("R12", "Speichermangel in allen Threads des Dienstes: Anfragen duerfen scheitern, Prozess und Inhalte bleiben")
{
    hook::Calm calm;   // dieser Thread bekommt immer Speicher
    HostRun h;
    REQUIRE(h.ok && h.Create(L'T'));
    auto d = TextLike(300000, 60);
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\a.bin", d)));
    int answered = 0, lost = 0, gone = 0;
    for (int perMille : { 20, 100, 300, 700 }) {
        hook::newStorm = perMille;
        unsigned long long end = GetTickCount64() + 1500;
        while (GetTickCount64() < end) {
            if (Ping(300)) answered++; else { lost++; gone += GetLastError() == ERROR_FILE_NOT_FOUND; }
        }
        hook::newStorm = 0;
        CHECKM(Ping(1000), std::to_string(perMille));   // danach sofort wieder da
    }
    Note("%d beantwortet, %d ohne Antwort", answered, lost);
    CHECK(answered > 20 && lost > 20);
    CHECKM(gone == 0, std::to_string(gone) + "-mal schien der Dienst beendet");
    std::vector<BYTE> g;
    CHECK(NT_SUCCESS(GetFile(*h.Fs(L'T'), L"\\a.bin", g)) && g == d);
}
#ifndef RDB_BASELINE
TEST("R12", "Dienst: \"Benutzer duerfen steuern\" gilt sofort, nicht erst nach einem Neustart")
{
    if (IsUserAnAdmin()) { Note("uebersprungen: Testprogramm laeuft mit Administratorrechten"); return; }
    HostRun h(true);
    REQUIRE(h.ok && Ping());
    HANDLE own = h.h->CreatePipeInstance();   // so eine Instanz hat ClientThread, wenn er SETTINGS beantwortet
    REQUIRE(own != INVALID_HANDLE_VALUE && DisconnectNamedPipe(own));   // soll selbst keine Verbindung annehmen
    Message r;
    std::wstring err;
    for (int i = 0; i < 2; i++) {
        REQUIRE(h.Do(Msg(L"SETTINGS", { { L"allowuser", L"0" } })).IsOk());
        h.h->UpdatePipeSecurity(own);
        CHECK(!PipeCall(Msg(L"LIST"), r, &err, 2000) && GetLastError() == ERROR_ACCESS_DENIED);
        CHECKM(err.find(L"verweigert") != std::wstring::npos, U8(err));
        for (auto c : { L"PING", L"LIST", L"MOUNT", L"QUIT" }) CHECK(!h.Do(Msg(c), false).IsOk());   // vorher verbunden
        CHECK(h.Do(Msg(L"PING"), true).IsOk());
        REQUIRE(h.Do(Msg(L"SETTINGS", { { L"allowuser", L"1" } })).IsOk());
        h.h->UpdatePipeSecurity(own);
        CHECK(Ping());
    }
    CloseHandle(own);
}
#endif
TEST("R12", "zweite Instanz wird abgewiesen, auch waehrend des Ladens; danach Neustart moeglich")
{
    {
        HostRun h;
        REQUIRE(h.ok);
        HostRun h2;
        CHECK(!h2.ok && !h2.err.empty());
        CHECK(Ping());
    }
    HostRun h3;
    CHECK(h3.ok);
}
