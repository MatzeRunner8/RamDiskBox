// R14 (TEMP umleiten), R17 (Laufwerksdialog). Dialoge laufen unsichtbar, die Registry ist nachgebildet.
#define FAKEWIN_ACTIVE
#include "fakewin.h"
#include "gui/dialogs.cpp"
#undef GetLogicalDrives   // hier zaehlen die echten Laufwerke des PCs
#undef QueryDosDeviceW
using namespace t;
using namespace gui;

static const wchar_t kEnv[] = L"HKCU\\Environment";

namespace {
struct TempRig {
    fw::Drive drive{ Work() + L"\\laufwerk" };
    KV vol;
    bool failUpdate = false;
    HWND dlg = nullptr;
    TempRig()
    {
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
        Message req;
        req.cmd = L"LIST";
        g_online = FakePipe(req, g_last, nullptr);
    }
    ~TempRig() { if (dlg) DestroyWindow(dlg); }
    void Open()
    {
        if (dlg) DestroyWindow(dlg);
        fw::boxes.clear();
        dlg = CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_TEMP), nullptr, TempProc, 0);
        REQUIRE(dlg != nullptr);
    }
    void Set(const wchar_t* folder = L"Temp")
    {
        Open();
        SetDlgItemTextW(dlg, IDC_TEMP_FOLDER, folder);
        SendMessageW(dlg, WM_COMMAND, IDOK, 0);
    }
    bool CanReset() { return IsWindowEnabled(GetDlgItem(dlg, IDC_TEMP_RESET)) != FALSE; }
    void Reset() { Open(); SendMessageW(dlg, WM_COMMAND, IDC_TEMP_RESET, 0); }
    std::wstring To(const wchar_t* f = L"Temp") { return drive.Path(f); }
    std::string Say() { std::string s; for (auto& b : fw::boxes) s += U8(b) + " // "; return s; }
    static std::string Now()
    {
        DWORD a, b;
        std::wstring t = fw::RegText(kEnv, L"TEMP", &a), m = fw::RegText(kEnv, L"TMP", &b);
        return "TEMP(" + std::to_string(a) + ")=" + U8(t) + " TMP(" + std::to_string(b) + ")=" + U8(m);
    }
    static bool Is(const wchar_t* name, const std::wstring& v, DWORD type)
    {
        DWORD ty;
        return fw::RegText(kEnv, name, &ty) == v && ty == type;
    }
};
}

TEST("R14", "verschiedene Werte und Typen kommen genau so zurueck")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    fw::RegPut(kEnv, L"TEMP", L"D:\\Eigenes Temp", REG_SZ);
    fw::RegPut(kEnv, L"TMP", L"%USERPROFILE%\\tmp", REG_EXPAND_SZ);
    r.Set();
    CHECKM(r.Is(L"TEMP", r.To(), REG_EXPAND_SZ) && r.Is(L"TMP", r.To(), REG_EXPAND_SZ), r.Now());
    CHECK(ExistsFile(r.drive.dir + L"\\Temp") && r.vol[L"folders"] == L"Temp");
    r.Set(L"Anderswo");   // zweite Umleitung: die ersten Werte gelten weiter
    CHECKM(r.Is(L"TEMP", r.To(L"Anderswo"), REG_EXPAND_SZ), r.Now());
    r.Reset();
    CHECKM(r.Is(L"TEMP", L"D:\\Eigenes Temp", REG_SZ) && r.Is(L"TMP", L"%USERPROFILE%\\tmp", REG_EXPAND_SZ), r.Now());
    CHECKM(fw::Said(L"D:\\Eigenes Temp") && fw::Said(L"%USERPROFILE%\\tmp"), r.Say());
    CHECK(fw::broadcasts == 3);
    r.Open();
    CHECK(!r.CanReset());
}

TEST("R14", "TMP oder beide fehlten vorher: danach fehlen sie wieder")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    fw::RegPut(kEnv, L"TEMP", L"C:\\T", REG_EXPAND_SZ);
    r.Set();
    CHECK(fw::RegHas(kEnv, L"TMP"));
    r.Reset();
    CHECKM(r.Is(L"TEMP", L"C:\\T", REG_EXPAND_SZ) && !fw::RegHas(kEnv, L"TMP"), r.Now());
    fw::reg[L"hkcu\\environment"].clear();
    r.Set();
    CHECK(fw::RegHas(kEnv, L"TEMP") && fw::RegHas(kEnv, L"TMP"));
    r.Open();
    CHECK(r.CanReset());
    r.Reset();
    CHECKM(!fw::RegHas(kEnv, L"TEMP") && !fw::RegHas(kEnv, L"TMP"), r.Now());
}

