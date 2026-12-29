// R05: abgelehntes Ueberschreiben. R06: Speichermangel an komprimierten Bloecken. R07: Speichermangel beim Speichern.
#include "harness.h"
using namespace rdb;
using namespace t;

static std::wstring Img(const wchar_t* n) { return Work() + L"\\" + n; }

struct Snap {   // sichtbarer Zustand einer Datei samt Zaehlern des Laufwerks
    std::vector<BYTE> data, stream;
    UINT64 size, alloc, ct, wt, cht;
    UINT32 attrs;
    unsigned long long used, memory, files;
    bool operator==(const Snap&) const = default;
};
static Snap Take(RamFs& fs)
{
    Snap s{};
    GetFile(fs, L"\\a.bin", s.data);
    GetFile(fs, L"\\a.bin:s", s.stream);
    Open o(fs, L"\\a.bin");
    s.size = o.fi.FileSize; s.alloc = o.fi.AllocationSize; s.attrs = o.fi.FileAttributes;
    s.ct = o.fi.CreationTime; s.wt = o.fi.LastWriteTime; s.cht = o.fi.ChangeTime;
    FsStats st = fs.Stats();
    s.used = st.used; s.memory = st.memory; s.files = st.files;
    return s;
}

TEST("R05", "Ueberschreiben ohne Platz: Inhalt, Groesse, Zeiten, Streams und Zaehler bleiben; danach Erfolgsfall")
{
    for (int level : { 0, 1, 3 }) {
        auto fs = MakeFs(L'T', 16ull << 20, level);
        auto a = TextLike(1 << 20, 1), str = TextLike(100000, 2);
        REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.bin", a)) && NT_SUCCESS(PutFile(*fs, L"\\a.bin:s", str)));
        REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\voll.bin", TextLike(13 << 20, 3))));
        if (level) REQUIRE(CompressNow(*fs));
        Snap before = Take(*fs);
        CHECK(before.data == a && before.stream == str);
        Sleep(20);
        {
            Open o(*fs, L"\\a.bin");
            FSP_FSCTL_FILE_INFO fi{};
            NTSTATUS st = RamFs::Overwrite(fs->fs_, o.ctx, FILE_ATTRIBUTE_HIDDEN, TRUE, 8ull << 20, &fi);
            CHECK(st == STATUS_DISK_FULL);
        }
        Snap after = Take(*fs);
        CHECK(after == before);
        // Mit Platz: die alten Daten (samt Stream) zaehlen dabei nicht mehr
        {
            Open o(*fs, L"\\a.bin");
            FSP_FSCTL_FILE_INFO fi{};
            unsigned long long freeNow = (16ull << 20) - fs->Stats().used;
            UINT64 want = freeNow + (1 << 20) + 65536;   // passt nur, wenn die alte Belegung angerechnet wird
            want -= want % 65536;
            CHECK(NT_SUCCESS(RamFs::Overwrite(fs->fs_, o.ctx, 0, TRUE, want, &fi)));
            CHECK(fi.FileSize == 0 && fi.AllocationSize == want);
        }
        std::vector<BYTE> g;
        CHECK(GetFile(*fs, L"\\a.bin:s", g) == STATUS_OBJECT_NAME_NOT_FOUND);
        CHECK(NT_SUCCESS(GetFile(*fs, L"\\a.bin", g)) && g.empty());
        CHECK(fs->Stats().used <= 16ull << 20);
    }
}

// Datei mit komprimierten Bloecken; Inhalt a
static FsPtr Compressed(int level, const std::vector<BYTE>& a)
{
    auto fs = MakeFs(L'T', 64ull << 20, level);
    if (!fs || !NT_SUCCESS(PutFile(*fs, L"\\a.bin", a)) || !CompressNow(*fs) || !CompressedChunks(*fs)) return nullptr;
    return fs;
}

