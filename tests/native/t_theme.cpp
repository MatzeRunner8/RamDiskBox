// R16: Zeichenweg der Listen, Kontrastdesign, Rueckfall ohne Zwischenspeicher; R17: Groessen lesen und anzeigen
#include "fakewin.h"
static bool g_noBitmap = false, g_hc = false;
static HBITMAP TestBitmap(HDC dc, int w, int h) { return g_noBitmap ? nullptr : CreateCompatibleBitmap(dc, w, h); }
static BOOL TestSpi(UINT a, UINT b, PVOID c, UINT d)
{
    if (a != SPI_GETHIGHCONTRAST) return SystemParametersInfoW(a, b, c, d);
    ((HIGHCONTRASTW*)c)->dwFlags = g_hc ? HCF_HIGHCONTRASTON : 0;
    return TRUE;
}
// Farben eines dunklen und eines hellen Kontrastdesigns von Windows 11 (Grund, Schrift, Auswahl, Schrift der Auswahl)
static const COLORREF* g_hcColors = nullptr;
static const COLORREF kAquatic[] = { RGB(32, 32, 32), RGB(255, 255, 255), RGB(142, 227, 240), RGB(38, 59, 80) };
static const COLORREF kDesert[] = { RGB(255, 250, 239), RGB(61, 61, 61), RGB(144, 57, 9), RGB(255, 245, 227) };
static DWORD TestSysColor(int i)
{
    if (g_hcColors) switch (i) {
        case COLOR_WINDOW: case COLOR_BTNFACE: return g_hcColors[0];
        case COLOR_WINDOWTEXT: case COLOR_BTNTEXT: return g_hcColors[1];
        case COLOR_HIGHLIGHT: return g_hcColors[2];
        case COLOR_HIGHLIGHTTEXT: return g_hcColors[3];
    }
    return GetSysColor(i);
}
#undef SystemParametersInfoW
#define GetSysColor TestSysColor
#define SystemParametersInfoW TestSpi
#define CreateCompatibleBitmap TestBitmap
#include "gui/theme.cpp"
#undef CreateCompatibleBitmap
using namespace t;
using namespace rdb;
using namespace gui;

namespace {
struct ListWin {   // sichtbare Liste ausserhalb des Bildschirms
    HWND top, lv;
    ListWin()
    {
        INITCOMMONCONTROLSEX icc{ sizeof icc, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES };
        InitCommonControlsEx(&icc);
        top = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, -3000, -3000, 420, 200, nullptr, nullptr, nullptr, nullptr);
        lv = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT, 0, 0, 420, 200, top, nullptr, nullptr, nullptr);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        for (int i = 0; i < 3; i++) {
            LVCOLUMNW c{ LVCF_TEXT | LVCF_WIDTH };
            c.pszText = (LPWSTR)L"Spalte";
            c.cx = 120;
            ListView_InsertColumn(lv, i, &c);
        }
        LVITEMW it{ LVIF_TEXT };
        it.pszText = (LPWSTR)L"MMMMMM";
        ListView_InsertItem(lv, &it);
        ShowWindow(top, SW_SHOWNOACTIVATE);
    }
    ~ListWin() { DestroyWindow(top); }
    // verschiedene Farben im Bereich der ersten Zeile, frisch gezeichnet
    size_t Colors()
    {
        InvalidateRect(lv, nullptr, TRUE);
        UpdateWindow(lv);
        GdiFlush();
        Sleep(150);   // der Desktopfenster-Manager uebernimmt das neue Bild
        RECT r, c;
        ListView_GetItemRect(lv, 0, &r, LVIR_BOUNDS);
        GetClientRect(top, &c);
        HDC sdc = GetDC(nullptr), dc = CreateCompatibleDC(sdc);
        HBITMAP bmp = CreateCompatibleBitmap(sdc, c.right, c.bottom);
        HGDIOBJ old = SelectObject(dc, bmp);
        PrintWindow(top, dc, 2 /* PW_RENDERFULLCONTENT: das Bild, das wirklich auf dem Schirm waere */);
        std::set<COLORREF> s;
        for (int y = r.top; y < r.bottom; y++) for (int x = 0; x < 110; x++) s.insert(GetPixel(dc, x, y));
        SelectObject(dc, old);
        DeleteObject(bmp);
        DeleteDC(dc);
        ReleaseDC(nullptr, sdc);
        return s.size();
    }
};
}

// Zeichnet die Liste ueber ListProc (eigene Spaltenlinien)? Fuer den Test des Cache-Dialogs
bool ListIsBuffered(HWND lv)
{
    DWORD_PTR d = 0;
    return GetWindowSubclass(lv, ListProc, 1, &d) != FALSE;
}

