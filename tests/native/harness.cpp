#include "fakewin.h"
#include "common/version.h"

using namespace rdb;

namespace t {

std::vector<Test>& All() { static std::vector<Test> v; return v; }
static std::atomic<int> g_fail{ 0 };
static std::mutex g_out;
int Failures() { return g_fail.load(); }
static std::atomic<unsigned long long> g_deadline{ 0 };   // 0 = kein Test laeuft
static std::string g_running;
void Limit(int seconds) { g_deadline = GetTickCount64() + seconds * 1000ull; }

std::string U8(const std::wstring& s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), u.data(), n, nullptr, nullptr);
    return u;
}
void Fail(const char* file, int line, const std::string& what)
{
    const char* b = strrchr(file, '\\');
    std::lock_guard<std::mutex> g(g_out);
    if (g_fail++ < 12) printf("      Fehler %s:%d  %s\n", b ? b + 1 : file, line, what.c_str());
}
void Note(const char* fmt, ...)
{
    std::lock_guard<std::mutex> g(g_out);
    va_list ap;
    va_start(ap, fmt);
    printf("      ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

// ---------------------------------------------------------------- Dateien

static std::wstring g_work;
std::wstring Work() { return g_work; }

static void Clear(const std::wstring& dir)   // folgt keinen Verknuepfungen
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        std::wstring p = dir + L"\\" + n;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) Clear(p);
            RemoveDirectoryW(p.c_str());
        } else {
            SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(p.c_str());
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

std::vector<std::wstring> Files(const std::wstring& dir)
{
    std::vector<std::wstring> r;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return r;
    do if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) r.push_back(fd.cFileName); while (FindNextFileW(h, &fd));
    FindClose(h);
    return r;
}
bool ExistsFile(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool WriteBytes(const std::wstring& p, const std::vector<BYTE>& d)
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"wb") || !f) return false;
    bool ok = d.empty() || fwrite(d.data(), 1, d.size(), f) == d.size();
    fclose(f);
    return ok;
}
std::vector<BYTE> ReadBytes(const std::wstring& p)
{
    std::vector<BYTE> d;
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"rb") || !f) return d;
    BYTE b[65536];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + n);
    fclose(f);
    return d;
}
void ResetConfig()
{
    for (auto f : { L"RamDiskBox.ini", L"RamDiskBox.log", L"RamDiskBox.log.1", kGuiConfigFile }) DeleteFileW(ServicePath(f).c_str());
}
std::wstring LogText()
{
    auto d = ReadBytes(ServicePath(kLogFile));
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char*)d.data(), (int)d.size(), nullptr, 0);
    std::wstring s(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, (const char*)d.data(), (int)d.size(), s.data(), n);
    return s;
}

// ---------------------------------------------------------------- Testdaten

