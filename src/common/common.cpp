#include "common.h"
#include <shlobj.h>
#include <sddl.h>
#include <aclapi.h>
#include <cwctype>
#include <cstdio>
#include <cstdarg>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")

namespace rdb {

// ---------------------------------------------------------------- Sprache

namespace {
std::atomic<int> g_procLang{ -1 };
thread_local int t_lang = -1;
}

bool ParseLang(const std::wstring& s, Lang& out)
{
    std::wstring t = Lower(Trim(s));
    if (t == L"de" || t == L"deutsch" || t == L"german") { out = Lang::De; return true; }
    if (t == L"en" || t == L"english" || t == L"englisch") { out = Lang::En; return true; }
    return false;
}

Lang DefaultLanguage()
{
    wchar_t buf[16];
    DWORD n = GetEnvironmentVariableW(L"RDB_LANG", buf, 16);
    Lang l;
    if (n > 0 && n < 16 && ParseLang(std::wstring(buf, n), l)) return l;
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN ? Lang::De : Lang::En;
}

Lang ProcessLanguage()
{
    int v = g_procLang.load();
    if (v < 0) {
        v = (int)DefaultLanguage();
        g_procLang = v;
    }
    return (Lang)v;
}

void SetProcessLanguage(Lang l) { g_procLang = (int)l; }
Lang CurrentLanguage() { return t_lang >= 0 ? (Lang)t_lang : ProcessLanguage(); }
void SetThreadLanguage(Lang l) { t_lang = (int)l; }
const wchar_t* LangCode(Lang l) { return l == Lang::En ? L"en" : L"de"; }

std::wstring TrF(const wchar_t* de, const wchar_t* en, ...)
{
    wchar_t buf[4096];
    va_list ap;
    va_start(ap, en);
    _vsnwprintf_s(buf, _TRUNCATE, En() ? en : de, ap);
    va_end(ap);
    return buf;
}

std::wstring Timestamp()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t b[64];
    swprintf_s(b, L"%04u-%02u-%02u %02u:%02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return b;
}

std::wstring DisplayTime(const std::wstring& s)
{
    unsigned y, mo, d, h, mi, se;
    wchar_t b[64];
    if (s.size() == 19 && swscanf_s(s.c_str(), L"%4u-%2u-%2u %2u:%2u:%2u", &y, &mo, &d, &h, &mi, &se) == 6) {
        if (!En()) { swprintf_s(b, L"%02u.%02u.%04u %02u:%02u:%02u", d, mo, y, h, mi, se); return b; }
        return s;
    }
    // aeltere Versionen speicherten "19.11.2026 18:04:05"
    if (s.size() == 19 && swscanf_s(s.c_str(), L"%2u.%2u.%4u %2u:%2u:%2u", &d, &mo, &y, &h, &mi, &se) == 6) {
        if (En()) { swprintf_s(b, L"%04u-%02u-%02u %02u:%02u:%02u", y, mo, d, h, mi, se); return b; }
        return s;
    }
    return s;
}

// ---------------------------------------------------------------- Protokoll

std::wstring InstanceSuffix()
{
    wchar_t buf[64];
    DWORD n = GetEnvironmentVariableW(L"RDB_INSTANCE", buf, 64);
    return (n > 0 && n < 64) ? L"." + std::wstring(buf, n) : std::wstring();
}

const wchar_t* PipeName()
{
    static std::wstring name = std::wstring(kPipeName) + InstanceSuffix();
    return name.c_str();
}

static std::wstring Escape(const std::wstring& s)
{
    std::wstring r;
    r.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L'%') r += L"%25";
        else if (c == L'\n') r += L"%0A";
        else if (c == L'\r') r += L"%0D";
        else r += c;
    }
    return r;
}

static std::wstring Unescape(const std::wstring& s)
{
    std::wstring r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == L'%' && i + 2 < s.size()) {
            std::wstring h = s.substr(i + 1, 2);
            if (h == L"25") { r += L'%'; i += 2; continue; }
            if (h == L"0A") { r += L'\n'; i += 2; continue; }
            if (h == L"0D") { r += L'\r'; i += 2; continue; }
        }
        r += s[i];
    }
    return r;
}

std::wstring Message::Get(const std::wstring& k, const std::wstring& def) const
{
    auto it = args.find(k);
    return it == args.end() ? def : it->second;
}

std::wstring Message::Serialize() const
{
    std::wstring t = cmd + L"\n";
    for (auto& [k, v] : args) t += k + L"=" + Escape(v) + L"\n";
    for (auto& [name, kv] : sections) {
        t += L"[" + name + L"]\n";
        for (auto& [k, v] : kv) t += k + L"=" + Escape(v) + L"\n";
    }
    return t;
}

