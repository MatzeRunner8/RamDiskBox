// R08: Einstellungen vollstaendig gespeichert oder Fehler. R11: gleichzeitiges Anlegen. R13: Bezeichnung.
// Dazu: Warnungen je Ursache, Netzwerkfreigaben, Attribute.
#include "harness.h"
using namespace rdb;
using namespace t;

static std::wstring Img(const wchar_t* n) { return Work() + L"\\" + n; }
static Message Cmd(HostRun& h, const wchar_t* c, wchar_t l, std::initializer_list<std::pair<const wchar_t*, std::wstring>> kv = {})
{
    Message m = Msg(c, kv);
    m.args[L"letter"] = Letter(l);
    return h.Do(m);
}
static std::wstring IniGet(const wchar_t* sec, const wchar_t* key)
{
    std::vector<wchar_t> b(70000);
    GetPrivateProfileStringW(sec, key, L"<fehlt>", b.data(), (DWORD)b.size(), ServicePath(kConfigFile).c_str());
    return b.data();
}
static const wchar_t* kCfg[] = { L"size", L"label", L"folders", L"image", L"loadimage", L"saveimage", L"compressimage", L"autosave",
    L"automount", L"ntfs", L"cache", L"wipe", L"compress", L"source", L"avexclude" };
// Stimmen LIST und INI fuer dieses Laufwerk ueberein (beide vorhanden und gleich oder beide nicht vorhanden)?
static std::string Mismatch(HostRun& h, wchar_t l)
{
    KV kv = h.List(l);
    std::wstring sec = L"Volume." + Letter(l);
    if (kv.empty()) return IniGet(sec.c_str(), L"size") == L"<fehlt>" ? "" : "INI hat Abschnitt, LIST nicht";
    for (auto k : kCfg)
        if (IniGet(sec.c_str(), k) != kv[k]) return U8(std::wstring(k) + L": INI '" + IniGet(sec.c_str(), k).substr(0, 60) + L"', LIST '" + kv[k].substr(0, 60) + L"'");
    return "";
}

