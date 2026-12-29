#pragma once
// Netzwerkfreigaben (SMB) auf RAM-Laufwerken merken und nach dem Hochfahren wiederherstellen.
#include <windows.h>
#include <string>
#include <vector>

namespace rdb {

struct ShareDef {
    std::wstring name;     // Freigabename
    std::wstring path;     // z. B. R:\ oder R:\Projekte
    std::wstring remark;
    std::wstring sddl;     // Freigabeberechtigungen (leer = Standard von Windows)
    bool sddlOk = true;    // false: Berechtigungen vorhanden, aber nicht lesbar (EnumDiskShares)
    DWORD type = 0;        // STYPE_DISKTREE (ohne STYPE_SPECIAL/STYPE_TEMPORARY)
    DWORD maxUses = (DWORD)-1;
    DWORD flags = 0;       // SHARE_INFO_1005: Offline-Verfuegbarkeit, zugriffsbasierte Aufzaehlung, Verschluesselung ...

    std::wstring Encode() const;                                            // INI-Wert
    static bool Decode(const std::wstring& name, const std::wstring& value, ShareDef& out);
    bool OnDrive(wchar_t letter) const;                                     // Pfad liegt auf <letter>:
    std::wstring RelPath() const;                                           // Ordner unterhalb der Wurzel ("" = Wurzel)
};

// Alle dauerhaften Datentraeger-Freigaben dieses PCs (Level 502, braucht Adminrechte bzw. SYSTEM).
// Rueckgabe NERR_Success oder Fehlercode; flags werden nicht gefuellt (ShareFlags).
DWORD EnumDiskShares(std::vector<ShareDef>& out);
DWORD ShareFlags(const std::wstring& name, DWORD& flags);
// NERR_Success: vorhanden (path = Pfad); NERR_NetNameNotFound: fehlt; sonst Fehler (z. B. Server laeuft nicht)
DWORD QueryShare(const std::wstring& name, std::wstring& path);
// Freigabe anlegen (mit Berechtigungen und flags); flagsErr = Fehler beim Setzen der flags (0 = ok)
DWORD AddShare(const ShareDef& d, DWORD* flagsErr = nullptr);
// Prozess-ID des laufenden Server-Dienstes (LanmanServer), 0 = laeuft nicht
DWORD LanmanServerPid();
// Fehlertext auch fuer NERR_-Codes (netmsg.dll)
std::wstring NetMessage(DWORD code);
// Fehler, bei denen ein neuer Versuch spaeter helfen kann (Server-Dienst startet gerade o. ae.)
bool ShareErrorTransient(DWORD code);

} // namespace rdb
