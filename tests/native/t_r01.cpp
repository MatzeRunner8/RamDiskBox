// R01: Komprimierte Bloecke zweier Laufwerke duerfen im Lese-Zwischenspeicher nie verwechselt werden.
#include "harness.h"
using namespace rdb;
using namespace t;

static const unsigned long long kCap = 64ull << 20;

// Datei anlegen, komprimieren, beide Laufwerke nacheinander im selben Thread sichern, Images laden, vergleichen
static bool SaveTwoAndCompare(size_t size, int level, bool compressImage, bool secondOnNewThread, const char** why)
{
    *why = "";
    std::vector<BYTE> a = Fill(size, 'A'), b = Fill(size, 'B');
    auto f1 = MakeFs(L'O', kCap, level), f2 = MakeFs(L'P', kCap, level);
    if (!f1 || !f2) { *why = "Create"; return false; }
    if (!NT_SUCCESS(PutFile(*f1, L"\\datei.txt", a)) || !NT_SUCCESS(PutFile(*f2, L"\\datei.txt", b))) { *why = "PutFile"; return false; }
    if (level && (!CompressNow(*f1) || !CompressNow(*f2))) { *why = "CompressNow"; return false; }
    if (level && size >= 1024 && (!CompressedChunks(*f1) || !CompressedChunks(*f2))) { *why = "nicht komprimiert"; return false; }
    std::wstring p1 = Work() + L"\\eins.img", p2 = Work() + L"\\zwei.img", err;
    bool s1 = false, s2 = false;
    std::thread th([&] {
        s1 = f1->SaveImage(p1, compressImage, err);
        if (!secondOnNewThread) s2 = f2->SaveImage(p2, compressImage, err);
    });
    th.join();
    if (secondOnNewThread) std::thread([&] { s2 = f2->SaveImage(p2, compressImage, err); }).join();
    if (!s1 || !s2) { *why = "SaveImage"; return false; }
    auto l1 = MakeFs(L'O', kCap, 0), l2 = MakeFs(L'P', kCap, 0);
    if (!Loaded(l1->LoadImage(p1, err)) || !Loaded(l2->LoadImage(p2, err))) { *why = "LoadImage"; return false; }
    std::vector<BYTE> r1, r2;
    GetFile(*l1, L"\\datei.txt", r1);
    GetFile(*l2, L"\\datei.txt", r2);
    if (r1 != a) { *why = "Datei 1 anders"; return false; }
    if (r2 != b) { *why = "Datei 2 anders"; return false; }
    return true;
}

static void Matrix(size_t size, std::initializer_list<int> levels, int reps, bool newThread)
{
    int runs = 0, bad = 0;
    for (int level : levels)
        for (bool ci : { true, false })
            for (int r = 0; r < reps; r++) {
                const char* why;
                runs++;
                if (!SaveTwoAndCompare(size, level, ci, newThread, &why)) {
                    if (!bad++) Note("Stufe %d, Image-Komprimierung %d: %s", level, ci, why);
                }
            }
    Note("%d Laeufe, davon falsch: %d", runs, bad);
    CHECK(bad == 0);
}

TEST("R01", "Matrix 3000 Bytes, Stufen 1-3, Image komprimiert/roh, je 3x (ein Thread)") { Matrix(3000, { 1, 2, 3 }, 3, false); }
TEST("R01", "Kontrolle 3000 Bytes ohne RAM-Komprimierung") { Matrix(3000, { 0 }, 3, false); }
TEST("R01", "Kontrolle 4096 Bytes, Stufen 0-3") { Matrix(4096, { 0, 1, 2, 3 }, 3, false); }
TEST("R01", "Kontrolle: zweites Image in neuem Thread") { Matrix(3000, { 0, 1, 2, 3 }, 3, true); Matrix(4096, { 0, 1, 2, 3 }, 3, true); }
TEST("R01", "grosse Datei mit angebrochenem letzten Block") { Matrix(65536 * 3 + 3000, { 1, 2, 3 }, 2, false); }