TEST("R08", "320 Ordnernamen (ueber 4096 Zeichen) ueberstehen den Neustart")
{
    std::wstring folders;
    for (int i = 0; i < 320; i++) {
        wchar_t b[32];
        swprintf_s(b, L"%sOrdner-%08d", i ? L";" : L"", i);
        folders += b;
    }
    Note("%zu Zeichen", folders.size());
    {
        HostRun h;
        REQUIRE(h.ok);
        REQUIRE(h.Create(L'T', { { L"folders", folders } }));
        CHECK(h.Fs(L'T')->Stats().dirs == 320);
        h.Stop();
    }
    HostRun h;
    REQUIRE(h.ok && h.Fs(L'T'));
    CHECK(h.List(L'T')[L"folders"] == folders);
    CHECK(h.Fs(L'T')->Stats().dirs == 320);
}
TEST("R08", "Sonderfaelle: Leerzeichen, Anfuehrungszeichen, zu lang, Zeilenumbruch")
{
    {
        HostRun h;
        REQUIRE(h.ok);
        REQUIRE(h.Create(L'T', { { L"label", L" \"Quer\" " } }));
        REQUIRE(h.Create(L'P', { { L"label", L"\"ganz\"" } }));
        Message r = h.Do(Msg(L"CREATE", { { L"letter", L"X" }, { L"size", U64(64ull << 20) }, { L"folders", std::wstring(33000, L'a') } }));
        CHECK(!r.IsOk());
        r = h.Do(Msg(L"CREATE", { { L"letter", L"X" }, { L"size", U64(64ull << 20) }, { L"label", L"a\r\n[Service]\r\nAllowUser=1" } }));
        CHECK(!r.IsOk());
        CHECK(h.List(L'X').empty() && !h.Fs(L'X'));
        h.Stop();
    }
    HostRun h;
    REQUIRE(h.ok);
    CHECKM(h.List(L'T')[L"label"] == L" \"Quer\" ", U8(h.List(L'T')[L"label"]));
    CHECKM(h.List(L'P')[L"label"] == L"\"ganz\"", U8(h.List(L'P')[L"label"]));
    CHECK(h.List(L'X').empty());
}
TEST("R08", "INI nicht beschreibbar: CREATE, UPDATE, RESIZE, SAVE und DELETE melden Fehler und aendern nichts")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(h.Create(L'T', { { L"label", L"Alt" } }));
    std::wstring ini = ServicePath(kConfigFile);
    for (int kind = 0; kind < 3; kind++) {   // schreibgeschuetzt; Fehler sofort; Fehler nach einigen Werten
        std::string w = std::to_string(kind);
        auto on = [&] {
            if (kind == 0) SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_READONLY);
            else hook::iniWrite.Arm(kind == 1 ? 0 : 5, kind == 1 ? 100000 : 1);
        };
        auto off = [&] { SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_NORMAL); hook::iniWrite.Off(); };
        auto bytes = ReadBytes(ini);
        KV before = h.List(L'T');
        auto expect = [&](const char* what, const Message& r) {
            off();
            CHECKM(!r.IsOk(), w + " " + what);
            KV now = h.List(L'T');
            for (auto k : kCfg) CHECKM(now[k] == before[k], w + " " + what + " " + U8(k));
            CHECKM(now[L"capacity"] == before[L"capacity"], w + " " + what);
            CHECKM(ReadBytes(ini) == bytes, w + " " + what + ": INI veraendert");
            if (!r.IsOk() && kind == 0) Note("%s: %s", what, U8(r.Get(L"message")).c_str());
        };
        on(); expect("CREATE", h.Do(Msg(L"CREATE", { { L"letter", L"P" }, { L"size", U64(64ull << 20) } })));
        CHECKM(h.List(L'P').empty() && !h.Fs(L'P'), w);
        Cmd(h, L"DELETE", L'P', { { L"discard", L"1" } });
        on(); expect("UPDATE", Cmd(h, L"UPDATE", L'T', { { L"size", U64(80ull << 20) }, { L"label", L"Neu" }, { L"folders", L"A;B" }, { L"compress", L"max" }, { L"autosave", L"7" }, { L"ntfs", L"0" }, { L"wipe", L"1" } }));
        if (kind < 2) { on(); expect("RESIZE", Cmd(h, L"RESIZE", L'T', { { L"size", U64(96ull << 20) } })); }
        if (kind < 2) { on(); expect("SAVE", Cmd(h, L"SAVE", L'T', { { L"path", Img(L"neu.img") } })); }
        if (kind < 2) {
            on();
            Message r = Cmd(h, L"DELETE", L'T');
            off();
            CHECKM(!r.IsOk() && !h.List(L'T').empty(), w + " DELETE");
            Cmd(h, L"MOUNT", L'T');
        }
        if (h.List(L'T').empty()) { h.Create(L'T', { { L"label", L"Alt" } }); }
    }
    CHECK(Cmd(h, L"UPDATE", L'T', { { L"size", U64(80ull << 20) }, { L"label", L"Neu" } }).IsOk());
    CHECKM(Mismatch(h, L'T').empty(), Mismatch(h, L'T'));
}
static std::string g_stage;
TEST("R08", "Speichermangel an jeder Stelle von CREATE/UPDATE/DELETE: LIST und INI stimmen immer ueberein")
{
    HostRun h;
    REQUIRE(h.ok);
    long n[3] = {};
    for (int op = 0; op < 3; op++)
        for (long k = 0; k < 5000; k++) {
            g_stage = "Befehl " + std::to_string(op) + ", Stelle " + std::to_string(k);
            if (op == 0) Cmd(h, L"DELETE", L'T', { { L"force", L"1" }, { L"discard", L"1" } });
            else if (h.List(L'T').empty()) REQUIRE(h.Create(L'T', { { L"label", L"Alt" } }));
            else REQUIRE(Cmd(h, L"UPDATE", L'T', { { L"size", U64(64ull << 20) }, { L"label", L"Alt" } }).IsOk());
            Message m = op == 0 ? Msg(L"CREATE", { { L"letter", L"T" }, { L"size", U64(64ull << 20) }, { L"label", L"eine laengere Bezeichnung hier" }, { L"folders", L"Ein langer Ordnername;Noch ein langer Ordnername" } })
                      : op == 1 ? Msg(L"UPDATE", { { L"letter", L"T" }, { L"size", U64(80ull << 20) }, { L"label", L"eine andere lange Bezeichnung" }, { L"folders", L"Ein langer Ordnername;Noch ein langer Ordnername" } })
                                : Msg(L"DELETE", { { L"letter", L"T" } });
            hook::FailNew(k);
            bool ok = false;
            try { ok = h.Do(m).IsOk(); }
            catch (const std::bad_alloc&) {}
            catch (const std::exception& e) { hook::NewOff(); Fail("t_config.cpp", __LINE__, g_stage + ": " + e.what()); return; }   // ClientThread meldet dann einen internen Fehler
            long hits = hook::NewHits();
            hook::NewOff();
            std::string bad = Mismatch(h, L'T');
            KV kv = h.List(L'T');
            if (bad.empty() && op != 2 && !kv.empty() && kv[L"state"] == L"mounted" && kv[L"capacity"] != kv[L"size"]) bad = "capacity " + U8(kv[L"capacity"]) + " size " + U8(kv[L"size"]);
            if (bad.empty() && ok && (op == 2) != kv.empty()) bad = "Erfolg gemeldet, aber nicht ausgefuehrt";
            if (!bad.empty()) { Fail("t_config.cpp", __LINE__, "Befehl " + std::to_string(op) + ", Stelle " + std::to_string(k) + ": " + bad); break; }
            if (!hits) { n[op] = k; break; }
        }
    Note("Fehlerstellen: CREATE %ld, UPDATE %ld, DELETE %ld", n[0], n[1], n[2]);
    CHECK(n[0] > 10 && n[1] > 10 && n[2] > 3);
}
TEST("R08", "lange Freigabedaten ueberstehen den Neustart; Lesefehler loeschen nichts")
{
    ShareDef d;
    d.name = L"Projekte";
    d.path = L"T:\\Projekte";
    d.remark = L" Bemerkung mit \"Zeichen\" ";
    d.sddl = L"D:";
    for (int i = 0; i < 150; i++) d.sddl += L"(A;;0x1200a9;;;S-1-5-21-1111111111-2222222222-3333333333-" + std::to_wstring(1000 + i) + L")";
    Note("SDDL %zu Zeichen", d.sddl.size());
    {
        HostRun h;
        REQUIRE(h.ok);
        REQUIRE(h.Create(L'T'));
        auto v = h.h->Get(L'T');
        hook::shareFlags = 0x800;
        { std::lock_guard<std::mutex> g(v->op); h.h->CaptureShares(*v, { d }); }
        std::wstring stored = IniGet(L"Shares.T", L"Projekte");
        ShareDef r;
        CHECK(ShareDef::Decode(d.name, stored, r));
        CHECK(r.sddl == d.sddl && r.remark == d.remark && r.path == d.path && r.flags == 0x800);
        // Einstellungen gerade nicht lesbar: der zuletzt gueltige Wert bleibt
        hook::shareInfo.Arm(0, 1000);
        { std::lock_guard<std::mutex> g(v->op); h.h->CaptureShares(*v, { d }); }
        CHECK(IniGet(L"Shares.T", L"Projekte") == stored);
        ShareDef neu = d;
        neu.name = L"Neu";
        { std::lock_guard<std::mutex> g(v->op); h.h->CaptureShares(*v, { d, neu }); }
        CHECK(IniGet(L"Shares.T", L"Neu") == L"<fehlt>");   // erst merken, wenn alles bekannt ist
        hook::shareInfo.Off();
        { std::lock_guard<std::mutex> g(v->op); h.h->CaptureShares(*v, { d, neu }); }
        CHECK(ShareDef::Decode(L"Neu", IniGet(L"Shares.T", L"Neu"), r) && r.flags == 0x800);
        CHECK(h.List(L'T')[L"shares"] == L"Neu;Projekte" || h.List(L'T')[L"shares"] == L"Projekte;Neu");
        { std::lock_guard<std::mutex> g(v->op); h.h->CaptureShares(*v, { neu }); }   // vom Benutzer entfernt
        CHECK(IniGet(L"Shares.T", L"Projekte") == L"<fehlt>");
        { std::lock_guard<std::mutex> g(v->op); h.h->CaptureShares(*v, { d }); }
        h.Stop();
    }
    {
        HostRun p;                                               // portabel: stellt nie Freigaben wieder her
        REQUIRE(p.ok);
        CHECK(p.List(L'T')[L"shareswaiting"].empty());
    }
    HostRun h(true);
    REQUIRE(h.ok);
    CHECK(h.List(L'T')[L"shares"].empty());                  // noch keine wirklich gesehen
    CHECK(h.List(L'T')[L"shareswaiting"] == L"Projekte");
    REQUIRE(Cmd(h, L"DELETE", L'T').IsOk());
    CHECK(IniGet(L"Shares.T", L"Projekte") == L"<fehlt>");
}

