// R02: ein nicht ladbares Image ist nicht gleich ein defektes. R03: force verwirft nichts. R04: ein Ziel, ein Laufwerk.
#include "fakewin.h"
using namespace rdb;
using namespace t;

static std::wstring Img(const wchar_t* n) { return Work() + L"\\" + n; }
static Message Cmd(HostRun& h, const wchar_t* c, wchar_t l, std::initializer_list<std::pair<const wchar_t*, std::wstring>> kv = {})
{
    Message m = Msg(c, kv);
    m.args[L"letter"] = Letter(l);
    return h.Do(m);
}
static bool Damaged(const std::wstring& part = L".damaged")
{
    for (auto& f : Files(Work())) if (f.find(part) != std::wstring::npos) return true;
    return false;
}
// Laufwerk T mit Image x.img und einer Datei anlegen, speichern, aushaengen
static bool Prepare(HostRun& h, const std::vector<BYTE>& d, bool compress = true)
{
    if (!h.Create(L'T', { { L"image", Img(L"x.img") }, { L"compressimage", compress ? L"1" : L"0" }, { L"label", L"Bilder" } })) return false;
    if (!NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\daten.bin", d))) return false;
    return Cmd(h, L"DISMOUNT", L'T').IsOk() && ExistsFile(Img(L"x.img"));
}
static void ExpectRefused(HostRun& h, const std::vector<BYTE>& image, const char* what)
{
    Message r = Cmd(h, L"MOUNT", L'T');
    CHECKM(!r.IsOk(), what);
    CHECKM(!h.Fs(L'T'), what);
    CHECKM(!Damaged(), what);
    CHECKM(ReadBytes(Img(L"x.img")) == image, what);
    if (h.Fs(L'T')) Cmd(h, L"DISMOUNT", L'T', { { L"discard", L"1" } });
    else Note("%s -> %s", what, U8(r.Get(L"message")).c_str());
}
static void ExpectLoads(HostRun& h, const std::vector<BYTE>& d, const char* what)
{
    Message r = Cmd(h, L"MOUNT", L'T');
    CHECKM(r.IsOk(), what);
    std::vector<BYTE> g;
    if (h.Fs(L'T')) GetFile(*h.Fs(L'T'), L"\\daten.bin", g);
    CHECKM(g == d, what);
}

TEST("R02", "17 MiB Inhalt auf 16-MiB-Laufwerk: abgelehnt, Image bleibt, nach Vergroessern ladbar")
{
    HostRun h;
    REQUIRE(h.ok);
    auto d = TextLike(17u << 20, 7);
    REQUIRE(Prepare(h, d));
    auto image = ReadBytes(Img(L"x.img"));
    REQUIRE(Cmd(h, L"UPDATE", L'T', { { L"size", U64(16ull << 20) }, { L"image", Img(L"x.img") } }).IsOk());
    ExpectRefused(h, image, "zu klein");
    REQUIRE(Cmd(h, L"RESIZE", L'T', { { L"size", U64(32ull << 20) } }).IsOk());
    ExpectLoads(h, d, "nach Vergroessern");
}
TEST("R02", "Speichermangel, Lesefehler, gesperrte Datei: abgelehnt, Image bleibt, danach ladbar")
{
    HostRun h;
    REQUIRE(h.ok);
    auto d = TextLike(300000, 8);
    REQUIRE(Prepare(h, d));
    auto image = ReadBytes(Img(L"x.img"));
    hook::block.Arm(1, 1000);
    ExpectRefused(h, image, "Bloecke: kein Speicher");
    hook::block.Off();
    hook::readFile.Arm(0, 1000);
    ExpectRefused(h, image, "Lesefehler (CRC) am Anfang");
    hook::readFile.Arm(1, 1000);
    ExpectRefused(h, image, "Lesefehler (CRC) mittendrin");
    hook::readFile.Off();
    HANDLE l = CreateFileW(Img(L"x.img").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(l != INVALID_HANDLE_VALUE);
    Message r = Cmd(h, L"MOUNT", L'T');
    CHECK(!r.IsOk());
    CloseHandle(l);
    CHECK(ReadBytes(Img(L"x.img")) == image);
    ExpectLoads(h, d, "danach");
}
TEST("R02", "neuere Image-Version: abgelehnt, Image bleibt")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(Prepare(h, TextLike(5000, 9)));
    auto image = ReadBytes(Img(L"x.img"));
    const char magic[] = "RDBIMG01";
    auto it = std::search(image.begin(), image.end(), magic, magic + 8);
    REQUIRE(it != image.end());
    size_t at = it - image.begin();
    image[at + 8] = 99;   // Version; der Kopf steht ohne Pruefsumme am Dateianfang
    REQUIRE(WriteBytes(Img(L"x.img"), image));
    ExpectRefused(h, image, "Version 99");
}
TEST("R02", "wirklich defektes Image: unter freiem Namen beiseitegelegt, Vorhandenes bleibt")
{
    for (int kind = 0; kind < 3; kind++) {
        ResetConfig();
        HostRun h;
        REQUIRE(h.ok);
        REQUIRE(Prepare(h, TextLike(200000, 10)));
        auto image = ReadBytes(Img(L"x.img"));
        if (kind == 0) image[image.size() / 2] ^= 0x55;          // Pruefsumme
        if (kind == 1) image.resize(image.size() / 2);           // abgeschnitten
        if (kind == 2) image = TextLike(5000, 11);               // etwas ganz anderes
        REQUIRE(WriteBytes(Img(L"x.img"), image));
        // Die naechsten Namen sind schon vergeben
        auto foreign = TextLike(50, 12);
        std::vector<std::wstring> taken;
        for (int s = 0; s < 4; s++) {
            FILETIME ft;
            GetSystemTimeAsFileTime(&ft);
            ULARGE_INTEGER u{ { ft.dwLowDateTime, ft.dwHighDateTime } };
            u.QuadPart += s * 10000000ull;
            ft = { u.LowPart, u.HighPart };
            SYSTEMTIME su, sl;
            FileTimeToSystemTime(&ft, &su);
            SystemTimeToTzSpecificLocalTime(nullptr, &su, &sl);
            wchar_t suf[64];
            swprintf_s(suf, L".damaged-%04u%02u%02u-%02u%02u%02u", sl.wYear, sl.wMonth, sl.wDay, sl.wHour, sl.wMinute, sl.wSecond);
            taken.push_back(Img(L"x.img") + suf);
            REQUIRE(WriteBytes(taken.back(), foreign));
        }
        Message r = Cmd(h, L"MOUNT", L'T');
        CHECK(r.IsOk());
        CHECK(!r.Get(L"warning").empty());
        CHECK(!ExistsFile(Img(L"x.img")));
        for (auto& p : taken) CHECK(ReadBytes(p) == foreign);
        int found = 0;
        for (auto& f : Files(Work())) if (f.find(L".damaged") != std::wstring::npos && ReadBytes(Img(f.c_str())) == image) found++;
        CHECK(found == 1);
        h.Stop();
        for (auto& f : Files(Work())) DeleteFileW(Img(f.c_str()).c_str());
    }
}
TEST("R02", "Speichern scheitert (voll, Umbenennen): altes Image bleibt, keine Reste, fremde .tmp bleibt")
{
    HostRun h;
    REQUIRE(h.ok);
    auto d = TextLike(300000, 13);
    REQUIRE(Prepare(h, d));
    auto image = ReadBytes(Img(L"x.img"));
    auto foreign = TextLike(77, 14);
    REQUIRE(WriteBytes(Img(L"x.img.tmp"), foreign));
    REQUIRE(Cmd(h, L"MOUNT", L'T').IsOk());
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\neu.bin", d)));
    for (int k = 0; k < 3; k++) {
        if (k == 0) hook::writeFile.Arm(0, 1000);
        if (k == 1) hook::moveFile.Arm(0, 1000);
        if (k == 2) hook::flushFile.Arm(0, 1000);
        Message r = Cmd(h, L"SAVE", L'T');
        hook::writeFile.Off(); hook::moveFile.Off(); hook::flushFile.Off();
        CHECKM(!r.IsOk(), std::to_string(k));
        CHECKM(ReadBytes(Img(L"x.img")) == image, std::to_string(k));
    }
    CHECK(ReadBytes(Img(L"x.img.tmp")) == foreign);
    CHECK(Files(Work()).size() == 2);
    CHECK(Cmd(h, L"SAVE", L'T').IsOk());
    CHECK(ReadBytes(Img(L"x.img")) != image);
    CHECK(ReadBytes(Img(L"x.img.tmp")) == foreign);
    CHECK(Files(Work()).size() == 2);
}

TEST("R02", "Speicherort fehlt (Ordner ist Verbindung auf ein fehlendes Ziel): abgelehnt statt leer eingehaengt")
{
    // Wie ein Image-Ordner, der auf ein zweites Laufwerk zeigt, das beim Hochfahren noch nicht da ist
    const std::wstring there = Work() + L"\\Ziel", away = Work() + L"\\weg", link = Work() + L"\\Link";
    CreateDirectoryW(there.c_str(), nullptr);
    _wsystem((L"mklink /J \"" + link + L"\" \"" + there + L"\" >nul").c_str());
    HostRun h;
    REQUIRE(h.ok);
    auto d = TextLike(5000, 15);
    REQUIRE(h.Create(L'T', { { L"image", link + L"\\Unter\\x.img" } }));
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\daten.bin", d)));
    REQUIRE(Cmd(h, L"DISMOUNT", L'T').IsOk() && ExistsFile(there + L"\\Unter\\x.img"));
    REQUIRE(MoveFileW(there.c_str(), away.c_str()));
    Message r = Cmd(h, L"MOUNT", L'T');
    CHECK(!r.IsOk() && !h.Fs(L'T'));
    Note("%s", U8(r.Get(L"message")).c_str());
    if (h.Fs(L'T')) Cmd(h, L"DISMOUNT", L'T', { { L"discard", L"1" } });
    REQUIRE(MoveFileW(away.c_str(), there.c_str()));
    ExpectLoads(h, d, "Ziel wieder da");
    // Gegenprobe: Ordner, die es nur noch nicht gibt, sind kein Hindernis
    REQUIRE(Cmd(h, L"DISMOUNT", L'T').IsOk());
    REQUIRE(Cmd(h, L"UPDATE", L'T', { { L"size", U64(64ull << 20) }, { L"image", link + L"\\neu\\noch einer\\x.img" } }).IsOk());
    CHECK(Cmd(h, L"MOUNT", L'T').IsOk() && h.Fs(L'T')->Stats().files == 0);
    CHECK(Cmd(h, L"DISMOUNT", L'T').IsOk() && ExistsFile(there + L"\\neu\\noch einer\\x.img"));
}
TEST("R02", "defektes Image beiseitegelegt, danach scheitert das Einhaengen: Die Meldung nennt trotzdem die Kopie")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(Prepare(h, TextLike(5000, 16)));
    REQUIRE(WriteBytes(Img(L"x.img"), TextLike(5000, 17)));
    fake::failMount = 1;
    Message r = Cmd(h, L"MOUNT", L'T');
    CHECK(!r.IsOk() && !h.Fs(L'T') && Damaged());
    CHECKM(r.Get(L"message").find(L".damaged-") != std::wstring::npos, U8(r.Get(L"message")));
    CHECKM(h.List(L'T')[L"lasterror"].find(L".damaged-") != std::wstring::npos, U8(h.List(L'T')[L"lasterror"]));
}
TEST("R02", "sehr lange Image-Pfade und Dateinamen lassen sich speichern und laden")
{
    HostRun h;
    REQUIRE(h.ok);
    fw::Drive dr(Work() + L"\\d");
    REQUIRE(dr.letter);
    auto d = TextLike(5000, 18);
    const std::wstring dir = Work() + L"\\" + std::wstring(100, L'o');
    const std::wstring paths[] = { dir + L"\\" + std::wstring(250 - dir.size() - 5, L'n') + L".img",   // Pfad mit 250 Zeichen
                                   dr.Path(std::wstring(245, L'n') + L".img") };                      // Dateiname mit 249 Zeichen
    for (auto& p : paths) {
        CHECK(p.size() >= 250 && p.size() < 256);
        REQUIRE(h.Create(L'T', { { L"image", p } }));
        REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\daten.bin", d)));
        for (int i = 0; i < 2; i++) {   // neu anlegen und ersetzen
            Message r = Cmd(h, L"SAVE", L'T');
            CHECKM(r.IsOk(), U8(r.Get(L"message")));
        }
        CHECK(Files(p.substr(0, p.find_last_of(L'\\'))).size() == 1);
        CHECK(Cmd(h, L"DISMOUNT", L'T', { { L"discard", L"1" } }).IsOk());
        ExpectLoads(h, d, "langer Pfad");
        REQUIRE(Cmd(h, L"DELETE", L'T', { { L"discard", L"1" } }).IsOk());
    }
}
TEST("R02", "Reste eines abgebrochenen Speicherns: vor dem Programmstart sofort weg, juengere und fremde bleiben")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(Prepare(h, TextLike(5000, 19)));
    REQUIRE(Cmd(h, L"MOUNT", L'T').IsOk());
    std::vector<BYTE> own = { 'R', 'D', 'B', 'I', 'M', 'G', '0', '1', 9, 9, 9 };
    FILETIME start, x;
    GetProcessTimes(GetCurrentProcess(), &start, &x, &x, &x);
    ULARGE_INTEGER u{ { start.dwLowDateTime, start.dwHighDateTime } };
    u.QuadPart -= 30 * 10000000ull;   // eine halbe Minute vor dem Start: Neustart nach einem Stromausfall
    const FILETIME before{ u.LowPart, u.HighPart };
    struct { const wchar_t* name; bool old, ours, stays; } f[] = {
        { L"x.img.0000abcd-00000001.tmp", true, true, false }, { L"x.img.tmp", true, true, false },
        { L"x.img.0000abcd-00000002.tmp", false, true, true }, { L"x.img.0000abcd-00000003.tmp", true, false, true },
        { L"x.img.sicherung.tmp", true, true, true }, { L"y.img.0000abcd-00000001.tmp", true, true, true } };
    for (auto& e : f) {
        REQUIRE(WriteBytes(Img(e.name), e.ours ? own : TextLike(50, 3)));
        HANDLE fh = CreateFileW(Img(e.name).c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (e.old) SetFileTime(fh, nullptr, nullptr, &before);
        CloseHandle(fh);
    }
    CHECK(Cmd(h, L"SAVE", L'T').IsOk());
    for (auto& e : f) CHECKM(ExistsFile(Img(e.name)) == e.stays, U8(e.name));
}