Message Message::Parse(const std::wstring& text)
{
    Message m;
    size_t pos = 0;
    bool first = true;
    KV* target = &m.args;
    while (pos <= text.size()) {
        size_t e = text.find(L'\n', pos);
        if (e == std::wstring::npos) e = text.size();
        std::wstring line = text.substr(pos, e - pos);
        pos = e + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (first) { m.cmd = Trim(line); first = false; continue; }
        if (line.empty()) { if (e >= text.size()) break; continue; }
        if (line.front() == L'[' && line.back() == L']') {
            m.sections.emplace_back(line.substr(1, line.size() - 2), KV{});
            target = &m.sections.back().second;
            continue;
        }
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        (*target)[line.substr(0, eq)] = Unescape(line.substr(eq + 1));
        if (e >= text.size()) break;
    }
    return m;
}

PipeIo::PipeIo(HANDLE pipe, HANDLE cancel) : pipe_(pipe), cancel_(cancel), ev_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
PipeIo::~PipeIo() { if (ev_) CloseHandle(ev_); }

void PipeIo::Begin()
{
    ov_ = {};
    ov_.hEvent = ev_;
    ResetEvent(ev_);
}

static unsigned long long Deadline(DWORD timeoutMs) { return timeoutMs == INFINITE ? ~0ull : GetTickCount64() + timeoutMs; }
static DWORD TimeLeft(unsigned long long deadline)
{
    const unsigned long long now = GetTickCount64();
    return deadline == ~0ull ? INFINITE : now >= deadline ? 0 : (DWORD)std::min<unsigned long long>(deadline - now, 0x7FFFFFFF);
}

bool PipeIo::Finish(BOOL started, DWORD& bytes, unsigned long long deadline, DWORD graceMs)
{
    bytes = 0;
    DWORD e = started ? ERROR_SUCCESS : GetLastError();
    if (e != ERROR_SUCCESS && e != ERROR_IO_PENDING && e != ERROR_MORE_DATA) return false;
    DWORD stopped = ERROR_SUCCESS;   // Grund eines Abbruchs
    if (e == ERROR_IO_PENDING) {
        HANDLE hs[2] = { ev_, cancel_ };
        DWORD w = WaitForMultipleObjects(cancel_ ? 2 : 1, hs, FALSE, TimeLeft(deadline));
        if (w == WAIT_OBJECT_0 + 1) {
            stopped = ERROR_OPERATION_ABORTED;
            w = graceMs ? WaitForSingleObject(ev_, std::min(graceMs, TimeLeft(deadline))) : WAIT_TIMEOUT;
        } else if (w != WAIT_OBJECT_0) {
            stopped = ERROR_TIMEOUT;
        }
        if (w != WAIT_OBJECT_0) CancelIoEx(pipe_, &ov_);
    }
    if (GetOverlappedResult(pipe_, &ov_, &bytes, TRUE)) return true;   // wartet auch das Ende eines Abbruchs ab
    if (GetLastError() == ERROR_OPERATION_ABORTED && stopped) SetLastError(stopped);
    return false;
}

bool PipeIo::WaitConnect()
{
    if (!ev_) return false;
    Begin();
    BOOL ok = ConnectNamedPipe(pipe_, &ov_);
    if (!ok && GetLastError() == ERROR_PIPE_CONNECTED) return true;
    DWORD n;
    return Finish(ok, n, ~0ull, 0);
}

bool PipeIo::ReadMessage(std::wstring& text, DWORD timeoutMs, DWORD graceMs)
{
    text.clear();
    if (!ev_) return false;
    unsigned long long deadline = Deadline(timeoutMs);
    std::vector<wchar_t> buf(kPipeBuffer / sizeof(wchar_t));
    for (;;) {
        DWORD n;
        Begin();
        BOOL started = ReadFile(pipe_, buf.data(), (DWORD)(buf.size() * sizeof(wchar_t)), nullptr, &ov_);
        bool ok = Finish(started, n, deadline, graceMs);
        DWORD e = ok ? ERROR_SUCCESS : GetLastError();
        text.append(buf.data(), n / sizeof(wchar_t));
        if (ok) return true;
        if (e == ERROR_MORE_DATA && text.size() * sizeof(wchar_t) > kPipeMaxMessage) e = ERROR_INVALID_DATA;
        if (e != ERROR_MORE_DATA) { text.clear(); SetLastError(e); return false; }
    }
}

bool PipeIo::WriteMessage(const std::wstring& text, DWORD timeoutMs, DWORD graceMs)
{
    if (!ev_) return false;
    Begin();
    DWORD n;
    BOOL started = WriteFile(pipe_, text.data(), (DWORD)(text.size() * sizeof(wchar_t)), nullptr, &ov_);
    return Finish(started, n, Deadline(timeoutMs), graceMs) && n == text.size() * sizeof(wchar_t);
}