TEST("R11", "12 gleichzeitige CREATE fuer einen Buchstaben, 9 Runden: genau einer gewinnt, INI = LIST")
{
    HostRun h;
    REQUIRE(h.ok);
    int wrong = 0;
    for (int round = 0; round < 9; round++) {
        const bool mount = round % 3 != 0;   // jede dritte Runde nur anlegen, nicht einhaengen
        fake::mountDelayMs = 5 * (round % 3);
        std::atomic<int> ok{ 0 }, go{ 0 };
        std::vector<std::thread> th;
        for (int i = 0; i < 12; i++)
            th.emplace_back([&, i] {
                Message m = Msg(L"CREATE", { { L"letter", L"T" }, { L"size", U64((64ull + i) << 20) }, { L"label", L"L" + std::to_wstring(i) }, { L"mount", mount ? L"1" : L"0" } });
                go++;
                while (go < 12) YieldProcessor();
                if (h.Do(m).IsOk()) ok++;
            });
        for (auto& x : th) x.join();
        fake::mountDelayMs = 0;
        KV kv = h.List(L'T');
        if (ok != 1 || kv.empty() || !Mismatch(h, L'T').empty() || (h.Fs(L'T') != nullptr) != mount ||
            (mount && h.Fs(L'T')->Stats().capacity != ToU64(kv[L"size"]))) {
            if (!wrong++) Note("Runde %d: %d Gewinner, %s", round, ok.load(), Mismatch(h, L'T').c_str());
        }
        REQUIRE(Cmd(h, L"DELETE", L'T').IsOk());
        CHECKM(Mismatch(h, L'T').empty(), Mismatch(h, L'T'));
    }
    CHECKM(wrong == 0, std::to_string(wrong) + " von 9 Runden falsch");
}
TEST("R11", "Anlegen, Loeschen, Aendern, Umbenennen, Anzeigen gleichzeitig: keine Geister, INI = LIST")
{
    HostRun h;
    REQUIRE(h.ok);
    std::atomic<bool> stop{ false };
    std::atomic<int> n{ 0 };
    std::vector<std::thread> th;
    const wchar_t letters[] = { L'O', L'P', L'T' };
    for (int i = 0; i < 8; i++)
        th.emplace_back([&, i] {
            unsigned s = 77 + i;
            while (!stop) {
                s = s * 1103515245 + 12345;
                wchar_t l = letters[(s >> 16) % 3], l2 = letters[(s >> 20) % 3];
                switch ((s >> 24) % 7) {
                case 0: case 1: h.Do(Msg(L"CREATE", { { L"letter", Letter(l) }, { L"size", U64(64ull << 20) }, { L"label", L"C" + std::to_wstring(i) } })); break;
                case 2: Cmd(h, L"DELETE", l); break;
                case 3: Cmd(h, L"UPDATE", l, { { L"size", U64((64ull + i) << 20) }, { L"label", L"U" + std::to_wstring(i) } }); break;
                case 4: Cmd(h, L"DISMOUNT", l); h.Do(Msg(L"UPDATE", { { L"letter", Letter(l2) }, { L"from", Letter(l) }, { L"size", U64(64ull << 20) } })); break;
                case 5: Cmd(h, L"MOUNT", l); break;
                case 6: h.Do(Msg(L"LIST")); break;
                }
                n++;
            }
        });
    Sleep(4000);
    stop = true;
    for (auto& x : th) x.join();
    Note("%d Auftraege", n.load());
    std::map<wchar_t, KV> before;
    for (wchar_t l : letters) {
        CHECKM(Mismatch(h, l).empty(), Mismatch(h, l));
        before[l] = h.List(l);
        if (h.Fs(l)) CHECK(h.Fs(l)->Options().letter == l);
    }
    h.Stop();
    HostRun h2;
    REQUIRE(h2.ok);
    for (wchar_t l : letters) CHECK(h2.List(l)[L"size"] == before[l][L"size"] && h2.List(l)[L"label"] == before[l][L"label"]);
}