TEST("R14", "Schreiben scheitert beim ersten oder zweiten Wert: alles wie vorher, Fehlermeldung")
{
    for (long at : { 0L, 1L }) {
        TempRig r;
        REQUIRE(r.drive.letter);
        fw::RegPut(kEnv, L"TEMP", L"C:\\A", REG_EXPAND_SZ);
        fw::RegPut(kEnv, L"TMP", L"C:\\B", REG_SZ);
        fw::failSetAfter = at;
        r.Set();
        CHECKM(r.Is(L"TEMP", L"C:\\A", REG_EXPAND_SZ) && r.Is(L"TMP", L"C:\\B", REG_SZ), r.Now());
        CHECKM(!fw::Said(L"zeigen jetzt") && fw::boxes.size() == 1 && fw::boxes[0].find(Win32Message(ERROR_ACCESS_DENIED)) != std::wstring::npos, r.Say());
        r.Open();
        CHECK(!r.CanReset());
        r.Set();   // zweiter Versuch
        CHECKM(r.Is(L"TEMP", r.To(), REG_EXPAND_SZ) && r.Is(L"TMP", r.To(), REG_EXPAND_SZ), r.Now());
        r.Reset();
        CHECKM(r.Is(L"TEMP", L"C:\\A", REG_EXPAND_SZ) && r.Is(L"TMP", L"C:\\B", REG_SZ), r.Now());
    }
}

TEST("R14", "Einstellungen nicht beschreibbar: TEMP bleibt unveraendert")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    fw::RegPut(kEnv, L"TEMP", L"C:\\A", REG_EXPAND_SZ);
    fw::RegPut(kEnv, L"TMP", L"C:\\B", REG_EXPAND_SZ);
    hook::iniWrite.Arm(0, 100);
    r.Set();
    hook::iniWrite.Off();
    CHECKM(r.Is(L"TEMP", L"C:\\A", REG_EXPAND_SZ) && r.Is(L"TMP", L"C:\\B", REG_EXPAND_SZ), r.Now() + " " + r.Say());
}

TEST("R14", "Zuruecksetzen scheitert in der Mitte: Sicherung bleibt, der zweite Versuch gelingt")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    fw::RegPut(kEnv, L"TEMP", L"C:\\A", REG_SZ);
    fw::RegPut(kEnv, L"TMP", L"C:\\B", REG_EXPAND_SZ);
    r.Set();
    fw::failSetAfter = 1;
    r.Reset();
    CHECKM(fw::boxes.size() == 1 && fw::boxes[0].find(Win32Message(ERROR_ACCESS_DENIED)) != std::wstring::npos, r.Say());
    r.Open();
    CHECK(r.CanReset());
    r.Reset();
    CHECKM(r.Is(L"TEMP", L"C:\\A", REG_SZ) && r.Is(L"TMP", L"C:\\B", REG_EXPAND_SZ), r.Now());
}

TEST("R14", "inzwischen selbst geaenderte Werte bleiben beim Zuruecksetzen")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    fw::RegPut(kEnv, L"TEMP", L"C:\\A", REG_EXPAND_SZ);
    fw::RegPut(kEnv, L"TMP", L"C:\\B", REG_EXPAND_SZ);
    r.Set();
    fw::RegPut(kEnv, L"TEMP", L"E:\\Neu", REG_SZ);
    r.Reset();
    CHECKM(r.Is(L"TEMP", L"E:\\Neu", REG_SZ) && r.Is(L"TMP", L"C:\\B", REG_EXPAND_SZ), r.Now());
    // selbst geaendert und danach neu umgeleitet: der neue eigene Wert ist die Sicherung
    r.Set();
    fw::RegPut(kEnv, L"TMP", L"F:\\Spaeter", REG_SZ);
    r.Set(L"Zwei");
    r.Reset();
    CHECKM(r.Is(L"TEMP", L"E:\\Neu", REG_SZ) && r.Is(L"TMP", L"F:\\Spaeter", REG_SZ), r.Now());
}