void PipeIo::WaitClosed(DWORD timeoutMs, DWORD graceMs)
{
    if (!ev_) return;
    Begin();
    wchar_t c;
    DWORD n;
    BOOL started = ReadFile(pipe_, &c, sizeof c, nullptr, &ov_);   // endet mit ERROR_BROKEN_PIPE
    Finish(started, n, Deadline(timeoutMs), graceMs);
}

struct Closer { HANDLE h; ~Closer() { CloseHandle(h); } };

// Verbinden; Windows-Fehlercode
static DWORD PipeConnect(HANDLE& h, unsigned long long deadline)
{
    for (;;) {
        h = CreateFileW(PipeName(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h != INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
        DWORD e = GetLastError();
        if (e != ERROR_PIPE_BUSY) return e;
        DWORD ms = TimeLeft(deadline);   // alle Instanzen belegt: Der Prozess laeuft also
        if (!ms) return ERROR_TIMEOUT;
        if (!WaitNamedPipeW(PipeName(), ms)) return (e = GetLastError()) == ERROR_SEM_TIMEOUT ? ERROR_TIMEOUT : e;
    }
}

// Verbinden, eine Nachricht hin und zurueck; Windows-Fehlercode
static DWORD PipeTransact(const std::wstring& out, std::wstring& in, DWORD timeoutMs)
{
    const unsigned long long deadline = Deadline(timeoutMs);
    HANDLE h;
    if (DWORD e = PipeConnect(h, deadline)) return e;
    Closer closer{ h };
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(h, &mode, nullptr, nullptr)) return GetLastError();
    PipeIo io(h);
    if (!io.WriteMessage(out, TimeLeft(deadline)) || !io.ReadMessage(in, TimeLeft(deadline))) {
        DWORD e = GetLastError();
        return e ? e : ERROR_BROKEN_PIPE;
    }
    return ERROR_SUCCESS;
}

std::wstring PipeDeniedText()
{
    return Tr(L"Zugriff auf den RamDiskBox-Dienst verweigert (Administratorrechte nötig oder Einstellung „Benutzer dürfen steuern“ aus).",
              L"Access to the RamDiskBox service denied (administrator rights required or setting \"users may control\" off).");
}

bool PipeCall(const Message& req, Message& resp, std::wstring* err, DWORD timeoutMs)
{
    Message r = req;
    if (r.args.find(L"lang") == r.args.end()) r.args[L"lang"] = LangCode(CurrentLanguage());
    std::wstring in;
    if (DWORD e = PipeTransact(r.Serialize(), in, timeoutMs)) {
        if (err) {
            if (e == ERROR_FILE_NOT_FOUND)
                *err = Tr(L"Der RamDiskBox-Hintergrundprozess läuft nicht.", L"The RamDiskBox background process is not running.");
            else if (e == ERROR_TIMEOUT)
                *err = Tr(L"Der RamDiskBox-Hintergrundprozess antwortet nicht rechtzeitig. Der Auftrag kann trotzdem noch ausgeführt werden.",
                          L"The RamDiskBox background process does not answer in time. The command may still be carried out.");
            else if (e == ERROR_ACCESS_DENIED)
                *err = PipeDeniedText();
            else
                *err = Tr(L"Verbindung zum Hintergrundprozess fehlgeschlagen: ", L"Connection to the background process failed: ") + Win32Message(e);
        }
        SetLastError(e);
        return false;
    }
    resp = Message::Parse(in);
    if (!resp.IsOk()) {
        if (err) *err = resp.Get(L"message", Tr(L"Unbekannter Fehler", L"Unknown error"));
        SetLastError(ERROR_SUCCESS);
        return false;
    }
    return true;
}

bool ServiceReachable()
{
    Message req, resp;
    req.cmd = L"PING";
    return PipeCall(req, resp, nullptr, 1500);
}

bool UnmountBeforeStop(const std::function<bool(const std::wstring& why)>& loseAnyway, std::wstring& err)
{
    Message req, list, resp;
    req.cmd = L"LIST";
    if (!PipeCall(req, list, &err, 15000)) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) { err.clear(); return true; }   // laeuft nicht
        if (!loseAnyway || !loseAnyway(err)) return false;   // laeuft: Ob etwas zu speichern ist, laesst sich nicht sagen
        err.clear();
        return true;
    }
    if (list.Get(L"mode") != L"service") return true;
    std::vector<std::wstring> done;
    for (auto& [name, kv] : list.sections) {
        auto get = [&](const wchar_t* k) { auto it = kv.find(k); return it == kv.end() ? std::wstring() : it->second; };
        if (get(L"state") == L"dismounted" || get(L"image").empty() || !ToBool(get(L"saveimage"))) continue;
        req = Message();
        resp = Message();
        req.args[L"letter"] = name;
        // Ohne "beim Einhaengen laden" kaeme das Laufwerk nach einem Abbruch leer zurueck und ueberschriebe spaeter sein
        // Image: nur speichern. Der Dienst speichert es beim Anhalten noch einmal.
        const bool reloads = ToBool(get(L"loadimage"));
        req.cmd = reloads ? L"DISMOUNT" : L"SAVE";
        if (PipeCall(req, resp, &err, kJobTimeoutMs)) {
            if (reloads) done.push_back(name);
            continue;
        }
        if (reloads && resp.Get(L"savefailed") != L"1") {   // offene Dateien (bis 1.7.4 ohne Kennung): laesst sich das Image speichern?
            req.cmd = L"SAVE";
            if (PipeCall(req, resp, &err, kJobTimeoutMs)) continue;
        }
        err = name + L": " + err;
        if (loseAnyway && loseAnyway(err)) continue;
        req.cmd = L"MOUNT";
        for (auto& l : done) {
            req.args[L"letter"] = l;
            std::wstring e;
            if (!PipeCall(req, resp, &e, kJobTimeoutMs))
                err += TrF(L" %s: ist gespeichert, ließ sich aber nicht wieder einhängen: %s",
                           L" %s: is saved but could not be mounted again: %s", l.c_str(), e.c_str());
        }
        return false;
    }
    err.clear();
    return true;
}

