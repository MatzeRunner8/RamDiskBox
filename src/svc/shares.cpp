// Netzwerkfreigaben (SMB) auf RAM-Laufwerken.
//
// Der Server-Dienst (LanmanServer) legt beim Hochfahren die gespeicherten Freigaben an. Startet er vor
// RamDiskBox, gibt es den Pfad R:\ noch nicht und die Freigabe fehlt danach. Aus- und Einhaengen im
// laufenden Betrieb aendert an einer Freigabe dagegen nichts. Deshalb merkt sich der Dienst die Freigaben
// seiner Laufwerke (INI-Abschnitt [Shares.<L>]) und legt fehlende nach einem Start des Server-Dienstes
// wieder an (Host::SyncShares).
#include "shares.h"
#include "../common/common.h"
#include <lm.h>
#include <sddl.h>
#include <cwctype>

namespace rdb {

// ----------------------------------------------------------------------- INI-Format

// Die Profile-API kuerzt Leerzeichen am Rand und entfernt Anfuehrungszeichen; '|' trennt die Felder.
static std::wstring Esc(const std::wstring& s)
{
    std::wstring r;
    for (wchar_t c : s) {
        if (c == L'%' || c == L'|' || c == L'"' || c == L'\'' || c <= L' ') {
            wchar_t b[8];
            swprintf_s(b, L"%%%04X", (unsigned)c);
            r += b;
        } else {
            r += c;
        }
    }
    return r;
}

static bool Unesc(const std::wstring& s, std::wstring& out)
{
    out.clear();
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != L'%') { out += s[i]; continue; }
        if (i + 5 > s.size()) return false;
        unsigned v = 0;
        for (size_t k = 1; k <= 4; k++) {
            wchar_t c = s[i + k];
            v <<= 4;
            if (c >= L'0' && c <= L'9') v |= c - L'0';
            else if (c >= L'A' && c <= L'F') v |= c - L'A' + 10;
            else if (c >= L'a' && c <= L'f') v |= c - L'a' + 10;
            else return false;
        }
        out += (wchar_t)v;
        i += 4;
    }
    return true;
}

// Version|Typ|MaxUses|Flags|Pfad|Kommentar|SDDL
std::wstring ShareDef::Encode() const
{
    wchar_t num[64];
    swprintf_s(num, L"1|%lu|%lu|%lu|", type, maxUses, flags);
    return num + Esc(path) + L"|" + Esc(remark) + L"|" + Esc(sddl);
}

bool ShareDef::Decode(const std::wstring& name, const std::wstring& value, ShareDef& out)
{
    std::vector<std::wstring> f;
    size_t a = 0;
    for (;;) {
        size_t b = value.find(L'|', a);
        f.push_back(value.substr(a, b == std::wstring::npos ? std::wstring::npos : b - a));
        if (b == std::wstring::npos) break;
        a = b + 1;
    }
    if (f.size() != 7 || f[0] != L"1" || name.empty()) return false;
    ShareDef d;
    d.name = name;
    d.type = (DWORD)ToU64(f[1]);
    d.maxUses = (DWORD)ToU64(f[2], (DWORD)-1);
    d.flags = (DWORD)ToU64(f[3]);
    if (!Unesc(f[4], d.path) || !Unesc(f[5], d.remark) || !Unesc(f[6], d.sddl)) return false;
    if (d.path.size() < 2 || d.path[1] != L':') return false;
    out = d;
    return true;
}

bool ShareDef::OnDrive(wchar_t letter) const
{
    return path.size() >= 2 && towupper(path[0]) == towupper(letter) && path[1] == L':' &&
           (path.size() == 2 || path[2] == L'\\');
}

std::wstring ShareDef::RelPath() const
{
    std::wstring r = path.size() > 3 ? path.substr(3) : L"";
    while (!r.empty() && r.back() == L'\\') r.pop_back();
    return r;
}

// ----------------------------------------------------------------------- Server-Dienst

DWORD EnumDiskShares(std::vector<ShareDef>& out)
{
    out.clear();
    DWORD resume = 0;
    NET_API_STATUS st;
    do {
        LPBYTE buf = nullptr;
        DWORD read = 0, total = 0;
        st = NetShareEnum(nullptr, 502, &buf, MAX_PREFERRED_LENGTH, &read, &total, &resume);
        if (st != NERR_Success && st != ERROR_MORE_DATA) {
            if (buf) NetApiBufferFree(buf);
            return st;
        }
        auto* a = (SHARE_INFO_502*)buf;
        for (DWORD i = 0; i < read; i++) {
            const SHARE_INFO_502& si = a[i];
            // nur dauerhafte Ordnerfreigaben, keine Verwaltungsfreigaben (C$, ADMIN$) oder temporaeren
            if ((si.shi502_type & STYPE_MASK) != STYPE_DISKTREE || (si.shi502_type & (STYPE_SPECIAL | STYPE_TEMPORARY))) continue;
            if (!si.shi502_netname || !si.shi502_path) continue;
            ShareDef d;
            d.name = si.shi502_netname;
            d.path = si.shi502_path;
            d.remark = si.shi502_remark ? si.shi502_remark : L"";
            d.type = si.shi502_type;
            d.maxUses = si.shi502_max_uses;
            if (si.shi502_security_descriptor) {
                LPWSTR s = nullptr;
                d.sddlOk = IsValidSecurityDescriptor(si.shi502_security_descriptor) &&
                    ConvertSecurityDescriptorToStringSecurityDescriptorW(si.shi502_security_descriptor, SDDL_REVISION_1,
                        OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &s, nullptr);
                if (d.sddlOk) d.sddl = s;
                if (s) LocalFree(s);
            }
            out.push_back(std::move(d));
        }
        if (buf) NetApiBufferFree(buf);
    } while (st == ERROR_MORE_DATA);
    return NERR_Success;
}