TEST("R14", "sehr langer Wert und Wert mit Leerzeichen am Rand")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    const std::wstring lang = L"C:\\" + std::wstring(5000, L'x'), rand = L" C:\\mit Rand ";
    fw::RegPut(kEnv, L"TEMP", lang, REG_EXPAND_SZ);
    fw::RegPut(kEnv, L"TMP", rand, REG_SZ);
    r.Set();
    r.Reset();
    CHECKM(r.Is(L"TEMP", lang, REG_EXPAND_SZ) && r.Is(L"TMP", rand, REG_SZ), std::to_string(r.Now().size()));
}

TEST("R14", "Sicherung aus 1.7.4 und Umleitung ohne Sicherung lassen sich zuruecksetzen")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    fw::RegPut(kEnv, L"TEMP", r.To(), REG_EXPAND_SZ);
    fw::RegPut(kEnv, L"TMP", r.To(), REG_EXPAND_SZ);
    GuiIni().Set(L"Temp", L"BackupTEMP", L"C:\\Alt");
    GuiIni().Set(L"Temp", L"BackupTMP", L"C:\\Alt2");
    r.Reset();
    CHECKM(r.Is(L"TEMP", L"C:\\Alt", REG_EXPAND_SZ) && r.Is(L"TMP", L"C:\\Alt2", REG_EXPAND_SZ), r.Now());
    fw::RegPut(kEnv, L"TEMP", r.To(), REG_EXPAND_SZ);   // zeigt aufs RAM-Laufwerk, aber nichts gemerkt
    fw::RegPut(kEnv, L"TMP", r.To(), REG_EXPAND_SZ);
    r.Open();
    CHECK(r.CanReset());
    r.Reset();
    CHECKM(r.Is(L"TEMP", L"%USERPROFILE%\\AppData\\Local\\Temp", REG_EXPAND_SZ), r.Now());
}

#ifndef RDB_BASELINE
static std::wstring MissingDrive()   // Buchstabe, den es gerade nicht gibt
{
    for (wchar_t l = L'Z'; l > L'D'; l--) if (!(GetLogicalDrives() & (1u << (l - L'A')))) return std::wstring(1, l) + L":";
    return L"";
}
TEST("R14", "Sicherung aus 1.7.4, RAM-Laufwerk inzwischen weg: Umleiten behaelt sie, Zuruecksetzen stellt sie her")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    SetEnvironmentVariableW(L"RDB_CACHE_TEST_ROOT", (Work() + L"\\leer").c_str());
    const std::wstring gone = MissingDrive() + L"\\Temp";
    auto old = [&](const std::wstring& now) {   // Zustand, den 1.7.4 hinterlaesst: kein Ziel in der Sicherung
        SaveTempBackup({});
        GuiIni().Set(L"Temp", L"BackupTEMP", L"C:\\Alt");
        GuiIni().Set(L"Temp", L"BackupTMP", L"C:\\Alt2");
        fw::RegPut(kEnv, L"TEMP", now, REG_EXPAND_SZ);
        fw::RegPut(kEnv, L"TMP", now, REG_EXPAND_SZ);
    };
    auto isOld = [&] { return r.Is(L"TEMP", L"C:\\Alt", REG_EXPAND_SZ) && r.Is(L"TMP", L"C:\\Alt2", REG_EXPAND_SZ); };
    old(gone);
    CHECK(ActiveRedirects() == 1);
    r.Reset();
    CHECKM(isOld(), r.Now());
    CHECK(ActiveRedirects() == 0 && !LoadTempBackup().have);
    old(gone);
    r.Set();                                    // auf ein anderes RAM-Laufwerk, dann zurueck
    CHECKM(r.Is(L"TEMP", r.To(), REG_EXPAND_SZ), r.Now());
    r.Reset();
    CHECKM(isOld(), r.Now());
    old(L"C:\\Selbst");                         // vom Benutzer inzwischen selbst eingestellt
    CHECK(ActiveRedirects() == 0);
    r.Reset();
    CHECKM(r.Is(L"TEMP", L"C:\\Selbst", REG_EXPAND_SZ) && r.Is(L"TMP", L"C:\\Selbst", REG_EXPAND_SZ), r.Now());
    SetEnvironmentVariableW(L"RDB_CACHE_TEST_ROOT", nullptr);
}
TEST("R14", "Ordnerliste: gilt der Stand von jetzt, nicht der beim Oeffnen des Dialogs")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    r.Open();
    r.vol[L"folders"] = L"Neu";                 // inzwischen an anderer Stelle geaendert
    SendMessageW(r.dlg, WM_COMMAND, IDOK, 0);
    CHECKM(r.vol[L"folders"] == L"Neu;Temp", U8(r.vol[L"folders"]));
    r.Open();
    fw::pipe = nullptr;                         // Dienst nicht mehr erreichbar: Hinweis statt Schweigen
    SetDlgItemTextW(r.dlg, IDC_TEMP_FOLDER, L"Temp2");
    SendMessageW(r.dlg, WM_COMMAND, IDOK, 0);
    CHECKM(fw::Said(T(S_SVC_NONE)), r.Say());
}
#endif