TEST("R06", "Teilschreiben in komprimierten Block ohne Speicher: Fehler, Inhalt bleibt, zweiter Versuch gelingt")
{
    for (int level : { 1, 2, 3 })
        for (UINT64 off : { 10ull, 70000ull, 200000ull - 50 }) {
            auto a = TextLike(200000, 4);
            auto fs = Compressed(level, a);
            REQUIRE(fs);
            auto part = Random(100, 5);
            {
                Open o(*fs, L"\\a.bin");
                hook::block.Arm(0, 1000);
                NTSTATUS st = o.Write(off, part);
                hook::block.Off();
                CHECKM(st == STATUS_INSUFFICIENT_RESOURCES, std::to_string(off));
            }
            std::vector<BYTE> g;
            CHECK(NT_SUCCESS(GetFile(*fs, L"\\a.bin", g)));
            CHECKM(g == a, std::to_string(off));
            {
                Open o(*fs, L"\\a.bin");
                CHECK(NT_SUCCESS(o.Write(off, part)));
            }
            if (off + 100 > a.size()) a.resize(off + 100);
            std::copy(part.begin(), part.end(), a.begin() + off);
            GetFile(*fs, L"\\a.bin", g);
            CHECKM(g == a, std::to_string(off));
        }
}
TEST("R06", "Kuerzen mitten im komprimierten Block ohne Speicher: Fehler, Datei bleibt; danach kuerzen und Nullen")
{
    for (int level : { 1, 3 }) {
        auto a = TextLike(200000, 6);
        auto fs = Compressed(level, a);
        REQUIRE(fs);
        FSP_FSCTL_FILE_INFO fi{};
        std::vector<BYTE> g;
        {
            Open o(*fs, L"\\a.bin");
            hook::block.Arm(0, 1000);
            NTSTATUS st = RamFs::SetFileSize(fs->fs_, o.ctx, 100000, FALSE, &fi);
            hook::block.Off();
            CHECK(st == STATUS_INSUFFICIENT_RESOURCES);
            GetFile(*fs, L"\\a.bin", g);
            CHECK(g == a);
            CHECK(NT_SUCCESS(RamFs::SetFileSize(fs->fs_, o.ctx, 100000, FALSE, &fi)) && fi.FileSize == 100000);
            CHECK(NT_SUCCESS(RamFs::SetFileSize(fs->fs_, o.ctx, 200000, FALSE, &fi)) && fi.FileSize == 200000);
        }
        auto want = a;
        std::fill(want.begin() + 100000, want.end(), (BYTE)0);
        GetFile(*fs, L"\\a.bin", g);
        CHECK(g == want);
    }
}
TEST("R06", "Entpacker nicht verfuegbar: Lesen und Speichern melden Fehler statt Nullen; zweiter Versuch gelingt")
{
    auto a = TextLike(200000, 7);
    auto fs = Compressed(3, a);
    REQUIRE(fs);
    std::wstring err;
    REQUIRE(fs->SaveImage(Img(L"x.img"), true, err));
    auto image = ReadBytes(Img(L"x.img"));
    // eigener Thread: der Entpacker wird je Thread einmal angelegt
    std::thread([&] {
        std::vector<BYTE> g;
        Open o(*fs, L"\\a.bin");
        hook::dctx.Arm(0, 1000);
        NTSTATUS st = o.Read(0, 200000, g);
        CHECK(st == STATUS_INSUFFICIENT_RESOURCES);
        bool ok = fs->SaveImage(Img(L"x.img"), true, err);
        CHECK(!ok);
        CHECK(ReadBytes(Img(L"x.img")) == image);
        hook::dctx.Off();
        CHECK(NT_SUCCESS(o.Read(0, 200000, g)) && g == a);
        CHECK(fs->SaveImage(Img(L"x.img"), true, err));
    }).join();
    CHECK(Files(Work()).size() == 1);
}
TEST("R06", "beschaedigter komprimierter Block: Lesefehler, kein neues Image")
{
    auto a = TextLike(200000, 8);
    auto fs = Compressed(3, a);
    REQUIRE(fs);
    std::wstring err;
    REQUIRE(fs->SaveImage(Img(L"x.img"), true, err));
    auto image = ReadBytes(Img(L"x.img"));
    {
        Open o(*fs, L"\\a.bin");
        o.Node()->chunks[1].p[0] ^= 0xFF;
    }
    std::vector<BYTE> g;
    NTSTATUS st = GetFile(*fs, L"\\a.bin", g);
    CHECKM(st == STATUS_DATA_ERROR, std::to_string((unsigned)st));
    CHECK(!fs->SaveImage(Img(L"x.img"), true, err));
    Note("%s", U8(err).c_str());
    CHECK(ReadBytes(Img(L"x.img")) == image);
}
TEST("R06", "Schreiben und Vergroessern ohne Speicher: Groesse, Belegung und Inhalt bleiben")
{
    auto a = TextLike(100000, 9);
    auto fs = MakeFs(L'T', 64ull << 20, 0);
    REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.bin", a)));
    Snap before = Take(*fs);
    for (long after = 0; after < 6; after++) {
        Open o(*fs, L"\\a.bin");
        hook::block.Arm(after, 1000);
        NTSTATUS st = o.Write(90000, Random(6 * 65536, 10));
        hook::block.Off();
        CHECK(st == STATUS_INSUFFICIENT_RESOURCES);
    }
    Snap s = Take(*fs);
    CHECK(s.data == a && s.size == before.size && s.alloc == before.alloc && s.used == before.used);
    CHECKM(s.memory <= before.memory + 65536 * 2, std::to_string(s.memory) + " statt " + std::to_string(before.memory));
}