DWORD ShareFlags(const std::wstring& name, DWORD& flags)
{
    LPBYTE buf = nullptr;
    NET_API_STATUS st = NetShareGetInfo(nullptr, const_cast<LPWSTR>(name.c_str()), 1005, &buf);
    if (st == NERR_Success && buf) flags = ((SHARE_INFO_1005*)buf)->shi1005_flags;
    if (buf) NetApiBufferFree(buf);
    return st;
}

DWORD QueryShare(const std::wstring& name, std::wstring& path)
{
    LPBYTE buf = nullptr;
    NET_API_STATUS st = NetShareGetInfo(nullptr, const_cast<LPWSTR>(name.c_str()), 2, &buf);
    if (st == NERR_Success && buf) {
        auto* si = (SHARE_INFO_2*)buf;
        path = si->shi2_path ? si->shi2_path : L"";
    }
    if (buf) NetApiBufferFree(buf);
    return st;
}

DWORD AddShare(const ShareDef& d, DWORD* flagsErr)
{
    if (flagsErr) *flagsErr = 0;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!d.sddl.empty() && !ConvertStringSecurityDescriptorToSecurityDescriptorW(d.sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
        return GetLastError();
    SHARE_INFO_502 si{};
    si.shi502_netname = const_cast<LPWSTR>(d.name.c_str());
    si.shi502_type = d.type & ~(STYPE_SPECIAL | STYPE_TEMPORARY);
    si.shi502_remark = const_cast<LPWSTR>(d.remark.c_str());
    si.shi502_permissions = 0;      // nur bei Freigabe-Sicherheit (Windows 9x) von Bedeutung
    si.shi502_max_uses = d.maxUses;
    si.shi502_path = const_cast<LPWSTR>(d.path.c_str());
    si.shi502_security_descriptor = sd;
    DWORD parm = 0;
    NET_API_STATUS st = NetShareAdd(nullptr, 502, (LPBYTE)&si, &parm);
    if (sd) LocalFree(sd);
    if (st == NERR_Success && d.flags) {
        SHARE_INFO_1005 f{ d.flags };
        NET_API_STATUS fs = NetShareSetInfo(nullptr, const_cast<LPWSTR>(d.name.c_str()), 1005, (LPBYTE)&f, nullptr);
        if (flagsErr) *flagsErr = fs;
    }
    return st;
}

DWORD LanmanServerPid()
{
    DWORD pid = 0;
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return 0;
    SC_HANDLE svc = OpenServiceW(scm, L"LanmanServer", SERVICE_QUERY_STATUS);
    if (svc) {
        SERVICE_STATUS_PROCESS ssp{};
        DWORD need = 0;
        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, (LPBYTE)&ssp, sizeof ssp, &need) &&
            ssp.dwCurrentState == SERVICE_RUNNING)
            pid = ssp.dwProcessId ? ssp.dwProcessId : 1;
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return pid;
}

std::wstring NetMessage(DWORD code)
{
    if (code >= NERR_BASE && code <= MAX_NERR) {
        static HMODULE mod = LoadLibraryExW(L"netmsg.dll", nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (mod) {
            wchar_t* msg = nullptr;
            const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS;
            DWORD lang = CurrentLanguage() == Lang::En ? MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US) : MAKELANGID(LANG_GERMAN, SUBLANG_GERMAN);
            DWORD n = FormatMessageW(flags, mod, code, lang, (LPWSTR)&msg, 0, nullptr);
            if (!n) n = FormatMessageW(flags, mod, code, 0, (LPWSTR)&msg, 0, nullptr);
            std::wstring s = n ? Trim(std::wstring(msg, n)) : L"";
            if (msg) LocalFree(msg);
            if (!s.empty()) {
                wchar_t c[24];
                swprintf_s(c, L" (%lu)", code);
                return s + c;
            }
        }
    }
    return Win32Message(code);
}

bool ShareErrorTransient(DWORD code)
{
    switch (code) {
    case NERR_ServerNotStarted:
    case RPC_S_SERVER_UNAVAILABLE:
    case RPC_S_SERVER_TOO_BUSY:
    case RPC_S_UNKNOWN_IF:
    case RPC_S_CALL_FAILED:
    case RPC_S_CALL_FAILED_DNE:
    case ERROR_SERVICE_NOT_ACTIVE:
    case ERROR_NOT_READY:
    case ERROR_PATH_NOT_FOUND:       // Laufwerk fuer den Server-Dienst noch nicht sichtbar
    case NERR_UnknownDevDir:
        return true;
    }
    return false;
}

} // namespace rdb