// Prozess am anderen Ende der Pipe, um auf sein Ende zu warten; nullptr = nicht feststellbar
static HANDLE HostProcess()
{
    HANDLE h;
    if (PipeConnect(h, Deadline(5000))) return nullptr;
    Closer closer{ h };
    ULONG pid = 0;
    return GetNamedPipeServerProcessId(h, &pid) ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
}

bool QuitHost(const std::function<bool(const std::wstring& why)>& loseAnyway, std::wstring& err)
{
    Message req, list, resp;
    req.cmd = L"LIST";
    if (!PipeCall(req, list, &err, 15000)) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) return false;
        err.clear();
        return true;   // laeuft nicht
    }
    // Bis 1.7.4 antwortet QUIT, bevor gespeichert ist, und ein Fehler dabei bliebe unbemerkt: vorher einzeln speichern
    const bool savesFirst = list.Get(L"quitsaves") == L"1";
    for (auto& [name, kv] : list.sections) {
        auto get = [&](const wchar_t* k) { auto it = kv.find(k); return it == kv.end() ? std::wstring() : it->second; };
        if (savesFirst || get(L"state") == L"dismounted" || get(L"image").empty() || !ToBool(get(L"saveimage"))) continue;
        req = Message();
        req.cmd = L"SAVE";
        req.args[L"letter"] = name;
        if (PipeCall(req, resp, &err, kJobTimeoutMs)) continue;
        err = name + L": " + err;
        if (!loseAnyway || !loseAnyway(err)) return false;
    }
    HANDLE proc = HostProcess();
    std::unique_ptr<void, BOOL(WINAPI*)(HANDLE)> closer(proc, CloseHandle);
    auto ended = [&](DWORD ms) {
        const unsigned long long end = Deadline(ms);
        if (proc) return WaitForSingleObject(proc, ms) == WAIT_OBJECT_0;
        while (ServiceReachable()) {
            if (!TimeLeft(end)) return false;
            Sleep(250);
        }
        return true;
    };
    std::wstring discard;   // Laufwerke, deren Inhalt verloren gehen darf
    for (;;) {
        req = Message();
        req.cmd = L"QUIT";
        if (!discard.empty()) req.args[L"discard"] = discard;
        if (PipeCall(req, resp, &err, kJobTimeoutMs)) break;
        if (GetLastError()) {   // Verbindung verloren: vielleicht, weil er schon beendet ist
            if (!ended(15000)) return false;
            err.clear();
            return true;
        }
        const std::wstring letter = resp.Get(L"letter");
        if (resp.Get(L"savefailed") != L"1" || letter.empty() || !loseAnyway || !loseAnyway(err)) return false;
        discard += letter;
    }
    const DWORD minutes = savesFirst ? 10 : 60;
    if (!ended(minutes * 60000)) {
        err = TrF(L"Er ist nach %lu Minuten noch aktiv.", L"It is still active after %lu minutes.", minutes);
        return false;
    }
    err.clear();
    return true;
}

// ---------------------------------------------------------------- VolumeConfig