TEST("R14", "Ordnerliste abgelehnt: Umleitung gilt, die Meldung nennt den Grund")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    fw::RegPut(kEnv, L"TEMP", L"C:\\A", REG_EXPAND_SZ);
    r.failUpdate = true;
    r.Set();
    CHECKM(r.Is(L"TEMP", r.To(), REG_EXPAND_SZ) && fw::Said(L"UPDATE abgelehnt"), r.Say());
}

#ifndef RDB_BASELINE
TEST("R14", "Frage der Deinstallation: erkennt umgeleitetes TEMP")
{
    TempRig r;
    REQUIRE(r.drive.letter);
    SetEnvironmentVariableW(L"RDB_CACHE_TEST_ROOT", (Work() + L"\\leer").c_str());   // keine echten Browser ansehen
    fw::RegPut(kEnv, L"TEMP", L"C:\\A", REG_EXPAND_SZ);
    CHECK(ActiveRedirects() == 0);
    r.Set();
    CHECK(ActiveRedirects() == 1);
    fw::pipe = nullptr;   // Dienst laeuft nicht mehr: die gemerkte Umleitung zaehlt trotzdem
    CHECK(ActiveRedirects() == 1);
    SetEnvironmentVariableW(L"RDB_CACHE_TEST_ROOT", nullptr);
}
#endif

// ---------------------------------------------------------------- R17

namespace {
struct VolRig {   // Laufwerksdialog unsichtbar oeffnen, Felder setzen, OK
    VolumeConfig c;
    VolCtx ctx{};
    HWND dlg = nullptr;
    VolRig(unsigned long long size)
    {
        c.letter = L'Q';
        c.size = size;
        ctx.cfg = &c;
        ctx.isNew = false;
        ctx.mounted = true;
        dlg = CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_VOLUME), nullptr, VolProc, (LPARAM)&ctx);
    }
    ~VolRig() { DestroyWindow(dlg); }
    void Ok() { fw::boxes.clear(); SendMessageW(dlg, WM_COMMAND, IDOK, 0); }
};
}

TEST("R17", "Dialog: OK ohne Aenderung laesst die Groesse bytegenau")
{
    const unsigned long long MB = 1ull << 20, GB = 1ull << 30;
    for (Lang lang : { Lang::De, Lang::En }) {
        SetProcessLanguage(lang);
        for (unsigned long long s : { 16 * MB, 16 * MB + MB / 2, 16 * MB + 65536, 100 * MB, GB, GB + GB / 2, 72 * GB, 3 * GB + 7 * MB, 5 * GB + 4096,
                                      17 * MB + 1, 123456789ull, 987654321987ull }) {
            VolRig d(s);
            REQUIRE(d.dlg);
            d.Ok();
            CHECKM(d.c.size == s, std::to_string(s) + " -> " + std::to_string(d.c.size) + " " + (fw::boxes.empty() ? "" : U8(fw::boxes[0])));
        }
    }
    SetProcessLanguage(Lang::De);
}