// ---------------------------------------------------------------------------- R03

TEST("R03", "DISMOUNT/DELETE mit und ohne force bei gesperrtem Image: Inhalt bleibt, neuer Versuch gelingt")
{
    for (const wchar_t* cmd : { L"DISMOUNT", L"DELETE" })
        for (const wchar_t* force : { L"0", L"1" })
            for (int fault = 0; fault < 2; fault++) {
                std::string what = U8(cmd) + " force=" + U8(force) + (fault ? " Schreibfehler" : " gesperrt");
                ResetConfig();
                HostRun h;
                REQUIRE(h.ok);
                auto alt = TextLike(4000, 20), neu = TextLike(200000, 21);
                REQUIRE(Prepare(h, alt));
                REQUIRE(Cmd(h, L"MOUNT", L'T').IsOk());
                REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\neu.bin", neu)));
                HANDLE lock = INVALID_HANDLE_VALUE;
                if (fault) hook::writeFile.Arm(0, 1000);
                else lock = CreateFileW(Img(L"x.img").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
                Message r = Cmd(h, cmd, L'T', { { L"force", force } });
                hook::writeFile.Off();
                if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
                CHECKM(!r.IsOk(), what);
                CHECKM(r.Get(L"savefailed") == L"1", what);
#ifndef RDB_BASELINE
                CHECKM(h.List(L'T')[L"lasterror"].find(L"nicht gespeichert") != std::wstring::npos, what);   // bleibt sichtbar
#endif
                std::vector<BYTE> g;
                if (h.Fs(L'T')) GetFile(*h.Fs(L'T'), L"\\neu.bin", g);
                CHECKM(g == neu, what);
                CHECKM(!h.List(L'T').empty(), what);
                if (!h.Fs(L'T')) { h.Stop(); DeleteFileW(Img(L"x.img").c_str()); continue; }
                CHECKM(Cmd(h, cmd, L'T', { { L"force", force } }).IsOk(), what);
                CHECKM(h.List(L'T')[L"lasterror"].empty(), what);
                auto fs = MakeFs(L'P', 64ull << 20, 0);
                std::wstring err;
                CHECKM(Loaded(fs->LoadImage(Img(L"x.img"), err)), what);
                GetFile(*fs, L"\\neu.bin", g);
                CHECKM(g == neu, what);
                h.Stop();
                DeleteFileW(Img(L"x.img").c_str());
            }
}
TEST("R03", "geoeffnete Dateien: nur force hilft; discard verwirft ausdruecklich")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(Prepare(h, TextLike(4000, 22)));
    auto image = ReadBytes(Img(L"x.img"));
    REQUIRE(Cmd(h, L"MOUNT", L'T').IsOk());
    {
        Open o(*h.Fs(L'T'), L"\\daten.bin");
        Message r = Cmd(h, L"DISMOUNT", L'T');
        CHECK(!r.IsOk() && r.Get(L"open") == L"1" && r.Get(L"savefailed").empty());
        r = Cmd(h, L"DISMOUNT", L'T', { { L"discard", L"1" } });
        CHECK(!r.IsOk() && r.Get(L"open") == L"1");
    }
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\neu.bin", TextLike(9000, 23))));
    hook::writeFile.Arm(0, 1000);
    CHECK(!Cmd(h, L"DISMOUNT", L'T').IsOk() && !h.List(L'T')[L"lasterror"].empty());
    hook::writeFile.Off();
    CHECK(Cmd(h, L"DISMOUNT", L'T', { { L"discard", L"1" } }).IsOk());
    CHECK(ReadBytes(Img(L"x.img")) == image && h.List(L'T')[L"lasterror"].empty());
}
TEST("R03", "QUIT: Speichern scheitert -> laeuft weiter; mit discard beendet es")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(Prepare(h, TextLike(4000, 24)));
    REQUIRE(Cmd(h, L"MOUNT", L'T').IsOk());
    hook::writeFile.Arm(0, 100000);
    Message r = h.Do(Msg(L"QUIT"));
    CHECK(!r.IsOk() && r.Get(L"savefailed") == L"1");
    CHECK(h.Fs(L'T') != nullptr);
    CHECK(WaitForSingleObject(h.h->StopEvent(), 0) == WAIT_TIMEOUT);
    if (WaitForSingleObject(h.h->StopEvent(), 0) != WAIT_TIMEOUT) return;
    r = h.Do(Msg(L"QUIT", { { L"discard", L"1" } }));
    hook::writeFile.Off();
    CHECK(r.IsOk() && !h.Fs(L'T'));
    CHECK(WaitForSingleObject(h.h->StopEvent(), 0) == WAIT_OBJECT_0);
}
TEST("R03", "Beenden (Herunterfahren) ohne Speichermoeglichkeit: Hinweis bis zum naechsten gelungenen Speichern")
{
    auto d = TextLike(4000, 25);
    std::vector<BYTE> image;
    {
        HostRun h;
        REQUIRE(h.ok);
        REQUIRE(Prepare(h, d));
        image = ReadBytes(Img(L"x.img"));
        REQUIRE(Cmd(h, L"MOUNT", L'T').IsOk());
        REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\neu.bin", d)));
        HANDLE lock = CreateFileW(Img(L"x.img").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        REQUIRE(lock != INVALID_HANDLE_VALUE);
        h.Stop();
        CloseHandle(lock);
    }
    CHECK(ReadBytes(Img(L"x.img")) == image);
    for (int i = 0; i < 2; i++) {   // der Hinweis uebersteht auch einen weiteren Neustart (dieser speichert ...)
        HostRun h;
        REQUIRE(h.ok);
        REQUIRE(h.Fs(L'T'));
        std::wstring e = h.List(L'T')[L"lasterror"];
        if (i == 0) { CHECK(e.find(L"ging der Inhalt verloren") != std::wstring::npos); Note("%s", U8(e).c_str()); }
        else CHECKM(e.empty(), U8(e));   // ... deshalb ist er beim zweiten Mal weg
        h.Stop();
    }
}
TEST("R03", "Beenden: kurz gesperrtes Image wird nach erneutem Versuch gespeichert")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(Prepare(h, TextLike(4000, 26)));
    auto image = ReadBytes(Img(L"x.img"));
    REQUIRE(Cmd(h, L"MOUNT", L'T').IsOk());
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\neu.bin", TextLike(9000, 27))));
    HANDLE lock = CreateFileW(Img(L"x.img").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(lock != INVALID_HANDLE_VALUE);
    std::thread th([&] { Sleep(700); CloseHandle(lock); });
    h.Stop();
    th.join();
    CHECK(ReadBytes(Img(L"x.img")) != image);
    CHECK(Files(Work()).size() == 1);
}

static bool ImageHas(const std::wstring& image, const wchar_t* file, const std::vector<BYTE>& d)
{
    auto fs = MakeFs(L'Y', 64ull << 20, 0);
    std::wstring err;
    std::vector<BYTE> g;
    return Loaded(fs->LoadImage(image, err)) && NT_SUCCESS(GetFile(*fs, file, g)) && g == d;
}
static std::wstring LostNote(wchar_t l)
{
    wchar_t b[512];
    GetPrivateProfileStringW(L"SaveFailed", Letter(l).c_str(), L"", b, 512, ServicePath(kConfigFile).c_str());
    return b;
}
TEST("R03", "Beenden: ein Laufwerk ohne Speichermoeglichkeit haelt die anderen nicht auf; der Vermerk steht sofort da")
{
    auto d = TextLike(50000, 28);
    {
        HostRun h;
        REQUIRE(h.ok);
        for (wchar_t l : { L'O', L'P' }) {
            REQUIRE(h.Create(l, { { L"image", Work() + L"\\" + l + L".img" } }));
            REQUIRE(NT_SUCCESS(PutFile(*h.Fs(l), L"\\neu.bin", d)));
        }
        CreateDirectoryW(Img(L"O.img").c_str(), nullptr);   // O kommt zuerst dran und scheitert immer
        std::atomic<bool> done{ false };
        std::wstring early;
        std::thread th([&] { while (!done && early.empty()) { early = LostNote(L'O'); Sleep(5); } });
        h.Stop();
        done = true;
        th.join();
        CHECK(!early.empty());
    }
    std::wstring log = LogText();
    size_t p = log.find(L"Laufwerk P: Image gespeichert"), first = log.find(L"Laufwerk O: Speichern fehlgeschlagen");
    size_t second = log.find(L"Laufwerk O: Speichern fehlgeschlagen", first + 1);
    CHECK(first != std::wstring::npos && second != std::wstring::npos && p != std::wstring::npos && p < second);
    CHECK(ImageHas(Img(L"P.img"), L"\\neu.bin", d));
    RemoveDirectoryW(Img(L"O.img").c_str());
    HostRun h;
    REQUIRE(h.ok);
    CHECK(h.List(L'O')[L"lasterror"].find(L"verloren") != std::wstring::npos && h.List(L'P')[L"lasterror"].empty());
}
TEST("R03", "Beenden: gelingt ein spaeterer Versuch, verschwindet der Vermerk wieder")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(Prepare(h, TextLike(4000, 29)));
    REQUIRE(Cmd(h, L"MOUNT", L'T').IsOk());
    auto d = TextLike(9000, 30);
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'T'), L"\\neu.bin", d)));
    HANDLE lock = CreateFileW(Img(L"x.img").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(lock != INVALID_HANDLE_VALUE);
    bool seen = false;
    std::thread th([&] {   // gibt das Image frei, sobald der Vermerk steht
        for (int i = 0; i < 150 && !seen; i++) { seen = !LostNote(L'T').empty(); Sleep(5); }
        CloseHandle(lock);
    });
    h.Stop();
    th.join();
    CHECK(seen);
    CHECKM(LostNote(L'T').empty(), U8(LostNote(L'T')));
    CHECK(ImageHas(Img(L"x.img"), L"\\neu.bin", d));
}
TEST("R03", "Beenden: ein langes Laden haelt das Speichern der anderen Laufwerke nicht auf")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(Prepare(h, Random(24u << 20, 31), false));      // T: 7 Bloecke
    auto image = ReadBytes(Img(L"x.img"));
    REQUIRE(h.Create(L'O', { { L"image", Img(L"O.img") } }));
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'O'), L"\\neu.bin", TextLike(5000, 32))));
    hook::readDelayMs = 300;                                // Laden dauert ueber 4 s
    Message r;
    std::wstring err;
    bool ok = true;
    std::thread client([&] { ok = PipeCall(Msg(L"MOUNT", { { L"letter", L"T" } }), r, &err, 30000); });
    auto v = h.h->Get(L'T');
    for (int i = 0; i < 300; i++) { if (!v->op.try_lock()) break; v->op.unlock(); Sleep(10); }
    unsigned long long t0 = GetTickCount64(), saved = 0;
    std::atomic<bool> done{ false };
    std::thread watch([&] { while (!done && !saved) { if (ExistsFile(Img(L"O.img"))) saved = GetTickCount64() - t0; else Sleep(5); } });
    h.Stop();
    unsigned long long all = GetTickCount64() - t0;
    done = true;
    watch.join();
    client.join();
    hook::readDelayMs = 0;
    Note("O gespeichert nach %llu ms, beendet nach %llu ms; MOUNT T: %s", saved, all, U8(err).c_str());
    CHECK(saved && saved < 1000 && all > 2000);
    CHECK(!ok && !fake::Mounted(L'T'));                     // nicht erst noch einhaengen
    CHECK(ReadBytes(Img(L"x.img")) == image);
}
TEST("R03", "Beenden bei Speichermangel an vielen Stellen: Prozess lebt, beide Images sind vollstaendig")
{
    int hits = 0;
    for (long k : { 0, 1, 2, 4, 7, 11, 17, 26, 40, 60, 90, 130 }) {
        ResetConfig();
        auto d = TextLike(60000, 40 + k);
        HostRun h;
        REQUIRE(h.ok);
        for (wchar_t l : { L'O', L'P' }) {
            REQUIRE(h.Create(l, { { L"image", Work() + L"\\" + l + L".img" }, { L"label", L"eine lange Bezeichnung" }, { L"loadimage", L"0" } }));
            REQUIRE(NT_SUCCESS(PutFile(*h.Fs(l), L"\\neu.bin", d)));
        }
        hook::FailNew(k);
        h.Stop();
        hits += hook::NewHits() != 0;
        hook::NewOff();
        for (wchar_t l : { L'O', L'P' }) CHECKM(ImageHas(Work() + L"\\" + l + L".img", L"\\neu.bin", d), std::to_string(k) + " " + (char)l);
        CHECKM(LostNote(L'O').empty() && LostNote(L'P').empty(), std::to_string(k));
    }
    Note("%d Laeufe mit Speichermangel", hits);
    CHECK(hits > 8);
}
TEST("R03", "QUIT: Laufwerke ohne Image kommen zuletzt; die Meldung nennt schon ausgehaengte")
{
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(h.Create(L'O'));                                                  // ohne Image
    REQUIRE(h.Create(L'P', { { L"image", Img(L"P.img") } }));
    REQUIRE(h.Create(L'T', { { L"image", Img(L"T.img") } }));
    auto d = TextLike(3000, 33);
    for (wchar_t l : { L'O', L'P', L'T' }) REQUIRE(NT_SUCCESS(PutFile(*h.Fs(l), L"\\neu.bin", d)));
    CreateDirectoryW(Img(L"T.img").c_str(), nullptr);                         // T laesst sich nicht speichern
    Message r = h.Do(Msg(L"QUIT"));
    CHECK(!r.IsOk() && r.Get(L"savefailed") == L"1");
    REQUIRE(h.Fs(L'O') && h.Fs(L'T'));
    std::vector<BYTE> g;
    CHECK(NT_SUCCESS(GetFile(*h.Fs(L'O'), L"\\neu.bin", g)) && g == d);
    CHECK(!h.Fs(L'P') && ImageHas(Img(L"P.img"), L"\\neu.bin", d));
    CHECKM(r.Get(L"message").find(L"ausgehängt: P:.") != std::wstring::npos, U8(r.Get(L"message")));
    RemoveDirectoryW(Img(L"T.img").c_str());
    CHECK(h.Do(Msg(L"QUIT")).IsOk() && !h.Fs(L'O') && !h.Fs(L'T'));
    CHECK(ImageHas(Img(L"T.img"), L"\\neu.bin", d));
}