TEST("R01", "umgekehrte Reihenfolge und erneutes Speichern im selben Thread")
{
    for (int level : { 1, 2, 3 }) {
        auto a = TextLike(3000, 1), b = TextLike(3000, 2);
        auto f1 = MakeFs(L'O', kCap, level), f2 = MakeFs(L'P', kCap, level);
        PutFile(*f1, L"\\x", a);
        PutFile(*f2, L"\\x", b);
        REQUIRE(CompressNow(*f1) && CompressNow(*f2));
        std::wstring err;
        for (int round = 0; round < 2; round++) {
            REQUIRE(f2->SaveImage(Work() + L"\\2.img", true, err));
            REQUIRE(f1->SaveImage(Work() + L"\\1.img", true, err));
            auto l1 = MakeFs(L'O', kCap, 0), l2 = MakeFs(L'P', kCap, 0);
            REQUIRE(Loaded(l1->LoadImage(Work() + L"\\1.img", err)) && Loaded(l2->LoadImage(Work() + L"\\2.img", err)));
            std::vector<BYTE> r1, r2;
            GetFile(*l1, L"\\x", r1);
            GetFile(*l2, L"\\x", r2);
            CHECK(r1 == a);
            CHECK(r2 == b);
        }
    }
}

TEST("R01", "Aus- und Wiedereinhaengen: neues Laufwerk im selben Thread")
{
    // Das neue Laufwerk zaehlte frueher wieder ab 1 und traf den Zwischenspeicher des alten
    for (int level : { 1, 2, 3 })
        for (int i = 0; i < 4; i++) {
            auto d = TextLike(3000, 100 + i);
            auto fs = MakeFs(L'O', kCap, level);
            PutFile(*fs, L"\\x", d);
            REQUIRE(CompressNow(*fs));
            std::vector<BYTE> r;
            CHECK(NT_SUCCESS(GetFile(*fs, L"\\x", r)));
            CHECKM(r == d, "Runde " + std::to_string(i));
        }
}

TEST("R01", "Lesen ueber den Dateisystem-Weg: kleine Stuecke aus zwei Laufwerken im Wechsel")
{
    for (int level : { 1, 2, 3 }) {
        auto a = TextLike(200000, 5), b = TextLike(200000, 6);
        auto f1 = MakeFs(L'O', kCap, level), f2 = MakeFs(L'P', kCap, level);
        PutFile(*f1, L"\\x", a);
        PutFile(*f2, L"\\x", b);
        REQUIRE(CompressNow(*f1) && CompressNow(*f2));
        Open o1(*f1, L"\\x"), o2(*f2, L"\\x");
        std::vector<BYTE> r;
        for (size_t p = 0; p < 200000; p += 777) {
            size_t n = std::min<size_t>(500, 200000 - p);
            o1.Read(p, n, r);
            CHECK(std::equal(r.begin(), r.end(), a.begin() + p) && r.size() == n);
            o2.Read(p, n, r);
            CHECK(std::equal(r.begin(), r.end(), b.begin() + p) && r.size() == n);
        }
    }
}

// ---------------------------------------------------------------- Wege im Dienst

struct Pair { std::vector<BYTE> a, b; };
static bool TwoVolumes(HostRun& h, int level, Pair& d, const wchar_t* autosave = L"0", bool compressImage = true)
{
    const wchar_t* lv[] = { L"off", L"fast", L"normal", L"max" };
    for (wchar_t l : { L'O', L'P' }) {
        Message r = h.Do(Msg(L"CREATE", { { L"letter", std::wstring(1, l) }, { L"size", L"33554432" }, { L"cache", L"0" },
            { L"compress", lv[level] }, { L"image", Work() + L"\\" + l + L".img" }, { L"autosave", autosave },
            { L"compressimage", compressImage ? L"1" : L"0" } }));
        if (!r.IsOk()) { Note("CREATE: %s", U8(r.Get(L"message")).c_str()); return false; }
    }
    d.a = Fill(3000, 'A');
    d.b = Fill(3000, 'B');
    if (!NT_SUCCESS(PutFile(*h.Fs(L'O'), L"\\datei.txt", d.a)) || !NT_SUCCESS(PutFile(*h.Fs(L'P'), L"\\datei.txt", d.b))) return false;
    return !level || (CompressNow(*h.Fs(L'O')) && CompressNow(*h.Fs(L'P')) && CompressedChunks(*h.Fs(L'O')) && CompressedChunks(*h.Fs(L'P')));
}
static void CompareImages(const Pair& d, const char* what)
{
    std::wstring err;
    auto l1 = MakeFs(L'O', kCap, 0), l2 = MakeFs(L'P', kCap, 0);
    REQUIRE(Loaded(l1->LoadImage(Work() + L"\\O.img", err)));
    REQUIRE(Loaded(l2->LoadImage(Work() + L"\\P.img", err)));
    std::vector<BYTE> r1, r2;
    GetFile(*l1, L"\\datei.txt", r1);
    GetFile(*l2, L"\\datei.txt", r2);
    CHECKM(r1 == d.a, what);
    CHECKM(r2 == d.b, std::string(what) + (r2 == d.a ? " (enthaelt den Inhalt von Laufwerk O)" : ""));
}