std::vector<BYTE> Fill(size_t n, BYTE b) { return std::vector<BYTE>(n, b); }
static unsigned Next(unsigned& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
std::vector<BYTE> TextLike(size_t n, unsigned seed)
{
    static const char* words[] = { "Laufwerk ", "Speicher ", "Block ", "Datei ", "Ordner ", "Windows ", "Test ", "Image ", "\r\n" };
    std::vector<BYTE> d;
    d.reserve(n + 16);
    unsigned s = seed * 2654435761u + 1;
    while (d.size() < n) {
        const char* w = words[Next(s) % 9];
        d.insert(d.end(), w, w + strlen(w));
    }
    d.resize(n);
    return d;
}
std::vector<BYTE> Random(size_t n, unsigned seed)
{
    std::vector<BYTE> d(n);
    unsigned s = seed * 2654435761u + 1;
    for (auto& b : d) b = (BYTE)(Next(s) >> 11);
    return d;
}

// ---------------------------------------------------------------- Dateisystem

FsPtr MakeFs(wchar_t letter, unsigned long long cap, int level, bool cache)
{
    VolumeOptions o;
    o.letter = letter;
    o.capacity = cap;
    o.compress = level;
    o.useCache = cache;
    FsPtr fs;
    NTSTATUS st = RamFs::Create(o, nullptr, fs);
    if (!NT_SUCCESS(st)) return nullptr;
    return fs;
}

Open::Open(RamFs& f, const wchar_t* path, bool create, UINT32 attrs) : fs(&f)
{
    std::wstring p = path;
    if (create) st = RamFs::CreateCb(f.fs_, p.data(), 0, FILE_GENERIC_READ | FILE_GENERIC_WRITE, attrs, nullptr, 0, (PVOID*)&full, &fi);
    else st = RamFs::Open(f.fs_, p.data(), 0, FILE_GENERIC_READ | FILE_GENERIC_WRITE, (PVOID*)&full, &fi);
    if (NT_SUCCESS(st)) ctx = CtxArg(full);
}
void Open::CloseNow(ULONG flags)
{
    if (!ctx) return;
    RamFs::Cleanup(fs->fs_, ctx, nullptr, flags);
    RamFs::Close(fs->fs_, ctx);
    ctx = nullptr;
}
void Open::DenyNow()
{
    if (!ctx) return;
    RamFs::Close(fs->fs_, ctx);
    ctx = nullptr;
}
Open::~Open() { CloseNow(); }
NTSTATUS Open::Write(UINT64 off, const std::vector<BYTE>& d)
{
    ULONG w = 0;
    NTSTATUS s = RamFs::Write(fs->fs_, ctx, (PVOID)d.data(), off, (ULONG)d.size(), FALSE, FALSE, &w, &fi);
    return NT_SUCCESS(s) && w != d.size() ? STATUS_UNSUCCESSFUL : s;
}
NTSTATUS Open::Read(UINT64 off, size_t n, std::vector<BYTE>& d)
{
    d.assign(n, 0xEE);
    ULONG r = 0;
    NTSTATUS s = RamFs::Read(fs->fs_, ctx, d.data(), off, (ULONG)n, &r);
    d.resize(NT_SUCCESS(s) ? r : 0);
    return s;
}

NTSTATUS PutFile(RamFs& fs, const wchar_t* path, const std::vector<BYTE>& d, size_t step)
{
    Open o(fs, path, true);
    if (!NT_SUCCESS(o.st)) return o.st;
    for (size_t p = 0; p < d.size(); p += step) {
        std::vector<BYTE> part(d.begin() + p, d.begin() + std::min(d.size(), p + step));
        NTSTATUS s = o.Write(p, part);
        if (!NT_SUCCESS(s)) return s;
    }
    o.CloseNow(FspCleanupSetAllocationSize | FspCleanupSetLastWriteTime);
    return STATUS_SUCCESS;
}
NTSTATUS GetFile(RamFs& fs, const wchar_t* path, std::vector<BYTE>& d, size_t step)
{
    d.clear();
    Open o(fs, path);
    if (!NT_SUCCESS(o.st)) return o.st;
    for (UINT64 p = 0; p < o.fi.FileSize; p += step) {
        std::vector<BYTE> part;
        NTSTATUS s = o.Read(p, step, part);
        if (!NT_SUCCESS(s)) return s;
        d.insert(d.end(), part.begin(), part.end());
    }
    return STATUS_SUCCESS;
}

bool CompressNow(RamFs& fs, int timeoutMs)
{
    {   // verzoegerte Eintraege aus Cleanup verwerfen, damit alles sofort faellig ist
        std::vector<rdb::Node*> drop;
        {
            std::lock_guard<std::mutex> g(fs.qMu_);
            for (auto& q : fs.queue_) { q.first->queued = false; drop.push_back(q.first); }
            fs.queue_.clear();
        }
        for (auto* n : drop) fs.Unref(n);
    }
    // Marke: ein zweiter Durchlauf ist erst dran, wenn der erste ganz fertig ist
    for (int pass = 0; pass < 2; pass++) {
        fs.EnqueueAll();
        unsigned long long end = GetTickCount64() + timeoutMs;
        for (;;) {
            { std::lock_guard<std::mutex> g(fs.qMu_); if (fs.queue_.empty()) break; }
            if (GetTickCount64() > end) return false;
            Sleep(1);
        }
    }
    // Der letzte Knoten kann noch in Arbeit sein: warten, bis der Bestand ruhig ist
    size_t last = CompressedChunks(fs);
    for (int same = 0; same < 5;) {
        Sleep(4);
        size_t n = CompressedChunks(fs);
        if (n == last) same++; else { same = 0; last = n; }
    }
    return true;
}
size_t CompressedChunks(RamFs& fs)
{
    size_t c = 0;
    Shared l(&fs.allLock_);
    for (rdb::Node* n = fs.allHead_; n; n = n->allNext) {
        Shared nl(&n->lock);
        for (auto& ch : n->chunks) if (ch.csize) c++;
    }
    return c;
}

// ---------------------------------------------------------------- Dienst

Message Msg(const wchar_t* cmd, std::initializer_list<std::pair<const wchar_t*, std::wstring>> kv)
{
    Message m;
    m.cmd = cmd;
    for (auto& [k, v] : kv) m.args[k] = v;
    return m;
}
HostRun::HostRun(bool service) : h(new Host) { ok = h->Start(service, err); }
HostRun::~HostRun() { Stop(); }
void HostRun::Stop() { if (h && ok) h->Stop(); ok = false; }
RamFs* HostRun::Fs(wchar_t l) { auto v = h->Get(l); return v && v->fs ? v->fs.get() : nullptr; }

KV HostRun::List(wchar_t l)
{
    Message m = Do(Msg(L"LIST"));
    for (auto& [name, kv] : m.sections) if (name == std::wstring(1, l)) return kv;
    return {};
}
bool HostRun::Create(wchar_t l, std::initializer_list<std::pair<const wchar_t*, std::wstring>> kv)
{
    Message m = Msg(L"CREATE", kv);
    m.args[L"letter"] = Letter(l);
    m.args.emplace(L"size", U64(64ull << 20));
    Message r = Do(m);
    if (!r.IsOk()) Note("CREATE %c: %s", (char)l, U8(r.Get(L"message")).c_str());
    return r.IsOk();
}
std::wstring Letter(wchar_t l) { return std::wstring(1, l); }

// ---------------------------------------------------------------- Instanz als eigener Prozess

bool RealPipe(const Message& req, Message& resp, std::wstring* err) { return PipeCall(req, resp, err, 60000); }

HostProc::HostProc(const std::vector<std::wstring>& drives, const wchar_t* kind)
{
    for (const wchar_t* f : { L"\\bereit", L"\\fertig", L"\\befehle" }) DeleteFileW((Work() + f).c_str());
    wchar_t exe[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    std::wstring c = std::wstring(L"\"") + exe + L"\" --hilfhost " + kind + L" \"" + Work() + L"\"";
    for (auto& d : drives) c += L" \"" + d + L"\"";
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return;
    CloseHandle(pi.hThread);
    proc = pi.hProcess;
    for (int i = 0; i < 400 && Running() && !ExistsFile(Work() + L"\\bereit"); i++) Sleep(50);
    if (!ExistsFile(Work() + L"\\bereit")) { Note("Instanz nicht gestartet"); TerminateProcess(proc, 1); }
}
HostProc::~HostProc()
{
    if (!proc) return;
    if (Running()) { TerminateProcess(proc, 1); WaitForSingleObject(proc, 5000); }
    CloseHandle(proc);
}
bool HostProc::Finished() { return ExistsFile(Work() + L"\\fertig"); }
std::vector<std::string> HostProc::Commands()
{
    auto d = ReadBytes(Work() + L"\\befehle");
    std::vector<std::string> r;
    std::string line;
    for (BYTE b : d) if (b == '\n') { r.push_back(line); line.clear(); } else line += (char)b;
    return r;
}
KV HostProc::List(wchar_t l)
{
    Message m;
    if (RealPipe(Msg(L"LIST"), m, nullptr)) for (auto& [name, kv] : m.sections) if (name == std::wstring(1, l)) return kv;
    return {};
}

static int OldHost(const std::wstring& work, const std::vector<std::wstring>& drives)
{
    auto make = [] {
        return CreateNamedPipeW(PipeName(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE,
                                PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, nullptr);
    };
    HANDLE pipe = make();
    WriteBytes(work + L"\\bereit", { 1 });
    auto wait = [](HANDLE h, OVERLAPPED& ov, BOOL started, DWORD& n) {
        const DWORD e = started ? 0 : GetLastError();
        return (!e || e == ERROR_IO_PENDING) && GetOverlappedResult(h, &ov, &n, TRUE);
    };
    for (bool quit = false; !quit;) {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD n = 0;
        const BOOL c = ConnectNamedPipe(pipe, &ov);
        if (!c && GetLastError() != ERROR_PIPE_CONNECTED) wait(pipe, ov, FALSE, n);
        HANDLE cur = pipe;
        pipe = make();
        wchar_t buf[8192];
        ResetEvent(ov.hEvent);
        if (wait(cur, ov, ReadFile(cur, buf, sizeof buf, nullptr, &ov), n) && n) {
            const Message q = Message::Parse(std::wstring(buf, n / 2));
            Message r = Message::Ok();
            std::vector<BYTE> log = ReadBytes(work + L"\\befehle");
            for (char c : U8(q.cmd) + " " + U8(q.Get(L"letter")) + "\n") log.push_back((BYTE)c);
            WriteBytes(work + L"\\befehle", log);
            if (q.cmd == L"PING" || q.cmd == L"LIST") r.args[L"mode"] = L"portable";
            if (q.cmd == L"LIST")
                for (auto& d : drives) {
                    VolumeConfig v;
                    v.letter = d[0];
                    v.image = d.substr(2);
                    KV kv = v.ToKV();
                    kv[L"state"] = d[1] == L'-' ? L"dismounted" : L"mounted";
                    r.sections.emplace_back(d.substr(0, 1), kv);
                }
            if (q.cmd == L"SAVE" && ExistsFile(work + L"\\gesperrt")) r = Message::Err(L"Image nicht gespeichert");
            quit = q.cmd == L"QUIT";
            const std::wstring out = r.Serialize();
            ResetEvent(ov.hEvent);
            wait(cur, ov, WriteFile(cur, out.data(), (DWORD)(out.size() * 2), nullptr, &ov), n);
            FlushFileBuffers(cur);
        }
        CloseHandle(cur);
        CloseHandle(ov.hEvent);
    }
    CloseHandle(pipe);   // ab hier nicht mehr erreichbar, gespeichert wird erst jetzt
    Sleep(1500);
    WriteBytes(work + L"\\fertig", { 1 });
    return 0;
}

// --hilfhost neu|alt <Arbeitsordner> <Laufwerke ...>
int HostProcMain(int argc, wchar_t** argv)
{
    if (argc < 4 || wcscmp(argv[1], L"--hilfhost") != 0) return -1;
    SetProcessLanguage(Lang::De);
    const std::wstring work = argv[3];
    const std::vector<std::wstring> drives(argv + 4, argv + argc);
    if (!wcscmp(argv[2], L"alt")) return OldHost(work, drives);
    HostRun h;
    if (!h.ok) return 90;
    for (auto& d : drives) {
        if (d.size() > 2 ? !h.Create(d[0], { { L"image", d.substr(2) } }) : !h.Create(d[0])) return 91;
        if (!NT_SUCCESS(PutFile(*h.Fs(d[0]), L"\\a.txt", Fill(1000, (BYTE)d[0])))) return 92;
    }
    WriteBytes(work + L"\\bereit", { 1 });
    WaitForSingleObject(h.h->StopEvent(), 120000);
    h.Stop();
    WriteBytes(work + L"\\fertig", { 1 });
    return 0;
}

} // namespace t

// ---------------------------------------------------------------- Hauptprogramm

static void AllOff()
{
    using namespace hook;
    for (Fault* f : { &block, &dctx, &writeFile, &readFile, &flushFile, &createFile, &moveFile, &iniWrite, &shareInfo }) f->Off();
    NewOff();
    newStorm = 0;
    createMatch.clear();
    readError = ERROR_CRC;
    createError = ERROR_SHARING_VIOLATION;
    readDelayMs = writeDelayMs = 0;
    shareFlags = 0;
    fw::Reset();
    fake::failMount = 0;
    fake::mountDelayMs = 0;
}

// RDB_TRACE=1: Aufrufliste jeder C++-Ausnahme ausser bad_alloc
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
static LONG CALLBACK Trace(EXCEPTION_POINTERS* x)
{
    if (x->ExceptionRecord->ExceptionCode != 0xE06D7363) return EXCEPTION_CONTINUE_SEARCH;
    static bool init = SymInitialize(GetCurrentProcess(), nullptr, TRUE);
    void* f[40];
    int n = RtlCaptureStackBackTrace(0, 40, f, nullptr);
    std::string out;
    for (int i = 0; i < n; i++) {
        alignas(SYMBOL_INFO) char b[sizeof(SYMBOL_INFO) + 512];
        auto* s = (SYMBOL_INFO*)b;
        s->SizeOfStruct = sizeof(SYMBOL_INFO);
        s->MaxNameLen = 500;
        if (!SymFromAddr(GetCurrentProcess(), (DWORD64)f[i], nullptr, s)) continue;
        IMAGEHLP_LINE64 l{ sizeof l };
        DWORD d;
        SymGetLineFromAddr64(GetCurrentProcess(), (DWORD64)f[i], &d, &l);
        out += std::string("        ") + s->Name + ":" + std::to_string(l.LineNumber) + "\n";
    }
    if (out.find("NewFails") == std::string::npos && out.find("operator new") == std::string::npos) printf("      Ausnahme:\n%s", out.c_str());
    return EXCEPTION_CONTINUE_SEARCH;
}

int wmain(int argc, wchar_t** argv)
{
    if (int h = fw::Helper(argc, argv); h >= 0) return h;   // Hilfsprozess eines Tests
    if (int h = t::HostProcMain(argc, argv); h >= 0) return h;
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetConsoleOutputCP(CP_UTF8);
    // Der Dienst legt INI, Protokoll und Images neben der EXE ab: nur im eigenen Testordner laufen.
    if (Lower(ExeDir()).find(L"\\build\\test-native\\") == std::wstring::npos) {
        printf("Abbruch: Das Testprogramm laeuft nur unterhalb von build\\test-native.\n");
        return 255;
    }
    SetEnvironmentVariableW(L"RDB_INSTANCE", (L"native" + std::to_wstring(GetCurrentProcessId())).c_str());
    SetProcessLanguage(Lang::De);
    if (GetEnvironmentVariableW(L"RDB_TRACE", nullptr, 0)) AddVectoredExceptionHandler(1, Trace);
    std::vector<std::string> pat;
    bool list = false;
    for (int i = 1; i < argc; i++) {
        if (std::wstring(argv[i]) == L"--list") list = true;
        else pat.push_back(t::U8(argv[i]));
    }
    auto tests = t::All();
    std::stable_sort(tests.begin(), tests.end(), [](auto& a, auto& b) { return strcmp(a.id, b.id) < 0; });
    int passed = 0, failed = 0;
    std::vector<std::string> bad;
    std::wstring root = ExeDir() + L"\\work";
    CreateDirectoryW(root.c_str(), nullptr);
    std::thread([] {   // haengt ein Test (Verklemmung), hier mit Meldung abbrechen
        for (;; Sleep(200)) {
            unsigned long long d = t::g_deadline;
            if (!d || GetTickCount64() < d) continue;
            printf("  FEHLER  %s (haengt, Abbruch nach Fristablauf)\n\nTests: abgebrochen\n", t::g_running.c_str());
            fw::DropDrives();
            TerminateProcess(GetCurrentProcess(), 252);
        }
    }).detach();
    for (auto& x : tests) {
        std::string full = std::string(x.id) + " " + x.name;
        bool use = pat.empty();
        for (auto& p : pat) if (full.rfind(p, 0) == 0 || full.find(p) != std::string::npos) use = true;
        if (!use) continue;
        if (list) { printf("%s\n", full.c_str()); continue; }
        t::g_work = root;
        t::Clear(L"\\\\?\\" + root);   // auch ueberlange Pfade
        if (!t::Files(root).empty()) { printf("Abbruch: %s laesst sich nicht leeren\n", t::U8(root).c_str()); return 253; }
        t::ResetConfig();
        AllOff();
        t::g_fail = 0;
        unsigned long long t0 = GetTickCount64();
        t::g_running = full;
        t::Limit(60);
        try { x.fn(); }
        catch (const std::exception& e) { t::Fail("", 0, std::string("Ausnahme: ") + e.what()); }
        t::g_deadline = 0;
        AllOff();
        if (t::g_fail == 0) { passed++; printf("  ok      %s (%llu ms)\n", full.c_str(), GetTickCount64() - t0); }
        else { failed++; bad.push_back(full); printf("  FEHLER  %s (%d Pruefungen)\n", full.c_str(), t::g_fail.load()); }
    }
    if (list) return 0;
    if (passed + failed == 0) { printf("\nTests: keiner passt zum Muster\n"); return 254; }
    t::Clear(L"\\\\?\\" + root);
    t::ResetConfig();
    printf("\nTests: %d bestanden, %d fehlgeschlagen\n", passed, failed);
    for (auto& b : bad) printf("  fehlgeschlagen: %s\n", b.c_str());
    return failed > 250 ? 250 : failed;
}