// ---------------------------------------------------------------------------- R04

TEST("R04", "zweites Laufwerk mit demselben Image: CREATE, UPDATE und Speichern unter werden abgelehnt")
{
    std::wstring sub = Work() + L"\\Unterordner";
    CreateDirectoryW(sub.c_str(), nullptr);
    _wsystem((L"mklink /J \"" + Work() + L"\\Link\" \"" + sub + L"\" >nul").c_str());
    std::wstring base = sub + L"\\O.img", up = base;
    for (auto& c : up) c = (wchar_t)towupper(c);
    HostRun h;
    REQUIRE(h.ok);
    REQUIRE(h.Create(L'O', { { L"image", base } }));
    REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'O'), L"\\o.txt", TextLike(3000, 30))));
    REQUIRE(Cmd(h, L"SAVE", L'O').IsOk());
    auto image = ReadBytes(base);
    REQUIRE(h.Create(L'P', { { L"image", Img(L"p.img") } }));
    const std::wstring forms[] = { base, up, Work() + L"\\Unterordner\\..\\Unterordner\\O.img", Work() + L"\\Link\\O.img" };
    for (auto& f : forms) {
        std::string w = U8(f.substr(Work().size()));
        CHECKM(!Cmd(h, L"UPDATE", L'P', { { L"size", U64(64ull << 20) }, { L"image", f } }).IsOk(), "UPDATE " + w);
        CHECKM(!Cmd(h, L"SAVE", L'P', { { L"path", f }, { L"bind", L"0" } }).IsOk(), "SAVE bind=0 " + w);
        CHECKM(!Cmd(h, L"SAVE", L'P', { { L"path", f } }).IsOk(), "SAVE " + w);
        Message c = Msg(L"CREATE", { { L"letter", L"T" }, { L"size", U64(64ull << 20) }, { L"image", f } });
        CHECKM(!h.Do(c).IsOk(), "CREATE " + w);
        CHECKM(ReadBytes(base) == image, w);
        CHECKM(h.List(L'P')[L"image"] == Img(L"p.img"), w);
        CHECKM(h.List(L'T').empty(), w);
        Cmd(h, L"DELETE", L'T', { { L"discard", L"1" } });
    }
    // Erlaubt: nur lesen; das eigene Ziel; nach dem Loesen der Zuordnung
    CHECK(Cmd(h, L"SAVE", L'O', { { L"path", up } }).IsOk());
    CHECK(h.Create(L'T', { { L"image", base }, { L"saveimage", L"0" } }));
    CHECK(Cmd(h, L"DELETE", L'O').IsOk());
    CHECK(Cmd(h, L"UPDATE", L'P', { { L"size", U64(64ull << 20) }, { L"image", base } }).IsOk());
}
TEST("R04", "alte INI mit doppeltem Ziel: nur eines wird eingehaengt, das Image bleibt heil")
{
    auto d = TextLike(5000, 31);
    {
        HostRun h;
        REQUIRE(h.ok);
        REQUIRE(h.Create(L'O', { { L"image", Img(L"x.img") }, { L"autosave", L"5" } }));
        REQUIRE(NT_SUCCESS(PutFile(*h.Fs(L'O'), L"\\o.txt", d)));
        h.Stop();
    }
    std::wstring ini = ServicePath(kConfigFile);
    for (auto& [k, v] : std::initializer_list<std::pair<const wchar_t*, std::wstring>>{ { L"letter", L"P" }, { L"size", U64(64ull << 20) }, { L"image", Img(L"x.img") } })
        WritePrivateProfileStringW(L"Volume.P", k, v.c_str(), ini.c_str());
    HostRun h;
    REQUIRE(h.ok);
    CHECK(h.Fs(L'O') && !h.Fs(L'P'));
    CHECK(h.List(L'P')[L"lasterror"].find(L"O:") != std::wstring::npos);
    Note("P: %s", U8(h.List(L'P')[L"lasterror"]).c_str());
    CHECK(!Cmd(h, L"MOUNT", L'P').IsOk());
    REQUIRE(Cmd(h, L"UPDATE", L'P', { { L"size", U64(64ull << 20) }, { L"image", Img(L"p.img") } }).IsOk());
    CHECK(Cmd(h, L"MOUNT", L'P').IsOk());
    h.Stop();
    auto fs = MakeFs(L'T', 64ull << 20, 0);
    std::wstring err;
    REQUIRE(Loaded(fs->LoadImage(Img(L"x.img"), err)));
    std::vector<BYTE> g;
    GetFile(*fs, L"\\o.txt", g);
    CHECK(g == d);
}
TEST("R04", "gleichzeitige Auftraege auf dasselbe Ziel: hoechstens einer gewinnt")
{
    for (int round = 0; round < 10; round++) {
        ResetConfig();
        HostRun h;
        REQUIRE(h.ok);
        std::atomic<int> ok{ 0 };
        std::vector<std::thread> th;
        for (wchar_t l : { L'O', L'P', L'T', L'X' })
            th.emplace_back([&, l] {
                Message m = Msg(L"CREATE", { { L"letter", Letter(l) }, { L"size", U64(64ull << 20) }, { L"image", Img(L"x.img") } });
                if (h.Do(m).IsOk()) ok++;
            });
        for (auto& x : th) x.join();
        CHECKM(ok == 1, std::to_string(ok));
        h.Stop();
        DeleteFileW(Img(L"x.img").c_str());
    }
}
TEST("R04", "Buchstabe aendern: Einstellungen, Image und Zuordnung wandern mit; Fehler aendern nichts")
{
    auto d = TextLike(5000, 32);
    {
        HostRun h;
        REQUIRE(h.ok);
        REQUIRE(Prepare(h, d));
        REQUIRE(h.Create(L'P'));
        auto args = [&](const wchar_t* to) {
            return Msg(L"UPDATE", { { L"letter", to }, { L"from", L"T" }, { L"size", U64(48ull << 20) }, { L"image", Img(L"x.img") }, { L"label", L"Umzug" } });
        };
        CHECK(!h.Do(args(L"P")).IsOk());                 // belegt
        CHECK(!h.List(L'T').empty() && h.List(L'T')[L"label"] == L"Bilder");
        hook::iniWrite.Arm(3, 1);                        // INI scheitert mittendrin
        CHECK(!h.Do(args(L"X")).IsOk());
        hook::iniWrite.Off();
        CHECK(!h.List(L'T').empty() && h.List(L'X').empty());
        CHECK(h.Do(args(L"X")).IsOk());
        CHECK(h.List(L'T').empty());
        CHECK(h.List(L'X')[L"label"] == L"Umzug");
        CHECK(Cmd(h, L"MOUNT", L'X').IsOk());
        std::vector<BYTE> g;
        if (h.Fs(L'X')) GetFile(*h.Fs(L'X'), L"\\daten.bin", g);
        CHECK(g == d);
        Message m = args(L"T");
        m.args[L"from"] = L"X";
        CHECK(!h.Do(m).IsOk());                          // eingehaengt
        CHECK(h.Fs(L'X') != nullptr);
        CHECK(!h.Create(L'T', { { L"image", Img(L"x.img") } }));   // Ziel gehoert weiter X
        h.Stop();
    }
    HostRun h;
    REQUIRE(h.ok);
    CHECK(h.List(L'T').empty() && h.Fs(L'X') && h.List(L'X')[L"size"] == U64(48ull << 20));
}
