#pragma once
#include <winfsp/winfsp.h>
#include "../common/common.h"
#include "ramfs.h"
#include "shares.h"
#include <mutex>
#include <memory>
#include <map>
#include <atomic>
#include <thread>

namespace rdb {

// Protokoll-Datei: printf-Format je Sprache; es gilt die Sprache des Dienstes (ProcessLanguage),
// nicht die der Anfrage.
void Log(const wchar_t* de, const wchar_t* en, ...);
std::wstring NtMessage(NTSTATUS st);
// defender.cpp; permanent = ein neuer Versuch hilft nicht (keine Rechte, Defender nicht vorhanden)
bool DefenderExclusion(bool add, const std::wstring& path, std::wstring& err, bool* permanent = nullptr);
bool DefenderHasExclusion(const std::wstring& path, bool& has, bool& hidden, std::wstring& err, bool* permanent = nullptr);

// Warnungen eines Laufwerks nach Ursache: Ist eine erledigt, bleiben die anderen stehen.
enum WarnKind {
    WarnMount,       // Einhaengen fehlgeschlagen, beschaedigtes Image beiseitegelegt
    WarnSource,      // Quellordner
    WarnSaveLost,    // beim letzten Beenden nicht gespeichert (steht in der INI, bis ein Speichern gelingt)
    WarnSave,        // Image nicht gespeichert (bis es gelingt oder der Inhalt ausdruecklich verworfen wird)
    WarnDefender,
    WarnKinds
};

// Image-Datei, in die ein Laufwerk schreibt: voller Pfad und (Verknuepfungen, SUBST, 8.3-Namen) aufgeloester Pfad
struct ImageTarget {
    std::wstring full, real;
    bool Same(const ImageTarget& o) const { return !full.empty() && !o.full.empty() && (full == o.full || real == o.real); }
};

// Sperren: 'op' serialisiert Einhaengen/Speichern/Aushaengen/Aendern. Wer cfg, fs, Warnungen
// oder lastSave SCHREIBT, haelt zusaetzlich 'state'; LIST liest nur unter 'state'.
struct Volume {
    VolumeConfig cfg;
    std::shared_ptr<RamFs> fs;
    std::mutex op;
    std::mutex state;
    unsigned long long lastSaveTick = 0;
    std::wstring warn[WarnKinds];  // Warnungen/Fehlermeldungen
    std::wstring lastSave;         // Zeitpunkt der letzten Sicherung (Timestamp(); Clients zeigen ihn mit DisplayTime)
    std::atomic<bool> saving{ false };
    std::atomic<bool> pending{ false };    // wird gerade angelegt (haelt den Buchstaben besetzt, LIST zeigt es noch nicht)
    // Vom Laufwerk beschriebene Image-Datei und Ziel eines laufenden Auftrags (unter Host::mu_)
    ImageTarget target, claim;
    std::atomic<bool> avActive{ false };   // Defender-Ausnahme gesetzt (geschrieben unter op)
    bool avOwned = false;          // ... und von RamDiskBox selbst eingetragen (nur dann wieder entfernen)
    unsigned long long avRetryTick = 0;  // naechster Versuch, falls das Setzen fehlschlug (0 = keiner)
    unsigned avRetries = 0;
    // Netzwerkfreigaben: nach einem Start des Server-Dienstes erst die gemerkten wiederherstellen, dann
    // die vorhandenen wieder merken (SyncShares)
    std::atomic<bool> sharesPending{ true };
    unsigned shareRetries = 0;     // (unter op)
    bool shareWarned = false;      // (unter op) Merken fehlgeschlagen, schon gemeldet
    std::vector<std::wstring> sharesLive;   // zuletzt wirklich vorgefundene Freigaben (unter state)

    void SetWarn(WarnKind k, const std::wstring& e) { std::lock_guard<std::mutex> g(state); warn[k] = e; }
    std::wstring JoinedWarnings() const   // unter state
    {
        std::wstring s;
        for (auto& w : warn) if (!w.empty()) s += (s.empty() ? L"" : L" · ") + w;
        return s;
    }
    std::wstring Warnings() { std::lock_guard<std::mutex> g(state); return JoinedWarnings(); }
};

// Ein ueber den Buchstaben geholtes und gesperrtes Laufwerk (v = nullptr: gibt es nicht bzw. nicht mehr)
struct LockedVolume {
    std::shared_ptr<Volume> v;
    std::unique_lock<std::mutex> op;       // wird vor v freigegeben
};

// Warum ein Laufwerk nicht ausgehaengt wurde
struct Unmount {
    enum Kind { Ok, OpenHandles, SaveFailed } kind = Ok;
    unsigned long long open = 0;
};

class Host {
public:
    bool Start(bool serviceMode, std::wstring& err);
    void Stop();                   // sichert und haengt alles aus
    HANDLE StopEvent() const { return stopEvent_; }
    bool ServiceMode() const { return serviceMode_; }

private:
    Message Handle(const Message& req, bool clientAdmin);
    Message CmdList();
    Message CmdCreate(const Message& req, bool clientAdmin);
    Message CmdUpdate(const Message& req, bool clientAdmin);
    Message CmdDelete(const Message& req);
    Message CmdMount(const Message& req);
    Message CmdDismount(const Message& req);
    Message CmdQuit(const Message& req);
    Message CmdResize(const Message& req);
    Message CmdSave(const Message& req, bool clientAdmin);
    bool CheckPrivileged(const VolumeConfig& c, const VolumeConfig* old, bool admin, std::wstring& err);
    Message CmdSettings(const Message& req, bool clientAdmin);