TEST("R17", "Dialog: ungueltige Groesse oder ungueltiges Intervall wird abgelehnt, nichts wird uebernommen")
{
    for (const wchar_t* bad : { L"", L"abc", L"1x", L"-5", L"1,2,3", L"0", L"99999999999999999999", L"1e3", L"5 5" }) {
        VolRig d(1ull << 30);
        SetDlgItemTextW(d.dlg, IDC_VSIZE, bad);
        d.Ok();
        CHECKM(d.c.size == 1ull << 30 && fw::boxes.size() == 1, U8(bad) + " -> " + std::to_string(d.c.size));
    }
    for (const wchar_t* bad : { L"10abc", L"-1", L"1.5", L"4294967297", L"abc" }) {
        VolRig d(1ull << 30);
        d.c.autoSaveMin = 7;
        SetDlgItemTextW(d.dlg, IDC_AUTOSAVE, bad);
        d.Ok();
        CHECKM(d.c.autoSaveMin == 7 && fw::boxes.size() == 1, U8(bad) + " -> " + std::to_string(d.c.autoSaveMin));
    }
    VolRig d(1ull << 30);
    SetDlgItemTextW(d.dlg, IDC_AUTOSAVE, L" 45 ");
    SetDlgItemTextW(d.dlg, IDC_VSIZE, L"2,5");
    d.Ok();
    CHECKM(d.c.autoSaveMin == 45 && d.c.size == (5ull << 29) && fw::boxes.empty(), std::to_string(d.c.size));
}

TEST("R08", "Dialog: eine lange Ordnerliste bleibt vollstaendig")
{
    std::wstring folders;
    for (int i = 0; folders.size() < 5000; i++) folders += (i ? L";Ordner " : L"Ordner ") + std::to_wstring(i);
    VolRig d(1ull << 30);
    SetDlgItemTextW(d.dlg, IDC_FOLDERS, folders.c_str());
    d.Ok();
    CHECKM(d.c.folders == folders, std::to_string(d.c.folders.size()) + " statt " + std::to_string(folders.size()) + " Zeichen");
}

// ---------------------------------------------------------------- Dienst einrichten/entfernen aus den Einstellungen

TEST("R15", "Aufruf mit Administratorrechten: Ende von RamDiskBox waehrend des Wartens geht nicht verloren")
{
    fw::shell = [](const std::wstring&, const std::wstring&) { return fw::StartHelper(L"3 0 300"); };
    CHECK(RunElevated(nullptr, L"x.exe", L"") == 3);
    fw::shell = nullptr;
    CHECK(RunElevated(nullptr, L"x.exe", L"") == -1);
    fw::shell = [](const std::wstring&, const std::wstring&) { return fw::StartHelper(L"0 0 1500"); };
    PostQuitMessage(5);
    RunElevated(nullptr, L"x.exe", L"");
    MSG m{};
    CHECK(PeekMessageW(&m, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE) && m.message == WM_QUIT && m.wParam == 5);
}

#ifndef RDB_BASELINE
TEST("R15", "Dienst entfernen: nicht speicherbare Laufwerke werden genannt, verworfen wird nur nach Rueckfrage")
{
    for (bool yes : { false, true }) {
        TempRig r;   // fuer die Antwort auf LIST
        r.vol[L"lasterror"] = L"Datenträger voll";
        std::vector<std::wstring> calls;
        fw::shell = [&](const std::wstring&, const std::wstring& a) { calls.push_back(a); return fw::StartHelper(calls.size() == 1 ? L"7 0 0" : L"0 0 0"); };
        fw::boxes.clear();
        fw::answers = { IDYES, yes ? IDYES : IDNO };
        SetCtx ctx;
        HWND dlg = CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, SetProc, (LPARAM)&ctx);
        REQUIRE(dlg);
        SendMessageW(dlg, WM_COMMAND, IDC_UNINSTALL, 0);
        DestroyWindow(dlg);
        CHECKM(fw::Said(Letter(r.drive.letter) + L": Datenträger voll"), r.Say());
        CHECK(calls.size() == (yes ? 2u : 1u) && calls[0] == L"uninstall" && (!yes || calls[1] == L"uninstall discard"));
        CHECK(fw::Said(T(S_SD_UNINSTALL_OK)) == yes && fw::boxes.size() == (yes ? 3u : 2u));
    }
}
#endif
