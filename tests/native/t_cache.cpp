// R09: Cache verlagern. Echte Ordner und Verknuepfungen im Testordner, Laufwerk per DefineDosDevice, Dienst nachgebildet.
#define FAKEWIN_ACTIVE
#include "fakewin.h"
#include "gui/cache.cpp"
using namespace t;

// Zustand, den sonst gui.cpp haelt
namespace gui {
HINSTANCE g_inst = nullptr;
HWND g_main = nullptr;
GuiSettings g_set;
Message g_last;
bool g_online = false;
void RequestRefresh() {}
const KV* FindVolume(wchar_t letter)
{
    for (auto& [name, kv] : g_last.sections) if (!name.empty() && towupper(name[0]) == towupper(letter)) return &kv;
    return nullptr;
}
void QueryList()
{
    Message req, resp;
    req.cmd = L"LIST";
    g_online = PipeCall(req, resp, nullptr, 2000);
    g_last = g_online ? resp : Message();
}
}
using namespace gui;

namespace {

struct Rig {   // ein Chrome-Profil mit Cache und ein eingehaengtes RAM-Laufwerk
    std::wstring root = Work() + L"\\profil", prof, link;
    fw::Drive drive{ Work() + L"\\laufwerk" };
    KV vol;
    bool failUpdate = false;
    HWND dlg = nullptr;
    Rig()
    {
        for (const wchar_t* d : { L"", L"\\Local", L"\\Roaming", L"\\Local\\Google", L"\\Local\\Google\\Chrome", L"\\Local\\Google\\Chrome\\User Data",
                                  L"\\Local\\Google\\Chrome\\User Data\\Default", L"\\Local\\Google\\Chrome\\User Data\\Default\\Cache" })
            CreateDirectoryW((root + d).c_str(), nullptr);
        prof = root + L"\\Local\\Google\\Chrome\\User Data\\Default";
        link = prof + L"\\Cache";
        WriteBytes(prof + L"\\Preferences", { 1 });
        WriteBytes(link + L"\\alt.bin", Fill(100, 7));
        SetEnvironmentVariableW(L"RDB_CACHE_TEST_ROOT", root.c_str());
        VolumeConfig c;
        c.letter = drive.letter;
        c.size = 1ull << 30;
        vol = c.ToKV();
        vol[L"state"] = L"mounted";
        fw::pipe = [this](const Message& q, Message& r, std::wstring* err) {
            r = Message();
            if (q.cmd == L"UPDATE") {
                if (failUpdate) { if (err) *err = L"UPDATE abgelehnt"; return false; }
                for (auto& [k, v] : q.args) vol[k] = v;
                return true;
            }
            r.sections.emplace_back(std::wstring(1, drive.letter), vol);
            return true;
        };
        QueryList();
    }
    ~Rig()
    {
        if (dlg) DestroyWindow(dlg);
        SetEnvironmentVariableW(L"RDB_CACHE_TEST_ROOT", nullptr);
    }
    // Dialog unsichtbar oeffnen, Eintrag auswaehlen, Knopf druecken; Ergebnis steht in fw::boxes
    void Click(int button, const wchar_t* folder = L"Cache")
    {
        if (dlg) DestroyWindow(dlg);
        fw::boxes.clear();
        QueryList();
        dlg = CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_CACHE), nullptr, CacheProc, 0);
        REQUIREM(dlg != nullptr, std::to_string(GetLastError()));
        SetDlgItemTextW(dlg, IDC_CACHE_FOLDER, folder);
        HWND lv = GetDlgItem(dlg, IDC_CACHE_LIST);
        CHECK(ListView_GetItemCount(lv) == 1);
        ListView_SetItemState(lv, 0, LVIS_SELECTED, LVIS_SELECTED);
        SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(button, BN_CLICKED), 0);
    }
    void Move(const wchar_t* folder = L"Cache") { Click(IDC_CACHE_MOVE, folder); }
    void Restore() { Click(IDC_CACHE_RESTORE); }
    std::wstring Target() { std::wstring t; return ReadLink(link, t) ? t : std::wstring(); }
    bool Plain() { DWORD a = GetFileAttributesW(link.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT); }
    std::string Say() { std::string s; for (auto& b : fw::boxes) s += U8(b) + " // "; return s; }
    void Dir(const std::wstring& rel) { CreateDirectoryW((drive.dir + L"\\" + rel).c_str(), nullptr); }
};

} // namespace