TEST("R01", "Host::TimerLoop: automatisches Speichern beider Laufwerke")
{
    for (int level : { 1, 2, 3 })
        for (bool ci : { true, false }) {
            ResetConfig();
            HostRun h;
            REQUIRE(h.ok);
            Pair d;
            REQUIRE(TwoVolumes(h, level, d, L"1", ci));
            {   // beide zugleich faellig machen
                auto v1 = h.h->Get(L'O'), v2 = h.h->Get(L'P');
                std::scoped_lock g(v1->op, v2->op);
                v1->lastSaveTick = v2->lastSaveTick = GetTickCount64() - 3600000;
            }
            for (int i = 0; i < 60 && !(ExistsFile(Work() + L"\\O.img") && ExistsFile(Work() + L"\\P.img")); i++) Sleep(100);
            Sleep(50);
            CompareImages(d, "autosave");
            for (wchar_t l : { L'O', L'P' }) h.Do(Msg(L"DELETE", { { L"letter", std::wstring(1, l) }, { L"discard", L"1" } }));
            h.Stop();
            DeleteFileW((Work() + L"\\O.img").c_str());
            DeleteFileW((Work() + L"\\P.img").c_str());
        }
}

TEST("R01", "Host::Stop: beide Images beim Beenden, danach Wiedereinhaengen")
{
    for (int level : { 1, 2, 3 })
        for (bool ci : { true, false }) {
            ResetConfig();
            Pair d;
            {
                HostRun h;
                REQUIRE(h.ok);
                REQUIRE(TwoVolumes(h, level, d, L"0", ci));
                h.Stop();
            }
            CompareImages(d, "stop");
            {
                HostRun h;   // laedt beide Images im selben Thread
                REQUIRE(h.ok);
                REQUIRE(h.Fs(L'O') && h.Fs(L'P'));
                REQUIRE(CompressNow(*h.Fs(L'O')) && CompressNow(*h.Fs(L'P')));
                std::vector<BYTE> r1, r2;
                GetFile(*h.Fs(L'O'), L"\\datei.txt", r1);
                GetFile(*h.Fs(L'P'), L"\\datei.txt", r2);
                CHECK(r1 == d.a);
                CHECK(r2 == d.b);
                h.Stop();
            }
            CompareImages(d, "zweites stop");
            DeleteFileW((Work() + L"\\O.img").c_str());
            DeleteFileW((Work() + L"\\P.img").c_str());
        }
}

TEST("R01", "manuelles SAVE nacheinander")
{
    for (int level : { 1, 2, 3 }) {
        ResetConfig();
        DeleteFileW((Work() + L"\\O.img").c_str());
        DeleteFileW((Work() + L"\\P.img").c_str());
        HostRun h;
        REQUIRE(h.ok);
        Pair d;
        REQUIRE(TwoVolumes(h, level, d));
        CHECK(h.Do(Msg(L"SAVE", { { L"letter", L"O" } })).IsOk());
        CHECK(h.Do(Msg(L"SAVE", { { L"letter", L"P" } })).IsOk());
        CompareImages(d, "SAVE");
        // Stufe im Betrieb wechseln und erneut sichern
        for (auto lv : { L"off", L"max", L"fast", L"normal" }) {
            for (wchar_t l : { L'O', L'P' }) {
                h.Fs(l)->SetCompression(ParseCompress(lv, 0));
                REQUIRE(CompressNow(*h.Fs(l)));
            }
            h.Do(Msg(L"SAVE", { { L"letter", L"O" } }));
            h.Do(Msg(L"SAVE", { { L"letter", L"P" } }));
            CompareImages(d, "SAVE nach Stufenwechsel");
        }
    }
}