KV VolumeConfig::ToKV() const
{
    KV kv;
    kv[L"letter"] = std::wstring(1, letter);
    kv[L"size"] = U64(size);
    kv[L"label"] = label;
    kv[L"folders"] = folders;
    kv[L"image"] = image;
    kv[L"loadimage"] = loadImage ? L"1" : L"0";
    kv[L"saveimage"] = saveImage ? L"1" : L"0";
    kv[L"compressimage"] = compressImage ? L"1" : L"0";
    kv[L"autosave"] = U64(autoSaveMin);
    kv[L"automount"] = autoMount ? L"1" : L"0";
    kv[L"ntfs"] = reportNtfs ? L"1" : L"0";
    kv[L"cache"] = useCache ? L"1" : L"0";
    kv[L"wipe"] = wipe ? L"1" : L"0";
    kv[L"compress"] = CompressName(compress);
    kv[L"source"] = source;
    kv[L"avexclude"] = avExclude ? L"1" : L"0";
    return kv;
}

bool VolumeConfig::FromKV(const KV& kv, VolumeConfig& c, std::wstring& err)
{
    auto get = [&](const wchar_t* k, const std::wstring& def) {
        auto it = kv.find(k);
        return it == kv.end() ? def : it->second;
    };
    std::wstring l = Trim(get(L"letter", L""));
    if (l.empty() || !iswalpha(l[0])) { err = Tr(L"Ungültiger Laufwerksbuchstabe.", L"Invalid drive letter."); return false; }
    c.letter = (wchar_t)towupper(l[0]);
    if (c.letter < L'D' || c.letter > L'Z') { err = Tr(L"Der Laufwerksbuchstabe muss zwischen D und Z liegen.", L"The drive letter must be between D and Z."); return false; }
    if (!ParseCount(get(L"size", L""), kMaxVolumeSize, c.size)) {
        err = Tr(L"Ungültige Größe (16 MB bis 1024 TB).", L"Invalid size (16 MB to 1024 TB).");
        return false;
    }
    if (c.size < kMinVolumeSize) { err = Tr(L"Die Größe muss mindestens 16 MB betragen.", L"The size must be at least 16 MB."); return false; }
    c.label = get(L"label", L"RAMDisk").substr(0, 32);
    c.folders = get(L"folders", L"");
    c.image = Trim(get(L"image", L""));
    c.loadImage = ToBool(get(L"loadimage", L"1"), true);
    c.saveImage = ToBool(get(L"saveimage", L"1"), true);
    c.compressImage = ToBool(get(L"compressimage", L"1"), true);
    unsigned long long autoSave = 0;
    const std::wstring as = Trim(get(L"autosave", L""));
    if (!as.empty() && !ParseCount(as, kMaxAutoSaveMin, autoSave)) {
        err = TrF(L"Ungültiges Speicherintervall: %s (ganze Minuten, 0 = aus, höchstens %u).",
                  L"Invalid save interval: %s (whole minutes, 0 = off, at most %u).", as.c_str(), kMaxAutoSaveMin);
        return false;
    }
    c.autoSaveMin = (unsigned)autoSave;
    c.autoMount = ToBool(get(L"automount", L"1"), true);
    c.reportNtfs = ToBool(get(L"ntfs", L"1"), true);
    c.useCache = ToBool(get(L"cache", L"1"), true);
    c.wipe = ToBool(get(L"wipe", L"0"), false);
    c.compress = ParseCompress(get(L"compress", L"off"), 0);
    if (c.compress < 0) { err = Tr(L"Ungültige Komprimierung (off, fast, normal, max).", L"Invalid compression (off, fast, normal, max)."); return false; }
    c.source = Trim(get(L"source", L""));
    while (c.source.size() > 3 && (c.source.back() == L'\\' || c.source.back() == L'/')) c.source.pop_back();
    c.avExclude = ToBool(get(L"avexclude", L"0"), false);
    return true;
}

// ---------------------------------------------------------------- Hilfen

std::wstring ExeDir()
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
    std::wstring p(buf, n);
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"." : p.substr(0, s);
}

std::wstring ExePath(const wchar_t* fileName) { return ExeDir() + L"\\" + fileName; }

// ---------------------------------------------------------------- Ablageorte

static std::wstring KnownFolder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) s = p;
    CoTaskMemFree(p);
    return s;
}

bool MachineInstall()
{
    static const bool machine = GetFileAttributesW(ExePath(kMachineMarker).c_str()) != INVALID_FILE_ATTRIBUTES;
    return machine;
}

std::wstring ServiceDataDir()
{
    if (!MachineInstall()) return ExeDir();
    std::wstring pd = KnownFolder(FOLDERID_ProgramData);
    return (pd.empty() ? std::wstring(L"C:\\ProgramData") : pd) + L"\\" + kAppName;
}