TEST("R09", "gewoehnlicher Ablauf: verlagern, anderer Ordner, wiederherstellen; nichts bleibt zurueck")
{
    Rig r;
    REQUIRE(r.drive.letter);
    r.Move();
    CHECKM(r.Target() == r.drive.Path(L"Cache\\Chrome-Default"), U8(r.Target()) + " " + r.Say());
    CHECK(r.vol[L"folders"] == L"Cache\\Chrome-Default");
    CHECK(WriteBytes(r.link + L"\\neu.bin", Fill(10, 1)) && ExistsFile(r.drive.dir + L"\\Cache\\Chrome-Default\\neu.bin"));
    CHECK(!ExistsFile(r.link + L"\\alt.bin"));
    r.Move();   // noch einmal dasselbe: bleibt, Inhalt auch
    CHECK(r.Target() == r.drive.Path(L"Cache\\Chrome-Default") && ExistsFile(r.link + L"\\neu.bin"));
    r.Move(L"Zweit");   // anderer Basisordner: altes eigenes Ziel wird aufgeraeumt
    CHECK(r.Target() == r.drive.Path(L"Zweit\\Chrome-Default"));
    CHECK(!ExistsFile(r.drive.dir + L"\\Cache\\Chrome-Default"));
    CHECKM(r.vol[L"folders"] == L"Zweit\\Chrome-Default", U8(r.vol[L"folders"]));
    r.Restore();
    CHECK(r.Plain() && Files(r.link).empty());
    CHECK(!ExistsFile(r.drive.dir + L"\\Zweit\\Chrome-Default") && r.vol[L"folders"].empty());
}

TEST("R09", "fremde Datei im gleichnamigen Zielordner uebersteht Verlagern und Wiederherstellen")
{
    Rig r;
    REQUIRE(r.drive.letter);
    r.Dir(L"Cache");
    r.Dir(L"Cache\\Chrome-Default");
    const std::wstring own = r.drive.dir + L"\\Cache\\Chrome-Default\\wichtig.txt";
    WriteBytes(own, Fill(50, 3));
    r.Move();
    CHECKM(!r.Target().empty(), r.Say());
    WriteBytes(r.link + L"\\cache.bin", Fill(10, 1));
    CHECK(ReadBytes(own) == Fill(50, 3));
    r.Restore();
    CHECK(r.Plain());
    CHECK(ReadBytes(own) == Fill(50, 3));
    CHECK(Files(r.drive.dir + L"\\Cache").size() == 1);
}

TEST("R09", "auch ein leerer vorhandener Ordner wird nicht uebernommen")
{
    Rig r;
    REQUIRE(r.drive.letter);
    r.Dir(L"Cache");
    r.Dir(L"Cache\\Chrome-Default");
    r.Move();
    CHECKM(!r.Target().empty(), r.Say());
    r.Restore();
    CHECK(r.Plain() && ExistsFile(r.drive.dir + L"\\Cache\\Chrome-Default"));
}

TEST("R09", "Verknuepfung stimmt, Ziel fehlt: Ordner und Eintrag in der Ordnerliste werden erneuert")
{
    Rig r;
    REQUIRE(r.drive.letter);
    r.Move();
    REQUIRE(!r.Target().empty());
    RemoveDirectoryW((r.drive.dir + L"\\Cache\\Chrome-Default").c_str());
    RemoveDirectoryW((r.drive.dir + L"\\Cache").c_str());
    r.vol[L"folders"] = L"Eigener";
    r.Move();
    CHECKM(ExistsFile(r.drive.dir + L"\\Cache\\Chrome-Default"), r.Say());
    CHECKM(r.vol[L"folders"] == L"Eigener;Cache\\Chrome-Default", U8(r.vol[L"folders"]));
    CHECK(WriteBytes(r.link + L"\\geht.bin", { 1 }));
    r.Restore();
    CHECK(r.Plain() && !ExistsFile(r.drive.dir + L"\\Cache\\Chrome-Default") && r.vol[L"folders"] == L"Eigener");
}

