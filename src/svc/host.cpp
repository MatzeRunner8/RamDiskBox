// RamDiskBox-Dienst: Laufwerksverwaltung, Steuer-Pipe, Statistik
#include "host.h"
#include "../common/version.h"
#include <sddl.h>
#include <lm.h>
#include <cstdarg>
#include <cwctype>
#include <algorithm>
#include <list>

namespace rdb {

// ----------------------------------------------------------------------- Protokoll-Datei

static std::mutex g_logMu;

// Das Protokoll ist in der Sprache des Dienstes geschrieben, nicht in der des Clients.
static bool LogEn() { return ProcessLanguage() == Lang::En; }
static const wchar_t* LT(const wchar_t* de, const wchar_t* en) { return LogEn() ? en : de; }
static std::wstring LogSize(unsigned long long bytes)
{
    Lang cur = CurrentLanguage();
    SetThreadLanguage(ProcessLanguage());
    std::wstring s = FormatSize(bytes);
    SetThreadLanguage(cur);
    return s;
}

void Log(const wchar_t* de, const wchar_t* en, ...)
{
    wchar_t msg[2048];
    va_list ap;
    va_start(ap, en);
    _vsnwprintf_s(msg, _TRUNCATE, LogEn() ? en : de, ap);
    va_end(ap);
    std::wstring line = Timestamp() + L"  " + msg + L"\r\n";
    std::lock_guard<std::mutex> g(g_logMu);
    std::wstring path = ServicePath(kLogFile);
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 1024 * 1024) {
        std::wstring old = path + L".1";
        MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string u(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, line.c_str(), -1, u.data(), n, nullptr, nullptr);
    DWORD w;
    WriteFile(h, u.data(), (DWORD)u.size(), &w, nullptr);
    CloseHandle(h);
}

std::wstring NtMessage(NTSTATUS st)
{
    switch (st) {
    case STATUS_OBJECT_NAME_COLLISION: return Tr(L"Laufwerksbuchstabe ist bereits belegt.", L"Drive letter is already in use.");
    case STATUS_ACCESS_DENIED: return Tr(L"Zugriff verweigert.", L"Access denied.");
    case STATUS_INSUFFICIENT_RESOURCES: return Tr(L"Zu wenig Arbeitsspeicher.", L"Not enough memory.");
    }
    std::wstring m = Win32Message(FspWin32FromNtStatus(st));
    wchar_t code[32];
    swprintf_s(code, L" (0x%08X)", (unsigned)st);
    return m + code;
}

static std::wstring SectionName(wchar_t letter) { return std::wstring(L"Volume.") + letter; }
static std::wstring SharesSection(wchar_t letter) { return std::wstring(L"Shares.") + letter; }
static const wchar_t kSaveLost[] = L"SaveFailed";   // Buchstabe = "Zeitpunkt|Meldung"

// So lange nach dem Start von RamDiskBox gelten voruebergehende Defender-Fehler als "Defender startet noch"
static constexpr unsigned long long kAvQuietMs = 180000;

// ----------------------------------------------------------------------- Start/Stopp

bool Host::Start(bool serviceMode, std::wstring& err)
{
    serviceMode_ = serviceMode;
    clientLang_ = (int)ProcessLanguage();
    startTick_ = GetTickCount64();
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    // Datenordner; bei einer Installation fuer alle Benutzer in ProgramData und nur fuer SYSTEM und
    // Administratoren schreibbar, weil der Dienst INI und Image-Pfaden darin vertraut.
    CreateDirectoryW(ServiceDataDir().c_str(), nullptr);
    if (MachineInstall() && serviceMode && !ProtectDir(ServiceDataDir()))
        Log(L"Rechte des Datenordners %s konnten nicht gesetzt werden.", L"Could not set permissions of the data folder %s.",
            ServiceDataDir().c_str());
    CreateDirectoryW(ImagesDir().c_str(), nullptr);
    ini_ = std::make_unique<Ini>(ServicePath(kConfigFile));
    allowUser_ = ToBool(ini_->Get(L"Service", L"AllowUser", L"1"), true);
    // Nur eine Instanz: Der Mutex besteht, solange dieser Prozess laeuft, also auch waehrend des Ladens. Die
    // Probe mit der Pipe erkennt zusaetzlich Versionen bis 1.7.4.
    const wchar_t* running = Tr(L"Es läuft bereits eine RamDiskBox-Instanz (Dienst oder portabel).",
                                L"A RamDiskBox instance is already running (service or portable).");
    instanceMutex_ = CreateMutexW(nullptr, FALSE, (L"Global\\RamDiskBox.Instance" + InstanceSuffix()).c_str());
    DWORD me = GetLastError();
    if (instanceMutex_ && me == ERROR_ALREADY_EXISTS) {
        CloseHandle(instanceMutex_);
        instanceMutex_ = nullptr;
    }
    if (!instanceMutex_) {
        err = me == ERROR_ALREADY_EXISTS || me == ERROR_ACCESS_DENIED ? std::wstring(running) : Win32Message(me);
        return false;
    }
    {
        std::wstring sddl = PipeSddl();
        PSECURITY_DESCRIPTOR sd = nullptr;
        ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr);
        SECURITY_ATTRIBUTES sa{ sizeof sa, sd, FALSE };
        HANDLE probe = CreateNamedPipeW(PipeName(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            PIPE_UNLIMITED_INSTANCES, kPipeBuffer, kPipeBuffer, 0, &sa);
        if (sd) LocalFree(sd);
        if (probe == INVALID_HANDLE_VALUE) {
            err = running;
            CloseHandle(instanceMutex_);
            instanceMutex_ = nullptr;
            return false;
        }
        CloseHandle(probe);
    }

    lifeRead_ = ini_->GetU64(L"Stats", L"LifetimeRead", 0);
    lifeWritten_ = ini_->GetU64(L"Stats", L"LifetimeWritten", 0);
    peakRead_ = ini_->GetU64(L"Stats", L"PeakRead", 0);
    peakWrite_ = ini_->GetU64(L"Stats", L"PeakWrite", 0);
    if (ini_->Get(L"Stats", L"Since", L"").empty()) ini_->Set(L"Stats", L"Since", Timestamp());

    LoadConfig();
    Log(L"RamDiskBox %s (Build %s) gestartet, Modus: %s", L"RamDiskBox %s (build %s) started, mode: %s",
        RDB_VERSION_W, RDB_BUILD_W, serviceMode ? LT(L"Dienst", L"service") : LT(L"portabel", L"portable"));

    // Übrig gebliebene Defender-Ausnahmen (z. B. nach einem Absturz) entfernen; Einhängen setzt sie neu.
    for (wchar_t l = L'D'; l <= L'Z'; l++) {
        wchar_t key[2] = { l, 0 };
        if (ini_->Get(L"Exclusions", key, L"").empty()) continue;
        std::wstring e;
        if (DefenderExclusion(false, std::wstring(1, l) + L":\\", e)) {
            Log(L"Laufwerk %c: alte Defender-Ausnahme entfernt.", L"Drive %c: old Defender exclusion removed.", l);
            ini_->DeleteKey(L"Exclusions", key);
        } else {
            // Eintrag behalten (z. B. Defender beim Hochfahren noch nicht bereit): Die Ausnahme gilt
            // weiter als eigene; der Zeitgeber versucht das Entfernen erneut (RetryStaleExclusions).
            Log(L"Laufwerk %c: alte Defender-Ausnahme konnte nicht entfernt werden: %s",
                L"Drive %c: could not remove old Defender exclusion: %s", l, e.c_str());
            staleExcl_.push_back(l);
        }
    }
    staleRetryTick_ = GetTickCount64() + 30000;

    std::vector<std::shared_ptr<Volume>> autos;
    {
        std::lock_guard<std::mutex> g(mu_);
        for (auto& [l, v] : vols_) if (v->cfg.autoMount) autos.push_back(v);
    }
    for (auto& v : autos) {
        std::lock_guard<std::mutex> g(v->op);
        std::wstring e;
        if (!MountVolume(*v, e)) {
            v->SetWarn(WarnMount, e);
            Log(L"Laufwerk %c: konnte nicht eingehängt werden: %s", L"Drive %c: could not be mounted: %s", v->cfg.letter, e.c_str());
        }
    }

    HANDLE pipe = CreatePipeInstance();   // schon hier: Nach Start() ist RamDiskBox erreichbar
    pipeThread_ = std::thread([this, pipe] { PipeLoop(pipe); });
    timerThread_ = std::thread([this] { TimerLoop(); });
    return true;
}

// Hier gibt es keine Rueckfrage mehr (Windows faehrt herunter, der Dienst wird beendet), und Windows wartet nur einige
// Minuten. Deshalb drei Runden ueber alle Laufwerke statt mehrerer Versuche hintereinander: Eines, das sich nicht
// speichern laesst oder gerade beschaeftigt ist, haelt die anderen nicht auf, und deren Speicher ist fuer den
// naechsten Versuch frei. Geht ein Inhalt verloren, steht das in der INI und wird nach dem naechsten Start angezeigt,
// bis wieder ein Image gespeichert wurde. Eine Ausnahme (kein Speicher) trifft nur das eine Laufwerk.
void Host::Stop()
{
    if (stopping_.exchange(true)) return;   // ab jetzt haengt MountVolume nichts mehr ein
    SetEvent(stopEvent_);
    std::shared_ptr<Volume> list[26];       // ohne Speicher anzufordern
    auto save = [&](Volume& v) {            // true = ausgehaengt
        try {
            std::wstring e;
            try {
                if (DismountVolume(v, true, false, e).kind == Unmount::Ok) {
                    if (!e.empty()) Log(L"Laufwerk %c: %s", L"Drive %c: %s", v.cfg.letter, e.c_str());
                    return true;
                }
            } catch (const std::exception&) {
                if (!v.fs) return true;     // erst danach gescheitert (z. B. an der Defender-Ausnahme)
                e = Tr(L"Zu wenig Arbeitsspeicher.", L"Not enough memory.");
            }
            // Gleich vermerken, falls Windows uns vor dem naechsten Versuch beendet; gelingt er, entfaellt der Vermerk
            v.SetWarn(WarnSaveLost, e);
            const wchar_t key[2] = { v.cfg.letter, 0 };
            if (!ini_->Set(kSaveLost, key, Timestamp() + L"|" + e))
                Log(L"Laufwerk %c: Der Hinweis auf das fehlgeschlagene Speichern konnte nicht vermerkt werden: %s",
                    L"Drive %c: the note about the failed save could not be stored: %s", v.cfg.letter, Win32Message(GetLastError()).c_str());
        } catch (const std::exception&) {}
        return false;
    };
    for (int round = 0; round < 3; round++) {
        if (round == 1) {
            if (pipeThread_.joinable()) pipeThread_.join();   // samt allen laufenden Anfragen
            if (timerThread_.joinable()) timerThread_.join();
        }
        {
            std::lock_guard<std::mutex> g(mu_);
            for (auto& [l, v] : vols_) list[l - L'A'] = v;
        }
        bool failed = false;
        for (auto& v : list) {
            if (!v) continue;
            std::unique_lock<std::mutex> op(v->op, std::defer_lock);
            if (round) op.lock();
            else if (!op.try_lock()) continue;   // laedt oder speichert gerade: naechste Runde
            if (v->fs && !save(*v)) failed = true;
        }
        if (!failed && round) break;
        if (failed && round < 2) Sleep(500);     // z. B. gerade von einem Virenscanner oder Sicherungsprogramm gesperrt
    }
    for (auto& v : list) {
        if (!v || !v->fs) continue;
        try {
            Log(L"Laufwerk %c: Inhalt beim Beenden verloren: %s", L"Drive %c: contents lost at shutdown: %s", v->cfg.letter,
                v->warn[WarnSaveLost].c_str());
            std::wstring e;
            DismountVolume(*v, true, true, e);
        } catch (const std::exception&) {}
    }
    try {
        PersistStats();
        Log(L"RamDiskBox beendet.", L"RamDiskBox stopped.");
    } catch (const std::exception&) {}
    if (instanceMutex_) { CloseHandle(instanceMutex_); instanceMutex_ = nullptr; }
}

// ----------------------------------------------------------------------- Konfiguration

// Schreibt das Laufwerk von sich aus in seine Image-Datei? Nur gelesene Images duerfen sich mehrere teilen.
static bool WritesImage(const VolumeConfig& c) { return !c.image.empty() && (c.saveImage || c.autoSaveMin > 0); }

void Host::LoadConfig()
{
    std::vector<std::shared_ptr<Volume>> loaded;
    for (auto& sec : ini_->Sections()) {
        if (sec.size() != 8 || _wcsnicmp(sec.c_str(), L"Volume.", 7) != 0) continue;
        KV kv;
        const wchar_t* keys[] = { L"letter", L"size", L"label", L"folders", L"image", L"loadimage", L"saveimage",
            L"compressimage", L"autosave", L"automount", L"ntfs", L"cache", L"wipe", L"compress", L"source", L"avexclude" };
        for (auto k : keys) {
            std::wstring v = ini_->Get(sec.c_str(), k, L"\x01");
            if (v != L"\x01") kv[k] = v;
        }
        kv[L"letter"] = std::wstring(1, (wchar_t)towupper(sec[7]));
        // Bis 1.7.4 wurden Zahlen nachsichtig gelesen (z. B. autosave=30min oder -1). Vorhandene Eintraege weiter
        // annehmen; ein Intervall ueber dem Hoechstwert loeste nie aus und gilt deshalb als aus.
        kv[L"size"] = U64(std::min(ToU64(kv[L"size"]), kMaxVolumeSize));
        const unsigned long long as = ToU64(kv[L"autosave"]);
        kv[L"autosave"] = U64(as <= kMaxAutoSaveMin ? as : 0);
        VolumeConfig c;
        std::wstring err;
        if (!VolumeConfig::FromKV(kv, c, err)) {
            Log(L"Konfiguration %s ignoriert: %s", L"Configuration %s ignored: %s", sec.c_str(), err.c_str());
            continue;
        }
        auto v = std::make_shared<Volume>();
        v->cfg = c;
        // Beim letzten Beenden nicht gespeichert?
        const wchar_t key[2] = { c.letter, 0 };
        std::wstring lost = ini_->Get(kSaveLost, key, L"");
        if (!lost.empty()) {
            size_t bar = lost.find(L'|');
            v->SetWarn(WarnSaveLost, TrF(L"Beim Beenden am %s ging der Inhalt verloren: %s", L"At shutdown on %s the contents were lost: %s",
                DisplayTime(lost.substr(0, bar)).c_str(), bar == std::wstring::npos ? L"" : lost.substr(bar + 1).c_str()));
        }
        {
            std::lock_guard<std::mutex> g(mu_);
            vols_[c.letter] = v;
        }
        loaded.push_back(v);
    }
    // Aeltere Versionen liessen zu, dass zwei Laufwerke in dieselbe Image-Datei schreiben. Das erste behaelt sie,
    // das andere wird nicht eingehaengt (MountVolume prueft erneut), bis eine andere Datei eingestellt ist.
    for (auto& v : loaded) {
        if (!WritesImage(v->cfg)) continue;
        TargetClaim claim{ *this, *v };
        std::wstring err;
        if (ClaimTarget(*v, v->cfg.image, err)) { claim.Commit(true); continue; }
        v->SetWarn(WarnMount, err);
        Log(L"Laufwerk %c: %s", L"Drive %c: %s", v->cfg.letter, err.c_str());
    }
}

static std::vector<Ini::Change> ConfigChanges(const VolumeConfig& c)
{
    std::vector<Ini::Change> ch;
    for (auto& [k, val] : c.ToKV()) ch.push_back({ SectionName(c.letter), k, val, false });
    return ch;
}

static std::wstring ConfigError(DWORD e)
{
    return TrF(L"Die Einstellungen konnten nicht gespeichert werden: %s (%s)", L"The settings could not be saved: %s (%s)",
        Win32Message(e).c_str(), ServicePath(kConfigFile).c_str());
}

// Alle Werte des Laufwerks oder keinen
bool Host::WriteVolumeConfig(const VolumeConfig& c, std::wstring& err)
{
    DWORD e = ERROR_NOT_ENOUGH_MEMORY;
    try {
        if (ini_->Apply(ConfigChanges(c))) return true;
        e = GetLastError();
    } catch (const std::bad_alloc&) {}
    err = ConfigError(e);
    Log(L"Laufwerk %c: %s", L"Drive %c: %s", c.letter, err.c_str());
    return false;
}

void Host::ClearSaveLost(Volume& v)
{
    {
        std::lock_guard<std::mutex> g(v.state);
        if (v.warn[WarnSaveLost].empty()) return;
        v.warn[WarnSaveLost].clear();
    }
    const wchar_t key[2] = { v.cfg.letter, 0 };
    ini_->DeleteKey(kSaveLost, key);
}

void Host::PersistStats()
{
    std::lock_guard<std::mutex> g(statMu_);
    bool ok = ini_->Apply({
        { L"Stats", L"LifetimeRead", U64(lifeRead_ + gc_.bytesRead.load() - offRead_) },
        { L"Stats", L"LifetimeWritten", U64(lifeWritten_ + gc_.bytesWritten.load() - offWritten_) },
        { L"Stats", L"PeakRead", U64(peakRead_) },
        { L"Stats", L"PeakWrite", U64(peakWrite_) } });
    if (!ok && !statsWarned_)
        Log(L"Statistik konnte nicht gespeichert werden: %s", L"Could not save the statistics: %s", Win32Message(GetLastError()).c_str());
    statsWarned_ = !ok;
}

std::shared_ptr<Volume> Host::Get(wchar_t letter)
{
    std::lock_guard<std::mutex> g(mu_);
    auto it = vols_.find((wchar_t)towupper(letter));
    return it == vols_.end() ? nullptr : it->second;
}

// Laufwerk holen und sperren. Waehrend des Wartens kann es entfernt, ersetzt oder umbenannt worden sein; ein
// Auftrag fuer das alte darf dann kein neues mit demselben Buchstaben treffen.
LockedVolume Host::Lock(const std::wstring& letter)
{
    LockedVolume r;
    if (letter.empty()) return r;
    auto v = Get(letter[0]);
    if (!v) return r;
    std::unique_lock<std::mutex> op(v->op);
    if (Get(letter[0]) != v) return r;
    r.v = std::move(v);
    r.op = std::move(op);
    return r;
}

static std::wstring Upper(std::wstring s)
{
    if (!s.empty()) CharUpperBuffW(s.data(), (DWORD)s.size());
    return s;
}

static ImageTarget TargetOf(const std::wstring& path)
{
    ImageTarget t;
    std::vector<wchar_t> buf(1024);
    DWORD n = GetFullPathNameW(path.c_str(), (DWORD)buf.size(), buf.data(), nullptr);
    if (n >= buf.size()) {
        buf.resize(n + 1);
        n = GetFullPathNameW(path.c_str(), (DWORD)buf.size(), buf.data(), nullptr);
    }
    std::wstring full = n && n < buf.size() ? std::wstring(buf.data(), n) : path;
    t.full = t.real = Upper(full);
    size_t cut = full.find_last_of(L'\\');
    if (cut == std::wstring::npos) return t;
    std::wstring dir = full.substr(0, cut), rest = full.substr(cut + 1);
    if (rest.find_first_of(L"*?") == std::wstring::npos) {
        WIN32_FIND_DATAW fd;   // langer Name statt 8.3; eine Verknuepfung bleibt stehen (Speichern ersetzt sie)
        HANDLE f = FindFirstFileW(full.c_str(), &fd);
        if (f != INVALID_HANDLE_VALUE) { rest = fd.cFileName; FindClose(f); }
    }
    // Den am weitesten vorhandenen Ordner aufloesen, der Rest entsteht erst beim Speichern
    for (;;) {
        HANDLE h = CreateFileW((dir + L"\\").c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD kind = VOLUME_NAME_DOS;
            n = GetFinalPathNameByHandleW(h, buf.data(), (DWORD)buf.size(), kind);
            if (!n) { kind = VOLUME_NAME_NT; n = GetFinalPathNameByHandleW(h, buf.data(), (DWORD)buf.size(), kind); }
            if (n >= buf.size()) {
                buf.resize(n + 1);
                n = GetFinalPathNameByHandleW(h, buf.data(), (DWORD)buf.size(), kind);
            }
            CloseHandle(h);
            if (n && n < buf.size()) {
                std::wstring real(buf.data(), n);
                while (!real.empty() && real.back() == L'\\') real.pop_back();
                t.real = Upper(real + L"\\" + rest);
            }
            return t;
        }
        size_t up = dir.find_last_of(L'\\');
        if (up == std::wstring::npos || up < 2) return t;
        rest = dir.substr(up + 1) + L"\\" + rest;
        dir.resize(up);
    }
}

bool Host::ClaimTarget(Volume& v, const std::wstring& path, std::wstring& err)
{
    ImageTarget t = TargetOf(path);   // kann bei Netzlaufwerken dauern, deshalb ausserhalb der Sperre
    std::lock_guard<std::mutex> g(mu_);
    for (auto& [l, o] : vols_) {
        if (o.get() == &v || (!o->target.Same(t) && !o->claim.Same(t))) continue;
        err = TrF(L"Laufwerk %c: speichert schon in die Image-Datei %s. Bitte eine andere Datei einstellen.",
                  L"Drive %c: already saves to the image file %s. Please choose another file.", l, path.c_str());
        return false;
    }
    v.claim = t;
    return true;
}

bool Host::ValidateConfig(const VolumeConfig& c, wchar_t ignoreLetter, std::wstring& err)
{
    // Was die INI nicht unveraendert aufnehmen kann, gleich ablehnen
    const std::pair<const wchar_t*, const std::wstring*> texts[] = {
        { Tr(L"Die Bezeichnung", L"The label"), &c.label }, { Tr(L"Die Ordnerliste", L"The folder list"), &c.folders },
        { Tr(L"Der Image-Pfad", L"The image path"), &c.image }, { Tr(L"Der Quellordner", L"The source folder"), &c.source } };
    for (auto& [what, text] : texts) {
        if (text->size() > kIniMaxValue) {
            err = TrF(L"%s ist zu lang (%zu Zeichen, höchstens %zu).", L"%s is too long (%zu characters, at most %zu).",
                what, text->size(), kIniMaxValue);
            return false;
        }
        for (wchar_t ch : *text)
            if (ch < L' ') { err = TrF(L"%s enthält ungültige Zeichen.", L"%s contains invalid characters.", what); return false; }
    }
    if (!c.image.empty()) {
        const std::wstring& p = c.image;
        if (p.size() < 4 || p[1] != L':' || p[2] != L'\\' || !iswalpha(p[0])) {
            err = Tr(L"Der Image-Pfad muss vollständig sein, z. B. C:\\RAMDisk\\R.img.",
                     L"The image path must be a full path, e.g. C:\\RAMDisk\\R.img.");
            return false;
        }
        wchar_t d = (wchar_t)towupper(p[0]);
        std::lock_guard<std::mutex> g(mu_);
        if (d == c.letter) {
            err = Tr(L"Das Image darf nicht auf dem RAM-Laufwerk selbst liegen.", L"The image must not be stored on the RAM drive itself.");
            return false;
        }
        for (auto& [l, v] : vols_)
            if (l == d && l != ignoreLetter) {
                err = Tr(L"Das Image darf nicht auf einem RAM-Laufwerk liegen.", L"The image must not be stored on a RAM drive.");
                return false;
            }
    }
    for (auto& f : Split(c.folders, L';')) {
        if (f.find_first_of(L":*?\"<>|") != std::wstring::npos) {
            err = TrF(L"Ungültiger Ordnername: %s", L"Invalid folder name: %s", f.c_str());
            return false;
        }
    }
    if (!c.source.empty()) {
        const std::wstring& s = c.source;
        bool drive = s.size() >= 3 && iswalpha(s[0]) && s[1] == L':' && s[2] == L'\\';
        bool unc = s.size() > 2 && s[0] == L'\\' && s[1] == L'\\';
        if (!drive && !unc) {
            err = Tr(L"Der Quellordner muss ein vollständiger Pfad sein, z. B. D:\\Vorlage.",
                     L"The source folder must be a full path, e.g. D:\\Template.");
            return false;
        }
        if (drive && towupper(s[0]) == c.letter) {
            err = Tr(L"Der Quellordner darf nicht auf dem RAM-Laufwerk selbst liegen.", L"The source folder must not be on the RAM drive itself.");
            return false;
        }
    }
    return true;
}

// ----------------------------------------------------------------------- Laufwerke

// Fehlt eine Image-Datei, ist das nur dann "noch nicht angelegt", wenn ihr Speicherort erreichbar ist und Windows
// "nicht gefunden" meldet (nicht etwa "Zugriff verweigert"). Vom Ordner des Images aufwaerts muss sich der erste
// vorhandene auch oeffnen lassen: Er kann eine Verbindung auf ein Laufwerk sein, das gerade fehlt.
static bool ImageLocationReachable(const std::wstring& path, DWORD attrErr)
{
    if (attrErr != ERROR_FILE_NOT_FOUND && attrErr != ERROR_PATH_NOT_FOUND) return false;
    size_t root = 0;   // Laenge von "C:\" bzw. "\\server\share\"
    if (path.size() >= 3 && path[1] == L':' && path[2] == L'\\') root = 3;
    else if (path.rfind(L"\\\\", 0) == 0) {
        size_t a = path.find(L'\\', 2), b = a == std::wstring::npos ? a : path.find(L'\\', a + 1);
        if (b != std::wstring::npos) root = b + 1;
    }
    if (!root) return false;
    for (size_t cut = path.find_last_of(L'\\');; cut = path.find_last_of(L'\\', cut - 1)) {
        const std::wstring dir = path.substr(0, std::max(cut, root));
        if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) {   // bei einer Verbindung deren eigene
            HANDLE h = CreateFileW(dir.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_ACCESS_DENIED;   // vorhanden, nur nicht lesbar
            CloseHandle(h);
            return true;
        }
        if (cut < root) return false;
    }
}

bool Host::MountVolume(Volume& v, std::wstring& err)
{
    if (v.fs) return true;
    auto ending = [&] {   // Stop() hat begonnen
        if (stopping_) err = Tr(L"RamDiskBox wird gerade beendet.", L"RamDiskBox is shutting down.");
        return stopping_.load();
    };
    if (ending()) return false;
    if (IsDriveLetterUsed(v.cfg.letter)) {
        err = IsRememberedNetworkLetter(v.cfg.letter)
            ? TrF(L"Laufwerk %c: ist für ein (getrenntes) Netzlaufwerk reserviert.", L"Drive %c: is reserved for a (disconnected) network drive.", v.cfg.letter)
            : TrF(L"Laufwerk %c: ist bereits belegt.", L"Drive %c: is already in use.", v.cfg.letter);
        return false;
    }
    VolumeOptions o;
    o.letter = v.cfg.letter;
    o.capacity = v.cfg.size;
    o.label = v.cfg.label;
    o.reportNtfs = v.cfg.reportNtfs;
    o.useCache = v.cfg.useCache;
    o.keepCache = serviceMode_ || ProcessIsAdmin();   // dann klappt der Volume-Flush vor dem Image-Speichern
    o.wipe = v.cfg.wipe;
    o.compress = v.cfg.compress;
    std::unique_ptr<RamFs> fs;
    NTSTATUS st = RamFs::Create(o, &gc_, fs);
    if (!NT_SUCCESS(st)) { err = Tr(L"Dateisystem konnte nicht erzeugt werden: ", L"Could not create the file system: ") + NtMessage(st); return false; }
    {
        std::lock_guard<std::mutex> g(v.state);
        for (int k = 0; k < WarnKinds; k++) if (k != WarnSaveLost) v.warn[k].clear();
    }
    // Die Image-Datei gehoert beim Speichern diesem Laufwerk allein
    if (WritesImage(v.cfg)) {
        TargetClaim claim{ *this, v };
        if (!ClaimTarget(v, v.cfg.image, err)) return false;
        claim.Commit(true);
    }
    bool imageLoaded = false;
    std::wstring setAside;   // Hinweis auf ein beiseitegelegtes Image; gehoert auch in eine spaetere Fehlermeldung
    if (!v.cfg.image.empty() && v.cfg.loadImage) {
        // Ein leer eingehaengtes Laufwerk ueberschreibt beim Aushaengen das Image. Leer starten darf es
        // deshalb nur, wenn das Image wirklich noch nicht existiert (erste Benutzung) oder nachweislich
        // beschaedigt ist und beiseitegelegt wurde - nie, wenn es nur gerade nicht geladen werden kann (gesperrt,
        // keine Rechte, Netz- oder USB-Laufwerk nicht da, Laufwerk zu klein, Speicher knapp, neuere Version).
        // Entschieden wird einmal, anhand des Ergebnisses von LoadImage.
        std::wstring le;
        DWORD oe = 0;
        switch (fs->LoadImage(v.cfg.image, le, &oe)) {
        case ImageLoad::Ok:
            Log(L"Laufwerk %c: Image %s geladen.", L"Drive %c: image %s loaded.", v.cfg.letter, v.cfg.image.c_str());
            imageLoaded = true;
            break;
        case ImageLoad::Missing:
            if (ImageLocationReachable(v.cfg.image, oe)) break;   // noch nicht angelegt
            err = TrF(L"Der Speicherort des Images ist nicht erreichbar (%s). Das Laufwerk wird nicht eingehängt, "
                      L"damit das Image beim Aushängen nicht durch ein leeres Laufwerk ersetzt wird.",
                      L"The image location is not reachable (%s). The drive is not mounted, "
                      L"so that the image is not replaced by an empty drive when unmounting.", Win32Message(oe).c_str());
            return false;
        case ImageLoad::NotOpened:
            err = TrF(L"%s Das Laufwerk wird nicht eingehängt, damit das Image nicht überschrieben wird "
                      L"(z. B. von einem Sicherungsprogramm gesperrt oder fehlende Rechte).",
                      L"%s The drive is not mounted, so that the image is not overwritten "
                      L"(e.g. locked by a backup program or missing permissions).", le.c_str());
            return false;
        default:
            err = TrF(L"%s Das Laufwerk wird nicht eingehängt, das Image bleibt unverändert.",
                      L"%s The drive is not mounted, the image is left unchanged.", le.c_str());
            return false;
        case ImageLoad::Damaged: {
            // Defektes Image nicht überschreiben: unter einem freien Namen beiseitelegen und leer starten.
            // Der Zusatz im Dateinamen ist sprachneutral (keine Meldung).
            SYSTEMTIME t;
            GetLocalTime(&t);
            wchar_t suf[64];
            swprintf_s(suf, L".damaged-%04u%02u%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            std::wstring bad = v.cfg.image + suf;
            DWORD me = ERROR_SUCCESS;
            for (int i = 2;; i++) {
                me = MoveFileExW(v.cfg.image.c_str(), bad.c_str(), 0) ? ERROR_SUCCESS : GetLastError();
                if ((me != ERROR_ALREADY_EXISTS && me != ERROR_FILE_EXISTS) || i > 1000) break;
                bad = v.cfg.image + suf + L"-" + std::to_wstring(i);
            }
            if (me != ERROR_SUCCESS) {
                err = TrF(L"Das Image ist beschädigt (%s) und konnte nicht beiseitegelegt werden: %s Das Laufwerk wird nicht eingehängt.",
                          L"The image is damaged (%s) and could not be set aside: %s The drive is not mounted.",
                          le.c_str(), Win32Message(me).c_str());
                return false;
            }
            setAside = TrF(L"Image konnte nicht geladen werden (%s). Es wurde nach %s verschoben; das Laufwerk startet leer.",
                           L"The image could not be loaded (%s). It was moved to %s; the drive starts empty.", le.c_str(), bad.c_str());
            v.SetWarn(WarnMount, setAside);
            Log(L"Laufwerk %c: %s", L"Drive %c: %s", v.cfg.letter, setAside.c_str());
            setAside += L" ";
            fs.reset();
            st = RamFs::Create(o, &gc_, fs);
            if (!NT_SUCCESS(st)) {
                err = setAside + Tr(L"Dateisystem konnte nicht erzeugt werden: ", L"Could not create the file system: ") + NtMessage(st);
                return false;
            }
            break;
        }
        }
    }
    for (auto& f : Split(v.cfg.folders, L';')) fs->EnsureFolder(f);
    // Quellordner als Vorlage, wenn kein Image geladen wurde
    if (!imageLoaded && !v.cfg.source.empty()) {
        RamFs::ImportStats ist;
        std::wstring ie;
        unsigned long long t0 = GetTickCount64();
        bool ok = fs->ImportFolder(v.cfg.source, ist, ie);
        Log(L"Laufwerk %c: Quellordner %s: %llu Dateien, %llu Ordner, %s, %llu übersprungen (%llu ms).",
            L"Drive %c: source folder %s: %llu files, %llu folders, %s, %llu skipped (%llu ms).", v.cfg.letter,
            v.cfg.source.c_str(), ist.files, ist.dirs, LogSize(ist.bytes).c_str(), ist.skipped, GetTickCount64() - t0);
        if (!ok || !ie.empty()) {
            v.SetWarn(WarnSource, Tr(L"Quellordner: ", L"Source folder: ") + ie);
            Log(L"Laufwerk %c: Quellordner: %s", L"Drive %c: source folder: %s", v.cfg.letter, ie.c_str());
        }
    }
    if (ending()) return false;   // das Laden kann lange gedauert haben
    st = fs->Mount();
    if (!NT_SUCCESS(st)) {
        err = setAside + Tr(L"Einhängen fehlgeschlagen: ", L"Mounting failed: ") + NtMessage(st);
        return false;
    }
    {
        std::lock_guard<std::mutex> g(v.state);
        v.fs = std::shared_ptr<RamFs>(std::move(fs));
    }
    v.lastSaveTick = GetTickCount64();
    Log(L"Laufwerk %c: eingehängt (%s, %s).", L"Drive %c: mounted (%s, %s).", v.cfg.letter, LogSize(v.cfg.size).c_str(), v.cfg.label.c_str());
    if (v.cfg.avExclude) SetExclusion(v, true);
    return true;
}

bool Host::SaveVolume(Volume& v, const std::wstring& path, std::wstring& err)
{
    if (!v.fs) { err = Tr(L"Laufwerk ist nicht eingehängt.", L"The drive is not mounted."); return false; }
    if (path.empty()) { err = Tr(L"Für dieses Laufwerk ist keine Image-Datei eingestellt.", L"No image file is set for this drive."); return false; }
    struct Saving {
        std::atomic<bool>& f;
        ~Saving() { f = false; }
    } saving{ v.saving };
    v.saving = true;
    unsigned long long t0 = GetTickCount64();
    bool ok = v.fs->SaveImage(path, v.cfg.compressImage, err);
    if (ok) {
        {
            std::lock_guard<std::mutex> g(v.state);
            v.lastSave = Timestamp();
            if (path == v.cfg.image) v.warn[WarnSave].clear();   // andere Warnungen bleiben
        }
        if (path == v.cfg.image) ClearSaveLost(v);
        v.lastSaveTick = GetTickCount64();
        Log(L"Laufwerk %c: Image gespeichert nach %s (%llu ms).", L"Drive %c: image saved to %s (%llu ms).",
            v.cfg.letter, path.c_str(), GetTickCount64() - t0);
    } else {
        if (path == v.cfg.image) v.SetWarn(WarnSave, Tr(L"Image nicht gespeichert: ", L"Image not saved: ") + err);
        Log(L"Laufwerk %c: Speichern fehlgeschlagen: %s", L"Drive %c: saving failed: %s", v.cfg.letter, err.c_str());
    }
    return ok;
}

Unmount Host::DismountVolume(Volume& v, bool force, bool discard, std::wstring& err)
{
    err.clear();
    if (!v.fs) return {};
    unsigned long long open = v.fs->OpenHandles();
    if (!force && open > 0) {
        err = TrF(L"Auf dem Laufwerk sind noch %llu Datei(en) bzw. Ordner geöffnet.",
                  L"%llu file(s) or folder(s) are still open on the drive.", open);
        return { Unmount::OpenHandles, open };
    }
    if (!discard && v.cfg.saveImage && !v.cfg.image.empty()) {
        std::wstring se;
        if (!SaveVolume(v, v.cfg.image, se)) {
            err = Tr(L"Image konnte nicht gespeichert werden: ", L"The image could not be saved: ") + se;
            return { Unmount::SaveFailed, 0 };
        }
    } else if (discard) {
        v.SetWarn(WarnSave, L"");
    }
    // Bezeichnung übernehmen, falls sie im Explorer geändert wurde
    std::wstring lbl = v.fs->Label();
    if (lbl != v.cfg.label) {
        {
            std::lock_guard<std::mutex> g(v.state);
            v.cfg.label = lbl;
        }
        WriteVolumeConfig(v.cfg, err);   // sonst nur ein Hinweis: der Inhalt ist gespeichert
    }
    v.fs->Unmount();
    std::shared_ptr<RamFs> gone;
    {
        std::lock_guard<std::mutex> g(v.state);
        gone.swap(v.fs);
        v.sharesLive.clear();
    }
    gone.reset();   // zerstört das Dateisystem, sobald auch LIST es losgelassen hat; dauert bei vielen GB, LIST wartet nicht mit
    SetExclusion(v, false);
    Log(L"Laufwerk %c: ausgehängt%s.", L"Drive %c: dismounted%s.", v.cfg.letter,
        discard ? LT(L" (ohne Speichern)", L" (without saving)") : L"");
    return {};
}

// Defender-Ausnahme für das Laufwerk setzen bzw. entfernen (Aufrufer hält v.op)
void Host::SetExclusion(Volume& v, bool on)
{
    wchar_t key[2] = { v.cfg.letter, 0 };
    std::wstring path = std::wstring(1, v.cfg.letter) + L":\\";
    std::wstring e;
    if (on) {
        if (v.avActive) return;
        auto succeeded = [&](bool owned) {
            v.avActive = true;
            v.avOwned = owned;
            v.avRetryTick = 0;
            v.avRetries = 0;
            v.SetWarn(WarnDefender, L"");
        };
        bool recorded;   // von einem frueheren Lauf selbst eingetragen und nicht entfernt (Absturz)
        {
            std::lock_guard<std::mutex> g(mu_);
            recorded = !ini_->Get(L"Exclusions", key, L"").empty();
        }
        auto failed = [&](bool permanent) {
            // Beim Hochfahren startet der Dienst oft vor Defender (WMI meldet dann z. B. 0x80041001). In den
            // ersten Minuten nach dem Start still alle 5 s erneut versuchen: kein Eintrag im Protokoll und
            // kein Warnsymbol, solange Defender noch hochfaehrt.
            unsigned long long now = GetTickCount64();
            if (!permanent && v.avRetries == 0 && now - startTick_ < kAvQuietMs) {
                v.avRetryTick = now + 5000;
                return;
            }
            // Danach spaeter erneut versuchen (15 s, 30 s, 60 s, ... hoechstens alle 5 Minuten), solange das
            // Laufwerk eingehaengt ist. Ohne Rechte bzw. ohne Defender hilft ein neuer Versuch nicht.
            if (permanent) {
                v.avRetryTick = 0;
            } else {
                unsigned long long delay = std::min(15000ull << std::min(v.avRetries, 5u), 300000ull);
                v.avRetryTick = GetTickCount64() + delay;
            }
            if (v.avRetries == 0) {
                if (permanent)
                    Log(L"Laufwerk %c: Defender-Ausnahme nicht möglich: %s", L"Drive %c: Defender exclusion not possible: %s",
                        v.cfg.letter, e.c_str());
                else
                    Log(L"Laufwerk %c: Defender-Ausnahme nicht möglich: %s (neuer Versuch folgt)",
                        L"Drive %c: Defender exclusion not possible: %s (will retry)", v.cfg.letter, e.c_str());
            }
            v.avRetries++;
            v.SetWarn(WarnDefender, Tr(L"Defender-Ausnahme nicht möglich: ", L"Defender exclusion not possible: ") + e);
        };
        // Steht das Laufwerk schon in den Defender-Ausnahmen (vom Benutzer selbst eingetragen), nur
        // uebernehmen: Beim Aushaengen bleibt diese Ausnahme dann erhalten. Laesst sich das nicht
        // pruefen, nichts eintragen (sonst gilt eine Ausnahme des Benutzers spaeter als eigene).
        bool has = false, hidden = false, permanent = false;
        if (!DefenderHasExclusion(path, has, hidden, e, &permanent)) { failed(permanent); return; }
        if (has) {
            succeeded(recorded);
            if (recorded)
                Log(L"Laufwerk %c: vom Defender-Echtzeitschutz ausgenommen.", L"Drive %c: excluded from Defender real-time protection.", v.cfg.letter);
            else
                Log(L"Laufwerk %c: war bereits vom Defender-Echtzeitschutz ausgenommen (Ausnahme bleibt beim Aushängen erhalten).",
                    L"Drive %c: was already excluded from Defender real-time protection (the exclusion is kept on dismount).", v.cfg.letter);
            return;
        }
        if (DefenderExclusion(true, path, e, &permanent)) {
            succeeded(true);
            {
                std::lock_guard<std::mutex> g(mu_);
                if (!ini_->Set(L"Exclusions", key, L"1"))
                    Log(L"Laufwerk %c: Die Defender-Ausnahme konnte nicht vermerkt werden (%s). Nach einem Absturz bliebe sie bestehen.",
                        L"Drive %c: could not record the Defender exclusion (%s). It would remain after a crash.",
                        v.cfg.letter, Win32Message(GetLastError()).c_str());
            }
            if (hidden)   // Ausnahmen verborgen: ob sie schon bestand, ist unbekannt; wie bisher als eigene behandeln
                Log(L"Laufwerk %c: vom Defender-Echtzeitschutz ausgenommen (vorhandene Ausnahmen nicht lesbar).",
                    L"Drive %c: excluded from Defender real-time protection (existing exclusions not readable).", v.cfg.letter);
            else
                Log(L"Laufwerk %c: vom Defender-Echtzeitschutz ausgenommen.", L"Drive %c: excluded from Defender real-time protection.", v.cfg.letter);
        } else {
            failed(permanent);
        }
        return;
    }
    v.avRetryTick = 0;
    v.avRetries = 0;
    v.SetWarn(WarnDefender, L"");
    bool recorded;
    {
        std::lock_guard<std::mutex> g(mu_);
        recorded = !ini_->Get(L"Exclusions", key, L"").empty();
    }
    if (!(v.avActive && v.avOwned) && !recorded) { v.avActive = false; return; }
    v.avActive = false;
    v.avOwned = false;
    if (DefenderExclusion(false, path, e)) {
        Log(L"Laufwerk %c: Defender-Ausnahme entfernt.", L"Drive %c: Defender exclusion removed.", v.cfg.letter);
        std::lock_guard<std::mutex> g(mu_);
        ini_->DeleteKey(L"Exclusions", key);
        staleExcl_.erase(std::remove(staleExcl_.begin(), staleExcl_.end(), v.cfg.letter), staleExcl_.end());
    } else {
        // Eintrag behalten: Die Ausnahme gilt weiter als eigene; der Zeitgeber versucht es erneut
        Log(L"Laufwerk %c: Defender-Ausnahme konnte nicht entfernt werden: %s", L"Drive %c: could not remove Defender exclusion: %s",
            v.cfg.letter, e.c_str());
        std::lock_guard<std::mutex> g(mu_);
        if (std::find(staleExcl_.begin(), staleExcl_.end(), v.cfg.letter) == staleExcl_.end()) staleExcl_.push_back(v.cfg.letter);
    }
}

// Eigene Defender-Ausnahmen, deren Entfernen fehlschlug (beim Start oder Aushaengen), spaeter erneut
// entfernen, solange auf dem Buchstaben kein eingehaengtes Laufwerk mit Ausnahme liegt.
void Host::RetryStaleExclusions()
{
    std::vector<wchar_t> letters;
    {
        std::lock_guard<std::mutex> g(mu_);
        unsigned long long now = GetTickCount64();
        if (staleExcl_.empty() || now < staleRetryTick_) return;
        staleRetryTick_ = now + 300000;   // alle 5 Minuten
        letters = staleExcl_;
    }
    for (wchar_t l : letters) {
        auto v = Get(l);
        std::unique_lock<std::mutex> op;   // waehrend des Entfernens kein Einhaengen auf diesem Buchstaben
        if (v) {
            op = std::unique_lock<std::mutex>(v->op, std::try_to_lock);
            if (!op.owns_lock()) continue;
            if (v->fs && v->cfg.avExclude) continue;   // gehoert wieder einem eingehaengten Laufwerk
        }
        std::wstring e;
        bool permanent = false;
        if (DefenderExclusion(false, std::wstring(1, l) + L":\\", e, &permanent) || permanent) {
            if (!permanent) Log(L"Laufwerk %c: alte Defender-Ausnahme entfernt.", L"Drive %c: old Defender exclusion removed.", l);
            std::lock_guard<std::mutex> g(mu_);
            staleExcl_.erase(std::remove(staleExcl_.begin(), staleExcl_.end(), l), staleExcl_.end());
            if (!permanent) {
                wchar_t key[2] = { l, 0 };
                ini_->DeleteKey(L"Exclusions", key);
            }
        }
    }
}

// ----------------------------------------------------------------------- Netzwerkfreigaben

struct NoCase {
    bool operator()(const std::wstring& a, const std::wstring& b) const { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
};

// Der Server-Dienst legt beim Hochfahren die gespeicherten Freigaben an. Startet er, bevor das RAM-Laufwerk
// eingehaengt ist, fehlt die Freigabe danach. Deshalb merkt sich der Dienst die Freigaben seiner Laufwerke
// und legt sie nach jedem (Neu-)Start des Server-Dienstes wieder an. Nur im Dienstmodus: portabel sind die
// Laufwerke nur in der eigenen Anmeldesitzung sichtbar und lassen sich gar nicht freigeben.
void Host::SyncShares()
{
    if (!serviceMode_) return;
    unsigned long long now = GetTickCount64();
    if (now < shareTick_) return;
    shareTick_ = now + 10000;
    DWORD pid = LanmanServerPid();
    if (!pid) { sharePid_ = 0; return; }
    if (pid != sharePid_) {
        // Server-Dienst (neu) gestartet bzw. erster Blick nach dem Start von RamDiskBox: erst wiederherstellen,
        // dann wieder merken. Kurz warten, bis er seine gespeicherten Freigaben selbst angelegt hat.
        sharePid_ = pid;
        shareReadyTick_ = now + 5000;
        shareTick_ = shareReadyTick_;
        std::lock_guard<std::mutex> g(mu_);
        for (auto& [l, v] : vols_) v->sharesPending = true;
        return;
    }
    if (now < shareReadyTick_) return;
    std::vector<ShareDef> live;
    DWORD st = EnumDiskShares(live);
    if (st != NERR_Success) {
        if (!shareEnumWarned_)
            Log(L"Netzwerkfreigaben konnten nicht gelesen werden: %s", L"Could not read the network shares: %s", NetMessage(st).c_str());
        shareEnumWarned_ = true;
        return;
    }
    shareEnumWarned_ = false;
    std::vector<std::shared_ptr<Volume>> list;
    {
        std::lock_guard<std::mutex> g(mu_);
        for (auto& [l, v] : vols_) list.push_back(v);
    }
    bool retry = false, slow = false;
    for (auto& v : list) {
        std::unique_lock<std::mutex> g(v->op, std::try_to_lock);
        if (!g.owns_lock()) { retry = true; continue; }
        if (!v->fs || Get(v->cfg.letter) != v) continue;
        if (v->sharesPending) {
            if (RestoreShares(*v, live)) {
                v->sharesPending = false;
                v->shareRetries = 0;
            }
            retry = true;   // gleich noch einmal ansehen (und dann merken)
            if (v->shareRetries > 20) slow = true;   // nach einer Minute nur noch alle 30 s
        } else {
            CaptureShares(*v, live);
        }
    }
    if (retry) shareTick_ = now + (slow ? 30000 : 3000);
}

// Gemerkte Freigaben des Laufwerks anlegen, die fehlen. false = spaeter noch einmal versuchen.
bool Host::RestoreShares(Volume& v, const std::vector<ShareDef>& live)
{
    const wchar_t drv = v.cfg.letter;
    std::wstring sec = SharesSection(drv);
    std::vector<ShareDef> saved;
    {
        std::lock_guard<std::mutex> g(mu_);
        for (auto& k : ini_->Keys(sec.c_str())) {
            ShareDef d;
            if (ShareDef::Decode(k, ini_->Get(sec.c_str(), k.c_str()), d) && d.OnDrive(drv)) saved.push_back(d);
        }
    }
    bool done = true;
    for (auto& d : saved) {
        auto it = std::find_if(live.begin(), live.end(), [&](const ShareDef& x) { return _wcsicmp(x.name.c_str(), d.name.c_str()) == 0; });
        if (it != live.end()) {
            if (_wcsicmp(it->path.c_str(), d.path.c_str()) != 0 && v.shareRetries == 0)
                Log(L"Laufwerk %c: Netzwerkfreigabe „%s“ nicht wiederhergestellt, der Name gehört inzwischen zu %s.",
                    L"Drive %c: network share \"%s\" not restored, the name now belongs to %s.", drv, d.name.c_str(), it->path.c_str());
            continue;   // vorhanden (vom Server-Dienst selbst angelegt oder schon wiederhergestellt)
        }
        std::wstring rel = d.RelPath();
        if (!rel.empty()) v.fs->EnsureFolder(rel);   // Unterordner gibt es nach dem Hochfahren ohne Image nicht mehr
        DWORD fe = 0;
        DWORD st = AddShare(d, &fe);
        if (st == NERR_Success) {
            Log(L"Laufwerk %c: Netzwerkfreigabe „%s“ (%s) wiederhergestellt.", L"Drive %c: network share \"%s\" (%s) restored.",
                drv, d.name.c_str(), d.path.c_str());
            if (fe)
                Log(L"Laufwerk %c: Einstellungen der Netzwerkfreigabe „%s“ nicht übernommen: %s",
                    L"Drive %c: settings of network share \"%s\" not applied: %s", drv, d.name.c_str(), NetMessage(fe).c_str());
        } else if (st == NERR_DuplicateShare) {
            // inzwischen vom Server-Dienst selbst angelegt
        } else if (ShareErrorTransient(st)) {
            if (v.shareRetries == 0)
                Log(L"Laufwerk %c: Netzwerkfreigabe „%s“ noch nicht möglich: %s (neuer Versuch folgt)",
                    L"Drive %c: network share \"%s\" not possible yet: %s (will retry)", drv, d.name.c_str(), NetMessage(st).c_str());
            done = false;
        } else {
            // dauerhaft (z. B. ungültige Berechtigungen): nicht endlos versuchen; beim nächsten Merken entfällt sie
            Log(L"Laufwerk %c: Netzwerkfreigabe „%s“ konnte nicht wiederhergestellt werden: %s",
                L"Drive %c: network share \"%s\" could not be restored: %s", drv, d.name.c_str(), NetMessage(st).c_str());
        }
    }
    if (!done) v.shareRetries++;
    return done;
}

// Freigaben auf dem Laufwerk merken; eine vom Benutzer entfernte Freigabe wird vergessen.
void Host::CaptureShares(Volume& v, const std::vector<ShareDef>& live)
{
    const wchar_t drv = v.cfg.letter;
    std::wstring sec = SharesSection(drv);
    struct Seen { ShareDef d; bool flagsOk; };
    std::map<std::wstring, Seen, NoCase> now;
    std::vector<std::wstring> names;
    for (auto& d : live) {
        if (!d.OnDrive(drv)) continue;
        Seen c{ d, false };
        c.flagsOk = ShareFlags(c.d.name, c.d.flags) == NERR_Success;
        names.push_back(d.name);
        now[d.name] = std::move(c);
    }
    {
        std::lock_guard<std::mutex> g(v.state);
        v.sharesLive = names;
    }
    std::lock_guard<std::mutex> g(mu_);
    bool ok = true;
    for (auto& k : ini_->Keys(sec.c_str())) {
        if (now.count(k)) continue;
        if (!ini_->DeleteKey(sec.c_str(), k.c_str())) { ok = false; continue; }
        Log(L"Laufwerk %c: Netzwerkfreigabe „%s“ wurde entfernt und wird nicht mehr wiederhergestellt.",
            L"Drive %c: network share \"%s\" was removed and will no longer be restored.", drv, k.c_str());
    }
    for (auto& [name, c] : now) {
        std::wstring old = ini_->Get(sec.c_str(), name.c_str(), L"\x01");
        if (!c.flagsOk || !c.d.sddlOk) {
            // Nicht alles lesbar: den zuletzt gueltigen Wert behalten; eine neue Freigabe beim naechsten Mal merken
            ShareDef prev;
            if (old == L"\x01" || !ShareDef::Decode(name, old, prev)) continue;
            if (!c.flagsOk) c.d.flags = prev.flags;
            if (!c.d.sddlOk) c.d.sddl = prev.sddl;
        }
        std::wstring val = c.d.Encode();
        if (old == val) continue;
        if (!ini_->Set(sec.c_str(), name.c_str(), val)) { ok = false; continue; }
        if (old == L"\x01")
            Log(L"Laufwerk %c: Netzwerkfreigabe „%s“ (%s) gemerkt, sie wird nach dem Hochfahren wiederhergestellt.",
                L"Drive %c: network share \"%s\" (%s) remembered, it will be restored after a restart.", drv, name.c_str(), c.d.path.c_str());
    }
    if (!ok && !v.shareWarned)
        Log(L"Laufwerk %c: Netzwerkfreigaben konnten nicht gemerkt werden: %s", L"Drive %c: could not remember the network shares: %s",
            drv, Win32Message(GetLastError()).c_str());
    v.shareWarned = !ok;
}

// ----------------------------------------------------------------------- Befehle

Message Host::Handle(const Message& req, bool clientAdmin)
{
    const std::wstring& c = req.cmd;
    if (serviceMode_ && !allowUser_ && !clientAdmin) return Message::Err(PipeDeniedText());   // schon vor dem Umschalten verbunden
    if (c == L"PING") {
        Message m = Message::Ok();
        m.args[L"version"] = RDB_VERSION_W;
        m.args[L"build"] = RDB_BUILD_W;
        m.args[L"mode"] = serviceMode_ ? L"service" : L"portable";
        m.args[L"exe"] = ExePath(kSvcExe);
        return m;
    }
    if (c == L"LIST") return CmdList();
    if (c == L"CREATE") return CmdCreate(req, clientAdmin);
    if (c == L"UPDATE") return CmdUpdate(req, clientAdmin);
    if (c == L"DELETE") return CmdDelete(req);
    if (c == L"MOUNT") return CmdMount(req);
    if (c == L"DISMOUNT") return CmdDismount(req);
    if (c == L"RESIZE") return CmdResize(req);
    if (c == L"SAVE") return CmdSave(req, clientAdmin);
    if (c == L"SETTINGS") return CmdSettings(req, clientAdmin);
    if (c == L"LIFETIMERESET") {
        std::lock_guard<std::mutex> g(statMu_);
        if (!ini_->Apply({ { L"Stats", L"Since", Timestamp() }, { L"Stats", L"LifetimeRead", L"0" }, { L"Stats", L"LifetimeWritten", L"0" },
                           { L"Stats", L"PeakRead", L"0" }, { L"Stats", L"PeakWrite", L"0" } }))
            return Message::Err(ConfigError(GetLastError()));
        lifeRead_ = lifeWritten_ = 0;
        offRead_ = gc_.bytesRead.load();
        offWritten_ = gc_.bytesWritten.load();
        peakRead_ = peakWrite_ = 0;
        return Message::Ok();
    }
    if (c == L"QUIT") return CmdQuit(req);
    return Message::Err(Tr(L"Unbekannter Befehl: ", L"Unknown command: ") + c);
}

Message Host::CmdList()
{
    Message m = Message::Ok();
    m.args[L"version"] = RDB_VERSION_W;
    m.args[L"build"] = RDB_BUILD_W;
    m.args[L"mode"] = serviceMode_ ? L"service" : L"portable";
    m.args[L"quitsaves"] = L"1";   // QUIT antwortet erst, wenn alles gespeichert ist (nach 1.7.4)
    m.args[L"allowuser"] = allowUser_ ? L"1" : L"0";
    m.args[L"exe"] = ExePath(kSvcExe);
    m.args[L"machine"] = MachineInstall() ? L"1" : L"0";
    m.args[L"imagesdir"] = ImagesDir();
    m.args[L"logfile"] = ServicePath(kLogFile);
    MEMORYSTATUSEX ms{ sizeof ms };
    GlobalMemoryStatusEx(&ms);
    m.args[L"ramtotal"] = U64(ms.ullTotalPhys);
    m.args[L"ramfree"] = U64(ms.ullAvailPhys);
    {
        std::lock_guard<std::mutex> g(statMu_);
        m.args[L"ioread"] = U64(gc_.bytesRead.load());
        m.args[L"iowritten"] = U64(gc_.bytesWritten.load());
        m.args[L"ioreadops"] = U64(gc_.readOps.load());
        m.args[L"iowriteops"] = U64(gc_.writeOps.load());
        m.args[L"liferead"] = U64(lifeRead_ + gc_.bytesRead.load() - offRead_);
        m.args[L"lifewritten"] = U64(lifeWritten_ + gc_.bytesWritten.load() - offWritten_);
        m.args[L"peakread"] = U64(peakRead_);
        m.args[L"peakwrite"] = U64(peakWrite_);
        m.args[L"speedread"] = U64(curRead_);
        m.args[L"speedwrite"] = U64(curWrite_);
        m.args[L"uptime"] = U64((GetTickCount64() - startTick_) / 1000);
    }
    m.args[L"since"] = ini_->Get(L"Stats", L"Since", L"");   // Timestamp() (ältere INIs: TT.MM.JJJJ), Anzeige mit DisplayTime
    std::vector<std::shared_ptr<Volume>> list;
    {
        std::lock_guard<std::mutex> g(mu_);
        for (auto& [l, v] : vols_) list.push_back(v);
    }
    for (auto& v : list) {
        if (v->pending) continue;   // wird gerade erst angelegt
        // Kein Warten auf laufende Sicherungen: Zustand nur unter v->state kopieren.
        std::shared_ptr<RamFs> fs;
        VolumeConfig cfg;
        std::wstring lastError, lastSave;
        std::vector<std::wstring> sharesLive;
        bool avActive = v->avActive;
        {
            std::lock_guard<std::mutex> g(v->state);
            fs = v->fs;
            cfg = v->cfg;
            lastError = v->JoinedWarnings();
            lastSave = v->lastSave;
            sharesLive = v->sharesLive;
        }
        if (fs) cfg.label = fs->Label();   // im Explorer geaendert: wird beim Aushaengen uebernommen
        KV kv = cfg.ToKV();
        if (fs) {
            FsStats s = fs->Stats();
            kv[L"state"] = v->saving ? L"saving" : L"mounted";
            kv[L"capacity"] = U64(s.capacity);
            kv[L"used"] = U64(s.used);
            kv[L"memory"] = U64(s.memory);
            kv[L"files"] = U64(s.files);
            kv[L"dirs"] = U64(s.dirs);
            kv[L"open"] = U64(s.openHandles);
            kv[L"read"] = U64(s.bytesRead);
            kv[L"written"] = U64(s.bytesWritten);
            kv[L"livelabel"] = cfg.label;
            kv[L"avactive"] = avActive ? L"1" : L"0";
            kv[L"compraw"] = U64(s.compRaw);
            kv[L"compstored"] = U64(s.compStored);
            // Netzwerkfreigaben (Dienstmodus): beim letzten Blick (alle 10 s) vorhandene, und gemerkte, deren
            // Wiederherstellung noch aussteht
            std::wstring shares, waiting;
            for (auto& n : sharesLive) shares += (shares.empty() ? L"" : L";") + n;
            if (serviceMode_) for (auto& k : ini_->Keys(SharesSection(cfg.letter).c_str())) {
                bool here = std::any_of(sharesLive.begin(), sharesLive.end(), [&](auto& n) { return _wcsicmp(n.c_str(), k.c_str()) == 0; });
                if (!here) waiting += (waiting.empty() ? L"" : L";") + k;
            }
            if (!shares.empty()) kv[L"shares"] = shares;
            if (!waiting.empty()) kv[L"shareswaiting"] = waiting;
        } else {
            kv[L"state"] = L"dismounted";
        }
        kv[L"lasterror"] = lastError;
        kv[L"lastsave"] = lastSave;   // Timestamp(), Anzeige mit DisplayTime
        m.sections.emplace_back(std::wstring(1, cfg.letter), kv);
    }
    return m;
}

// Ablehnung, die mit Administratorrechten klappen wuerde: needadmin=1, damit die Oberflaeche anbieten
// kann, die Aenderung per UAC zu uebernehmen.
static Message NeedAdmin(const std::wstring& err)
{
    Message m = Message::Err(err);
    m.args[L"needadmin"] = L"1";
    return m;
}

// Liegt die Datei direkt im Image-Ordner des Dienstes (kein Unterordner, kein Datenstrom)?
static bool InImagesDir(const std::wstring& p)
{
    wchar_t full[MAX_PATH * 2];
    wchar_t* name = nullptr;
    DWORD n = GetFullPathNameW(p.c_str(), (DWORD)std::size(full), full, &name);
    if (!n || n >= std::size(full) || !name || !*name || wcspbrk(name, L":\\/")) return false;
    std::wstring dir(full, name - full);
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    return _wcsicmp(dir.c_str(), ImagesDir().c_str()) == 0;
}

// Im Dienstmodus liest und schreibt der Dienst Images und Quellordner als SYSTEM. Damit Benutzer ohne
// Adminrechte darueber keine fremden Dateien lesen oder ueberschreiben koennen, duerfen sie neue
// Image-Dateien nur im geschuetzten Image-Ordner anlegen; Quellordner und Defender-Ausnahme legen nur
// Administratoren fest. Bereits gesetzte Werte (old) duerfen bleiben.
bool Host::CheckPrivileged(const VolumeConfig& c, const VolumeConfig* old, bool admin, std::wstring& err)
{
    if (!serviceMode_ || admin) return true;
    const wchar_t* how = Tr(L"Oberfläche oder rdbctl als Administrator starten", L"run the user interface or rdbctl as administrator");
    if (!c.image.empty() && !(old && _wcsicmp(old->image.c_str(), c.image.c_str()) == 0) && !InImagesDir(c.image)) {
        err = TrF(L"Im Dienstmodus können Image-Dateien ohne Administratorrechte nur direkt im Ordner %s liegen (oder %s).",
                  L"In service mode, image files can only be placed directly in %s without administrator rights (or %s).",
                  ImagesDir().c_str(), how);
        return false;
    }
    if (!c.source.empty() && !(old && _wcsicmp(old->source.c_str(), c.source.c_str()) == 0)) {
        err = TrF(L"Einen Quellordner können im Dienstmodus nur Administratoren festlegen (%s).",
                  L"In service mode, only administrators can set a source folder (%s).", how);
        return false;
    }
    if (c.avExclude && !(old && old->avExclude)) {
        err = TrF(L"Die Defender-Ausnahme können nur Administratoren einschalten (%s).",
                  L"Only administrators can enable the Defender exclusion (%s).", how);
        return false;
    }
    return true;
}

static Message NoDrive() { return Message::Err(Tr(L"Kein solches RAM-Laufwerk.", L"No such RAM drive.")); }

// Gleiche Antwortfelder fuer DISMOUNT, DELETE und QUIT: open = Zahl geoeffneter Dateien (hilft force),
// savefailed = 1, wenn das Image nicht gespeichert werden konnte (hilft nur ein neuer Versuch oder discard)
static Message UnmountErr(const Unmount& u, const std::wstring& err)
{
    Message m = Message::Err(err);
    if (u.kind == Unmount::OpenHandles) m.args[L"open"] = U64(u.open);
    if (u.kind == Unmount::SaveFailed) m.args[L"savefailed"] = L"1";
    return m;
}

Message Host::CmdCreate(const Message& req, bool clientAdmin)
{
    VolumeConfig c;
    std::wstring err;
    if (!VolumeConfig::FromKV(req.args, c, err)) return Message::Err(err);
    if (!ValidateConfig(c, 0, err)) return Message::Err(err);
    if (!CheckPrivileged(c, nullptr, clientAdmin, err)) return NeedAdmin(err);
    bool mount = ToBool(req.Get(L"mount", L"1"), true);
    if (mount && !Get(c.letter) && IsDriveLetterUsed(c.letter))
        return Message::Err(TrF(L"Laufwerk %c: ist bereits belegt.", L"Drive %c: is already in use.", c.letter));

    // Erst den Buchstaben besetzen, dann in Ruhe einrichten: Von mehreren gleichzeitigen Auftraegen gewinnt einer.
    auto v = std::make_shared<Volume>();
    v->cfg = c;
    v->pending = true;
    std::unique_lock<std::mutex> op(v->op);
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!vols_.emplace(c.letter, v).second)
            return Message::Err(TrF(L"Für %c: gibt es bereits ein RAM-Laufwerk.", L"A RAM drive for %c: already exists.", c.letter));
    }
    struct Undo {   // gibt den Buchstaben bei jedem Fehler wieder frei
        Host& h;
        std::shared_ptr<Volume>& v;
        bool stored = false, keep = false;
        ~Undo()
        {
            if (keep) return;
            try { if (stored) h.ini_->DeleteSection(SectionName(v->cfg.letter).c_str()); }
            catch (const std::exception&) {}
            std::lock_guard<std::mutex> g(h.mu_);
            h.vols_.erase(v->cfg.letter);
        }
    } undo{ *this, v };
    if (WritesImage(c)) {
        TargetClaim claim{ *this, *v };
        if (!ClaimTarget(*v, c.image, err)) return Message::Err(err);
        claim.Commit(true);
    }
    if (!WriteVolumeConfig(c, err)) return Message::Err(err);
    undo.stored = true;
    if (mount && !MountVolume(*v, err)) return Message::Err(err);
    undo.keep = true;
    v->pending = false;
    Message m = Message::Ok();
    std::wstring warn = v->Warnings();
    if (!warn.empty()) m.args[L"warning"] = warn;
    return m;
}

// from=<alter Buchstabe>: Das Laufwerk bekommt zugleich einen neuen Buchstaben (nur ausgehaengt). Einstellungen
// und Image-Zuordnung wandern in einem Schritt mit.
Message Host::CmdUpdate(const Message& req, bool clientAdmin)
{
    VolumeConfig c;
    std::wstring err;
    if (!VolumeConfig::FromKV(req.args, c, err)) return Message::Err(err);
    std::wstring from = req.Get(L"from", std::wstring(1, c.letter));
    const wchar_t old = from.empty() ? c.letter : (wchar_t)towupper(from[0]);
    LockedVolume lv = Lock(std::wstring(1, old));
    if (!lv.v) return Message::Err(TrF(L"Kein RAM-Laufwerk %c:.", L"No RAM drive %c:.", old));
    Volume& v = *lv.v;
    if (!ValidateConfig(c, old, err)) return Message::Err(err);
    if (!CheckPrivileged(c, &v.cfg, clientAdmin, err)) return NeedAdmin(err);
    if (old != c.letter && v.fs)
        return Message::Err(TrF(L"Der Buchstabe von %c: lässt sich nur im ausgehängten Zustand ändern.",
                                L"The letter of %c: can only be changed while the drive is unmounted.", old));
    TargetClaim claim{ *this, v };
    if (WritesImage(c) && !ClaimTarget(v, c.image, err)) return Message::Err(err);

    if (old != c.letter) {
        std::lock_guard<std::mutex> g(mu_);
        if (vols_.count(c.letter))
            return Message::Err(TrF(L"Für %c: gibt es bereits ein RAM-Laufwerk.", L"A RAM drive for %c: already exists.", c.letter));
        struct Entry {   // neuer Buchstabe, bis alles gespeichert ist
            decltype(vols_)& m;
            wchar_t l;
            bool keep = false;
            ~Entry() { if (!keep) m.erase(l); }
        } entry{ vols_, c.letter };
        vols_[c.letter] = lv.v;
        const wchar_t ok[2] = { old, 0 }, nk[2] = { c.letter, 0 };
        auto ch = ConfigChanges(c);
        std::wstring lost = ini_->Get(kSaveLost, ok, L"");
        if (!lost.empty()) {
            ch.push_back({ kSaveLost, nk, lost, false });
            ch.push_back({ kSaveLost, ok, L"", true });
        }
        ch.push_back({ SectionName(old), L"", L"", true });
        ch.push_back({ SharesSection(old), L"", L"", true });   // Freigaben gehoeren zum alten Buchstaben
        if (!ini_->Apply(ch)) return Message::Err(ConfigError(GetLastError()));
        entry.keep = true;
        vols_.erase(old);
        std::lock_guard<std::mutex> gs(v.state);
        std::swap(v.cfg, c);
    } else {
        // Was fehlschlagen kann, zuerst; der Rest wird danach sofort wirksam
        std::wstring label = c.label;
        const unsigned long long oldSize = v.cfg.size;
        const bool resized = v.fs && c.size != oldSize;
        if (resized && !v.fs->Resize(c.size, err)) return Message::Err(err);
        if (!WriteVolumeConfig(c, err)) {
            std::wstring e2;
            if (resized) v.fs->Resize(oldSize, e2);
            return Message::Err(err);
        }
        if (v.fs) {
            v.fs->SetLabel(std::move(label));
            if (c.compress != v.cfg.compress) v.fs->SetCompression(c.compress);
        }
        const bool exclusion = v.fs && c.avExclude != v.cfg.avExclude;
        {
            std::lock_guard<std::mutex> gs(v.state);
            std::swap(v.cfg, c);
        }
        if (exclusion) SetExclusion(v, v.cfg.avExclude);
    }
    // Uebrige Optionen werden beim nächsten Einhängen wirksam.
    claim.Commit(WritesImage(v.cfg));
    if (!v.fs) v.SetWarn(WarnMount, L"");   // gilt fuer die alten Einstellungen
    if (!v.cfg.autoSaveMin || v.cfg.image != c.image) v.SetWarn(WarnSave, L"");   // c: jetzt die alten
    if (!WritesImage(v.cfg)) ClearSaveLost(v);
    if (old != v.cfg.letter) Log(L"Laufwerk %c: hat jetzt den Buchstaben %c:.", L"Drive %c: now has the letter %c:.", old, v.cfg.letter);
    Log(L"Laufwerk %c: Einstellungen geändert.", L"Drive %c: settings changed.", v.cfg.letter);
    return Message::Ok();
}

Message Host::CmdDelete(const Message& req)
{
    std::wstring l = req.Get(L"letter");
    if (l.empty()) return Message::Err(Tr(L"Laufwerksbuchstabe fehlt.", L"Drive letter missing."));
    LockedVolume lv = Lock(l);
    if (!lv.v) return NoDrive();
    Volume& v = *lv.v;
    std::wstring err;
    Unmount u = DismountVolume(v, ToBool(req.Get(L"force", L"0")), ToBool(req.Get(L"discard", L"0")), err);
    if (u.kind != Unmount::Ok) return UnmountErr(u, err);
    {
        std::lock_guard<std::mutex> g2(mu_);
        const wchar_t key[2] = { v.cfg.letter, 0 };
        if (!ini_->Apply({ { SectionName(v.cfg.letter), L"", L"", true },
                           { SharesSection(v.cfg.letter), L"", L"", true },   // Freigaben des Laufwerks nicht mehr wiederherstellen
                           { kSaveLost, key, L"", true } }))
            return Message::Err(ConfigError(GetLastError()));
        vols_.erase(v.cfg.letter);
    }
    Log(L"Laufwerk %c: entfernt.", L"Drive %c: removed.", v.cfg.letter);
    Message m = Message::Ok();
    if (!err.empty()) m.args[L"warning"] = err;
    return m;
}

Message Host::CmdMount(const Message& req)
{
    LockedVolume lv = Lock(req.Get(L"letter"));
    if (!lv.v) return NoDrive();
    std::wstring err;
    if (!MountVolume(*lv.v, err)) return Message::Err(err);
    Message m = Message::Ok();
    std::wstring warn = lv.v->Warnings();
    if (!warn.empty()) m.args[L"warning"] = warn;
    return m;
}

Message Host::CmdDismount(const Message& req)
{
    LockedVolume lv = Lock(req.Get(L"letter"));
    if (!lv.v) return NoDrive();
    std::wstring err;
    Unmount u = DismountVolume(*lv.v, ToBool(req.Get(L"force", L"0")), ToBool(req.Get(L"discard", L"0")), err);
    if (u.kind != Unmount::Ok) return UnmountErr(u, err);
    Message m = Message::Ok();
    if (!err.empty()) m.args[L"warning"] = err;
    return m;
}

// Portable Instanz beenden. Die Laufwerke werden schon hier ausgehaengt, solange noch jemand auf einen Fehler
// reagieren kann: Laesst sich ein Image nicht speichern, laeuft die Instanz mit diesem Laufwerk weiter. Laufwerke, die
// beim Aushaengen nichts speichern, kommen zuletzt - bis dahin ist also noch kein Inhalt verloren. discard nennt die
// Buchstaben, deren Inhalt verloren gehen darf (1 = alle); der Fehler nennt den Buchstaben, um den es geht.
Message Host::CmdQuit(const Message& req)
{
    if (serviceMode_) return Message::Err(Tr(L"Der Dienst wird über die Dienstverwaltung beendet.",
                                             L"The service is stopped via the Windows service manager."));
    const std::wstring discard = req.Get(L"discard");
    std::vector<std::wstring> letters;
    {
        std::lock_guard<std::mutex> g(mu_);
        for (bool saving : { true, false })
            for (auto& [l, v] : vols_) {
                std::lock_guard<std::mutex> gs(v->state);
                if ((v->cfg.saveImage && !v->cfg.image.empty()) == saving) letters.push_back(std::wstring(1, l));
            }
    }
    std::wstring done;
    for (auto& l : letters) {
        LockedVolume lv = Lock(l);
        if (!lv.v || !lv.v->fs) continue;
        std::wstring err;
        Unmount u = DismountVolume(*lv.v, true, false, err);
        if (u.kind == Unmount::SaveFailed && (discard == L"1" || discard.find(l) != std::wstring::npos)) u = DismountVolume(*lv.v, true, true, err);
        if (u.kind != Unmount::Ok) {
            err = TrF(L"Laufwerk %c: %s RamDiskBox läuft weiter, das Laufwerk bleibt eingehängt.",
                      L"Drive %c: %s RamDiskBox keeps running and the drive stays mounted.", l[0], err.c_str());
            if (!done.empty()) err += TrF(L" Bereits gespeichert und ausgehängt: %s.", L" Already saved and dismounted: %s.", done.c_str());
            Message m = UnmountErr(u, err);
            m.args[L"letter"] = l;
            return m;
        }
        done += (done.empty() ? L"" : L", ") + l + L":";
    }
    SetEvent(stopEvent_);
    return Message::Ok();
}

Message Host::CmdResize(const Message& req)
{
    unsigned long long size = 0;
    if (!ParseCount(req.Get(L"size"), kMaxVolumeSize, size))
        return Message::Err(Tr(L"Ungültige Größe (16 MB bis 1024 TB).", L"Invalid size (16 MB to 1024 TB)."));
    LockedVolume lv = Lock(req.Get(L"letter"));
    if (!lv.v) return NoDrive();
    Volume& v = *lv.v;
    std::wstring err;
    if (size < kMinVolumeSize) return Message::Err(Tr(L"Die Mindestgröße ist 16 MB.", L"The minimum size is 16 MB."));
    if (v.fs && !v.fs->Resize(size, err)) return Message::Err(err);
    VolumeConfig c = v.cfg;
    c.size = size;
    if (!WriteVolumeConfig(c, err)) {
        std::wstring e2;
        if (v.fs) v.fs->Resize(v.cfg.size, e2);
        return Message::Err(err);
    }
    {
        std::lock_guard<std::mutex> gs(v.state);
        v.cfg.size = size;
    }
    Log(L"Laufwerk %c: Größe auf %s geändert.", L"Drive %c: size changed to %s.", v.cfg.letter, LogSize(size).c_str());
    return Message::Ok();
}

Message Host::CmdSave(const Message& req, bool clientAdmin)
{
    LockedVolume lv = Lock(req.Get(L"letter"));
    if (!lv.v) return NoDrive();
    Volume& v = *lv.v;
    std::wstring path = Trim(req.Get(L"path")), err;
    VolumeConfig c = v.cfg;
    if (!path.empty()) {
        c.image = path;
        if (!ValidateConfig(c, c.letter, err)) return Message::Err(err);
        if (!CheckPrivileged(c, &v.cfg, clientAdmin, err)) return NeedAdmin(err);
    }
    TargetClaim claim{ *this, v };
    if (!c.image.empty() && !ClaimTarget(v, c.image, err)) return Message::Err(err);
    if (!SaveVolume(v, c.image, err)) return Message::Err(err);
    if (!path.empty() && ToBool(req.Get(L"bind", L"1"), true)) {
        if (!WriteVolumeConfig(c, err)) return Message::Err(err);   // gespeichert, aber die Zuordnung bleibt wie bisher
        {
            std::lock_guard<std::mutex> gs(v.state);
            v.cfg.image = path;
            v.warn[WarnSave].clear();
        }
        claim.Commit(WritesImage(c));
        ClearSaveLost(v);
    }
    return Message::Ok();
}

Message Host::CmdSettings(const Message& req, bool clientAdmin)
{
    auto it = req.args.find(L"allowuser");
    if (it != req.args.end()) {
        if (serviceMode_ && !clientAdmin) return Message::Err(Tr(L"Diese Einstellung erfordert Administratorrechte.",
                                                                 L"This setting requires administrator rights."));
        bool allow = ToBool(it->second, true);
        if (!ini_->Set(L"Service", L"AllowUser", allow ? L"1" : L"0")) return Message::Err(ConfigError(GetLastError()));
        allowUser_ = allow;
        Log(L"Einstellung: Benutzer dürfen steuern = %s", L"Setting: users may control = %s",
            allowUser_ ? LT(L"ja", L"yes") : LT(L"nein", L"no"));
    }
    Message m = Message::Ok();
    m.args[L"allowuser"] = allowUser_ ? L"1" : L"0";
    return m;
}

// ----------------------------------------------------------------------- Pipe

std::wstring Host::PipeSddl()
{
    if (serviceMode_) {
        std::wstring s = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
        if (allowUser_) s += L"(A;;GRGW;;;IU)";
        return s;
    }
    // portabel: der startende Benutzer
    std::wstring s = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
    HANDLE tok;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        BYTE buf[256];
        DWORD len = 0;
        if (GetTokenInformation(tok, TokenUser, buf, sizeof buf, &len)) {
            LPWSTR sid = nullptr;
            if (ConvertSidToStringSidW(((TOKEN_USER*)buf)->User.Sid, &sid)) {
                s += L"(A;;GA;;;" + std::wstring(sid) + L")";
                LocalFree(sid);
            }
        }
        CloseHandle(tok);
    }
    return s;
}