    bool MountVolume(Volume& v, std::wstring& err);
    // force: auch mit geoeffneten Dateien. Laesst sich das Image nicht speichern, bleibt das Laufwerk trotzdem
    // eingehaengt; nur discard (ausdruecklich verwerfen) ueberspringt das Speichern. Bei Erfolg kann err einen
    // Hinweis enthalten.
    Unmount DismountVolume(Volume& v, bool force, bool discard, std::wstring& err);
    bool SaveVolume(Volume& v, const std::wstring& path, std::wstring& err);
    void SetExclusion(Volume& v, bool on);
    void RetryStaleExclusions();
    void SyncShares();
    bool RestoreShares(Volume& v, const std::vector<ShareDef>& live);
    void CaptureShares(Volume& v, const std::vector<ShareDef>& live);
    std::shared_ptr<Volume> Get(wchar_t letter);
    LockedVolume Lock(const std::wstring& letter);
    // Zieldatei fuer v vormerken; schlaegt fehl, wenn ein anderes Laufwerk sie beschreibt. TargetClaim gibt frei.
    bool ClaimTarget(Volume& v, const std::wstring& path, std::wstring& err);
    struct TargetClaim {
        Host& h;
        Volume& v;
        ~TargetClaim() { std::lock_guard<std::mutex> g(h.mu_); v.claim = {}; }
        void Commit(bool writes) { std::lock_guard<std::mutex> g(h.mu_); v.target = writes ? std::move(v.claim) : ImageTarget{}; }
    };
    bool ValidateConfig(const VolumeConfig& c, wchar_t ignoreLetter, std::wstring& err);
    void LoadConfig();
    bool WriteVolumeConfig(const VolumeConfig& c, std::wstring& err);
    void ClearSaveLost(Volume& v);
    void PersistStats();

    void PipeLoop(HANDLE pipe);
    HANDLE CreatePipeInstance();
    void UpdatePipeSecurity(HANDLE pipe);
    void ClientThread(HANDLE pipe);
    void TimerLoop();
    std::wstring PipeSddl();

    bool serviceMode_ = false;
    std::mutex mu_;
    std::map<wchar_t, std::shared_ptr<Volume>> vols_;
    GlobalCounters gc_;
    std::unique_ptr<Ini> ini_;
    HANDLE stopEvent_ = nullptr;
    std::thread pipeThread_, timerThread_;
    std::atomic<bool> allowUser_{ true };
    std::atomic<bool> stopping_{ false };
    std::atomic<int> clientLang_{ 0 };   // Sprache der letzten Anfrage (Lang), fuer Meldungen des Zeitgebers
    HANDLE instanceMutex_ = nullptr;     // besteht, solange diese Instanz laeuft (nur eine je PipeName)
    bool statsWarned_ = false;           // (unter statMu_)
    std::vector<wchar_t> staleExcl_;     // eigene Defender-Ausnahmen, deren Entfernen fehlschlug (unter mu_)
    unsigned long long staleRetryTick_ = 0;
    // Netzwerkfreigaben (nur Zeitgeber-Thread)
    unsigned long sharePid_ = 0;            // Prozess des Server-Dienstes beim letzten Blick (0 = lief nicht)
    unsigned long long shareTick_ = 0, shareReadyTick_ = 0;
    bool shareEnumWarned_ = false;

    // Statistik
    std::mutex statMu_;
    unsigned long long lifeRead_ = 0, lifeWritten_ = 0;     // gespeicherte Basis
    unsigned long long offRead_ = 0, offWritten_ = 0;       // Zaehlerstand beim letzten Zuruecksetzen
    unsigned long long peakRead_ = 0, peakWrite_ = 0;       // Bytes/s
    unsigned long long curRead_ = 0, curWrite_ = 0;         // aktuelle Bytes/s
    unsigned long long startTick_ = 0;
};

} // namespace rdb