TEST("R07", "Speichermangel beim Speichern: Fehlermeldung, Ziel sofort wieder beschreibbar, keine Reste")
{
    auto fs = MakeFs(L'T', 64ull << 20, 0);
    auto a = TextLike(300000, 11);
    REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.bin", a)));
    std::wstring err;
    int fails = 0;
    for (long after = 0; after < 4; after++) {
        hook::FailNew(after, 1 << 20);   // die grossen Puffer
        bool ok = false;
        try { ok = fs->SaveImage(Img(L"x.img"), true, err); }
        catch (const std::bad_alloc&) { Fail("t_memory.cpp", __LINE__, "bad_alloc verlaesst SaveImage"); }
        long hits = hook::NewHits();
        hook::NewOff();
        if (hits) { CHECK(!ok); fails++; Note("%s", U8(err).c_str()); }
        else CHECK(ok);
        CHECK(fs->SaveImage(Img(L"x.img"), true, err));
        CHECKM(Files(Work()).size() == 1, std::to_string(Files(Work()).size()));
    }
    CHECK(fails >= 1);
}

// ---------------------------------------------------------------- jede einzelne Allokation einmal scheitern lassen
// call() ist der zu pruefende Aufruf, check(getroffen) das Danach. Rueckgabe: Zahl der Fehlerstellen.
template <class C, class K> static long Sweep(C call, K check)
{
    for (long n = 0; n < 20000; n++) {
        bool threw = false;
        hook::FailNew(n);
        try { call(); } catch (const std::bad_alloc&) { threw = true; }
        long hits = hook::NewHits();
        hook::NewOff();
        if (threw) { Fail("t_memory.cpp", __LINE__, "bad_alloc verlaesst die Funktion, Stelle " + std::to_string(n)); return n; }
        int before = Failures();
        check(hits > 0);
        if (Failures() != before) { Note("... an Stelle %ld", n); return n; }
        if (!hits) return n;
    }
    return -1;
}
static bool Same(RamFs& fs, const wchar_t* p, const std::vector<BYTE>& d)
{
    std::vector<BYTE> g;
    return NT_SUCCESS(GetFile(fs, p, g)) && g == d;
}