TEST("R16", "ohne Speicher fuer das Zwischenbild zeichnet die Liste trotzdem ihren Inhalt")
{
    ThemeInit(ThemeMode::Light);
    ListWin w;
    ThemeApply(w.top);
    for (int i = 0; i < 10 && w.Colors() < 4; i++) {}   // das erste Bild eines neuen Fensters kommt spaeter
    size_t normal = w.Colors();
    g_noBitmap = true;
    size_t without = w.Colors();
    RECT upd;
    CHECK(!GetUpdateRect(w.lv, &upd, FALSE));   // keine endlose Neuzeichnung
    g_noBitmap = false;
    size_t again = w.Colors();
    CHECKM(normal > 3 && without > 3 && again > 3, std::to_string(normal) + " " + std::to_string(without) + " " + std::to_string(again));
}

TEST("R16", "Spaltenlinien: ausgewaehlte Zeile links und rechts mit gleichem Rand, auch bei schmaler letzter Spalte")
{
    ListWin w;   // drei Spalten zu 120 in 420 Pixeln: rechts bleibt Platz
    ListView_SetItemState(w.lv, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemText(w.lv, 0, 1, (LPWSTR)L"MMMMMMMM");
    RECT c, r;
    GetClientRect(w.lv, &c);
    HDC sdc = GetDC(nullptr), dc = CreateCompatibleDC(sdc);
    HBITMAP bmp = CreateCompatibleBitmap(sdc, c.right, c.bottom);
    HGDIOBJ old = SelectObject(dc, bmp);
    auto draw = [&] {   // wie PaintListBuffered
        HBRUSH bg = CreateSolidBrush(ListView_GetBkColor(w.lv));
        FillRect(dc, &c, bg);
        DeleteObject(bg);
        SendMessageW(w.lv, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT | PRF_ERASEBKGND);
        ThemeFixColumnLines(w.lv, dc);
        ListView_GetItemRect(w.lv, 0, &r, LVIR_BOUNDS);
    };
    // Rand rechts (right = letztes Pixel der Zeile) gleich dem linken gespiegelt? Und ist dort wirklich ein Rand?
    auto same = [&](int right) {
        bool edge = false;
        for (int y = r.top; y < r.bottom; y++) for (int j = 0; j < 3; j++) {
            if (GetPixel(dc, right - j, y) != GetPixel(dc, j, y)) return false;
            edge |= GetPixel(dc, j, (r.top + r.bottom) / 2) != GetPixel(dc, 4, (r.top + r.bottom) / 2);
        }
        return edge;
    };
    for (ThemeMode m : { ThemeMode::Light, ThemeMode::Dark }) {
        ThemeInit(m);
        ThemeApply(w.top);
        for (int i = 0; i < 3; i++) ListView_SetColumnWidth(w.lv, i, 120);
        draw();
        const int mid = (r.top + r.bottom) / 2;
        CHECK(same(358));
        CHECK(GetPixel(dc, 359, mid) == ColumnLineColor() && GetPixel(dc, 119, mid) == ColumnLineColor());
        CHECK(GetPixel(dc, 361, mid) == ListView_GetBkColor(w.lv) && GetPixel(dc, 358, r.bottom + 20) == ListView_GetBkColor(w.lv));
        ListView_SetColumnWidth(w.lv, 2, c.right - 240);   // letzte Spalte bis an den Rahmen (Hauptliste)
        draw();
        CHECK(same(c.right - 1));
        // breiter als das Fenster und ganz nach rechts gerollt: Am linken Fensterrand steht jetzt Schrift der zweiten Spalte
        for (int i = 0; i < 3; i++) ListView_SetColumnWidth(w.lv, i, 160 + 40 * i);
        ListView_Scroll(w.lv, 1000, 0);
        draw();
        RECT h;
        Header_GetItemRect(ListView_GetHeader(w.lv), 2, &h);
        MapWindowPoints(ListView_GetHeader(w.lv), w.lv, (POINT*)&h, 2);
        bool ok = h.right <= c.right && h.right > c.right - 4;
        for (int y = r.top; y < r.bottom; y++) for (int j = 1; j <= 3; j++) ok &= GetPixel(dc, h.right - j, y) == GetPixel(dc, h.right - j - 3, y);
        CHECKM(ok, "letzte Spalte endet bei " + std::to_string(h.right) + " von " + std::to_string(c.right));
        ListView_Scroll(w.lv, -1000, 0);
    }
    ThemeInit(ThemeMode::Light);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, sdc);
}

#ifndef RDB_BASELINE
TEST("R16", "Kontrastdesign: Systemfarben, Wechsel wird erkannt")
{
    ThemeInit(ThemeMode::Dark);
    CHECK(IsDark() && ColumnLineColor() == RGB(58, 58, 58));
    g_hc = true;
    CHECK(ThemeUpdate() && !IsDark());
    CHECK(ColumnLineColor() == GetSysColor(COLOR_WINDOWTEXT));
    CHECK(!ThemeUpdate());
    g_hc = false;
    CHECK(ThemeSetMode(ThemeMode::Light) && ColumnLineColor() == RGB(229, 229, 229));
    g_hc = true;
    CHECK(ThemeUpdate() && !IsDark());   // von Hell zu Kontrast: Listenfarben muessen neu gesetzt werden
    g_hc = false;
    CHECK(ThemeUpdate());
}