TEST("R09", "Verknuepfung ohne Nachweis (bis 1.7.4): nur die Verknuepfung wird entfernt, der Ordner bleibt mit Hinweis")
{
    Rig r;
    REQUIRE(r.drive.letter);
    r.Dir(L"Cache");
    r.Dir(L"Cache\\Chrome-Default");
    WriteBytes(r.drive.dir + L"\\Cache\\Chrome-Default\\fremd.txt", Fill(20, 9));
    r.vol[L"folders"] = L"Cache\\Chrome-Default";
    DeleteFileW((r.link + L"\\alt.bin").c_str());
    RemoveDirectoryW(r.link.c_str());
    DWORD e = 0;
    REQUIRE(CreateJunction(r.link, r.drive.Path(L"Cache\\Chrome-Default"), e));
    r.Restore();
    CHECK(r.Plain());
    CHECK(ReadBytes(r.drive.dir + L"\\Cache\\Chrome-Default\\fremd.txt") == Fill(20, 9));
    CHECKM(fw::boxes.size() == 2 && fw::boxes.back().find(L"Cache\\Chrome-Default") != std::wstring::npos, r.Say());
}

TEST("R09", "Laufwerk ausgehaengt, Buchstabe fremd, Eintrag fehlt oder Verknuepfung im Pfad: Ziel bleibt stehen")
{
    for (int kind = 0; kind < 4; kind++) {
        for (auto& f : Files(Work())) if (f != L"laufwerk") Note("Rest: %s", U8(f).c_str());
        Rig r;
        REQUIRE(r.drive.letter);
        r.Move();
        REQUIRE(!r.Target().empty());
        const std::wstring dir = r.drive.dir + L"\\Cache\\Chrome-Default";
        WriteBytes(dir + L"\\daten.bin", Fill(10, 5));
        if (kind == 0) r.vol[L"state"] = L"dismounted";
        if (kind == 1) fw::pipe = [](const Message&, Message& m, std::wstring*) { m = Message(); return true; };   // Buchstabe gehoert nicht (mehr) zu uns
        if (kind == 2) r.vol[L"folders"] = L"";
        if (kind == 3) {   // jemand hat den Basisordner durch eine Verknuepfung ersetzt
            MoveFileExW((r.drive.dir + L"\\Cache").c_str(), (Work() + L"\\woanders").c_str(), 0);
            DWORD e = 0;
            REQUIRE(CreateJunction(r.drive.dir + L"\\Cache", Work() + L"\\woanders", e));
        }
        r.Restore();
        CHECKM(r.Plain(), "Fall " + std::to_string(kind));
        CHECKM(ExistsFile(kind == 3 ? Work() + L"\\woanders\\Chrome-Default\\daten.bin" : dir + L"\\daten.bin"), "Fall " + std::to_string(kind));
        // aufraeumen fuer den naechsten Fall
        RemoveDirectoryW((r.drive.dir + L"\\Cache").c_str());
        DeleteFileW((Work() + L"\\woanders\\Chrome-Default\\daten.bin").c_str());
        RemoveDirectoryW((Work() + L"\\woanders\\Chrome-Default").c_str());
        RemoveDirectoryW((Work() + L"\\woanders").c_str());
        DeleteFileW((dir + L"\\daten.bin").c_str());
        RemoveDirectoryW(dir.c_str());
        RemoveDirectoryW((r.drive.dir + L"\\Cache").c_str());
        DeleteFileW((ExeDir() + L"\\" + kGuiConfigFile).c_str());
    }
}