std::wstring ServicePath(const wchar_t* fileName) { return ServiceDataDir() + L"\\" + fileName; }

std::wstring GuiDataDir()
{
    if (!MachineInstall()) return ExeDir();
    std::wstring ad = KnownFolder(FOLDERID_RoamingAppData);
    if (ad.empty()) return ExeDir();
    std::wstring d = ad + L"\\" + kAppName;
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

std::wstring ImagesDir() { return ServiceDataDir() + L"\\Images"; }

bool ProtectDir(const std::wstring& dir)
{
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)",
            SDDL_REVISION_1, &sd, nullptr))
        return false;
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted);
    DWORD r = SetNamedSecurityInfoW((LPWSTR)dir.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        nullptr, nullptr, dacl, nullptr);
    LocalFree(sd);
    return r == ERROR_SUCCESS;
}

std::wstring Trim(const std::wstring& s)
{
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) a++;
    while (b > a && iswspace(s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::wstring Lower(std::wstring s)
{
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::vector<std::wstring> Split(const std::wstring& s, wchar_t sep)
{
    std::vector<std::wstring> r;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t e = s.find(sep, pos);
        if (e == std::wstring::npos) e = s.size();
        std::wstring part = Trim(s.substr(pos, e - pos));
        if (!part.empty()) r.push_back(part);
        pos = e + 1;
    }
    return r;
}

std::wstring FormatSize(unsigned long long b)
{
    wchar_t buf[64];
    const double k = 1024.0;
    if (b < 1024) swprintf_s(buf, L"%llu B", b);
    else if (b < 1024ull * 1024) swprintf_s(buf, L"%.1f KB", b / k);
    else if (b < 1024ull * 1024 * 1024) swprintf_s(buf, L"%.1f MB", b / (k * k));
    else if (b < 1024ull * 1024 * 1024 * 1024) swprintf_s(buf, L"%.2f GB", b / (k * k * k));
    else swprintf_s(buf, L"%.2f TB", b / (k * k * k * k));
    std::wstring s = buf;
    if (!En()) for (auto& c : s) if (c == L'.') c = L',';
    return s;
}

bool ParseSize(const std::wstring& text, unsigned long long& out)
{
    std::wstring t = Lower(Trim(text));
    for (auto& c : t) if (c == L',') c = L'.';
    // Nur Ziffern mit hoechstens einem Trennzeichen: wcstod naehme auch "nan", "inf", "1e9", "0x10" oder "-1"
    size_t n = t.find_first_not_of(L"0123456789.");
    const std::wstring num = t.substr(0, n), unit = n == std::wstring::npos ? L"" : Trim(t.substr(n));
    if (num.find_first_of(L"0123456789") == std::wstring::npos || num.find(L'.') != num.rfind(L'.')) return false;
    double mul;
    if (unit.empty() || unit == L"m" || unit == L"mb" || unit == L"mib") mul = 1024.0 * 1024;
    else if (unit == L"g" || unit == L"gb" || unit == L"gib") mul = 1024.0 * 1024 * 1024;
    else if (unit == L"t" || unit == L"tb" || unit == L"tib") mul = 1024.0 * 1024 * 1024 * 1024;
    else if (unit == L"k" || unit == L"kb" || unit == L"kib") mul = 1024.0;
    else if (unit == L"b") mul = 1.0;
    else return false;
    const double v = wcstod(num.c_str(), nullptr) * mul;
    if (!(v >= 1.0 && v <= (double)kMaxVolumeSize)) return false;
    out = (unsigned long long)(v + 0.5);
    return true;
}

std::wstring SizeInput(unsigned long long bytes, bool& gb)
{
    gb = bytes >= 1ull << 30 && bytes % (1ull << 28) == 0;   // ganze Viertel-GB als GB, sonst MB
    const double unit = gb ? 1024.0 * 1024 * 1024 : 1024.0 * 1024;
    for (int digits = 0; ; digits++) {   // so wenige Nachkommastellen wie moeglich
        wchar_t b[64];
        swprintf_s(b, L"%.*f", digits, bytes / unit);
        unsigned long long back = 0;
        if (digits < 20 && !(ParseSize(std::wstring(b) + (gb ? L"g" : L"m"), back) && back == bytes)) continue;
        std::wstring s = b;
        if (!En()) for (auto& c : s) if (c == L'.') c = L',';
        return s;
    }
}

bool ParseCount(const std::wstring& text, unsigned long long max, unsigned long long& out)
{
    const std::wstring t = Trim(text);
    if (t.empty()) return false;
    unsigned long long v = 0;
    for (wchar_t c : t) {
        if (c < L'0' || c > L'9') return false;
        const unsigned d = c - L'0';
        if (v > (~0ull - d) / 10) return false;
        v = v * 10 + d;
        if (v > max) return false;
    }
    out = v;
    return true;
}

std::wstring U64(unsigned long long v) { return std::to_wstring(v); }

unsigned long long ToU64(const std::wstring& s, unsigned long long def)
{
    std::wstring t = Trim(s);
    if (t.empty()) return def;
    wchar_t* end = nullptr;
    unsigned long long v = wcstoull(t.c_str(), &end, 10);
    return end == t.c_str() ? def : v;
}

bool ToBool(const std::wstring& s, bool def)
{
    std::wstring t = Lower(Trim(s));
    if (t == L"1" || t == L"on" || t == L"true" || t == L"ja" || t == L"yes") return true;
    if (t == L"0" || t == L"off" || t == L"false" || t == L"nein" || t == L"no") return false;
    return def;
}

std::wstring Win32Message(DWORD code)
{
    wchar_t* msg = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    // zuerst in der eingestellten Sprache (falls das Sprachpaket fehlt: Windows-Standard)
    DWORD lang = En() ? MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US) : MAKELANGID(LANG_GERMAN, SUBLANG_GERMAN);
    DWORD n = FormatMessageW(flags, nullptr, code, lang, (LPWSTR)&msg, 0, nullptr);
    if (!n) n = FormatMessageW(flags, nullptr, code, 0, (LPWSTR)&msg, 0, nullptr);
    std::wstring s = n ? std::wstring(msg, n) : TrF(L"Fehler %lu", L"Error %lu", code);
    if (msg) LocalFree(msg);
    return Trim(s);
}

const wchar_t* CompressName(int level)
{
    switch (level) {
    case 1: return L"fast";
    case 2: return L"normal";
    case 3: return L"max";
    }
    return L"off";
}

int ParseCompress(const std::wstring& s, int def)
{
    std::wstring t = Lower(Trim(s));
    if (t.empty()) return def;
    if (t == L"off" || t == L"0" || t == L"aus" || t == L"none") return 0;
    if (t == L"fast" || t == L"1" || t == L"schnell" || t == L"lz4") return 1;
    if (t == L"normal" || t == L"2" || t == L"hc") return 2;
    if (t == L"max" || t == L"3" || t == L"stark" || t == L"strong" || t == L"high" || t == L"zstd") return 3;
    return -1;
}

bool ProcessIsAdmin()
{
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD sz = sizeof sid;
    BOOL member = FALSE;
    return CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sid, &sz) && CheckTokenMembership(nullptr, sid, &member) && member;
}