static bool ClientIsAdmin(HANDLE pipe)
{
    if (!ImpersonateNamedPipeClient(pipe)) return false;
    bool admin = false;
    HANDLE tok;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &tok)) {
        BYTE sid[SECURITY_MAX_SID_SIZE];
        DWORD sz = sizeof sid;
        BOOL member = FALSE;
        if (CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sid, &sz) && CheckTokenMembership(tok, sid, &member) && member)
            admin = true;
        sz = sizeof sid;
        member = FALSE;
        if (!admin && CreateWellKnownSid(WinLocalSystemSid, nullptr, sid, &sz) && CheckTokenMembership(tok, sid, &member) && member)
            admin = true;
        CloseHandle(tok);
    }
    RevertToSelf();
    return admin;
}

// Eine Anfrage beantworten. Alle Zugriffe auf die Pipe laufen ueber PipeIo (ueberlappt, mit Frist) und sind beim
// Verlassen abgeschlossen; Beenden bricht wartendes Lesen sofort ab, eine Antwort darf noch kurz hinaus.
void Host::ClientThread(HANDLE pipe)
{
    try {
        PipeIo io(pipe, stopEvent_);
        std::wstring text;
        if (io.ReadMessage(text, 30000, 0) && !text.empty()) {
            Message req = Message::Parse(text);
            // Antworten in der Sprache des Aufrufers; der Zeitgeber übernimmt die zuletzt verwendete.
            Lang l;
            if (ParseLang(req.Get(L"lang"), l)) {
                SetThreadLanguage(l);
                clientLang_ = (int)l;
            }
            Message resp;
            try {
                resp = Handle(req, ClientIsAdmin(pipe));
            } catch (const std::exception&) {
                resp = Message::Err(Tr(L"Interner Fehler im Dienst.", L"Internal error in the service."));
            }
            if (req.cmd == L"SETTINGS") UpdatePipeSecurity(pipe);
            std::wstring out = resp.Serialize();
            if (out.size() * sizeof(wchar_t) > kPipeMaxMessage) out = Message::Err(Tr(L"Antwort zu groß.", L"Response too large.")).Serialize();
            // Warten, bis der Aufrufer die Antwort abgeholt hat und schliesst (statt FlushFileBuffers, das endlos
            // blockieren kann)
            if (io.WriteMessage(out, 10000, 2000)) io.WaitClosed(10000, 2000);
        }
    } catch (const std::exception&) {}   // kein Speicher: Verbindung schliessen, der Aufrufer meldet den Abbruch
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
}