TEST("R06", "Speichermangel an jeder Stelle: Anlegen, Umbenennen, Ordner (Dateisystem bleibt heil)")
{
    auto fs = MakeFs(L'T', 64ull << 20, 0);
    auto a = TextLike(3000, 12), b = TextLike(4000, 13);
    REQUIRE(fs->EnsureFolder(L"Ordner"));
    REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.bin", a)) && NT_SUCCESS(PutFile(*fs, L"\\Ordner\\b.bin", b)));
    FsStats s0 = fs->Stats();
    long n[4];
    int k = 0;
    for (const wchar_t* name : { L"\\Ordner\\ein recht langer neuer Dateiname.txt", L"\\a.bin:ein recht langer Streamname" }) {
        std::wstring p = name;
        NTSTATUS st = 0;
        FSP_FSCTL_TRANSACT_FULL_CONTEXT ctx{};
        FSP_FSCTL_FILE_INFO fi{};
        n[k++] = Sweep([&] { ctx = {}; st = RamFs::CreateCb(fs->fs_, p.data(), 0, FILE_GENERIC_WRITE, 0, nullptr, 65536, (PVOID*)&ctx, &fi); },
            [&](bool hit) {
                if (!hit) { CHECK(NT_SUCCESS(st)); RamFs::Cleanup(fs->fs_, CtxArg(ctx), nullptr, FspCleanupDelete); RamFs::Close(fs->fs_, CtxArg(ctx)); }
                else CHECK(st == STATUS_INSUFFICIENT_RESOURCES);
                FsStats s1 = fs->Stats();
                CHECK(s1.files == s0.files && s1.used == s0.used && s1.openHandles == s0.openHandles);
                Open o(*fs, p.c_str());
                CHECK(o.st == STATUS_OBJECT_NAME_NOT_FOUND);
            });
    }
    {
        std::wstring from = L"\\a.bin", to = L"\\Ordner\\b.bin";   // ersetzt eine vorhandene Datei
        Open o(*fs, from.c_str());
        NTSTATUS st = 0;
        n[2] = Sweep([&] { st = RamFs::Rename(fs->fs_, o.ctx, from.data(), to.data(), TRUE); },
            [&](bool hit) {
                if (hit) CHECK(st == STATUS_INSUFFICIENT_RESOURCES && Same(*fs, from.c_str(), a) && Same(*fs, to.c_str(), b));
                else CHECK(NT_SUCCESS(st) && Same(*fs, to.c_str(), a) && !Same(*fs, from.c_str(), a));
            });
    }
    std::wstring dir = L"Eins mit langem Namen darin\\Zwei mit langem Namen darin\\Drei";
    bool ok = false;
    n[3] = Sweep([&] { ok = fs->EnsureFolder(dir); }, [&](bool hit) { if (!hit) CHECK(ok); });
    Note("Fehlerstellen: Datei %ld, Stream %ld, Umbenennen %ld, Ordner %ld", n[0], n[1], n[2], n[3]);
    CHECK(n[0] > 3 && n[1] > 3 && n[2] > 0 && n[3] > 3);
    { Open o(*fs, (L"\\" + dir).c_str()); CHECK(NT_SUCCESS(o.st)); }
}
TEST("R07", "Speichermangel an jeder Stelle: Speichern und Laden (Image nie halb, nie als defekt gemeldet)")
{
    auto fs = MakeFs(L'T', 64ull << 20, 0);
    auto a = TextLike(150000, 14);
    REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.bin", a)) && fs->EnsureFolder(L"Ordner\\Unter"));
    REQUIRE(NT_SUCCESS(PutFile(*fs, L"\\a.bin:strom", TextLike(700, 15))));
    std::wstring err, path = Img(L"x.img");
    REQUIRE(fs->SaveImage(path, true, err));
    auto image = ReadBytes(path);
    bool ok = false;
    long n1 = Sweep([&] { ok = fs->SaveImage(path, true, err); }, [&](bool hit) {
        CHECK(ok != hit);
        CHECK(Files(Work()).size() == 1);
        if (hit) CHECK(ReadBytes(path) == image);
    });
    FsPtr l = MakeFs(L'P', 64ull << 20, 0);
    decltype(l->LoadImage(path, err)) r{};
    long n2 = Sweep([&] { r = l->LoadImage(path, err); }, [&](bool hit) {
        if (hit) CHECKM(!Loaded(r) && (std::is_same_v<decltype(r), bool> || (int)r == 4), std::to_string((int)r));   // ImageLoad::NoMemory
        else CHECK(Loaded(r) && Same(*l, L"\\a.bin", a));
        l = MakeFs(L'P', 64ull << 20, 0);
    });
    Note("Fehlerstellen: Speichern %ld, Laden %ld", n1, n2);
    CHECK(n1 > 5 && n2 > 5);
}