bool IsRememberedNetworkLetter(wchar_t letter)
{
    // Dauerhaft verbundene Netzlaufwerke stehen unter HKCU\Network\<Buchstabe>, auch wenn sie gerade
    // getrennt sind; GetLogicalDrives meldet den Buchstaben dann als frei.
    wchar_t key[] = L"Network\\X";
    key[8] = (wchar_t)towupper(letter);
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

bool IsDriveLetterUsed(wchar_t letter)
{
    DWORD mask = GetLogicalDrives();
    int idx = towupper(letter) - L'A';
    if (idx < 0 || idx > 25) return true;
    if (mask & (1u << idx)) return true;
    if (IsRememberedNetworkLetter(letter)) return true;
    wchar_t dev[3] = { (wchar_t)towupper(letter), L':', 0 };
    wchar_t target[512];
    return QueryDosDeviceW(dev, target, (DWORD)std::size(target)) != 0;
}

// ---------------------------------------------------------------- INI

// UTF-16LE mit BOM anlegen, damit die Profile-API Unicode schreibt.
static void EnsureIniFile(const std::wstring& path)
{
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const unsigned char bom[2] = { 0xFF, 0xFE };
    DWORD w;
    WriteFile(h, bom, 2, &w, nullptr);
    CloseHandle(h);
}

Ini::Ini(std::wstring p) : path(std::move(p)) { EnsureIniFile(path); }

std::wstring Ini::Get(const wchar_t* sec, const wchar_t* key, const wchar_t* def) const
{
    // Passt der Wert nicht in den Puffer, meldet Windows nSize - 1 und kuerzt ihn
    for (DWORD size = 4096;; size *= 4) {
        std::vector<wchar_t> buf(size);
        DWORD n = GetPrivateProfileStringW(sec, key, def, buf.data(), size, path.c_str());
        if (n < size - 1 || size >= 65536) return std::wstring(buf.data(), n);
    }
}

unsigned long long Ini::GetU64(const wchar_t* sec, const wchar_t* key, unsigned long long def) const
{
    return ToU64(Get(sec, key, L""), def);
}

// Die Profile-API entfernt beim Lesen Leerzeichen am Rand und ein umschliessendes Paar Anfuehrungszeichen.
static std::wstring IniQuote(const std::wstring& v)
{
    auto edge = [](wchar_t c) { return c == L'"' || c == L'\'' || iswspace(c); };
    return !v.empty() && (edge(v.front()) || edge(v.back())) ? L"\"" + v + L"\"" : v;
}

static bool ReadFileBytes(const std::wstring& path, std::vector<char>& data)
{
    data.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart < 64 * 1024 * 1024;
    DWORD r = 0;
    try { if (ok) data.resize((size_t)size.QuadPart); }
    catch (const std::bad_alloc&) { ok = false; SetLastError(ERROR_NOT_ENOUGH_MEMORY); }
    ok = ok && ReadFile(h, data.data(), (DWORD)data.size(), &r, nullptr) && r == data.size();
    DWORD e = GetLastError();
    CloseHandle(h);
    SetLastError(e);
    return ok;
}

static bool WriteFileBytes(const std::wstring& path, const std::vector<char>& data)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &w, nullptr) && w == data.size() && SetEndOfFile(h);
    CloseHandle(h);
    return ok;
}