// Die Rechte gehoeren der Pipe, nicht der einzelnen Instanz: Weitere Instanzen uebernehmen die der ersten, was sie
// selbst mitbringen, zaehlt nicht. Eine geaenderte Einstellung deshalb ueber eine bestehende Instanz eintragen; sie
// gilt dann ab der naechsten Verbindung.
void Host::UpdatePipeSecurity(HANDLE pipe)
{
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(PipeSddl().c_str(), SDDL_REVISION_1, &sd, nullptr) ||
        !SetKernelObjectSecurity(pipe, DACL_SECURITY_INFORMATION, sd))
        Log(L"Zugriffsrechte der Pipe nicht geändert: %s", L"Access rights of the pipe not changed: %s", Win32Message(GetLastError()).c_str());
    if (sd) LocalFree(sd);
}

HANDLE Host::CreatePipeInstance()
{
    std::wstring sddl = PipeSddl();
    PSECURITY_DESCRIPTOR sd = nullptr;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {   // nie mit Standardrechten
        SECURITY_ATTRIBUTES sa{ sizeof sa, sd, FALSE };
        pipe = CreateNamedPipeW(PipeName(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | WRITE_DAC,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            PIPE_UNLIMITED_INSTANCES, kPipeBuffer, kPipeBuffer, 0, &sa);
    }
    DWORD e = GetLastError();
    if (sd) LocalFree(sd);
    if (pipe == INVALID_HANDLE_VALUE)
        Log(L"Pipe konnte nicht angelegt werden: %s", L"Could not create the pipe: %s", Win32Message(e).c_str());
    return pipe;
}

void Host::PipeLoop(HANDLE pipe)
{
    struct Worker {
        std::thread t;
        std::atomic<bool> done{ false };
    };
    std::list<Worker> workers;
    auto reap = [&](bool all) {
        for (auto it = workers.begin(); it != workers.end();) {
            if (!all && !it->done) { ++it; continue; }
            if (it->t.joinable()) it->t.join();
            it = workers.erase(it);
        }
    };
    // Es bleibt immer mindestens eine Instanz bestehen, sonst hielten andere RamDiskBox fuer beendet: Eine Verbindung
    // bekommt erst dann ihren Thread, wenn die naechste Instanz steht. Geht das nicht (kein Speicher), wird sie
    // getrennt - die Anfrage scheitert, die Laufwerke bleiben.
    while (WaitForSingleObject(stopEvent_, 0) != WAIT_OBJECT_0) {
        HANDLE next = INVALID_HANDLE_VALUE;
        bool given = false;   // pipe gehoert jetzt dem Thread
        try {
            reap(false);
            if (pipe == INVALID_HANDLE_VALUE) pipe = CreatePipeInstance();
            const bool connected = pipe != INVALID_HANDLE_VALUE && PipeIo(pipe, stopEvent_).WaitConnect();
            if (connected && WaitForSingleObject(stopEvent_, 0) != WAIT_OBJECT_0) next = CreatePipeInstance();
            if (next != INVALID_HANDLE_VALUE) {
                workers.emplace_back();
                Worker& w = workers.back();
                try {
                    w.t = std::thread([this, pipe, &w] { ClientThread(pipe); w.done = true; });
                    given = true;
                } catch (const std::exception&) { workers.pop_back(); }   // kein Thread moeglich
            }
        } catch (const std::exception&) {}
        if (given) { pipe = next; continue; }
        if (next != INVALID_HANDLE_VALUE) CloseHandle(next);
        if (pipe != INVALID_HANDLE_VALUE) DisconnectNamedPipe(pipe);   // auch, wenn der Client sofort wieder weg war
        if (WaitForSingleObject(stopEvent_, pipe != INVALID_HANDLE_VALUE ? 20 : 1000) == WAIT_OBJECT_0) break;
    }
    if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
    reap(true);
}

// ----------------------------------------------------------------------- Zeitgeber

void Host::TimerLoop()
{
    unsigned long long lastR = gc_.bytesRead.load(), lastW = gc_.bytesWritten.load();
    unsigned long long lastTick = GetTickCount64();
    unsigned tickCount = 0;
    while (WaitForSingleObject(stopEvent_, 1000) == WAIT_TIMEOUT) try {
        // Hintergrundmeldungen (z. B. automatisches Speichern) in der Sprache des letzten Clients
        SetThreadLanguage((Lang)clientLang_.load());
        unsigned long long now = GetTickCount64();
        unsigned long long r = gc_.bytesRead.load(), w = gc_.bytesWritten.load();
        unsigned long long dt = now - lastTick;
        if (dt > 0) {
            std::lock_guard<std::mutex> g(statMu_);
            curRead_ = (r - lastR) * 1000 / dt;
            curWrite_ = (w - lastW) * 1000 / dt;
            if (curRead_ > peakRead_) peakRead_ = curRead_;
            if (curWrite_ > peakWrite_) peakWrite_ = curWrite_;
        }
        lastR = r; lastW = w; lastTick = now;

        // Automatisches Speichern
        std::vector<std::shared_ptr<Volume>> list;
        {
            std::lock_guard<std::mutex> g(mu_);
            for (auto& [l, v] : vols_) list.push_back(v);
        }
        for (auto& v : list) {
            // Erst die Sperre, dann lesen (fs/cfg werden nur unter 'op' geändert)
            std::unique_lock<std::mutex> g(v->op, std::try_to_lock);
            if (!g.owns_lock() || Get(v->cfg.letter) != v) continue;   // beschaeftigt bzw. inzwischen entfernt
            // Defender-Ausnahme erneut versuchen (z. B. war Defender beim Hochfahren noch nicht bereit)
            if (v->fs && v->cfg.avExclude && !v->avActive && v->avRetryTick && now >= v->avRetryTick) SetExclusion(*v, true);
            if (!v->fs || !v->cfg.autoSaveMin || v->cfg.image.empty()) continue;
            // Nicht mit now rechnen: Waehrend das Laufwerk davor gespeichert wurde, kann dieses schon gespeichert worden sein
            if (GetTickCount64() - v->lastSaveTick < (unsigned long long)v->cfg.autoSaveMin * 60000ull) continue;
            std::wstring err;
            if (!SaveVolume(*v, v->cfg.image, err)) {
                v->SetWarn(WarnSave, Tr(L"Automatisches Speichern fehlgeschlagen: ", L"Automatic save failed: ") + err);
                v->lastSaveTick = GetTickCount64();  // nicht jede Sekunde neu versuchen
            }
        }
        RetryStaleExclusions();
        SyncShares();
        if (++tickCount % 60 == 0) PersistStats();
    } catch (const std::exception&) {}   // z. B. kein Speicher: beim naechsten Takt weiter
}

} // namespace rdb