TEST("R16", "Kontrastdesign: Schrift in der ausgewaehlten Zeile und Symbole heben sich vom Grund ab")
{
    HDC sdc = GetDC(nullptr), dc = CreateCompatibleDC(sdc);
    HBITMAP bmp = CreateCompatibleBitmap(sdc, 8, 8);
    HGDIOBJ old = SelectObject(dc, bmp);
    auto on = [&](COLORREF ground) {   // Schriftfarbe auf diesem Grund
        HBRUSH br = CreateSolidBrush(ground);
        RECT r{ 0, 0, 8, 8 };
        FillRect(dc, &r, br);
        DeleteObject(br);
        return ListTextColor(dc, 4, 4);
    };
    g_hc = true;
    for (const COLORREF* c : { kAquatic, kDesert }) {
        g_hcColors = c;
        ThemeInit(ThemeMode::System);
        CHECK(IsContrast() && !IsDark() && OnDarkGround() == (c == kAquatic));
        CHECK(on(c[0]) == c[1]);                         // gewoehnliche Zeile
        CHECK(on(c[2]) == c[3]);                         // ausgewaehlte Zeile
        CHECK(ListTextColor(dc, -5, 400) == c[1]);       // ausserhalb: gewoehnliche Schrift
    }
    // Ohne Kontrastdesign unveraendert: hell immer die Fensterschrift, dunkel die des eigenen Designs
    g_hc = false;
    g_hcColors = nullptr;
    ThemeInit(ThemeMode::Light);
    CHECK(!IsContrast() && !OnDarkGround() && on(GetSysColor(COLOR_HIGHLIGHT)) == (COLORREF)GetSysColor(COLOR_WINDOWTEXT));
    ThemeInit(ThemeMode::Dark);
    CHECK(OnDarkGround() && on(RGB(60, 60, 60)) == Colors().text);
    ThemeInit(ThemeMode::Light);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, sdc);
}

TEST("R17", "Groessen lesen: nur eindeutige Angaben; Anzeige und Lesen ergeben genau denselben Wert")
{
    struct { const wchar_t* s; unsigned long long v; } good[] = {
        { L"16.5 MB", 17301504 }, { L"16,5MB", 17301504 }, { L"2,5 GB", 5ull << 29 }, { L"512", 512ull << 20 }, { L"1 tb", 1ull << 40 },
        { L" 64 mib ", 64ull << 20 }, { L"1048576 KB", 1ull << 30 }, { L"67108864 B", 64ull << 20 }, { L"8g", 8ull << 30 } };
    for (auto& g : good) {
        unsigned long long v = 0;
        CHECKM(ParseSize(g.s, v) && v == g.v, U8(g.s) + " -> " + std::to_string(v));
    }
    for (const wchar_t* bad : { L"", L" ", L"MB", L"5 5 MB", L"1.2.3 GB", L"1,2.3 GB", L"-5 GB", L"5 XB", L"5 GBB", L"5 GB x", L"99999999 TB", L"1e9", L"nan", L"inf", L"0x10 MB", L"." }) {
        unsigned long long v = 77;
        CHECKM(!ParseSize(bad, v), U8(bad) + " -> " + std::to_string(v));
    }
    unsigned long long c = 0;
    CHECK(ParseCount(L" 15 ", 100, c) && c == 15 && ParseCount(L"100", 100, c) && c == 100 && ParseCount(L"0", 100, c) && c == 0);
    for (const wchar_t* bad : { L"", L"101", L"-1", L"+5", L"1 5", L"1.0", L"99999999999999999999999", L"5x" }) CHECKM(!ParseCount(bad, 100, c), U8(bad));
    unsigned s = 12345;
    for (Lang lang : { Lang::De, Lang::En }) {
        SetProcessLanguage(lang);
        for (int i = 0; i < 20000; i++) {
            s = s * 1664525u + 1013904223u;
            unsigned long long v = kMinVolumeSize + (((unsigned long long)s << 17) ^ (s >> 3)) % (i % 2 ? kMaxVolumeSize - kMinVolumeSize : 64ull << 30), back = 0;
            bool gb = false;
            std::wstring t = SizeInput(v, gb);
            if (!ParseSize(t + (gb ? L" GB" : L" MB"), back) || back != v) { CHECKM(false, U8(t) + " " + std::to_string(v) + " -> " + std::to_string(back)); break; }
        }
    }
    SetProcessLanguage(Lang::De);
}
#endif