TEST("R09", "Einstellungen nicht beschreibbar: nichts wird veraendert, Meldung statt Erfolg")
{
    Rig r;
    REQUIRE(r.drive.letter);
    hook::iniWrite.Arm(0, 100);
    r.Move();
    hook::iniWrite.Off();
    CHECK(r.Plain() && ExistsFile(r.link + L"\\alt.bin"));
    CHECK(!ExistsFile(r.drive.dir + L"\\Cache\\Chrome-Default"));
    CHECKM(!fw::boxes.empty() && fw::boxes.back().find(L"0 von 1") != std::wstring::npos, r.Say());
}

TEST("R09", "Cache in Benutzung: kein Erfolg, kein Zielordner bleibt zurueck; Ordnerliste abgelehnt: Hinweis")
{
    Rig r;
    REQUIRE(r.drive.letter);
    HANDLE h = CreateFileW((r.link + L"\\alt.bin").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    r.Move();
    CloseHandle(h);
    CHECK(r.Plain() && ExistsFile(r.link + L"\\alt.bin"));
    CHECK(!ExistsFile(r.drive.dir + L"\\Cache\\Chrome-Default"));
    CHECKM(!fw::boxes.empty() && fw::boxes.back().find(L"0 von 1") != std::wstring::npos, r.Say());
    r.failUpdate = true;
    r.Move();
    CHECK(!r.Target().empty());
    CHECKM(!fw::boxes.empty() && fw::boxes.back().find(L"UPDATE abgelehnt") != std::wstring::npos, r.Say());
}

#ifndef RDB_BASELINE
TEST("R09", "Laufwerk oder Dienst verschwindet, waehrend der Dialog offen ist: nichts wird veraendert")
{
    for (bool service : { false, true }) {
        Rig r;
        REQUIRE(r.drive.letter);
        r.Click(0);
        fw::boxes.clear();
        fw::pipe = [&](const Message& q, Message& m, std::wstring*) { m = Message(); if (service) SetLastError(ERROR_TIMEOUT); return !service && q.cmd == L"LIST"; };
        SendMessageW(r.dlg, WM_COMMAND, MAKEWPARAM(IDC_CACHE_MOVE, BN_CLICKED), 0);
        CHECKM(fw::Said(T(service ? S_SVC_NONE : S_CD_NO_DRIVE)), r.Say());
        CHECK(r.Plain() && ExistsFile(r.link + L"\\alt.bin") && Files(r.drive.dir).empty());
        std::wstring err;
        CHECK(!UpdateFolders(r.drive.letter, L"Cache\\x", L"", err) && !err.empty());
        CHECK(UpdateFolders(r.drive.letter, L"", L"Cache\\x", err));
        t::ResetConfig();
    }
}
#endif

#ifndef RDB_BASELINE
TEST("R09", "Frage der Deinstallation: erkennt umgeleitete Caches")
{
    Rig r;
    REQUIRE(r.drive.letter);
    CHECK(!CacheRedirected());
    r.Move();
    QueryList();
    CHECK(CacheRedirected());
    r.Restore();
    CHECK(!CacheRedirected());
}
#endif

bool ListIsBuffered(HWND lv);   // t_theme.cpp

TEST("R16", "Cache-Dialog: Die Liste hat hell und dunkel denselben Zeichenweg wie das Hauptfenster")
{
    Rig r;
    REQUIRE(r.drive.letter);
    for (ThemeMode m : { ThemeMode::Light, ThemeMode::Dark }) {
        ThemeInit(m);
        r.Click(IDC_CACHE_REFRESH);
        HWND lv = GetDlgItem(r.dlg, IDC_CACHE_LIST);
        CHECKM(ListIsBuffered(lv), m == ThemeMode::Light ? "hell" : "dunkel");
        CHECK(ListView_GetBkColor(lv) == (IsDark() ? Colors().listBg : GetSysColor(COLOR_WINDOW)));
    }
    ThemeInit(ThemeMode::Light);
}