TEST("R01", "Dauerlauf: 4 Laufwerke, Schreiben/Lesen/Komprimieren/Speichern gleichzeitig")
{
    const int kDrives = 4, kFiles = 12;
    const wchar_t* letters = L"OPQX";
    std::vector<FsPtr> fs;
    for (int i = 0; i < kDrives; i++) fs.push_back(MakeFs(letters[i], 256ull << 20, 1 + i % 3));
    auto size = [](int f) { return (size_t)(1500 + f * 9371); };
    auto data = [&](int d, int f, int gen) { return TextLike(size(f), 1000 * d + 10 * f + gen); };
    for (int d = 0; d < kDrives; d++)
        for (int f = 0; f < kFiles; f++) REQUIRE(NT_SUCCESS(PutFile(*fs[d], (L"\\f" + std::to_wstring(f)).c_str(), data(d, f, 0))));
    for (auto& f : fs) REQUIRE(CompressNow(*f));
    std::atomic<bool> stop{ false };
    std::atomic<int> bad{ 0 }, reads{ 0 }, saves{ 0 };
    std::vector<std::thread> th;
    // Leser springen zwischen allen Laufwerken (gerade Dateien aendern sich nie)
    for (int k = 0; k < 4; k++)
        th.emplace_back([&, k] {
            unsigned s = 77 + k;
            std::vector<std::vector<BYTE>> want;
            for (int d = 0; d < kDrives; d++) for (int f = 0; f < kFiles; f += 2) want.push_back(data(d, f, 0));
            while (!stop) {
                s = s * 1664525 + 1013904223;
                int d = (s >> 8) % kDrives, f = ((s >> 12) % (kFiles / 2)) * 2;
                auto& w = want[d * (kFiles / 2) + f / 2];
                Open o(*fs[d], (L"\\f" + std::to_wstring(f)).c_str());
                size_t off = (s >> 3) % w.size(), n = std::min<size_t>(1 + (s >> 5) % 3000, w.size() - off);
                std::vector<BYTE> r;
                if (!NT_SUCCESS(o.Read(off, n, r)) || r.size() != n || memcmp(r.data(), w.data() + off, n)) bad++;
                reads++;
            }
        });
    // Schreiber: ungerade Dateien, dazu staendig neu komprimieren und Stufen wechseln
    th.emplace_back([&] {
        for (int g = 1; !stop; g++)
            for (int d = 0; d < kDrives && !stop; d++) {
                for (int f = 1; f < kFiles; f += 2) {
                    Open o(*fs[d], (L"\\f" + std::to_wstring(f)).c_str());
                    o.Write(0, data(d, f, g));
                }
                fs[d]->SetCompression(1 + (g + d) % 3);
                fs[d]->EnqueueAll();
            }
    });
    // Speichern reihum in einem Thread, jedes Image wird geladen und verglichen
    std::thread saver([&] {
        const unsigned long long end = GetTickCount64() + 4000;
        for (int round = 0; round < 6 || GetTickCount64() < end; round++)
            for (int d = 0; d < kDrives; d++) {
                std::wstring err, p = Work() + L"\\d" + std::to_wstring(d) + L".img";
                if (!fs[d]->SaveImage(p, (round & 1) != 0, err)) { bad++; continue; }
                auto l = MakeFs(letters[d], 256ull << 20, 0);
                if (!Loaded(l->LoadImage(p, err))) { bad++; continue; }
                for (int f = 0; f < kFiles; f += 2) {
                    std::vector<BYTE> r;
                    GetFile(*l, (L"\\f" + std::to_wstring(f)).c_str(), r, 5000);
                    if (r != data(d, f, 0)) bad++;
                }
                saves++;
            }
    });
    saver.join();
    stop = true;
    for (auto& x : th) x.join();
    Note("%d Lesezugriffe, %d Images geprueft, falsch: %d", reads.load(), saves.load(), bad.load());
    CHECK(bad == 0);
}