bool Ini::Apply(const std::vector<Change>& changes) const
{
    static std::mutex mu;   // Lesen, Aendern und Zuruecknehmen am Stueck
    std::lock_guard<std::mutex> g(mu);
    EnsureIniFile(path);    // inzwischen geloescht: wieder als Unicode-Datei anlegen
    std::vector<char> before;   // nur gefuellt, bis alles geklappt hat
    if (!ReadFileBytes(path, before)) return false;
    static const wchar_t kNone[] = L"\x01";   // kommt in keinem Wert vor
    DWORD err = ERROR_SUCCESS;
    bool touched = false;
    try {
    for (auto& c : changes) {
        const wchar_t* key = c.key.empty() ? nullptr : c.key.c_str();
        auto done = [&] {
            if (key) return Get(c.sec.c_str(), key, kNone) == (c.del ? std::wstring(kNone) : c.val);
            for (auto& x : Sections()) if (_wcsicmp(x.c_str(), c.sec.c_str()) == 0) return false;
            return true;
        };
        if (done()) continue;   // steht schon so da
        if (!c.del && c.val.size() > kIniMaxValue) { err = ERROR_INVALID_PARAMETER; break; }
        std::wstring val = IniQuote(c.val);
        touched = true;
        if (!WritePrivateProfileStringW(c.sec.c_str(), key, c.del ? nullptr : val.c_str(), path.c_str())) {
            err = GetLastError();
            if (!err) err = ERROR_WRITE_FAULT;
            break;
        }
        if (!done()) { err = ERROR_WRITE_FAULT; break; }   // kam nicht so an, wie es geschrieben wurde
    }
    } catch (const std::bad_alloc&) { err = ERROR_NOT_ENOUGH_MEMORY; }
    if (err && touched) WriteFileBytes(path, before);
    SetLastError(err);
    return err == ERROR_SUCCESS;
}

bool Ini::Set(const wchar_t* sec, const wchar_t* key, const std::wstring& val) const { return Apply({ { sec, key, val, false } }); }
bool Ini::DeleteSection(const wchar_t* sec) const { return Apply({ { sec, L"", L"", true } }); }
bool Ini::DeleteKey(const wchar_t* sec, const wchar_t* key) const { return Apply({ { sec, key, L"", true } }); }

// Doppelt nullterminierte Liste lesen; bei zu kleinem Puffer meldet Windows nSize - 2
template <class F> static std::vector<std::wstring> ReadIniList(F read)
{
    std::vector<wchar_t> buf;
    DWORD n = 0;
    for (DWORD size = 32768;; size *= 4) {
        buf.assign(size, L'\0');
        n = read(buf.data(), size);
        if (n < size - 2 || size >= 8u * 1024 * 1024) break;
    }
    std::vector<std::wstring> r;
    for (DWORD i = 0; i < n;) {
        std::wstring s(&buf[i]);
        if (s.empty()) break;
        i += (DWORD)s.size() + 1;
        r.push_back(std::move(s));
    }
    return r;
}

std::vector<std::wstring> Ini::Sections() const
{
    return ReadIniList([&](wchar_t* b, DWORD n) { return GetPrivateProfileSectionNamesW(b, n, path.c_str()); });
}

std::vector<std::wstring> Ini::Keys(const wchar_t* sec) const
{
    return ReadIniList([&](wchar_t* b, DWORD n) { return GetPrivateProfileStringW(sec, nullptr, L"", b, n, path.c_str()); });
}

} // namespace rdb