static void ExplorerRename(HostRun& h, wchar_t l, const wchar_t* label)
{
    std::wstring s = label;
    FSP_FSCTL_VOLUME_INFO vi{};
    RamFs::SetVolumeLabel(h.Fs(l)->fs_, s.data(), &vi);
}
static std::wstring LiveLabel(HostRun& h, wchar_t l)
{
    FSP_FSCTL_VOLUME_INFO vi{};
    RamFs::GetVolumeInfo(h.Fs(l)->fs_, &vi);
    return std::wstring(vi.VolumeLabel, vi.VolumeLabelLength / sizeof(WCHAR));
}
TEST("R13", "Bezeichnung: Aenderung im Programm sofort sichtbar, spaetere Aenderung im Explorer gewinnt und bleibt")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(h.Create(L'T', { { L"label", L"Alt" } }));
    // 1. Programm aendert
    REQUIRE(Cmd(h, L"UPDATE", L'T', { { L"size", U64(64ull << 20) }, { L"label", L"Programm" } }).IsOk());
    CHECKM(LiveLabel(h, L'T') == L"Programm", U8(LiveLabel(h, L'T')));
    REQUIRE(Cmd(h, L"DISMOUNT", L'T').IsOk() && Cmd(h, L"MOUNT", L'T').IsOk());
    CHECKM(LiveLabel(h, L'T') == L"Programm", U8(LiveLabel(h, L'T')));
    // 2. Explorer aendert; danach speichert der Dialog (mit der Bezeichnung aus LIST) etwas anderes
    ExplorerRename(h, L'T', L"Explorer");
    KV kv = h.List(L'T');
    CHECKM(kv[L"label"] == L"Explorer", U8(kv[L"label"]));
    REQUIRE(Cmd(h, L"UPDATE", L'T', { { L"size", U64(80ull << 20) }, { L"label", kv[L"label"] } }).IsOk());
    CHECKM(LiveLabel(h, L'T') == L"Explorer", U8(LiveLabel(h, L'T')));
    REQUIRE(Cmd(h, L"DISMOUNT", L'T').IsOk());
    CHECK(h.List(L'T')[L"label"] == L"Explorer");
    // 3. beide Reihenfolgen, leere und lange Bezeichnung
    REQUIRE(Cmd(h, L"MOUNT", L'T').IsOk());
    ExplorerRename(h, L'T', L"E2");
    REQUIRE(Cmd(h, L"UPDATE", L'T', { { L"size", U64(80ull << 20) }, { L"label", L"P2" } }).IsOk());
    CHECK(LiveLabel(h, L'T') == L"P2");
    ExplorerRename(h, L'T', L"");
    CHECK(h.List(L'T')[L"label"].empty());
    REQUIRE(Cmd(h, L"DISMOUNT", L'T').IsOk() && Cmd(h, L"MOUNT", L'T').IsOk());
    CHECK(LiveLabel(h, L'T').empty());
    CHECKM(Mismatch(h, L'T').empty(), Mismatch(h, L'T'));
}

