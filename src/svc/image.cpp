// RamDiskBox - Image-Dateien (Inhalt eines Laufwerks sichern und wiederherstellen)
//
// Aufbau: FileHeader, danach eine Folge von Bloecken (BlockHeader + Daten, XPRESS-komprimiert
// oder roh, CRC32 ueber die Rohdaten), abgeschlossen durch einen Block mit rawLen 0.
// Der Blockstrom enthaelt Datensaetze in Vorordnung (Eltern vor Kindern).
#include "ramfs.h"
#include "../common/common.h"
#include <compressapi.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwctype>
#include <new>

namespace rdb {

namespace {

constexpr char kMagic[8] = { 'R', 'D', 'B', 'I', 'M', 'G', '0', '1' };
constexpr UINT32 kVersion = 1;
constexpr size_t kBlock = 4 * 1024 * 1024;
constexpr size_t kChunk = 64 * 1024;
constexpr UINT64 kAllocUnit = 4096;

enum : UINT8 { RecEnd = 0, RecDir = 1, RecFile = 2, RecStream = 3 };

#pragma pack(push, 1)
struct FileHeader {
    char magic[8];
    UINT32 version;
    UINT32 flags;          // Bit 0: komprimiert
    UINT64 capacity;
    UINT64 created;
    UINT32 labelLen;
    WCHAR label[32];
};
struct BlockHeader {
    UINT32 rawLen;
    UINT32 storedLen;
    UINT32 crc;
    UINT8 method;          // 0 = roh, 1 = XPRESS
};
#pragma pack(pop)

typedef ULONG(NTAPI* RtlComputeCrc32Fn)(ULONG, const BYTE*, INT);

ULONG Crc(const BYTE* p, size_t n)
{
    static RtlComputeCrc32Fn f = (RtlComputeCrc32Fn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlComputeCrc32");
    return f ? f(0, p, (INT)n) : 0;
}

UINT64 NowFt()
{
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    return ((UINT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

bool WriteAll(HANDLE h, const void* p, size_t n)
{
    const BYTE* b = (const BYTE*)p;
    while (n) {
        DWORD k = (DWORD)std::min<size_t>(n, 1u << 30), w = 0;
        if (!WriteFile(h, b, k, &w, nullptr)) return false;
        if (w != k) { SetLastError(ERROR_WRITE_FAULT); return false; }
        b += k; n -= k;
    }
    return true;
}

// Dateiende und Lesefehler unterscheiden: Nur eine zu kurze Datei ist beschaedigt, ein Lesefehler kann
// voruebergehend sein (Netzwerk getrennt, USB-Laufwerk abgezogen).
enum class ReadRes { Ok, Eof, Error };
ReadRes ReadAll(HANDLE h, void* p, size_t n)
{
    BYTE* b = (BYTE*)p;
    while (n) {
        DWORD k = (DWORD)std::min<size_t>(n, 1u << 30), r = 0;
        if (!ReadFile(h, b, k, &r, nullptr)) return GetLastError() == ERROR_HANDLE_EOF ? ReadRes::Eof : ReadRes::Error;
        if (!r) return ReadRes::Eof;
        b += r; n -= r;
    }
    return ReadRes::Ok;
}

bool AllZero(const BYTE* p, size_t n)
{
    size_t i = 0;
    for (; i + 8 <= n; i += 8)
        if (*(const UINT64*)(p + i)) return false;
    for (; i < n; i++)
        if (p[i]) return false;
    return true;
}

bool CreateParentDirs(const std::wstring& path)
{
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return true;
    std::wstring dir = path.substr(0, pos);
    if (dir.empty() || (dir.size() == 2 && dir[1] == L':')) return true;
    DWORD a = GetFileAttributesW(dir.c_str());
    if (a != INVALID_FILE_ATTRIBUTES) return (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (!CreateParentDirs(dir)) return false;
    return CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

// Der Name der Zwischendatei ist laenger als der des Images: ohne die Grenze von 260 Zeichen ansprechen, und sehr
// lange Dateinamen kuerzen (hoechstens 255 Zeichen je Name).
constexpr size_t kTempSuffix = 22;   // ".xxxxxxxx-xxxxxxxx.tmp"

std::wstring TempBase(const std::wstring& image)
{
    std::vector<wchar_t> b(image.size() + 8);
    DWORD n = GetFullPathNameW(image.c_str(), (DWORD)b.size(), b.data(), nullptr);
    std::wstring p = LongPath(n && n < b.size() ? std::wstring(b.data(), n) : image);
    const size_t name = p.find_last_of(L"\\/") + 1;
    if (p.size() - name > 255 - kTempSuffix) p.resize(name + 255 - kTempSuffix);
    return p;
}

// Zwischendatei beim Speichern: eigener Name je Vorgang, exklusiv neu angelegt. Der Destruktor schliesst
// und loescht sie, solange sie nicht an ihren Platz verschoben wurde - auch bei einer Ausnahme.
struct TempFile {
    HANDLE h = INVALID_HANDLE_VALUE;
    std::wstring path;
    ~TempFile() { Close(); if (!path.empty()) DeleteFileW(path.c_str()); }
    void Close() { if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); h = INVALID_HANDLE_VALUE; } }
};

bool CreateTemp(const std::wstring& base, TempFile& t)
{
    static std::atomic<unsigned> serial{ 0 };
    for (int i = 0; i < 100; i++) {
        wchar_t suf[48];
        swprintf_s(suf, L".%08lx-%08x.tmp", GetCurrentProcessId() ^ (DWORD)GetTickCount64(), ++serial);
        std::wstring p = base + suf;
        HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (h != INVALID_HANDLE_VALUE) { t.path = std::move(p); t.h = h; return true; }
        if (GetLastError() != ERROR_FILE_EXISTS) return false;
    }
    return false;
}

// Liegen gebliebene Zwischendateien dieses Images entfernen (Absturz oder Stromausfall beim Speichern), auch die
// mit dem festen Namen bis 1.7.4. Nur, was nach unserem Muster heisst, mit unserer Kennung beginnt (oder leer
// ist), gerade niemand offen hat und mindestens 10 Minuten alt ist oder aus der Zeit vor unserem Start stammt.
void RemoveStaleTemps(const std::wstring& target)
{
    size_t slash = target.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return;
    const std::wstring dir = target.substr(0, slash + 1), base = target.substr(slash + 1);
    UINT64 before = NowFt() - 10ull * 60 * 10000000;
    FILETIME started, unused;
    if (GetProcessTimes(GetCurrentProcess(), &started, &unused, &unused, &unused))
        before = std::max(before, ((UINT64)started.dwHighDateTime << 32) | started.dwLowDateTime);
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((target + L".*tmp").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> stale;
    struct Finder { HANDLE f; ~Finder() { FindClose(f); } } finder{ f };
    do {
        std::wstring n = fd.cFileName;
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || n.size() <= base.size() ||
            _wcsnicmp(n.c_str(), base.c_str(), base.size()) != 0) continue;
        std::wstring suf = Lower(n.substr(base.size()));
        bool ours = suf == L".tmp";
        if (suf.size() == kTempSuffix && suf[0] == L'.' && suf[9] == L'-' && suf.substr(18) == L".tmp") {
            ours = true;
            for (size_t i = 1; i < 18; i++)
                if (i != 9 && !iswxdigit(suf[i])) ours = false;
        }
        UINT64 written = ((UINT64)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        if (ours && written < before) stale.push_back(dir + n);
    } while (FindNextFileW(f, &fd));
    for (auto& p : stale) {
        HANDLE h = CreateFileW(p.c_str(), GENERIC_READ | DELETE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;   // in Benutzung
        char head[8];
        LARGE_INTEGER size{};
        bool own = GetFileSizeEx(h, &size) && (size.QuadPart == 0 || (ReadAll(h, head, 8) == ReadRes::Ok && memcmp(head, kMagic, 8) == 0));
        if (own) {
            FILE_DISPOSITION_INFO di{ TRUE };
            SetFileInformationByHandle(h, FileDispositionInfo, &di, sizeof di);
        }
        CloseHandle(h);
    }
}

} // namespace

// ----------------------------------------------------------------------- Schreiber

struct RamFs::ImageWriter {
    HANDLE h = INVALID_HANDLE_VALUE;
    bool compress = false;
    COMPRESSOR_HANDLE comp = nullptr;
    std::vector<BYTE> buf, out;
    size_t fill = 0;

    bool Init(HANDLE file, bool c)
    {
        h = file;
        compress = c;
        buf.resize(kBlock);
        if (compress) {
            if (!CreateCompressor(COMPRESS_ALGORITHM_XPRESS | COMPRESS_RAW, nullptr, &comp)) compress = false;
            else out.resize(kBlock + kBlock / 2);
        }
        return true;
    }
    ~ImageWriter() { if (comp) CloseCompressor(comp); }

    bool FlushBlock()
    {
        if (!fill) return true;
        BlockHeader bh{};
        bh.rawLen = (UINT32)fill;
        bh.crc = Crc(buf.data(), fill);
        const BYTE* data = buf.data();
        bh.storedLen = (UINT32)fill;
        bh.method = 0;
        if (compress) {
            SIZE_T cs = 0;
            if (Compress(comp, buf.data(), fill, out.data(), out.size(), &cs) && cs < fill) {
                data = out.data();
                bh.storedLen = (UINT32)cs;
                bh.method = 1;
            }
        }
        if (!WriteAll(h, &bh, sizeof bh) || !WriteAll(h, data, bh.storedLen)) return false;
        fill = 0;
        return true;
    }

    bool Put(const void* p, size_t n)
    {
        const BYTE* b = (const BYTE*)p;
        while (n) {
            size_t k = std::min(n, kBlock - fill);
            memcpy(buf.data() + fill, b, k);
            fill += k; b += k; n -= k;
            if (fill == kBlock && !FlushBlock()) return false;
        }
        return true;
    }
    template <class T> bool PutV(const T& v) { return Put(&v, sizeof v); }
    bool PutStr(const std::wstring& s)
    {
        UINT16 l = (UINT16)std::min<size_t>(s.size(), 32767);
        return PutV(l) && Put(s.data(), l * sizeof(WCHAR));
    }
    bool PutBlob(const std::vector<UINT8>& v)
    {
        UINT32 l = (UINT32)v.size();
        return PutV(l) && (l == 0 || Put(v.data(), l));
    }
    bool Finish()
    {
        if (!FlushBlock()) return false;
        BlockHeader end{};
        return WriteAll(h, &end, sizeof end);
    }
};

// ----------------------------------------------------------------------- Leser

struct RamFs::ImageReader {
    HANDLE h = INVALID_HANDLE_VALUE;
    DECOMPRESSOR_HANDLE dec = nullptr;
    std::vector<BYTE> buf, in;
    size_t pos = 0, len = 0;
    ImageLoad res = ImageLoad::Damaged;   // Art des letzten Fehlers (Text in err)
    std::wstring err;

    bool Fail(ImageLoad r, std::wstring text) { res = r; err = std::move(text); return false; }
    bool Read(void* p, size_t n)
    {
        ReadRes rr = ReadAll(h, p, n);
        if (rr == ReadRes::Ok) return true;
        DWORD e = GetLastError();
        if (rr == ReadRes::Eof) return Fail(ImageLoad::Damaged, Tr(L"Image ist abgeschnitten.", L"Image is truncated."));
        return Fail(ImageLoad::ReadError, TrF(L"Lesefehler: %s", L"Read error: %s", Win32Message(e).c_str()));
    }

    bool Init(HANDLE file)
    {
        h = file;
        buf.resize(kBlock);
        in.resize(kBlock + kBlock / 2);
        if (!CreateDecompressor(COMPRESS_ALGORITHM_XPRESS | COMPRESS_RAW, nullptr, &dec))
            return Fail(ImageLoad::NoMemory, Tr(L"Dekompressor nicht verfügbar.", L"Decompressor not available."));
        return true;
    }
    ~ImageReader() { if (dec) CloseDecompressor(dec); }

    bool NextBlock()
    {
        BlockHeader bh;
        if (!Read(&bh, sizeof bh)) return false;
        if (bh.rawLen == 0) return Fail(ImageLoad::Damaged, Tr(L"Unerwartetes Ende des Images.", L"Unexpected end of image."));
        if (bh.rawLen > kBlock || bh.storedLen > in.size() || (bh.method == 0 && bh.storedLen != bh.rawLen))
            return Fail(ImageLoad::Damaged, Tr(L"Image ist beschädigt (Blockkopf).", L"Image is damaged (block header)."));
        if (bh.method == 0) {
            if (!Read(buf.data(), bh.rawLen)) return false;
        } else if (bh.method == 1) {
            if (!Read(in.data(), bh.storedLen)) return false;
            SIZE_T outLen = 0;
            if (!Decompress(dec, in.data(), bh.storedLen, buf.data(), bh.rawLen, &outLen) || outLen != bh.rawLen)
                return Fail(ImageLoad::Damaged, Tr(L"Image ist beschädigt (Entpacken).", L"Image is damaged (decompression)."));
        } else {
            return Fail(ImageLoad::Damaged, Tr(L"Image ist beschädigt (Verfahren).", L"Image is damaged (method)."));
        }
        if (Crc(buf.data(), bh.rawLen) != bh.crc)
            return Fail(ImageLoad::Damaged, Tr(L"Image ist beschädigt (Prüfsumme).", L"Image is damaged (checksum)."));
        pos = 0;
        len = bh.rawLen;
        return true;
    }

    bool Get(void* p, size_t n)
    {
        BYTE* b = (BYTE*)p;
        while (n) {
            if (pos == len && !NextBlock()) return false;
            size_t k = std::min(n, len - pos);
            memcpy(b, buf.data() + pos, k);
            pos += k; b += k; n -= k;
        }
        return true;
    }
    template <class T> bool GetV(T& v) { return Get(&v, sizeof v); }
    bool GetStr(std::wstring& s)
    {
        UINT16 l;
        if (!GetV(l)) return false;
        s.resize(l);
        return l == 0 || Get(s.data(), l * sizeof(WCHAR));
    }
    bool GetBlob(std::vector<UINT8>& v, size_t maxLen)
    {
        UINT32 l;
        if (!GetV(l)) return false;
        if (l > maxLen) return Fail(ImageLoad::Damaged, Tr(L"Image ist beschädigt (Feldlänge).", L"Image is damaged (field length)."));
        v.resize(l);
        return l == 0 || Get(v.data(), l);
    }
};

// ----------------------------------------------------------------------- Speichern

bool RamFs::WriteNodeRec(ImageWriter& w, Node* n, const std::wstring& rel, std::wstring& err)
{
    Shared nl(&n->lock);
    UINT8 type = n->isStream ? RecStream : (n->IsDir() ? RecDir : RecFile);
    bool ok = w.PutV(type) && w.PutStr(rel) &&
        w.PutV(n->attributes) && w.PutV(n->reparseTag) &&
        w.PutV(n->creationTime) && w.PutV(n->lastAccessTime) && w.PutV(n->lastWriteTime) && w.PutV(n->changeTime) &&
        w.PutBlob(n->sd) && w.PutBlob(n->reparse) &&
        w.PutV(n->fileSize) && w.PutV(n->allocSize);
    auto writeError = [&] { err = TrF(L"Schreibfehler: %s", L"Write error: %s", Win32Message(GetLastError()).c_str()); return false; };
    if (!ok) return writeError();
    if (type != RecDir && n->fileSize) {
        std::vector<UINT8> tmp(kChunk);
        UINT64 chunks = (n->fileSize + kChunk - 1) / kChunk;
        for (UINT64 c = 0; c < chunks; c++) {
            size_t k = (size_t)std::min<UINT64>(kChunk, n->fileSize - c * kChunk);
            bool present = c < n->chunks.size() && n->chunks[(size_t)c].p != nullptr;
            if (present) {
                // Laesst sich ein Block nicht lesen, das Speichern abbrechen: Das bisherige Image bleibt.
                NTSTATUS st = ReadRange(n, c * kChunk, tmp.data(), k);
                if (!NT_SUCCESS(st)) {
                    err = st == STATUS_INSUFFICIENT_RESOURCES
                        ? std::wstring(Tr(L"Zu wenig Arbeitsspeicher zum Speichern.", L"Not enough memory to save."))
                        : TrF(L"Datei %s konnte nicht entpackt werden.", L"File %s could not be decompressed.", rel.c_str());
                    return false;
                }
                if (AllZero(tmp.data(), k)) present = false;
            }
            UINT8 flag = present ? 1 : 0;
            if (!w.PutV(flag) || (present && !w.Put(tmp.data(), k))) return writeError();
        }
    }
    return true;
}

bool RamFs::SaveTree(ImageWriter& w, Node* dir, const std::wstring& rel, std::wstring& err)
{
    for (auto& kv : *dir->children) {
        Node* c = kv.second;
        std::wstring cr = rel.empty() ? c->name : rel + L"\\" + c->name;
        if (!WriteNodeRec(w, c, cr, err)) return false;
        if (c->streams)
            for (auto& s : *c->streams)
                if (!WriteNodeRec(w, s.second, cr + L":" + s.second->name, err)) return false;
        if (c->IsDir() && !SaveTree(w, c, cr, err)) return false;
    }
    return true;
}

bool RamFs::SaveImage(const std::wstring& path, bool compress, std::wstring& err)
{
    try {
        if (path.size() >= 2 && path[1] == L':' && towupper(path[0]) == towupper(opt_.letter)) {
            err = Tr(L"Das Image darf nicht auf dem RAM-Laufwerk selbst liegen.", L"The image must not be stored on the RAM drive itself.");
            return false;
        }
        if (!CreateParentDirs(path)) { err = Tr(L"Zielordner kann nicht angelegt werden.", L"Cannot create the target folder."); return false; }
        // ohne gehaltene Sperren: der Treiber schreibt dabei ueber uns zurueck. Bleibt der Windows-Cache
        // beim Schliessen erhalten, ist der Flush Pflicht - sonst fehlten juengste Aenderungen im Image.
        if (!FlushVolume() && opt_.useCache && opt_.keepCache) {
            err = Tr(L"Der Windows-Cache des Laufwerks konnte nicht zurückgeschrieben werden; das Image wurde nicht gespeichert.",
                     L"The drive's Windows cache could not be written back; the image was not saved.");
            return false;
        }
        const std::wstring base = TempBase(path);
        RemoveStaleTemps(base);
        TempFile tmp;
        auto failed = [&](const wchar_t* text) { err = text + Win32Message(GetLastError()); return false; };
        if (!CreateTemp(base, tmp)) return failed(Tr(L"Image-Datei kann nicht angelegt werden: ", L"Cannot create the image file: "));
        {
            FileHeader fh{};
            memcpy(fh.magic, kMagic, 8);
            fh.version = kVersion;
            fh.flags = compress ? 1 : 0;
            fh.capacity = capacity_;
            fh.created = NowFt();
            std::wstring lbl = Label();
            fh.labelLen = (UINT32)std::min<size_t>(lbl.size(), 32);
            memcpy(fh.label, lbl.data(), fh.labelLen * sizeof(WCHAR));
            if (!WriteAll(tmp.h, &fh, sizeof fh)) return failed(Tr(L"Schreibfehler: ", L"Write error: "));
        }
        {
            ImageWriter w;
            w.Init(tmp.h, compress);
            {
                Shared tl(&tree_);
                if (!WriteNodeRec(w, root_, L"", err) || !SaveTree(w, root_, L"", err)) return false;
            }
            UINT8 end = RecEnd;
            if (!w.PutV(end) || !w.Finish()) return failed(Tr(L"Schreibfehler: ", L"Write error: "));
        }
        if (!FlushFileBuffers(tmp.h)) return failed(Tr(L"Image konnte nicht auf den Datenträger geschrieben werden: ", L"The image could not be written to disk: "));
        tmp.Close();
        if (!MoveFileExW(tmp.path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return failed(Tr(L"Image konnte nicht ersetzt werden: ", L"The image could not be replaced: "));
        tmp.path.clear();   // jetzt das Image selbst: nicht loeschen
        return true;
    } catch (const std::bad_alloc&) {
        err = Tr(L"Zu wenig Arbeitsspeicher zum Speichern.", L"Not enough memory to save.");
        return false;
    }
}

// ----------------------------------------------------------------------- Laden

ImageLoad RamFs::LoadImage(const std::wstring& path, std::wstring& err, DWORD* openErr)
{
    if (openErr) *openErr = 0;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (openErr) *openErr = e;
        err = TrF(L"Image-Datei kann nicht geöffnet werden: %s", L"Cannot open the image file: %s", Win32Message(e).c_str());
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? ImageLoad::Missing : ImageLoad::NotOpened;
    }
    struct Closer { HANDLE h; ~Closer() { CloseHandle(h); } } closer{ h };
    try {
        ImageReader r;
        if (!r.Init(h)) { err = r.err; return r.res; }
        FileHeader fh{};
        if (!r.Read(&fh, sizeof fh)) {
            if (r.res != ImageLoad::Damaged) { err = r.err; return r.res; }
            memset(&fh, 0, sizeof fh);   // zu kurz
        }
        if (memcmp(fh.magic, kMagic, 8) != 0) {
            err = Tr(L"Keine RamDiskBox-Image-Datei.", L"Not a RamDiskBox image file.");
            return ImageLoad::Damaged;
        }
        if (fh.version != kVersion) {
            err = TrF(L"Unbekannte Image-Version (%lu).", L"Unknown image version (%lu).", fh.version);
            return ImageLoad::Version;
        }
        ImageLoad res = LoadRecords(r, err);
        // ausserhalb der Namensraumsperre: EnqueueAll sperrt selbst (geteilt)
        if (res == ImageLoad::Ok && compLevel_.load() > 0) EnqueueAll();
        return res;
    } catch (const std::bad_alloc&) {
        err = Tr(L"Zu wenig Arbeitsspeicher zum Laden des Images.", L"Not enough memory to load the image.");
        return ImageLoad::NoMemory;
    }
}

ImageLoad RamFs::LoadRecords(ImageReader& r, std::wstring& err)
{
    auto damaged = [&](const std::wstring& text) { err = text; return ImageLoad::Damaged; };
    auto failed = [&] { err = r.err; return r.res; };
    Excl tl(&tree_);
    std::vector<UINT8> tmp(kChunk);
    for (;;) {
        UINT8 type;
        if (!r.GetV(type)) return failed();
        if (type == RecEnd) break;
        if (type != RecDir && type != RecFile && type != RecStream) return damaged(Tr(L"Image ist beschädigt (Satzart).", L"Image is damaged (record type)."));
        std::wstring rel;
        UINT32 attrs, tag;
        UINT64 ct, at, wt, cht, fsize, asize;
        std::vector<UINT8> sd, rp;
        if (!r.GetStr(rel) || !r.GetV(attrs) || !r.GetV(tag) || !r.GetV(ct) || !r.GetV(at) || !r.GetV(wt) ||
            !r.GetV(cht) || !r.GetBlob(sd, 65536) || !r.GetBlob(rp, 16 * 1024 + 8) || !r.GetV(fsize) || !r.GetV(asize))
            return failed();
        Node* n = nullptr;
        if (rel.empty()) {
            if (type != RecDir) return damaged(Tr(L"Image ist beschädigt (Wurzel).", L"Image is damaged (root)."));
            n = root_;
            n->attributes = attrs | FILE_ATTRIBUTE_DIRECTORY;
            n->creationTime = ct; n->lastAccessTime = at; n->lastWriteTime = wt; n->changeTime = cht;
            if (!sd.empty() && IsValidSecurityDescriptor(sd.data())) n->sd = sd;
            continue;
        }
        std::wstring full = L"\\" + rel;
        ParsedPath pp;
        if (!ParsePath(full.c_str(), pp) || pp.comps.empty() || ((type == RecStream) != !pp.stream.empty()))
            return damaged(Tr(L"Image ist beschädigt (Pfad).", L"Image is damaged (path)."));
        Node* existing = nullptr;
        Node* parent = nullptr;
        NTSTATUS st = Find(pp, &existing, &parent);
        if (NT_SUCCESS(st) || st != STATUS_OBJECT_NAME_NOT_FOUND || !parent)
            return damaged(TrF(L"Image ist beschädigt (Struktur: %s).", L"Image is damaged (structure: %s).", rel.c_str()));
        n = NewNode();
        if (type == RecStream) {
            n->isStream = true;
            n->name = pp.stream;
        } else {
            n->name = pp.comps.back();
            n->attributes = attrs;
            n->reparseTag = tag;
            n->creationTime = ct; n->lastAccessTime = at; n->lastWriteTime = wt; n->changeTime = cht;
            n->indexNumber = nextIndex_++;
            n->sd = (!sd.empty() && IsValidSecurityDescriptor(sd.data())) ? sd : parent->sd;
            if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) n->reparse = rp;
            if (type == RecDir) {
                n->attributes |= FILE_ATTRIBUTE_DIRECTORY;
                n->children = new NodeMap;
            } else {
                n->attributes &= ~FILE_ATTRIBUTE_DIRECTORY;
            }
        }
        Link(parent, n);
        if (type != RecDir) {
            UINT64 a = std::max<UINT64>((fsize + kAllocUnit - 1) / kAllocUnit * kAllocUnit,
                asize / kAllocUnit * kAllocUnit);
            if (!Charge(n, a)) {
                err = Tr(L"Das Image ist größer als das Laufwerk. Bitte die Größe erhöhen.", L"The image is larger than the drive. Please increase the size.");
                return ImageLoad::TooSmall;
            }
            n->fileSize = fsize;
            UINT64 chunks = (fsize + kChunk - 1) / kChunk;
            for (UINT64 c = 0; c < chunks; c++) {
                UINT8 flag;
                if (!r.GetV(flag)) return failed();
                if (!flag) continue;
                size_t k = (size_t)std::min<UINT64>(kChunk, fsize - c * kChunk);
                if (!r.Get(tmp.data(), k)) return failed();
                if (!NT_SUCCESS(WriteRange(n, c * kChunk, tmp.data(), k))) {
                    err = Tr(L"Zu wenig Arbeitsspeicher zum Laden des Images.", L"Not enough memory to load the image.");
                    return ImageLoad::NoMemory;
                }
            }
            n->compDirty = false;
        }
    }
    return ImageLoad::Ok;
}

} // namespace rdb
