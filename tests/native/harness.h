#pragma once
// Kleiner Testrahmen: TEST(Kennung, "Beschreibung") { ... CHECK(...); }
#include "svc/host.h"
#include "fakefsp.h"

namespace t {

struct Test { const char* id; const char* name; void (*fn)(); };
std::vector<Test>& All();
struct Reg { Reg(const char* id, const char* name, void (*fn)()) { All().push_back({ id, name, fn }); } };
void Fail(const char* file, int line, const std::string& what);
void Note(const char* fmt, ...);
int Failures();   // im laufenden Test
void Limit(int seconds);   // laengere Frist fuer den laufenden Test (sonst 60 s, danach Abbruch mit Exit 252)

#define T_CAT2(a, b) a##b
#define T_CAT(a, b) T_CAT2(a, b)
#define TEST(id, name) \
    static void T_CAT(tfn_, __LINE__)(); \
    static t::Reg T_CAT(treg_, __LINE__)(id, name, &T_CAT(tfn_, __LINE__)); \
    static void T_CAT(tfn_, __LINE__)()
#define CHECK(c) do { if (!(c)) t::Fail(__FILE__, __LINE__, #c); } while (0)
#define CHECKM(c, m) do { if (!(c)) t::Fail(__FILE__, __LINE__, std::string(#c) + " | " + (m)); } while (0)
#define REQUIRE(c) do { if (!(c)) { t::Fail(__FILE__, __LINE__, #c); return; } } while (0)
#define REQUIREM(c, m) do { if (!(c)) { t::Fail(__FILE__, __LINE__, std::string(#c) + " | " + (m)); return; } } while (0)

std::string U8(const std::wstring& s);

// ---------------------------------------------------------------- Dateien der Tests (nur im Arbeitsordner)
std::wstring Work();                              // leerer Ordner je Test, neben dem Testprogramm
std::vector<std::wstring> Files(const std::wstring& dir);
bool ExistsFile(const std::wstring& p);
bool WriteBytes(const std::wstring& p, const std::vector<BYTE>& d);
std::vector<BYTE> ReadBytes(const std::wstring& p);
void ResetConfig();                               // INI und Protokoll neben dem Testprogramm entfernen

// ---------------------------------------------------------------- Testdaten
std::vector<BYTE> Fill(size_t n, BYTE b);
std::vector<BYTE> TextLike(size_t n, unsigned seed);     // gut komprimierbar, je seed anders
std::vector<BYTE> Random(size_t n, unsigned seed);       // nicht komprimierbar

// ---------------------------------------------------------------- Dateisystem ohne Treiber
using FsPtr = std::unique_ptr<rdb::RamFs>;
// Ergebnis von LoadImage: frueher bool, jetzt ImageLoad (0 = Ok)
template <class T> bool Loaded(T r) { if constexpr (std::is_same_v<T, bool>) return r; else return (int)r == 0; }
FsPtr MakeFs(wchar_t letter, unsigned long long cap, int level, bool cache = false);
NTSTATUS PutFile(rdb::RamFs& fs, const wchar_t* path, const std::vector<BYTE>& d, size_t step = 65536);
NTSTATUS GetFile(rdb::RamFs& fs, const wchar_t* path, std::vector<BYTE>& d, size_t step = 1 << 20);
// Dateikontext, wie ihn die Rueckrufe erwarten: beide Werte des Treibers, bis 1.7.4 der Knoten selbst
inline void* CtxArg(FSP_FSCTL_TRANSACT_FULL_CONTEXT& f) { return f.UserContext2 ? (void*)&f : (void*)(UINT_PTR)f.UserContext; }
struct Open {   // offener Kontext (wie ein Handle)
    rdb::RamFs* fs = nullptr;
    FSP_FSCTL_TRANSACT_FULL_CONTEXT full{};
    void* ctx = nullptr;
    NTSTATUS st = STATUS_UNSUCCESSFUL;
    FSP_FSCTL_FILE_INFO fi{};
    Open(rdb::RamFs& f, const wchar_t* path, bool create = false, UINT32 attrs = 0);
    ~Open();
    Open(const Open&) = delete;
    Open& operator=(const Open&) = delete;
    void CloseNow(ULONG cleanupFlags = 0);
    void DenyNow();     // vom Treiber nach dem Open noch abgewiesen (Datei gesperrt): nur Close, kein Cleanup
    NTSTATUS Write(UINT64 off, const std::vector<BYTE>& d);
    NTSTATUS Read(UINT64 off, size_t n, std::vector<BYTE>& d);
    rdb::Node* Node() { return (rdb::Node*)(UINT_PTR)full.UserContext; }
};
// Alles jetzt komprimieren und warten, bis der Hintergrund-Thread fertig ist
bool CompressNow(rdb::RamFs& fs, int timeoutMs = 20000);
size_t CompressedChunks(rdb::RamFs& fs);

// ---------------------------------------------------------------- Dienst ohne Pipe
rdb::Message Msg(const wchar_t* cmd, std::initializer_list<std::pair<const wchar_t*, std::wstring>> kv = {});
struct HostRun {      // Host mit allen Threads; Destruktor beendet ihn
    std::unique_ptr<rdb::Host> h;
    bool ok = false;
    std::wstring err;
    explicit HostRun(bool service = false);
    ~HostRun();
    void Stop();
    rdb::Message Do(const rdb::Message& m, bool admin = true) { return h->Handle(m, admin); }
    rdb::RamFs* Fs(wchar_t l);
    rdb::KV List(wchar_t l);                       // Abschnitt aus LIST, leer = nicht vorhanden
    bool Create(wchar_t l, std::initializer_list<std::pair<const wchar_t*, std::wstring>> kv = {});   // 64 MB, eingehaengt
};
std::wstring Letter(wchar_t l);
std::wstring LogText();

// Portable Instanz dieser Testinstanz als eigener Prozess: kann sich wirklich beenden. Je Laufwerk "O=<Image>" oder
// "O=" (ohne Image), jedes mit der Datei \\a.txt (1000 Bytes). kind "alt" spielt eine Instanz bis 1.7.4 nach.
struct HostProc {
    HANDLE proc = nullptr;
    explicit HostProc(const std::vector<std::wstring>& drives, const wchar_t* kind = L"neu");
    ~HostProc();
    bool Running() const { return proc && WaitForSingleObject(proc, 0) == WAIT_TIMEOUT; }
    static bool Finished();                        // hat sich ordentlich beendet (nach dem Speichern)
    static std::vector<std::string> Commands();    // nur "alt": empfangene Befehle, z. B. "SAVE O"
    static rdb::KV List(wchar_t l);                // ueber die Pipe
};
int HostProcMain(int argc, wchar_t** argv);        // -1 = nicht gemeint
bool RealPipe(const rdb::Message& req, rdb::Message& resp, std::wstring* err);   // echter PipeCall, auch wo er ersetzt ist

} // namespace t