TEST("R08", "Gesamtzaehler zuruecksetzen: ohne beschreibbare INI bleiben alle Werte, sonst sind alle null")
{
    HostRun h;
    REQUIRE(h.ok && h.Create(L'T'));
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\a.bin", TextLike(100000, 1))));
    auto life = [&] { return ToU64(h.Do(Msg(L"LIST")).Get(L"lifewritten")); };
    REQUIRE(life() >= 100000);
    for (long after : { 0, 1, 2 }) {
        auto before = life();
        auto bytes = ReadBytes(ServicePath(kConfigFile));
        hook::iniWrite.Arm(after, 1);
        CHECK(!h.Do(Msg(L"LIFETIMERESET")).IsOk());
        hook::iniWrite.Off();
        CHECKM(life() == before, std::to_string(after) + ": " + std::to_string(life()));
        CHECKM(ReadBytes(ServicePath(kConfigFile)) == bytes, std::to_string(after));
    }
    CHECK(h.Do(Msg(L"LIFETIMERESET")).IsOk());
    CHECK(life() == 0 && IniGet(L"Stats", L"LifetimeWritten") == L"0" && IniGet(L"Stats", L"PeakWrite") == L"0");
}

TEST("W", "Automatisches Speichern: ein inzwischen von Hand gespeichertes Laufwerk kommt nicht gleich noch einmal dran")
{
    HostRun h;
    REQUIRE(h.ok);
    for (wchar_t l : { L'O', L'P' }) REQUIRE(h.Create(l, { { L"image", Work() + L"\\" + l + L".img" }, { L"autosave", L"60" } }));
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'O'), L"\\gross.bin", Random(20u << 20, 41))));
    auto o = h.h->Get(L'O'), p = h.h->Get(L'P');
    hook::writeDelayMs = 100;   // O zu speichern dauert ueber eine Sekunde
    { std::lock_guard<std::mutex> g(o->op); o->lastSaveTick = GetTickCount64() - 2 * 3600000; }
    for (int i = 0; i < 300 && !o->saving; i++) Sleep(10);
    REQUIRE(o->saving);
    REQUIRE(Cmd(h, L"SAVE", L'P').IsOk());
    REQUIRE(o->saving);         // P war fertig, bevor der Zeitgeber zu P kommt
    unsigned long long tick;
    { std::lock_guard<std::mutex> g(p->op); tick = p->lastSaveTick; }
    for (int i = 0; i < 1000 && o->saving; i++) Sleep(10);
    Sleep(1500);
    std::lock_guard<std::mutex> g(p->op);
    CHECKM(p->lastSaveTick == tick, std::to_string(p->lastSaveTick - tick) + " ms spaeter noch einmal");
}
TEST("W", "Warnungen je Ursache: gelungenes automatisches Speichern loescht nur die eigene")
{
    CreateDirectoryW((Work() + L"\\quelle").c_str(), nullptr);
    REQUIRE(WriteBytes(Work() + L"\\quelle\\gross.bin", Random(17u << 20, 40)));
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(h.Create(L'T', { { L"size", U64(16ull << 20) }, { L"image", Img(L"x.img") }, { L"autosave", L"1" }, { L"source", Work() + L"\\quelle" } }));
    std::wstring w0 = h.List(L'T')[L"lasterror"];
    CHECKM(w0.find(L"Quellordner") != std::wstring::npos, U8(w0));
    auto due = [&] { auto v = h.h->Get(L'T'); std::lock_guard<std::mutex> g(v->op); v->lastSaveTick = GetTickCount64() - 3600000; };
    auto wait = [&](bool want) {
        for (int i = 0; i < 50; i++) { if ((h.List(L'T')[L"lasterror"].find(L"Automatisches") != std::wstring::npos) == want) return true; Sleep(100); }
        return false;
    };
    hook::moveFile.Arm(0, 100000);
    due();
    CHECK(wait(true));
    CHECKM(h.List(L'T')[L"lasterror"].find(w0) != std::wstring::npos, U8(h.List(L'T')[L"lasterror"]));
    hook::moveFile.Off();
    due();
    CHECK(wait(false));
    CHECKM(h.List(L'T')[L"lasterror"] == w0, U8(h.List(L'T')[L"lasterror"]));
    // Wer das automatische Speichern abschaltet, braucht dessen Warnung nicht mehr
    hook::moveFile.Arm(0, 100000);
    due();
    CHECK(wait(true));
    REQUIRE(Cmd(h, L"UPDATE", L'T', { { L"size", U64(16ull << 20) }, { L"image", Img(L"x.img") }, { L"autosave", L"0" }, { L"source", Work() + L"\\quelle" } }).IsOk());
    CHECK(wait(false));
    hook::moveFile.Off();
}
TEST("A", "Attribute auf Normal setzen entfernt Schreibgeschuetzt und Versteckt; keine Aenderung bleibt keine")
{
    auto fs = MakeFs(L'T', 64ull << 20, 0);
    REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.txt", TextLike(100, 1))) && fs->EnsureFolder(L"Ordner"));
    for (const wchar_t* p : { L"\\a.txt", L"\\Ordner" }) {
        Open o(*fs, p);
        UINT32 dir = o.fi.FileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        FSP_FSCTL_FILE_INFO fi{};
        RamFs::SetBasicInfo(fs->fs_, o.ctx, FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | dir, 0, 0, 0, 0, &fi);
        CHECK(fi.FileAttributes == (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | dir));
        RamFs::SetBasicInfo(fs->fs_, o.ctx, INVALID_FILE_ATTRIBUTES, 0, 0, 0, 0, &fi);
        CHECK(fi.FileAttributes == (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | dir));
        RamFs::SetBasicInfo(fs->fs_, o.ctx, 0, 0, 0, 0, 0, &fi);   // so kommt FILE_ATTRIBUTE_NORMAL bei WinFsp an
        CHECKM(fi.FileAttributes == dir, std::to_string(fi.FileAttributes));
    }
}
