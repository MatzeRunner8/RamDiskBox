// Zahl der offenen Dateien: Davon haengt ab, ob das Aushaengen nachfragt. Zaehlen duerfen nur Dateien, die
// ein Programm wirklich offen haelt. Der Treiber ruft Open auch fuer Zugriffe auf, die er danach selbst
// abweist (Datei anderweitig gesperrt); dann folgt nur Close. Und geschlossene Dateien, die Windows noch im
// Zwischenspeicher haelt, meldet er erst sehr viel spaeter mit Close.
#include "harness.h"
#include <algorithm>
using namespace rdb;
using namespace t;

TEST("H", "Abgewiesene Zugriffe zaehlen nicht als offene Dateien, auch neben offenen und zwischengespeicherten")
{
    auto fs = MakeFs(L'T', 64ull << 20, 0);
    REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.txt", TextLike(100, 1))) && fs->OpenHandles() == 0);
    for (int i = 0; i < 100; i++) Open(*fs, L"\\a.txt").DenyNow();
    CHECKM(fs->OpenHandles() == 0, std::to_string(fs->OpenHandles()));
    Open a(*fs, L"\\a.txt"), dir(*fs, L"\\");
    for (int i = 0; i < 100; i++) Open(*fs, L"\\a.txt").DenyNow();
    CHECKM(fs->OpenHandles() == 2 && fs->Stats().openHandles == 2, std::to_string(fs->OpenHandles()));
    // Geschlossen, aber noch im Windows-Zwischenspeicher: kein offener Handle mehr
    Open cached(*fs, L"\\a.txt");
    RamFs::Cleanup(fs->fs_, cached.ctx, nullptr, 0);
    CHECKM(fs->OpenHandles() == 2 && fs->Stats().openHandles == 2, std::to_string(fs->Stats().openHandles));
    Open(*fs, L"\\a.txt").DenyNow();
    CHECKM(fs->OpenHandles() == 2, std::to_string(fs->OpenHandles()));
    a.CloseNow();
    dir.CloseNow();
    CHECKM(fs->OpenHandles() == 0 && fs->Stats().openHandles == 0, std::to_string(fs->OpenHandles()));
    cached.DenyNow();   // spaetes Close
    CHECKM(fs->OpenHandles() == 0, std::to_string(fs->OpenHandles()));
    std::vector<BYTE> d;
    CHECK(NT_SUCCESS(GetFile(*fs, L"\\a.txt", d)) && d == TextLike(100, 1));
}

TEST("H", "Aushaengen fragt nach abgewiesenen Zugriffen nicht nach, bei wirklich offenen Dateien schon")
{
    HostRun h;
    REQUIRE(h.ok && h.Create(L'T') && NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\a.txt", TextLike(100, 1))));
    {
        Open a(*h.Fs(L'T'), L"\\a.txt");
        for (int i = 0; i < 500; i++) Open(*h.Fs(L'T'), L"\\a.txt").DenyNow();
        CHECKM(h.List(L'T')[L"open"] == L"1", U8(h.List(L'T')[L"open"]));
        Message m = h.Do(Msg(L"DISMOUNT", { { L"letter", L"T" } }));
        CHECKM(!m.IsOk() && m.Get(L"open") == L"1", U8(m.Get(L"open") + L" " + m.Get(L"message")));
    }
    Message m = h.Do(Msg(L"DISMOUNT", { { L"letter", L"T" } }));
    CHECKM(m.IsOk(), U8(m.Get(L"message")));
    CHECK(h.List(L'T')[L"state"] == L"dismounted");
}

TEST("H", "Viele Programme gleichzeitig: Zaehler am Ende genau, nichts bleibt nach dem Aushaengen uebrig")
{
    DWORD heaps = GetProcessHeaps(0, nullptr);
    {
        auto fs = MakeFs(L'T', 64ull << 20, 0);
        REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.txt", TextLike(5000, 1))));
        std::atomic<unsigned long long> most{ 0 };
        std::vector<std::thread> v;
        for (int t = 0; t < 8; t++) v.emplace_back([&, t] {
            std::wstring mine = L"\\neu" + std::to_wstring(t);
            for (int i = 0; i < 20000; i++) {
                Open o(*fs, L"\\a.txt"), n(*fs, mine.c_str(), true);
                Open(*fs, L"\\a.txt").DenyNow();
                unsigned long long c = fs->OpenHandles(), m = most;
                while (c > m && !most.compare_exchange_weak(m, c)) {}
                n.CloseNow(FspCleanupDelete);
                if (i % 3) o.CloseNow(); else o.DenyNow();
            }
        });
        for (auto& t : v) t.join();
        CHECKM(fs->OpenHandles() == 0, std::to_string(fs->OpenHandles()));
        CHECKM(most <= 24, std::to_string(most));   // je Faden hoechstens drei gleichzeitig
        CHECK(fs->Stats().files == 1);
        // Beim erzwungenen Aushaengen meldet der Treiber fuer offene Dateien kein Close mehr
        Open left(*fs, L"\\a.txt"), left2(*fs, L"\\");
        CHECK(fs->OpenHandles() == 2);
        left.ctx = left2.ctx = nullptr;
    }
    CHECKM(GetProcessHeaps(0, nullptr) == heaps, std::to_string(GetProcessHeaps(0, nullptr)));
}

TEST("H", "Zurueckschreiben: eine Datei und das ganze Laufwerk (dabei schickt der Treiber einen leeren Kontext)")
{
    auto fs = MakeFs(L'T', 64ull << 20, 0);
    REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.txt", TextLike(100, 1))));
    Open o(*fs, L"\\a.txt");
    FSP_FSCTL_TRANSACT_FULL_CONTEXT empty{};
    FSP_FSCTL_FILE_INFO fi{};
    void* volume = o.ctx == &o.full ? (void*)&empty : nullptr;   // bis 1.7.4 kam hier nullptr an
    CHECK(NT_SUCCESS(RamFs::Flush(fs->fs_, volume, &fi)) && fi.FileSize == 0);
    CHECK(NT_SUCCESS(RamFs::Flush(fs->fs_, o.ctx, &fi)) && fi.FileSize == 100);
}

TEST("H", "Speichermangel beim Oeffnen: saubere Fehlermeldung, nichts bleibt offen")
{
    auto fs = MakeFs(L'T', 64ull << 20, 0);
    REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.txt", TextLike(100, 1))));
    LONG refs = Open(*fs, L"\\a.txt").Node()->refs;
    FsStats s0 = fs->Stats();
    for (bool create : { false, true }) {
        hook::block.Arm(0);
        Open o(*fs, create ? L"\\neu.txt" : L"\\a.txt", create);
        hook::block.Off();
        CHECKM(o.st == (hook::block.hits ? STATUS_INSUFFICIENT_RESOURCES : STATUS_SUCCESS), std::to_string(o.st));
        o.CloseNow(create ? FspCleanupDelete : 0);   // bis 1.7.4 brauchte das Oeffnen selbst keinen Speicher
        FsStats s1 = fs->Stats();
        CHECK(s1.openHandles == 0 && s1.files == s0.files && s1.used == s0.used);
    }
    Open o(*fs, L"\\a.txt");
    CHECK(NT_SUCCESS(o.st) && o.Node()->refs == refs && fs->OpenHandles() == 1);
}
